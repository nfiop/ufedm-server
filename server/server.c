/*
 * SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 Liav A
 */

#include "server/server.h"
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* Imported from compiled & installed libuv */
#include "uv.h"

/* Imported from compiled & installed libnghttp2 */
#include "nghttp2/nghttp2.h"

/* Imported from libufedmd */
#include "ufedmd-common/macros.h"

#include "config/server_context.h"
#include "server/platform/platform.h"
#include "server/protocol.h"
#include "server/signal_handler.h"
#include "server/version.h"

#include "common/logger.h"
#include "common/parse_int.h"
#include "common/uv_errno.h"

#define MAX_BODY (1024 * 1024)

static pthread_t s_worker;
static uv_loop_t *s_loop;
static uv_tcp_t s_tcp4_server;
static uv_tcp_t s_tcp6_server;
static uv_pipe_t s_unix_server;
static bool s_server_unix_initialized = false;
static bool s_server_tcp4_initialized = false;
static bool s_server_tcp6_initialized = false;

typedef struct client client_t;
typedef struct request request_t;
typedef struct response_context response_context_t;

struct request {
	int32_t stream_id;
	char method[32];
	char raw_path[1024];
	char path[1024];
	struct imnand_request request_details;

	char *body;
	size_t body_len;
};

struct response_context {
	int32_t stream_id;

	char8_t *body;
	size_t body_len;
	size_t offset;

	response_context_t *next;
};

enum client_conn_type {
	CLIENT_CONN_TYPE_TCP,
	CLIENT_CONN_TYPE_PIPE,
};

struct client {
	enum client_conn_type conn_type;
	union {
		uv_tcp_t tcp;
		uv_pipe_t pipe;
	};

	nghttp2_session *session;

	int closing;
	atomic_uint refs;
	response_context_t *responses;
};

static void free_client_resources(client_t *c)
{
	response_context_t *r;
	if (c->session)
		nghttp2_session_del(c->session);

	r = c->responses;

	while (r) {
		response_context_t *next = r->next;
		free(r->body);
		free(r);
		r = next;
	}
}

static void client_free(client_t *c)
{
	free_client_resources(c);
	free(c);
}

static inline void client_ref(client_t *client)
{
	atomic_fetch_add_explicit(&client->refs, 1, memory_order_relaxed);
}

static inline void client_unref(client_t *client)
{
	if (atomic_fetch_sub_explicit(&client->refs, 1, memory_order_acq_rel) ==
	    1) {
		client_free(client);
	}
}

typedef struct {
	uv_work_t work;

	client_t *client;
	request_t *request;

	unsigned http_response_code;
	char8_t *result;
	size_t result_len;
} job_t;

static void on_tcp_closed(uv_handle_t *handle)
{
	client_t *c = handle->data;
	client_unref(c);
}

static void close_client(client_t *c)
{
	uv_stream_t *s;
	if (c->closing)
		return;

	c->closing = 1;

	s = (c->conn_type == CLIENT_CONN_TYPE_TCP) ? (uv_stream_t *)&c->tcp
						   : (uv_stream_t *)&c->pipe;
	uv_read_stop((uv_stream_t *)s);
	uv_close((uv_handle_t *)s, on_tcp_closed);
}

static void free_request(request_t *r)
{
	if (!r)
		return;

	free(r->body);
	free(r);
}

static nghttp2_ssize read_response(nghttp2_session *session, int32_t stream_id,
    uint8_t *buf, size_t length, uint32_t *flags, nghttp2_data_source *source,
    void *user_data)
{
	UNUSED(session);
	UNUSED(stream_id);
	UNUSED(user_data);
	response_context_t *r = source->ptr;

	size_t remaining = r->body_len - r->offset;
	size_t n = remaining < length ? remaining : length;

	memcpy(buf, r->body + r->offset, n);
	r->offset += n;

	if (r->offset == r->body_len)
		*flags |= NGHTTP2_DATA_FLAG_EOF;

	return (nghttp2_ssize)n;
}

typedef struct {
	uv_write_t req;
	char *data;
} write_request_t;

static void on_write_done(uv_write_t *req, int status)
{
	write_request_t *wr = (write_request_t *)req;

	client_t *c = req->handle->data;

	free(wr->data);
	free(wr);

	if (status < 0 && !c->closing)
		close_client(c);
}

static void flush_http2(client_t *c)
{
	int rv;
	uv_stream_t *s;
	const uint8_t *data;
	write_request_t *wr;
	nghttp2_ssize len;

	if (c->closing)
		return;

	s = (c->conn_type == CLIENT_CONN_TYPE_TCP) ? (uv_stream_t *)&c->tcp
						   : (uv_stream_t *)&c->pipe;

	while ((len = nghttp2_session_mem_send2(c->session, &data)) > 0) {
		wr = zalloc_obj(wr);

		if (!wr) {
			close_client(c);
			return;
		}

		wr->data = malloc((size_t)len);

		if (!wr->data) {
			free(wr);
			close_client(c);
			return;
		}

		memcpy(wr->data, data, (size_t)len);

		uv_buf_t buf = uv_buf_init(wr->data, (unsigned int)len);

		rv = uv_write(&wr->req, s, &buf, 1, on_write_done);
		if (rv < 0) {
			free(wr->data);
			free(wr);
			close_client(c);
			return;
		}
	}

	if (len < 0)
		close_client(c);
}

/* Response submission (EVENT LOOP ONLY) */
static void submit_response(client_t *c, int32_t stream_id,
    unsigned http_res_code, char8_t *body, size_t body_len)
{
	response_context_t *r;
	uint8_t status_name[] = ":status";
	char status_value[4];
	uint8_t type_name[] = "content-type";
	uint8_t type_value[] = "text/plain";

	snprintf(status_value, sizeof(status_value), "%03u", http_res_code);
	nghttp2_nv headers[] = {
	    {status_name, (uint8_t *)status_value, 7, 3, NGHTTP2_NV_FLAG_NONE},
	    {type_name, type_value, 12, 10, NGHTTP2_NV_FLAG_NONE}};

	r = zalloc_obj(r);
	if (!r) {
		free(body);
		close_client(c);
		return;
	}

	r->stream_id = stream_id;
	r->body = body;
	r->body_len = body_len;

	nghttp2_data_provider provider = {
	    .source.ptr = r, .read_callback = read_response};

	int rv = nghttp2_submit_response(
	    c->session, stream_id, headers, 2, &provider);

	if (rv != 0) {
		free(r->body);
		free(r);
		return;
	}

	r->next = c->responses;
	c->responses = r;

	flush_http2(c);
}

static int on_stream_close(nghttp2_session *session, int32_t stream_id,
    uint32_t error_code, void *user_data)
{
	UNUSED(error_code);
	UNUSED(session);

	client_t *c = user_data;

	response_context_t **p = &c->responses;

	while (*p) {
		response_context_t *r = *p;

		if (r->stream_id == stream_id) {
			*p = r->next;

			free(r->body);
			free(r);
			break;
		}

		p = &r->next;
	}

	return 0;
}

typedef int (*cmd_parse_func_t)(
    struct imnand_request *r, size_t parameter_idx, const char *parameter);

typedef http_res_code_t (*cmd_work_func_t)(
    request_t *r, char8_t **buf, size_t *buf_size);

#define REMAINING_PARAMETERS(__params_count, __current_idx)                    \
	(__params_count - 1 - __current_idx)

static int imnand_protocol_cmd_with_bus_locator_and_slot_id(
    struct imnand_request *r, size_t parameter_idx, const char *parameter)
{
	static size_t params_count = 3;
	if (parameter_idx == 0) {
		if (parse_decimal_u8(parameter, &r->bus_id_locator.bus_type) <
		    0)
			return -1;
		if (r->bus_id_locator.bus_type >= __NAND_BUS_TYPE_MAX)
			return -1;
		return REMAINING_PARAMETERS(params_count, parameter_idx);
	}

	if (parameter_idx == 1) {
		if (parse_decimal_u64(parameter, &r->bus_id_locator.bus_num) <
		    0)
			return -1;
		if (r->bus_id_locator.bus_type >= __NAND_BUS_TYPE_MAX)
			return -1;
		return REMAINING_PARAMETERS(params_count, parameter_idx);
	}

	if (parameter_idx == 2) {
		if (parse_decimal_u64(parameter, &r->slot_idx) < 0)
			return -1;
		return REMAINING_PARAMETERS(params_count, parameter_idx);
	}

	return 0;
}

static int imnand_protocol_cmd_with_bus_locator_and_slot_id_and_uuid(
    struct imnand_request *r, size_t parameter_idx, const char *parameter)
{
	static size_t params_count = 4;
	if (parameter_idx == 0) {
		if (parse_decimal_u8(parameter, &r->bus_id_locator.bus_type) <
		    0)
			return -1;
		if (r->bus_id_locator.bus_type >= __NAND_BUS_TYPE_MAX)
			return -1;
		return REMAINING_PARAMETERS(params_count, parameter_idx);
	}

	if (parameter_idx == 1) {
		if (parse_decimal_u64(parameter, &r->slot_idx) < 0)
			return -1;
		return REMAINING_PARAMETERS(params_count, parameter_idx);
	}

	if (parameter_idx == 2) {
		if (parse_decimal_u64(parameter, &r->bus_id_locator.bus_num) <
		    0)
			return -1;
		if (r->bus_id_locator.bus_type >= __NAND_BUS_TYPE_MAX)
			return -1;
		return REMAINING_PARAMETERS(params_count, parameter_idx);
	}

	if (parameter_idx == 3) {
		if (string_to_uuid_v4(
			parameter, strlen(parameter), &r->dev_uuid) < 0)
			return -1;
		return REMAINING_PARAMETERS(params_count, parameter_idx);
	}

	return 0;
}

static int
imnand_protocol_cmd_with_bus_locator_and_slot_id_and_uuid_and_item_id(
    struct imnand_request *r, size_t parameter_idx, const char *parameter)
{
	static size_t params_count = 5;
	if (parameter_idx == 0) {
		if (parse_decimal_u8(parameter, &r->bus_id_locator.bus_type) <
		    0)
			return -1;
		if (r->bus_id_locator.bus_type >= __NAND_BUS_TYPE_MAX)
			return -1;
		return REMAINING_PARAMETERS(params_count, parameter_idx);
	}

	if (parameter_idx == 1) {
		if (parse_decimal_u64(parameter, &r->bus_id_locator.bus_num) <
		    0)
			return -1;
		return REMAINING_PARAMETERS(params_count, parameter_idx);
	}

	if (parameter_idx == 2) {
		if (parse_decimal_u64(parameter, &r->slot_idx) < 0)
			return -1;
		if (r->bus_id_locator.bus_type >= __NAND_BUS_TYPE_MAX)
			return -1;
		return REMAINING_PARAMETERS(params_count, parameter_idx);
	}

	if (parameter_idx == 3) {
		if (string_to_uuid_v4(
			parameter, strlen(parameter), &r->dev_uuid) < 0)
			return -1;
		return REMAINING_PARAMETERS(params_count, parameter_idx);
	}

	if (parameter_idx == 4) {
		if (parse_decimal_u64(parameter, &r->index) < 0)
			return -1;
		return REMAINING_PARAMETERS(params_count, parameter_idx);
	}

	return 0;
}

static http_res_code_t ping_cmd(request_t *r, char8_t **buf, size_t *buf_size)
{
	int formatted_len;
	char tmp_buf[MAX_NAME_LEN];
	if (r->body_len != 0)
		return HTTP2_RES_CODE_BAD_REQUEST;

	formatted_len = snprintf(tmp_buf, sizeof(tmp_buf), VERSION_STRING "\n",
	    VERSION_PROGRAM_NAME, VERSION_MAJOR_NUM, VERSION_SUBMAJOR_NUM,
	    VERSION_MINOR_NUM);
	if (formatted_len < 0)
		return HTTP2_RES_CODE_INTERNAL_ERROR;

	*buf = (char8_t *)strdup(tmp_buf);
	if (!*buf)
		return HTTP2_RES_CODE_INTERNAL_ERROR;
	*buf_size = formatted_len;
	return HTTP2_RES_CODE_OK;
}

static http_res_code_t query_platform_cmd(
    request_t *r, char8_t **buf, size_t *buf_size)
{
	int formatted_len;
	char tmp_buf[MAX_NAME_LEN];

	if (r->body_len != 0)
		return HTTP2_RES_CODE_BAD_REQUEST;

	formatted_len = snprintf(tmp_buf, sizeof(tmp_buf), "%s %s %zu-bit\n",
	    GLOBAL_PLATFORM_FIELD(os_name),
	    GLOBAL_PLATFORM_FIELD(cpu_arch_name),
	    GLOBAL_PLATFORM_FIELD(os_bitness));
	if (formatted_len < 0)
		return HTTP2_RES_CODE_INTERNAL_ERROR;

	*buf = (char8_t *)strdup(tmp_buf);
	if (!*buf)
		return HTTP2_RES_CODE_INTERNAL_ERROR;
	*buf_size = formatted_len;
	return HTTP2_RES_CODE_OK;
}

static http_res_code_t query_devices_cmd(
    request_t *r, char8_t **buf, size_t *buf_size)
{
	http_res_code_t res_code;
	struct byte_buffer tmpbuf;

	if (r->body_len != 0)
		return HTTP2_RES_CODE_BAD_REQUEST;

	if (GLOBAL_PLATFORM_ENCODE_DEVICES_MAP(&tmpbuf) < 0) {
		res_code = HTTP2_RES_CODE_INTERNAL_ERROR;
		goto exit;
	}

	*buf_size = tmpbuf.length;
	*buf = tmpbuf.buf;
	res_code = HTTP2_RES_CODE_OK;
exit:
	return res_code;
}

static http_res_code_t not_implemented_cmd(
    request_t *r, char8_t **buf, size_t *buf_size)
{
	UNUSED(r);
	UNUSED(buf);
	UNUSED(buf_size);
	return HTTP2_RES_CODE_NOT_IMPLEMENTED;
}

#define PARSER_KEY_MATCH(__key, __name) (strcmp(__key, __name) == 0)

#define TRY_MATCH_CMD_KEY(__cmdp, __key_value, __name, __key)                  \
	do {                                                                   \
		if (PARSER_KEY_MATCH(__key, __name)) {                         \
			*__cmdp = __key_value;                                 \
			return true;                                           \
		}                                                              \
	} while (0)

static bool parse_cmd_in_path(const char *path, enum imnand_protocol_cmd *cmdp)
{
	TRY_MATCH_CMD_KEY(cmdp, IMNAND_PROTOCOL_CMD_PING, "ping", path);
	TRY_MATCH_CMD_KEY(
	    cmdp, IMNAND_PROTOCOL_CMD_QUERY_PLATFORM, "query_platform", path);
	TRY_MATCH_CMD_KEY(
	    cmdp, IMNAND_PROTOCOL_CMD_QUERY_DEVICES, "query_devices", path);
	TRY_MATCH_CMD_KEY(
	    cmdp, IMNAND_PROTOCOL_CMD_QUERY_DEVICE, "query_device", path);
	TRY_MATCH_CMD_KEY(
	    cmdp, IMNAND_PROTOCOL_CMD_LOAD_MTD_CONFIGURATION, "load_mtd", path);
	TRY_MATCH_CMD_KEY(cmdp, IMNAND_PROTOCOL_CMD_UNLOAD_MTD_CONFIGURATION,
	    "unload_mtd", path);
	TRY_MATCH_CMD_KEY(cmdp, IMNAND_PROTOCOL_CMD_RELOAD_MTD_CONFIGURATION,
	    "reload_mtd", path);
	TRY_MATCH_CMD_KEY(cmdp, IMNAND_PROTOCOL_CMD_ERASE_DEVICE_ALL_BLOCKS,
	    "erase_all_blocks", path);
	TRY_MATCH_CMD_KEY(
	    cmdp, IMNAND_PROTOCOL_CMD_ERASE_DEVICE_BLOCK, "erase_block", path);
	TRY_MATCH_CMD_KEY(
	    cmdp, IMNAND_PROTOCOL_CMD_WRITE_DEVICE_PAGE, "write_page", path);
	TRY_MATCH_CMD_KEY(
	    cmdp, IMNAND_PROTOCOL_CMD_READ_DEVICE_PAGE, "read_page", path);
	return false;
}

struct cmd_parser {
	cmd_parse_func_t parse;
	cmd_work_func_t cmd;
};

static struct cmd_parser cmds[__IMNAND_PROTOCOL_LAST_INDEX] = {
    /* IMNAND_PROTOCOL_CMD_PING */
    {NULL, ping_cmd},
    /* IMNAND_PROTOCOL_CMD_QUERY_PLATFORM */
    {NULL, query_platform_cmd},
    /* IMNAND_PROTOCOL_CMD_QUERY_DEVICES */
    {NULL, query_devices_cmd},

    /* IMNAND_PROTOCOL_CMD_QUERY_DEVICE */
    {imnand_protocol_cmd_with_bus_locator_and_slot_id, not_implemented_cmd},
    /* IMNAND_PROTOCOL_CMD_LOAD_MTD_CONFIGURATION */
    {imnand_protocol_cmd_with_bus_locator_and_slot_id_and_uuid,
	not_implemented_cmd},
    /* IMNAND_PROTOCOL_CMD_UNLOAD_MTD_CONFIGURATION */
    {imnand_protocol_cmd_with_bus_locator_and_slot_id_and_uuid,
	not_implemented_cmd},
    /* IMNAND_PROTOCOL_CMD_RELOAD_MTD_CONFIGURATION */
    {imnand_protocol_cmd_with_bus_locator_and_slot_id_and_uuid,
	not_implemented_cmd},
    /* IMNAND_PROTOCOL_CMD_ERASE_DEVICE_ALL_BLOCKS */
    {imnand_protocol_cmd_with_bus_locator_and_slot_id_and_uuid,
	not_implemented_cmd},

    /* IMNAND_PROTOCOL_CMD_ERASE_DEVICE_BLOCK */
    {imnand_protocol_cmd_with_bus_locator_and_slot_id_and_uuid_and_item_id,
	not_implemented_cmd},

    /* IMNAND_PROTOCOL_CMD_WRITE_DEVICE_PAGE */
    {imnand_protocol_cmd_with_bus_locator_and_slot_id_and_uuid_and_item_id,
	not_implemented_cmd},

    /* IMNAND_PROTOCOL_CMD_READ_DEVICE_PAGE */
    {imnand_protocol_cmd_with_bus_locator_and_slot_id_and_uuid_and_item_id,
	not_implemented_cmd},
};

static http_res_code_t parse_path(request_t *r)
{
	int parser_rc;
	char *saveptr = NULL;
	size_t parameter_idx;
	cmd_parse_func_t cmd_parse;

	char *token = strtok_r(r->path, "/", &saveptr);

	if (!token) {
		return HTTP2_RES_CODE_NOT_FOUND;
	}

	if (!parse_cmd_in_path(token, &r->request_details.cmd)) {
		return HTTP2_RES_CODE_NOT_FOUND;
	}

	cmd_parse = cmds[(unsigned)r->request_details.cmd].parse;

	/* Get to the first parameter */
	token = strtok_r(NULL, "/", &saveptr);
	parameter_idx = 0;
	while (token != NULL) {
		if (!cmd_parse) {
			return HTTP2_RES_CODE_BAD_REQUEST;
		}
		parser_rc =
		    cmd_parse(&r->request_details, parameter_idx, token);
		/* Some error occured, give up */
		if (parser_rc < 0) {
			return HTTP2_RES_CODE_BAD_REQUEST;
		}
		token = strtok_r(NULL, "/", &saveptr);
		/* This is the last parameter to parse, so if there are more,
		 * fail now */
		if (parser_rc == 0) {
			if (!token)
				return HTTP2_RES_CODE_OK;

			return HTTP2_RES_CODE_BAD_REQUEST;
		}

		/* Otherwise, a positive value indicates remaining parameters to
		 * parse */
		parameter_idx++;
	}

	/* If there's no parse method, there is no need to parse anything */
	return cmd_parse ? HTTP2_RES_CODE_BAD_REQUEST : HTTP2_RES_CODE_OK;
}

static const char *internal_error_str = "Internal Error\n";

static void decline_job_with_error_response(
    job_t *job, http_res_code_t res_code)
{
	char buffer[2048];
	int formatted_len = 0;
	request_t *r = job->request;

	assert(res_code != HTTP2_RES_CODE_OK);
	if (res_code == HTTP2_RES_CODE_NOT_FOUND) {
		formatted_len = snprintf(buffer, sizeof(buffer),
		    "404 Not Found\n"
		    "Method: %s\n"
		    "Path: %s\n"
		    "Body size: %zu\n",
		    r->method, r->raw_path, r->body_len);
	} else if (res_code == HTTP2_RES_CODE_INTERNAL_ERROR) {
		formatted_len = snprintf(buffer, sizeof(buffer),
		    "500 Internal Server Error\n"
		    "Method: %s\n"
		    "Path: %s\n"
		    "Body size: %zu\n",
		    r->method, r->raw_path, r->body_len);
	} else if (res_code == HTTP2_RES_CODE_NOT_IMPLEMENTED) {
		formatted_len = snprintf(buffer, sizeof(buffer),
		    "501 Not Implemented\n"
		    "Method: %s\n"
		    "Path: %s\n"
		    "Body size: %zu\n",
		    r->method, r->raw_path, r->body_len);
	} else if (res_code == HTTP2_RES_CODE_BAD_REQUEST) {
		formatted_len = snprintf(buffer, sizeof(buffer),
		    "400 Bad Request\n"
		    "Method: %s\n"
		    "Path: %s\n"
		    "Body size: %zu\n",
		    r->method, r->raw_path, r->body_len);
	} else if (res_code == HTTP2_RES_CODE_METHOD_NOT_ALLOWED) {
		formatted_len = snprintf(buffer, sizeof(buffer),
		    "405 Method Not Allowed\n"
		    "Method: %s\n"
		    "Path: %s\n"
		    "Body size: %zu\n",
		    r->method, r->raw_path, r->body_len);
	} else {
		formatted_len = snprintf(buffer, sizeof(buffer),
		    "%u (Unspecified HTTP error?)\n"
		    "Method: %s\n"
		    "Path: %s\n"
		    "Body size: %zu\n",
		    res_code, r->method, r->raw_path, r->body_len);
	}

	if (formatted_len < 0) {
		job->result = (char8_t *)strdup(internal_error_str);
		job->result_len = job->result ? sizeof(internal_error_str) : 0;
		job->http_response_code = HTTP2_RES_CODE_INTERNAL_ERROR;
		return;
	}

	job->result = (char8_t *)strdup(buffer);
	job->result_len = job->result ? formatted_len : 0;
	job->http_response_code = res_code;
}

static bool job_has_been_declined_with_uri_parse_error(job_t *job)
{
	http_res_code_t res_code;
	request_t *r = job->request;

	res_code = parse_path(r);
	if (res_code != HTTP2_RES_CODE_OK) {
		decline_job_with_error_response(job, res_code);
		return true;
	}

	return false;
}

/*
 * Runs in a worker thread.
 * Never access nghttp2_session here.
 */
static void do_work(uv_work_t *work)
{
	char8_t *out_buffer;
	size_t out_buf_size;
	job_t *job = (job_t *)work->data;
	cmd_work_func_t cmd_work_func;
	http_res_code_t http_res_code;
	request_t *r;

	if (job_has_been_declined_with_uri_parse_error(job))
		return;

	r = job->request;
	cmd_work_func = cmds[(unsigned)r->request_details.cmd].cmd;
	assert(cmd_work_func != NULL);

	http_res_code = cmd_work_func(r, &out_buffer, &out_buf_size);
	if (http_res_code != HTTP2_RES_CODE_OK) {
		decline_job_with_error_response(job, http_res_code);
		return;
	}

	job->result = out_buffer;
	job->result_len = out_buf_size;
	job->http_response_code = HTTP2_RES_CODE_OK;
}

/*
 * Runs on the libuv event-loop thread.
 */
static void after_work(uv_work_t *work, int status)
{
	job_t *job = (job_t *)work->data;

	client_t *c = job->client;

	if (status == 0 && !c->closing && job->result) {
		submit_response(c, job->request->stream_id,
		    job->http_response_code, job->result, job->result_len);

		job->result = NULL;
	}

	free(job->result);
	free_request(job->request);

	free(job);

	/* Unref the client now, as we "donated" a ref in dispatch_request */
	client_unref(c);
}

static void dispatch_request(client_t *c, request_t *r)
{
	int rv;
	job_t *job = zalloc_obj(job);

	if (!job) {
		free_request(r);
		close_client(c);
		return;
	}

	job->client = c;
	job->request = r;

	job->work.data = job;

	/* We "donate" a ref, so it will be dropped when the work is done */
	client_ref(c);
	rv = uv_queue_work(s_loop, &job->work, do_work, after_work);
	if (rv < 0) {
		client_unref(c);
		free_request(r);
		free(job);
		close_client(c);
	}
}

static int on_begin_headers(
    nghttp2_session *session, const nghttp2_frame *frame, void *user_data)
{
	request_t *r;
	UNUSED(user_data);

	if (frame->hd.type != NGHTTP2_HEADERS)
		return 0;

	r = zalloc_obj(r);

	if (!r)
		return NGHTTP2_ERR_CALLBACK_FAILURE;

	r->stream_id = frame->hd.stream_id;

	nghttp2_session_set_stream_user_data(session, r->stream_id, r);

	return 0;
}

static int on_header(nghttp2_session *session, const nghttp2_frame *frame,
    const uint8_t *name, size_t namelen, const uint8_t *value, size_t valuelen,
    uint8_t flags, void *user_data)
{
	size_t n;
	request_t *r =
	    nghttp2_session_get_stream_user_data(session, frame->hd.stream_id);

	UNUSED(flags);
	UNUSED(user_data);

	if (!r)
		return 0;

	if (namelen == 7 && memcmp(name, ":method", 7) == 0) {
		n = valuelen < sizeof(r->method) - 1 ? valuelen
						     : sizeof(r->method) - 1;

		memcpy(r->method, value, n);
		r->method[n] = '\0';
	}

	if (namelen == 5 && memcmp(name, ":path", 5) == 0) {
		n = valuelen < sizeof(r->raw_path) - 1
			? valuelen
			: sizeof(r->raw_path) - 1;

		memcpy(r->raw_path, value, n);
		memcpy(r->path, value, n);
		r->raw_path[n] = '\0';
		r->path[n] = '\0';
	}

	return 0;
}

static int on_data_chunk_recv(nghttp2_session *session, uint8_t flags,
    int32_t stream_id, const uint8_t *data, size_t len, void *user_data)
{
	char *new_body;
	request_t *r = nghttp2_session_get_stream_user_data(session, stream_id);

	UNUSED(user_data);
	UNUSED(flags);

	if (!r)
		return 0;

	if (len > MAX_BODY - r->body_len)
		return NGHTTP2_ERR_CALLBACK_FAILURE;

	new_body = realloc(r->body, r->body_len + len);

	if (!new_body && len)
		return NGHTTP2_ERR_CALLBACK_FAILURE;

	r->body = new_body;

	memcpy(r->body + r->body_len, data, len);

	r->body_len += len;

	return 0;
}

static int on_frame_recv(
    nghttp2_session *session, const nghttp2_frame *frame, void *user_data)
{
	request_t *r;
	client_t *c = user_data;

	if (!(frame->hd.flags & NGHTTP2_FLAG_END_STREAM))
		return 0;

	if (frame->hd.type != NGHTTP2_HEADERS && frame->hd.type != NGHTTP2_DATA)
		return 0;

	r = nghttp2_session_get_stream_user_data(session, frame->hd.stream_id);
	if (!r)
		return 0;
	/*
	 * Transfer ownership to the worker.
	 * The stream close callback must no longer free it.
	 */
	nghttp2_session_set_stream_user_data(
	    session, frame->hd.stream_id, NULL);

	dispatch_request(c, r);
	return 0;
}

static void alloc_buffer(
    uv_handle_t *handle, size_t suggested_size, uv_buf_t *buf)
{
	UNUSED(handle);
	buf->base = malloc(suggested_size);
	buf->len = buf->base ? suggested_size : 0;
}

static void on_read(uv_stream_t *stream, ssize_t nread, const uv_buf_t *buf)
{
	nghttp2_ssize rv;
	client_t *c = stream->data;

	if (nread < 0) {
		free(buf->base);
		close_client(c);
		return;
	}

	if (nread > 0) {
		rv = nghttp2_session_mem_recv2(
		    c->session, (const uint8_t *)buf->base, (size_t)nread);

		if (rv < 0 || rv != nread) {
			free(buf->base);
			close_client(c);
			return;
		}

		flush_http2(c);
	}

	free(buf->base);
}

static void on_tcp_connection(uv_stream_t *server, int status)
{
	int rv;
	client_t *c;
	nghttp2_session_callbacks *callbacks;

	if (status < 0)
		return;

	c = zalloc_obj(c);
	if (!c)
		return;

	if (uv_tcp_init(server->loop, &c->tcp) < 0) {
		free(c);
		return;
	}

	/* 1 is the initial value of the ref count, 0 means dropped and can be
	 * free.
	 */
	atomic_init(&c->refs, 1);
	c->tcp.data = c;
	c->conn_type = CLIENT_CONN_TYPE_TCP;

	if (uv_accept(server, (uv_stream_t *)&c->tcp) < 0) {
		close_client(c);
		return;
	}

	nghttp2_session_callbacks_new(&callbacks);

	nghttp2_session_callbacks_set_on_begin_headers_callback(
	    callbacks, on_begin_headers);

	nghttp2_session_callbacks_set_on_header_callback(callbacks, on_header);

	nghttp2_session_callbacks_set_on_data_chunk_recv_callback(
	    callbacks, on_data_chunk_recv);

	nghttp2_session_callbacks_set_on_frame_recv_callback(
	    callbacks, on_frame_recv);

	nghttp2_session_callbacks_set_on_stream_close_callback(
	    callbacks, on_stream_close);

	rv = nghttp2_session_server_new(&c->session, callbacks, c);

	nghttp2_session_callbacks_del(callbacks);

	if (rv != 0) {
		close_client(c);
		return;
	}

	nghttp2_submit_settings(c->session, NGHTTP2_FLAG_NONE, NULL, 0);

	uv_read_start((uv_stream_t *)&c->tcp, alloc_buffer, on_read);

	flush_http2(c);
}

static void on_ipc_connection(uv_stream_t *server, int status)
{
	int rv;
	client_t *c;
	nghttp2_session_callbacks *callbacks;

	if (status < 0)
		return;

	c = zalloc_obj(c);
	if (!c)
		return;

	if (uv_pipe_init(server->loop, &c->pipe, 0) < 0) {
		free(c);
		return;
	}

	/* 1 is the initial value of the ref count, 0 means dropped and can be
	 * free.
	 */
	atomic_init(&c->refs, 1);
	c->pipe.data = c;
	c->conn_type = CLIENT_CONN_TYPE_PIPE;

	if (uv_accept(server, (uv_stream_t *)&c->pipe) < 0) {
		close_client(c);
		return;
	}

	nghttp2_session_callbacks_new(&callbacks);

	nghttp2_session_callbacks_set_on_begin_headers_callback(
	    callbacks, on_begin_headers);

	nghttp2_session_callbacks_set_on_header_callback(callbacks, on_header);

	nghttp2_session_callbacks_set_on_data_chunk_recv_callback(
	    callbacks, on_data_chunk_recv);

	nghttp2_session_callbacks_set_on_frame_recv_callback(
	    callbacks, on_frame_recv);

	nghttp2_session_callbacks_set_on_stream_close_callback(
	    callbacks, on_stream_close);

	rv = nghttp2_session_server_new(&c->session, callbacks, c);

	nghttp2_session_callbacks_del(callbacks);

	if (rv != 0) {
		close_client(c);
		return;
	}

	nghttp2_submit_settings(c->session, NGHTTP2_FLAG_NONE, NULL, 0);

	uv_read_start((uv_stream_t *)&c->pipe, alloc_buffer, on_read);

	flush_http2(c);
}

static void close_tcp_callback(uv_handle_t *handle)
{
	UNUSED(handle);
}

static void stop_callback(uv_async_t *handle)
{
	LOG_REGULAR("Stopping server!\n");
	if (s_server_tcp4_initialized)
		uv_close((uv_handle_t *)&s_tcp4_server, close_tcp_callback);
	if (s_server_tcp6_initialized)
		uv_close((uv_handle_t *)&s_tcp6_server, close_tcp_callback);
	if (s_server_unix_initialized)
		uv_close((uv_handle_t *)&s_unix_server, close_tcp_callback);

	uv_close((uv_handle_t *)handle, NULL);
	uv_stop(s_loop);
}

void server_exit(uv_async_t *stop_async)
{
	// Request event loop shutdown
	uv_async_send(stop_async);

	// Wait for thread to finish
	pthread_join(s_worker, NULL);
}

static void *loop_thread(void *arg)
{
	/* The order of execution is -
	 * First uv_run(): Runs the event loop until uv_stop() is called.
	 * uv_close(): Starts closing the async handle. Closing is asynchronous.
	 * Second uv_run(): Processes the pending close callback and completes
	 * handle cleanup.
	 */

	UNUSED(arg);
	uv_run(s_loop, UV_RUN_DEFAULT);

	/* Close everything elegantly (we are handling the close of the TCP
	 * server gracefully as well).
	 */
	uv_run(s_loop, UV_RUN_DEFAULT);
	uv_loop_close(s_loop);

	return NULL;
}

static errno_t create_tcp_server(uv_loop_t *loop, tcp_ip_type_t ip_type,
    const struct server_context *context)
{
	int uv_ret;
	errno_t rc;
	struct sockaddr_in addr;
	struct sockaddr_in6 addr6;

	assert(ip_type == TCP_IP_TYPE_V4 || ip_type == TCP_IP_TYPE_V6);
	if (ip_type == TCP_IP_TYPE_V6)
		assert(context->has_tcp6_transport == true);
	if (ip_type == TCP_IP_TYPE_V4)
		assert(context->has_tcp4_transport == true);

	if (ip_type == TCP_IP_TYPE_V4) {
		uv_ret = uv_ip4_addr(context->values.tcp4.addr,
		    context->values.tcp4.port, &addr);
		if (uv_ret != 0) {
			LOG_ERROR(
			    "uv_ip4_addr failed: %s\n", uv_strerror(uv_ret));
			rc = -uv_errno_to_posix_errno(uv_ret);
			goto exit;
		}
	} else {
		uv_ret = uv_ip6_addr(context->values.tcp6.addr,
		    context->values.tcp6.port, &addr6);
		if (uv_ret != 0) {
			LOG_ERROR(
			    "uv_ip6_addr failed: %s\n", uv_strerror(uv_ret));
			rc = -uv_errno_to_posix_errno(uv_ret);
			goto exit;
		}
	}

	if (ip_type == TCP_IP_TYPE_V4)
		uv_ret = uv_tcp_init(loop, &s_tcp4_server);
	else
		uv_ret = uv_tcp_init(loop, &s_tcp6_server);
	if (uv_ret != 0) {
		LOG_ERROR("uv_tcp_init failed: %s\n", uv_strerror(uv_ret));
		rc = -uv_errno_to_posix_errno(uv_ret);
		goto exit;
	}

	if (ip_type == TCP_IP_TYPE_V4)
		uv_ret = uv_tcp_bind(
		    &s_tcp4_server, (const struct sockaddr *)&addr, 0);
	else
		uv_ret = uv_tcp_bind(&s_tcp6_server,
		    (const struct sockaddr *)&addr6, UV_TCP_IPV6ONLY);
	if (uv_ret != 0) {
		LOG_ERROR("uv_tcp_bind failed: %s\n", uv_strerror(uv_ret));
		rc = -uv_errno_to_posix_errno(uv_ret);
		goto close_tcp;
	}

	if (ip_type == TCP_IP_TYPE_V4)
		uv_ret = uv_listen(
		    (uv_stream_t *)&s_tcp4_server, 128, on_tcp_connection);
	else
		uv_ret = uv_listen(
		    (uv_stream_t *)&s_tcp6_server, 128, on_tcp_connection);
	if (uv_ret != 0) {
		LOG_ERROR("uv_listen failed: %s\n", uv_strerror(uv_ret));
		rc = -uv_errno_to_posix_errno(uv_ret);
		goto close_tcp;
	}

	return 0;
close_tcp:
	if (ip_type == TCP_IP_TYPE_V4)
		uv_close((uv_handle_t *)&s_tcp4_server, NULL);
	else
		uv_close((uv_handle_t *)&s_tcp6_server, NULL);
exit:
	return rc;
}

static errno_t create_unix_server(
    uv_loop_t *loop, const struct server_context *context)
{
	int uv_ret;

	uv_ret = uv_pipe_init(loop, &s_unix_server, 0);
	if (uv_ret != 0)
		goto exit;

	uv_ret = uv_pipe_bind(&s_unix_server, context->values.ipc.path);
	if (uv_ret != 0)
		goto fail;

	uv_ret =
	    uv_listen((uv_stream_t *)&s_unix_server, 128, on_ipc_connection);
	if (uv_ret != 0)
		goto fail;

	return 0;
fail:
	uv_close((uv_handle_t *)&s_unix_server, NULL);
exit:
	return -uv_errno_to_posix_errno(uv_ret);
}

errno_t server_main(const struct server_context *context)
{
	int uv_ret;
	errno_t rc;
	volatile sig_atomic_t exit_flag;
	uv_loop_t loop;
	uv_async_t stop_async;

	if (!(context->has_tcp4_transport || context->has_tcp4_transport ||
		context->has_unix_transport)) {
		LOG_ERROR("No server will be initialized\n");
		rc = -EINVAL;
		goto exit;
	}

	register_signal_interrupt_handler(&exit_flag);

	uv_ret = uv_loop_init(&loop);
	if (uv_ret != 0) {
		LOG_ERROR("uv_loop_init failed: %s\n", uv_strerror(uv_ret));
		rc = -uv_errno_to_posix_errno(uv_ret);
		goto exit;
	}

	/* Other callbacks might need this loop */
	s_loop = &loop;

	uv_ret = uv_async_init(&loop, &stop_async, stop_callback);
	if (uv_ret != 0) {
		LOG_ERROR("uv_async_init failed: %s\n", uv_strerror(uv_ret));
		rc = -uv_errno_to_posix_errno(uv_ret);
		goto close_loop;
	}

	if (context->has_tcp6_transport) {
		rc = create_tcp_server(&loop, TCP_IP_TYPE_V6, context);
		if (rc < 0) {
			LOG_ERROR(
			    "create_tcp_server failed: %s\n", strerror(-rc));
			goto destroy_async_stop;
		}

		s_server_tcp6_initialized = true;
	}

	if (context->has_tcp4_transport) {
		rc = create_tcp_server(&loop, TCP_IP_TYPE_V4, context);
		if (rc < 0) {
			LOG_ERROR(
			    "create_tcp_server failed: %s\n", strerror(-rc));
			goto destroy_tcp6_server;
		}

		s_server_tcp4_initialized = true;
	}

	if (context->has_unix_transport) {
		rc = create_unix_server(&loop, context);
		if (rc < 0) {
			LOG_ERROR(
			    "create_unix_server failed: %s\n", strerror(-rc));
			goto destroy_tcp4_server;
		}

		s_server_unix_initialized = true;
	}

	rc = pthread_create(&s_worker, NULL, loop_thread, NULL);
	if (rc != 0) {
		LOG_ERROR("Thread creation failed: %s\n", strerror(errno));
		rc = -errno;
		goto destroy_unix_server;
	}

	exit_flag = 0;

	while (1) {
		if (exit_flag == 1)
			break;
		sleep(1);
	}

	server_exit(&stop_async);
	return 0;

destroy_unix_server:
	if (s_server_unix_initialized)
		uv_close((uv_handle_t *)&s_unix_server, NULL);
destroy_tcp4_server:
	if (s_server_tcp4_initialized)
		uv_close((uv_handle_t *)&s_tcp4_server, NULL);
destroy_tcp6_server:
	if (s_server_tcp6_initialized)
		uv_close((uv_handle_t *)&s_tcp6_server, NULL);
	uv_run(&loop, UV_RUN_NOWAIT);
destroy_async_stop:
	uv_close((uv_handle_t *)&stop_async, NULL);
close_loop:
	uv_loop_close(&loop);
exit:
	return rc;
}
