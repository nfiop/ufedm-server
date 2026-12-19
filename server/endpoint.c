/*
 * SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 Liav A
 */

#include "server/endpoint.h"
#include "server/platform/platform.h"
#include "server/version.h"

#include "common/parse_int.h"

/* Imported from libufedmd */
#include "ufedmd-common/byte_buffer.h"
#include "ufedmd-common/macros.h"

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
void do_endpoint_work(uv_work_t *work)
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
