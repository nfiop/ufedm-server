/*
 * SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 Liav A
 */

#include "server/server.h"
#include "server.h"
#include <assert.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef _WIN32
#include <sys/stat.h>
#include <unistd.h>
#endif

/* Imported from libufedmd */
#include "ufedmd-common/byte_buffer.h"
#include "ufedmd-common/macros.h"

#include "server/endpoint.h"

#include "common/logger.h"
#include "common/uv_errno.h"

#define MAX_HTTP_BODY_SIZE_PER_REQUEST (1024 * 1024)

/*
 * Advertised in SETTINGS: bounds the memory and worker time one connection can
 * hold (each stream may buffer up to MAX_HTTP_BODY_SIZE_PER_REQUEST).
 */
#define MAX_CONCURRENT_STREAMS_PER_CLIENT 32

/* Connections beyond this are accepted and closed at once. */
#define MAX_CLIENTS 128

#define LISTEN_BACKLOG 128
#define READ_BUFFER_SIZE (64 * 1024)

/*
 * Output is coalesced into writes of about this size, and once this much is
 * queued and not yet sent, we stop producing more and stop reading from the
 * peer until it drains (a peer that never reads can't make us buffer more).
 */
#define WRITE_COALESCE_SIZE (16 * 1024)
#define WRITE_QUEUE_HIGH_WATERMARK (256 * 1024)

/*
 * When a new connection can't be set up (out of memory), it stays queued and
 * accepting it is retried after this long.
 */
#define ACCEPT_RETRY_MS 100

/* How long connections get to finish their requests on shutdown. */
#define SHUTDOWN_GRACE_MS 2000

#ifndef _WIN32
/* Owner and group can connect to the UNIX socket. */
#define UNIX_SOCKET_MODE 0660
#endif

#define ARRAY_LEN(__a) (sizeof(__a) / sizeof((__a)[0]))

#define MAKE_NV(__name, __value, __value_len)                                  \
	{(uint8_t *)(__name), (uint8_t *)(__value), sizeof(__name) - 1,        \
	    (__value_len), NGHTTP2_NV_FLAG_NONE}

static uv_loop_t *s_loop;
static uv_tcp_t s_tcp4_server;
static uv_tcp_t s_tcp6_server;
static uv_pipe_t s_unix_server;
static bool s_server_unix_initialized = false;
static bool s_server_tcp4_initialized = false;
static bool s_server_tcp6_initialized = false;
/* Set while we own a UNIX socket file that must be removed on exit. */
static const char *s_unix_path;

static uv_signal_t s_sigint;
static uv_signal_t s_sigterm;
static bool s_sigint_initialized = false;
static bool s_sigterm_initialized = false;

/*
 * Set on a listener whose last connection wasn't accepted. libuv stops
 * watching a listener until uv_accept() is called (and on Windows the
 * connection waits for it), so it must be retried or the listener stalls.
 */
static bool s_tcp4_accept_pending = false;
static bool s_tcp6_accept_pending = false;
static bool s_unix_accept_pending = false;
static uv_timer_t s_accept_retry_timer;
static bool s_accept_retry_timer_initialized = false;

static uv_timer_t s_shutdown_timer;
static bool s_shutdown_timer_initialized = false;
static bool s_shutting_down = false;

static nghttp2_session_callbacks *s_callbacks;

static client_t *s_clients;
static size_t s_num_clients;

static void flush_http2(client_t *c);
static void stop_shutdown_timer(void);
static void alloc_buffer(
    uv_handle_t *handle, size_t suggested_size, uv_buf_t *buf);
static void on_read(uv_stream_t *stream, ssize_t nread, const uv_buf_t *buf);

static uv_stream_t *client_stream(client_t *c)
{
	return (c->conn_type == CLIENT_CONN_TYPE_TCP) ? (uv_stream_t *)&c->tcp
						      : (uv_stream_t *)&c->pipe;
}

/* Intrusive doubly-linked lists (event-loop thread only) */

static void client_link(client_t *c)
{
	c->prev = NULL;
	c->next = s_clients;
	if (s_clients)
		s_clients->prev = c;
	s_clients = c;
	s_num_clients++;
}

static void client_unlink(client_t *c)
{
	if (c->prev)
		c->prev->next = c->next;
	else
		s_clients = c->next;
	if (c->next)
		c->next->prev = c->prev;
	c->prev = c->next = NULL;
	s_num_clients--;
}

static void stream_ctx_link(client_t *c, stream_ctx_t *s)
{
	s->prev = NULL;
	s->next = c->streams;
	if (c->streams)
		c->streams->prev = s;
	c->streams = s;
}

static void stream_ctx_unlink(client_t *c, stream_ctx_t *s)
{
	if (s->prev)
		s->prev->next = s->next;
	else
		c->streams = s->next;
	if (s->next)
		s->next->prev = s->prev;
	s->prev = s->next = NULL;
}

static void job_link(client_t *c, job_t *job)
{
	job->prev = NULL;
	job->next = c->jobs;
	if (c->jobs)
		c->jobs->prev = job;
	c->jobs = job;
}

static void job_unlink(client_t *c, job_t *job)
{
	if (job->prev)
		job->prev->next = job->next;
	else
		c->jobs = job->next;
	if (job->next)
		job->next->prev = job->prev;
	job->prev = job->next = NULL;
}

static void free_request(request_t *r)
{
	if (!r)
		return;

	free(r->body.buf);
	free(r);
}

static void stream_ctx_free(stream_ctx_t *s)
{
	free_request(s->request);
	free(s->resp_body);
	free(s);
}

static void client_free(client_t *c)
{
	stream_ctx_t *s, *next;

	/* Every job holds a ref, so none can be left. */
	assert(c->jobs == NULL);

	/*
	 * nghttp2_session_del() doesn't call on_stream_close, so the streams
	 * still open are freed here, once the session (which uses them as
	 * data sources) is gone.
	 */
	if (c->session)
		nghttp2_session_del(c->session);

	for (s = c->streams; s; s = next) {
		next = s->next;
		stream_ctx_free(s);
	}

	free(c->read_buf);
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

static void on_client_closed(uv_handle_t *handle)
{
	client_t *c = handle->data;

	client_unlink(c);

	if (s_shutting_down && s_num_clients == 0)
		stop_shutdown_timer();

	client_unref(c);
}

static void close_client(client_t *c)
{
	job_t *job;

	if (c->closing)
		return;

	c->closing = 1;

	/*
	 * Jobs no worker has picked up yet are cancelled (their after_work
	 * runs with UV_ECANCELED). Jobs already running finish, and after_work
	 * drops their result.
	 */
	for (job = c->jobs; job; job = job->next)
		uv_cancel((uv_req_t *)&job->work);

	/* Closing also stops reading and cancels pending writes. */
	uv_close((uv_handle_t *)client_stream(c), on_client_closed);
}

static nghttp2_ssize read_response(nghttp2_session *session, int32_t stream_id,
    uint8_t *buf, size_t length, uint32_t *flags, nghttp2_data_source *source,
    void *user_data)
{
	UNUSED(session);
	UNUSED(stream_id);
	UNUSED(user_data);
	stream_ctx_t *s = source->ptr;

	size_t remaining = s->resp_len - s->resp_off;
	size_t n = remaining < length ? remaining : length;

	if (n)
		memcpy(buf, s->resp_body + s->resp_off, n);
	s->resp_off += n;

	if (s->resp_off == s->resp_len)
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

	if (c->closing)
		return;

	if (status < 0) {
		close_client(c);
		return;
	}

	/* Output drained: produce more, and resume reading if paused. */
	flush_http2(c);
}

/* Takes ownership of data. */
static int queue_write(client_t *c, char *data, size_t len)
{
	int rv;
	uv_buf_t buf;
	write_request_t *wr = zalloc_obj(wr);

	if (!wr) {
		free(data);
		return UV_ENOMEM;
	}

	wr->data = data;
	buf = uv_buf_init(data, (unsigned int)len);

	rv = uv_write(&wr->req, client_stream(c), &buf, 1, on_write_done);
	if (rv < 0) {
		free(wr->data);
		free(wr);
	}

	return rv;
}

/*
 * Applies backpressure, and closes the connection once nghttp2 has nothing
 * more to read or write (GOAWAY sent or received and all streams done).
 */
static void update_client_state(client_t *c)
{
	int rv;
	uv_stream_t *s = client_stream(c);
	size_t queued = uv_stream_get_write_queue_size(s);

	if (!nghttp2_session_want_read(c->session) &&
	    !nghttp2_session_want_write(c->session)) {
		/* Let what is queued (such as a GOAWAY) go out first. */
		if (queued == 0)
			close_client(c);
		return;
	}

	if (queued >= WRITE_QUEUE_HIGH_WATERMARK) {
		if (!c->read_paused) {
			uv_read_stop(s);
			c->read_paused = true;
		}
	} else if (c->read_paused) {
		c->read_paused = false;
		rv = uv_read_start(s, alloc_buffer, on_read);
		if (rv < 0) {
			LOG_ERROR("uv_read_start failed: %s\n", uv_strerror(rv));
			close_client(c);
		}
	}
}

static void flush_http2(client_t *c)
{
	uv_stream_t *s;
	const uint8_t *data;
	nghttp2_ssize len;
	char *out = NULL;
	char *grown;
	size_t out_len = 0;
	size_t out_cap = 0;

	if (c->closing)
		return;

	s = client_stream(c);

	while (uv_stream_get_write_queue_size(s) + out_len <
	       WRITE_QUEUE_HIGH_WATERMARK) {
		len = nghttp2_session_mem_send2(c->session, &data);
		if (len < 0) {
			LOG_ERROR("nghttp2_session_mem_send2 failed: %s\n",
			    nghttp2_strerror((int)len));
			free(out);
			close_client(c);
			return;
		}

		if (len == 0)
			break;

		if (out_len + (size_t)len > out_cap) {
			out_cap = out_len + (size_t)len;
			if (out_cap < WRITE_COALESCE_SIZE)
				out_cap = WRITE_COALESCE_SIZE;
			grown = realloc(out, out_cap);
			if (!grown) {
				free(out);
				close_client(c);
				return;
			}
			out = grown;
		}

		/* data is only valid until the next mem_send2 call */
		memcpy(out + out_len, data, (size_t)len);
		out_len += (size_t)len;

		if (out_len >= WRITE_COALESCE_SIZE) {
			if (queue_write(c, out, out_len) < 0) {
				close_client(c);
				return;
			}
			out = NULL;
			out_len = out_cap = 0;
		}
	}

	if (out_len && queue_write(c, out, out_len) < 0) {
		close_client(c);
		return;
	}

	update_client_state(c);
}

static void output_content_type_to_output_content_header(
    http_output_content_type_t output_content_type,
    byte_buffer_t *output_content_header)
{
	switch (output_content_type) {
	case HTTP_OUTPUT_CONTENT_TYPE_EMPTY:
		output_content_header->buf = CHAR_BUFFER_AS_BYTE_BUFFER_POINTER(
		    HTTP_CONTENT_TYPE_RAW_DATA_STR);
		output_content_header->length =
		    STRING_VIEW_LENGTH_FROM_CHAR_BUFFER(
			HTTP_CONTENT_TYPE_RAW_DATA_STR);
		break;
	case HTTP_OUTPUT_CONTENT_TYPE_CBOR:
		output_content_header->buf = CHAR_BUFFER_AS_BYTE_BUFFER_POINTER(
		    HTTP_CONTENT_TYPE_CBOR_STR);
		output_content_header->length =
		    STRING_VIEW_LENGTH_FROM_CHAR_BUFFER(
			HTTP_CONTENT_TYPE_CBOR_STR);
		break;
	case HTTP_OUTPUT_CONTENT_TYPE_PLAIN_TEXT:
		output_content_header->buf = CHAR_BUFFER_AS_BYTE_BUFFER_POINTER(
		    HTTP_CONTENT_TYPE_PLAIN_TEXT_STR);
		output_content_header->length =
		    STRING_VIEW_LENGTH_FROM_CHAR_BUFFER(
			HTTP_CONTENT_TYPE_PLAIN_TEXT_STR);
		break;
	case HTTP_OUTPUT_CONTENT_TYPE_RAW_DATA:
		output_content_header->buf = CHAR_BUFFER_AS_BYTE_BUFFER_POINTER(
		    HTTP_CONTENT_TYPE_RAW_DATA_STR);
		output_content_header->length =
		    STRING_VIEW_LENGTH_FROM_CHAR_BUFFER(
			HTTP_CONTENT_TYPE_RAW_DATA_STR);
		break;
	default:
		ASSERTION_NOT_REACHED();
		break;
	}
}

/*
 * Response submission (EVENT LOOP ONLY). Takes ownership of body, which may be
 * NULL for a response without a body. Doesn't flush: the caller does, since
 * this is also called from inside nghttp2 callbacks.
 */
static void submit_response(client_t *c, int32_t stream_id,
    unsigned http_res_code, char8_t *body, size_t body_len,
    http_output_content_type_t output_content_type)
{
	int rv;
	stream_ctx_t *s;
	char status_value[4];
	nghttp2_data_provider2 provider;
	byte_buffer_t output_content_header;

	output_content_type_to_output_content_header(
	    output_content_type, &output_content_header);

	nghttp2_nv headers[] = {MAKE_NV(":status", status_value, 3),
	    MAKE_NV("content-type", output_content_header.buf,
		output_content_header.length)};

	s = nghttp2_session_get_stream_user_data(c->session, stream_id);
	if (!s) {
		/* The stream is gone: the peer reset it while we worked. */
		free(body);
		return;
	}

	assert(!s->resp_body);

	if (http_res_code < 100 || http_res_code > 999)
		http_res_code = HTTP2_RES_CODE_INTERNAL_ERROR;
	snprintf(status_value, sizeof(status_value), "%03u", http_res_code);

	s->resp_body = body;
	s->resp_len = body ? body_len : 0;
	s->resp_off = 0;

	provider.source.ptr = s;
	provider.read_callback = read_response;

	rv = nghttp2_submit_response2(c->session, stream_id, headers,
	    ARRAY_LEN(headers), body ? &provider : NULL);
	if (rv != 0) {
		LOG_ERROR("nghttp2_submit_response2 failed: %s\n",
		    nghttp2_strerror(rv));
		free(s->resp_body);
		s->resp_body = NULL;
		s->resp_len = 0;
		/* Don't leave the peer waiting for an answer forever. */
		nghttp2_submit_rst_stream(c->session, NGHTTP2_FLAG_NONE,
		    stream_id, NGHTTP2_INTERNAL_ERROR);
	}
}

/* An error response produced on the event loop, without a worker. */
static void submit_error_response(
    client_t *c, int32_t stream_id, unsigned http_res_code)
{
	const char *text;
	char8_t *body;

	switch (http_res_code) {
	case HTTP2_RES_CODE_BAD_REQUEST:
		text = "400 Bad Request\n";
		break;
	case HTTP2_RES_CODE_PAYLOAD_TOO_LARGE:
		text = "413 Payload Too Large\n";
		break;
	case HTTP2_RES_CODE_URI_TOO_LONG:
		text = "414 URI Too Long\n";
		break;
	case HTTP2_RES_CODE_SERVICE_UNAVAILABLE:
		text = "503 Service Unavailable\n";
		break;
	default:
		http_res_code = HTTP2_RES_CODE_INTERNAL_ERROR;
		text = "500 Internal Server Error\n";
		break;
	}

	/* If this fails, a response without a body is still sent. */
	body = (char8_t *)strdup(text);
	submit_response(c, stream_id, http_res_code, body, strlen(text),
	    HTTP_OUTPUT_CONTENT_TYPE_PLAIN_TEXT);
}

static int on_stream_close(nghttp2_session *session, int32_t stream_id,
    uint32_t error_code, void *user_data)
{
	UNUSED(error_code);

	client_t *c = user_data;
	stream_ctx_t *s = nghttp2_session_get_stream_user_data(session, stream_id);

	if (!s)
		return 0;

	/* A job finishing later must find no stream to answer. */
	nghttp2_session_set_stream_user_data(session, stream_id, NULL);
	stream_ctx_unlink(c, s);

	/* Also frees a request that was never completed and dispatched. */
	stream_ctx_free(s);

	return 0;
}

/*
 * Runs on the libuv event-loop thread.
 */
static void after_work(uv_work_t *work, int status)
{
	job_t *job = (job_t *)work->data;
	client_t *c = job->client;
	unsigned http_res_code;

	job_unlink(c, job);

	if (status == 0 && !c->closing) {
		/*
		 * Always answer, even if the endpoint produced no body (for
		 * example when it ran out of memory building one).
		 */
		http_res_code = job->http_response_code
				    ? job->http_response_code
				    : HTTP2_RES_CODE_INTERNAL_ERROR;

		submit_response(c, job->request->stream_id, http_res_code,
		    job->result, job->result_len, job->output_content_type);
		job->result = NULL;

		flush_http2(c);
	}

	free(job->result);
	free_request(job->request);

	free(job);

	/* Unref the client now, as we "donated" a ref in dispatch_request */
	client_unref(c);
}

/* Called from inside nghttp2 callbacks: must not flush. */
static void dispatch_request(client_t *c, request_t *r)
{
	int rv;
	int32_t stream_id = r->stream_id;
	job_t *job = zalloc_obj(job);

	if (!job) {
		free_request(r);
		submit_error_response(c, stream_id, HTTP2_RES_CODE_SERVICE_UNAVAILABLE);
		return;
	}

	job->client = c;
	job->request = r;

	job->work.data = job;

	/* We "donate" a ref, so it will be dropped when the work is done */
	client_ref(c);
	job_link(c, job);
	rv = uv_queue_work(s_loop, &job->work, do_endpoint_work, after_work);
	if (rv < 0) {
		LOG_ERROR("uv_queue_work failed: %s\n", uv_strerror(rv));
		job_unlink(c, job);
		/* Can't be the last ref: the open handle holds one. */
		client_unref(c);
		free_request(r);
		free(job);
		submit_error_response(c, stream_id, HTTP2_RES_CODE_SERVICE_UNAVAILABLE);
	}
}

static void reject_request(request_t *r, unsigned http_res_code)
{
	if (!r->reject_code)
		r->reject_code = http_res_code;

	/* What was received so far won't be used. */
	free(r->body.buf);
	r->body.buf = NULL;
	r->body.len = 0;
	r->body.cap = 0;
}

static int on_begin_headers(
    nghttp2_session *session, const nghttp2_frame *frame, void *user_data)
{
	client_t *c = user_data;
	stream_ctx_t *s;
	request_t *r;

	/* Only the request headers start a request, not trailers. */
	if (frame->hd.type != NGHTTP2_HEADERS ||
	    frame->headers.cat != NGHTTP2_HCAT_REQUEST)
		return 0;

	s = zalloc_obj(s);
	r = zalloc_obj(r);
	if (!s || !r)
		goto fail;

	s->stream_id = frame->hd.stream_id;
	s->request = r;
	r->stream_id = frame->hd.stream_id;

	if (nghttp2_session_set_stream_user_data(session, s->stream_id, s) != 0)
		goto fail;

	stream_ctx_link(c, s);

	return 0;
fail:
	free(r);
	free(s);
	/* Resets only this stream. */
	return NGHTTP2_ERR_TEMPORAL_CALLBACK_FAILURE;
}

static bool header_is(const uint8_t *name, size_t namelen, const char *what)
{
	size_t len = strlen(what);

	return namelen == len && memcmp(name, what, len) == 0;
}

static int on_header(nghttp2_session *session, const nghttp2_frame *frame,
    const uint8_t *name, size_t namelen, const uint8_t *value, size_t valuelen,
    uint8_t flags, void *user_data)
{
	char *new_body;
	char cl_buf[24];
	unsigned long long content_length;
	request_t *r;
	stream_ctx_t *s;

	UNUSED(flags);
	UNUSED(user_data);

	/* Trailers are ignored. */
	if (frame->hd.type != NGHTTP2_HEADERS ||
	    frame->headers.cat != NGHTTP2_HCAT_REQUEST)
		return 0;

	s = nghttp2_session_get_stream_user_data(session, frame->hd.stream_id);
	if (!s || !s->request)
		return 0;

	r = s->request;

	/*
	 * Values that don't fit are rejected rather than cut off: a shortened
	 * path could match a different endpoint.
	 */
	if (header_is(name, namelen, ":method")) {
		if (valuelen >= sizeof(r->method)) {
			reject_request(r, HTTP2_RES_CODE_BAD_REQUEST);
			return 0;
		}

		memcpy(r->method, value, valuelen);
		r->method[valuelen] = '\0';
	} else if (header_is(name, namelen, ":path")) {
		if (valuelen >= sizeof(r->raw_path)) {
			reject_request(r, HTTP2_RES_CODE_URI_TOO_LONG);
			return 0;
		}

		memcpy(r->raw_path, value, valuelen);
		memcpy(r->path, value, valuelen);
		r->raw_path[valuelen] = '\0';
		r->path[valuelen] = '\0';
	} else if (header_is(name, namelen, "content-length")) {
		/* nghttp2 has checked it is all digits. */
		if (valuelen >= sizeof(cl_buf)) {
			reject_request(r, HTTP2_RES_CODE_PAYLOAD_TOO_LARGE);
			return 0;
		}

		memcpy(cl_buf, value, valuelen);
		cl_buf[valuelen] = '\0';
		content_length = strtoull(cl_buf, NULL, 10);

		if (content_length > MAX_HTTP_BODY_SIZE_PER_REQUEST) {
			reject_request(r, HTTP2_RES_CODE_PAYLOAD_TOO_LARGE);
			return 0;
		}

		/* Reserve the whole body up front. */
		if (!r->reject_code && content_length > r->body.cap) {
			new_body = realloc(r->body.buf, (size_t)content_length);
			if (new_body) {
				r->body.buf = new_body;
				r->body.cap = (size_t)content_length;
			}
		}
	}

	return 0;
}

static int on_data_chunk_recv(nghttp2_session *session, uint8_t flags,
    int32_t stream_id, const uint8_t *data, size_t len, void *user_data)
{
	char *new_body;
	size_t new_cap;
	request_t *r;
	stream_ctx_t *s = nghttp2_session_get_stream_user_data(session, stream_id);

	UNUSED(user_data);
	UNUSED(flags);

	if (!s || !s->request || len == 0)
		return 0;

	r = s->request;

	/* A rejected request's body is discarded. */
	if (r->reject_code)
		return 0;

	/*
	 * Only this stream is rejected (answered with 413 once the client is
	 * done sending), not the whole connection.
	 */
	if (len > MAX_HTTP_BODY_SIZE_PER_REQUEST - r->body.len) {
		reject_request(r, HTTP2_RES_CODE_PAYLOAD_TOO_LARGE);
		return 0;
	}

	if (r->body.len + len > r->body.cap) {
		/* Grow geometrically, not once per chunk. */
		new_cap = r->body.cap ? r->body.cap * 2 : 4096;
		if (new_cap < r->body.len + len)
			new_cap = r->body.len + len;
		if (new_cap > MAX_HTTP_BODY_SIZE_PER_REQUEST)
			new_cap = MAX_HTTP_BODY_SIZE_PER_REQUEST;

		new_body = realloc(r->body.buf, new_cap);
		if (!new_body) {
			reject_request(r, HTTP2_RES_CODE_SERVICE_UNAVAILABLE);
			return 0;
		}

		r->body.buf = new_body;
		r->body.cap = new_cap;
	}

	memcpy(r->body.buf + r->body.len, data, len);

	r->body.len += len;

	return 0;
}

static int on_frame_recv(
    nghttp2_session *session, const nghttp2_frame *frame, void *user_data)
{
	request_t *r;
	stream_ctx_t *s;
	unsigned reject_code;
	client_t *c = user_data;

	if (!(frame->hd.flags & NGHTTP2_FLAG_END_STREAM))
		return 0;

	if (frame->hd.type != NGHTTP2_HEADERS && frame->hd.type != NGHTTP2_DATA)
		return 0;

	s = nghttp2_session_get_stream_user_data(session, frame->hd.stream_id);
	if (!s || !s->request)
		return 0;

	/*
	 * Transfer ownership of the request to the worker. The stream context
	 * stays, to carry the response.
	 */
	r = s->request;
	s->request = NULL;

	if (r->reject_code) {
		reject_code = r->reject_code;
		free_request(r);
		submit_error_response(c, frame->hd.stream_id, reject_code);
		return 0;
	}

	dispatch_request(c, r);
	return 0;
}

static void alloc_buffer(
    uv_handle_t *handle, size_t suggested_size, uv_buf_t *buf)
{
	client_t *c = handle->data;

	UNUSED(suggested_size);

	/*
	 * One read is in flight per client, and nghttp2 copies whatever it
	 * keeps, so the client's buffer is reused for every read.
	 */
	buf->base = c->read_buf;
	buf->len = READ_BUFFER_SIZE;
}

static void on_read(uv_stream_t *stream, ssize_t nread, const uv_buf_t *buf)
{
	nghttp2_ssize rv;
	client_t *c = stream->data;

	if (nread < 0) {
		close_client(c);
		return;
	}

	if (nread == 0)
		return;

	rv = nghttp2_session_mem_recv2(
	    c->session, (const uint8_t *)buf->base, (size_t)nread);

	if (rv < 0 || rv != nread) {
		LOG_ERROR("nghttp2_session_mem_recv2 failed: %s\n",
		    rv < 0 ? nghttp2_strerror((int)rv) : "short read");
		close_client(c);
		return;
	}

	flush_http2(c);
}

/*
 * Accepts one connection from a listener (TCP or UNIX socket). Returns false
 * when no client could be set up, without having called uv_accept(): the
 * connection is still queued and the caller must retry later.
 */
static bool accept_client(uv_stream_t *server)
{
	int rv;
	client_t *c;
	nghttp2_settings_entry settings[] = {
	    {NGHTTP2_SETTINGS_MAX_CONCURRENT_STREAMS,
		MAX_CONCURRENT_STREAMS_PER_CLIENT},
	};

	c = zalloc_obj(c);
	if (!c)
		return false;

	if (server == (uv_stream_t *)&s_unix_server) {
		c->conn_type = CLIENT_CONN_TYPE_PIPE;
		rv = uv_pipe_init(server->loop, &c->pipe, 0);
	} else {
		c->conn_type = CLIENT_CONN_TYPE_TCP;
		rv = uv_tcp_init(server->loop, &c->tcp);
	}

	if (rv < 0) {
		free(c);
		return false;
	}

	/* 1 is the initial value of the ref count (the handle's ref), 0 means
	 * dropped and can be free.
	 */
	atomic_init(&c->refs, 1);
	((uv_handle_t *)client_stream(c))->data = c;
	client_link(c);

	/* From here on, close_client() does all the cleanup. */
	rv = uv_accept(server, client_stream(c));
	if (rv < 0) {
		/* EAGAIN: a retry found the connection already gone. */
		if (rv != UV_EAGAIN)
			LOG_ERROR("uv_accept failed: %s\n", uv_strerror(rv));
		close_client(c);
		return true;
	}

	if (c->conn_type == CLIENT_CONN_TYPE_TCP)
		uv_tcp_nodelay(&c->tcp, 1);

	if (s_num_clients > MAX_CLIENTS) {
		LOG_ERROR("Too many clients (%d), refusing connection\n",
		    MAX_CLIENTS);
		close_client(c);
		return true;
	}

	c->read_buf = malloc(READ_BUFFER_SIZE);
	if (!c->read_buf) {
		close_client(c);
		return true;
	}

	rv = nghttp2_session_server_new(&c->session, s_callbacks, c);
	if (rv != 0) {
		LOG_ERROR("nghttp2_session_server_new failed: %s\n",
		    nghttp2_strerror(rv));
		c->session = NULL;
		close_client(c);
		return true;
	}

	rv = nghttp2_submit_settings(
	    c->session, NGHTTP2_FLAG_NONE, settings, ARRAY_LEN(settings));
	if (rv != 0) {
		LOG_ERROR("nghttp2_submit_settings failed: %s\n",
		    nghttp2_strerror(rv));
		close_client(c);
		return true;
	}

	rv = uv_read_start(client_stream(c), alloc_buffer, on_read);
	if (rv < 0) {
		LOG_ERROR("uv_read_start failed: %s\n", uv_strerror(rv));
		close_client(c);
		return true;
	}

	flush_http2(c);
	return true;
}

static bool *accept_pending_flag(uv_stream_t *server)
{
	if (server == (uv_stream_t *)&s_tcp4_server)
		return &s_tcp4_accept_pending;
	if (server == (uv_stream_t *)&s_tcp6_server)
		return &s_tcp6_accept_pending;
	if (server == (uv_stream_t *)&s_unix_server)
		return &s_unix_accept_pending;
	ASSERTION_NOT_REACHED();
}

static void on_accept_retry(uv_timer_t *timer);

static void schedule_accept_retry(uv_stream_t *server)
{
	int rv;

	*accept_pending_flag(server) = true;

	if (!s_accept_retry_timer_initialized ||
	    uv_is_active((uv_handle_t *)&s_accept_retry_timer))
		return;

	LOG_ERROR("Can't set up a new connection (out of memory), retrying "
		  "in %d ms\n",
	    ACCEPT_RETRY_MS);
	rv = uv_timer_start(
	    &s_accept_retry_timer, on_accept_retry, ACCEPT_RETRY_MS, 0);
	if (rv != 0)
		LOG_ERROR("uv_timer_start failed: %s\n", uv_strerror(rv));
}

static void retry_accept(
    uv_stream_t *server, bool listener_initialized, bool *pending)
{
	if (!listener_initialized || !*pending)
		return;

	*pending = false;
	if (!accept_client(server))
		schedule_accept_retry(server);
}

static void on_accept_retry(uv_timer_t *timer)
{
	UNUSED(timer);

	retry_accept((uv_stream_t *)&s_tcp4_server, s_server_tcp4_initialized,
	    &s_tcp4_accept_pending);
	retry_accept((uv_stream_t *)&s_tcp6_server, s_server_tcp6_initialized,
	    &s_tcp6_accept_pending);
	retry_accept((uv_stream_t *)&s_unix_server, s_server_unix_initialized,
	    &s_unix_accept_pending);
}

static void on_connection(uv_stream_t *server, int status)
{
	if (status < 0) {
		LOG_ERROR("Incoming connection failed: %s\n", uv_strerror(status));
		return;
	}

	if (!accept_client(server))
		schedule_accept_retry(server);
}

static errno_t create_nghttp2_callbacks(void)
{
	int rv;

	rv = nghttp2_session_callbacks_new(&s_callbacks);
	if (rv != 0) {
		LOG_ERROR("nghttp2_session_callbacks_new failed: %s\n",
		    nghttp2_strerror(rv));
		return -ENOMEM;
	}

	nghttp2_session_callbacks_set_on_begin_headers_callback(
	    s_callbacks, on_begin_headers);

	nghttp2_session_callbacks_set_on_header_callback(s_callbacks, on_header);

	nghttp2_session_callbacks_set_on_data_chunk_recv_callback(
	    s_callbacks, on_data_chunk_recv);

	nghttp2_session_callbacks_set_on_frame_recv_callback(
	    s_callbacks, on_frame_recv);

	nghttp2_session_callbacks_set_on_stream_close_callback(
	    s_callbacks, on_stream_close);

	return 0;
}

/* Shutdown */

static void remove_unix_socket_file(void)
{
#ifndef _WIN32
	if (s_unix_path)
		unlink(s_unix_path);
#endif
	s_unix_path = NULL;
}

static void close_handle(uv_handle_t *handle, bool *initialized)
{
	if (!*initialized)
		return;

	*initialized = false;
	if (!uv_is_closing(handle))
		uv_close(handle, NULL);
}

static void close_listeners(void)
{
	close_handle((uv_handle_t *)&s_tcp4_server, &s_server_tcp4_initialized);
	close_handle((uv_handle_t *)&s_tcp6_server, &s_server_tcp6_initialized);
	close_handle((uv_handle_t *)&s_unix_server, &s_server_unix_initialized);
	remove_unix_socket_file();
}

/*
 * Closing the signal handles gives the signals their default action again, so
 * a second Ctrl+C during a stuck shutdown kills the process.
 */
static void close_signal_handlers(void)
{
	close_handle((uv_handle_t *)&s_sigint, &s_sigint_initialized);
	close_handle((uv_handle_t *)&s_sigterm, &s_sigterm_initialized);
}

static void stop_shutdown_timer(void)
{
	close_handle((uv_handle_t *)&s_shutdown_timer,
	    &s_shutdown_timer_initialized);
}

static void close_all_clients(void)
{
	client_t *c;

	/* close_client() doesn't unlink: that happens in on_client_closed. */
	for (c = s_clients; c; c = c->next)
		close_client(c);
}

static void on_shutdown_timeout(uv_timer_t *timer)
{
	UNUSED(timer);

	LOG_REGULAR("Shutdown grace period expired, closing %zu connection(s)\n",
	    s_num_clients);
	close_all_clients();
	stop_shutdown_timer();
}

static void begin_shutdown(void)
{
	int rv;
	client_t *c;

	if (s_shutting_down)
		return;

	s_shutting_down = true;
	LOG_REGULAR("Stopping server!\n");

	close_signal_handlers();
	close_listeners();
	close_handle((uv_handle_t *)&s_accept_retry_timer,
	    &s_accept_retry_timer_initialized);

	/*
	 * Tell every client to open no new streams. Requests in flight still
	 * get their answers; nghttp2 then wants neither to read nor to write,
	 * and update_client_state() closes the connection.
	 */
	for (c = s_clients; c; c = c->next) {
		if (c->closing || !c->session)
			continue;

		nghttp2_submit_goaway(c->session, NGHTTP2_FLAG_NONE,
		    nghttp2_session_get_last_proc_stream_id(c->session),
		    NGHTTP2_NO_ERROR, NULL, 0);
		flush_http2(c);
	}

	if (s_num_clients == 0)
		return;

	/* Clients that don't finish in time (or never read) are cut off. */
	rv = uv_timer_init(s_loop, &s_shutdown_timer);
	if (rv == 0) {
		s_shutdown_timer_initialized = true;
		rv = uv_timer_start(
		    &s_shutdown_timer, on_shutdown_timeout, SHUTDOWN_GRACE_MS, 0);
	}

	if (rv != 0) {
		LOG_ERROR("Shutdown timer failed: %s\n", uv_strerror(rv));
		stop_shutdown_timer();
		close_all_clients();
	}
}

static void on_signal(uv_signal_t *handle, int signum)
{
	UNUSED(handle);

	LOG_REGULAR("\nCaught signal %d, shutting down (send it again to "
		    "force exit)\n",
	    signum);
	begin_shutdown();
}

static errno_t start_signal_handlers(uv_loop_t *loop)
{
	int uv_ret;

	uv_ret = uv_signal_init(loop, &s_sigint);
	if (uv_ret != 0)
		goto fail;
	s_sigint_initialized = true;

	uv_ret = uv_signal_start(&s_sigint, on_signal, SIGINT);
	if (uv_ret != 0)
		goto fail;

	uv_ret = uv_signal_init(loop, &s_sigterm);
	if (uv_ret != 0)
		goto fail;
	s_sigterm_initialized = true;

	/* Not delivered on Windows, so a failure there isn't fatal. */
	uv_ret = uv_signal_start(&s_sigterm, on_signal, SIGTERM);
	if (uv_ret != 0)
		LOG_INFO("Can't handle SIGTERM: %s\n", uv_strerror(uv_ret));

	return 0;
fail:
	LOG_ERROR("Signal handler setup failed: %s\n", uv_strerror(uv_ret));
	return -uv_errno_to_posix_errno(uv_ret);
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
			goto l_exit;
		}
	} else {
		uv_ret = uv_ip6_addr(context->values.tcp6.addr,
		    context->values.tcp6.port, &addr6);
		if (uv_ret != 0) {
			LOG_ERROR(
			    "uv_ip6_addr failed: %s\n", uv_strerror(uv_ret));
			rc = -uv_errno_to_posix_errno(uv_ret);
			goto l_exit;
		}
	}

	if (ip_type == TCP_IP_TYPE_V4)
		uv_ret = uv_tcp_init(loop, &s_tcp4_server);
	else
		uv_ret = uv_tcp_init(loop, &s_tcp6_server);
	if (uv_ret != 0) {
		LOG_ERROR("uv_tcp_init failed: %s\n", uv_strerror(uv_ret));
		rc = -uv_errno_to_posix_errno(uv_ret);
		goto l_exit;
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
		uv_ret = uv_listen((uv_stream_t *)&s_tcp4_server,
		    LISTEN_BACKLOG, on_connection);
	else
		uv_ret = uv_listen((uv_stream_t *)&s_tcp6_server,
		    LISTEN_BACKLOG, on_connection);
	if (uv_ret != 0) {
		LOG_ERROR("uv_listen failed: %s\n", uv_strerror(uv_ret));
		rc = -uv_errno_to_posix_errno(uv_ret);
		goto close_tcp;
	}

	return 0;
close_tcp:
	/* The loop is run in server_main's teardown to finish the close. */
	if (ip_type == TCP_IP_TYPE_V4)
		uv_close((uv_handle_t *)&s_tcp4_server, NULL);
	else
		uv_close((uv_handle_t *)&s_tcp6_server, NULL);
l_exit:
	return rc;
}

#ifndef _WIN32
/*
 * A socket file left behind by a previous run that crashed makes bind() fail.
 * The PID lock (taken in main) guarantees no other instance is listening on
 * it, so it is removed, but only if it really is a socket.
 */
static errno_t remove_stale_unix_socket(const char *path)
{
	errno_t rc;
	struct stat st;

	if (lstat(path, &st) != 0) {
		if (errno == ENOENT)
			return 0;
		rc = -errno;
		LOG_ERROR("Can't stat %s: %s\n", path, strerror(-rc));
		return rc;
	}

	if (!S_ISSOCK(st.st_mode)) {
		LOG_ERROR("%s exists and is not a socket, not removing it\n",
		    path);
		return -EEXIST;
	}

	if (unlink(path) != 0) {
		rc = -errno;
		LOG_ERROR("Can't remove stale socket %s: %s\n", path,
		    strerror(-rc));
		return rc;
	}

	return 0;
}
#endif

static errno_t create_unix_server(
    uv_loop_t *loop, const struct server_context *context)
{
	int uv_ret;
	errno_t rc;
	const char *path = context->values.ipc.path;

#ifndef _WIN32
	rc = remove_stale_unix_socket(path);
	CHECK_RC_NON_NEGATIVE_OR_RETURN_RC(rc);
#endif

	uv_ret = uv_pipe_init(loop, &s_unix_server, 0);
	if (uv_ret != 0) {
		LOG_ERROR("uv_pipe_init failed: %s\n", uv_strerror(uv_ret));
		return -uv_errno_to_posix_errno(uv_ret);
	}

	uv_ret = uv_pipe_bind(&s_unix_server, path);
	if (uv_ret != 0) {
		LOG_ERROR("uv_pipe_bind(%s) failed: %s\n", path,
		    uv_strerror(uv_ret));
		rc = -uv_errno_to_posix_errno(uv_ret);
		goto close_pipe;
	}

	/* From here on, the socket file is ours to remove. */
	s_unix_path = path;

#ifndef _WIN32
	/* Before listen(), so nobody can connect while it is still open. */
	if (chmod(path, UNIX_SOCKET_MODE) != 0) {
		rc = -errno;
		LOG_ERROR("chmod(%s) failed: %s\n", path, strerror(-rc));
		goto close_pipe;
	}
#endif

	uv_ret = uv_listen(
	    (uv_stream_t *)&s_unix_server, LISTEN_BACKLOG, on_connection);
	if (uv_ret != 0) {
		LOG_ERROR("uv_listen(%s) failed: %s\n", path,
		    uv_strerror(uv_ret));
		rc = -uv_errno_to_posix_errno(uv_ret);
		goto close_pipe;
	}

	return 0;
close_pipe:
	uv_close((uv_handle_t *)&s_unix_server, NULL);
	remove_unix_socket_file();
	return rc;
}

static void close_walk_cb(uv_handle_t *handle, void *arg)
{
	UNUSED(arg);

	if (!uv_is_closing(handle))
		uv_close(handle, NULL);
}

/*
 * Finishes closing every handle and closes the loop. After a normal shutdown
 * nothing is left open; on an error path during startup (no client exists
 * yet) this closes the listeners and signal handles set up so far.
 */
static void teardown_loop(uv_loop_t *loop)
{
	int uv_ret;

	s_server_tcp4_initialized = false;
	s_server_tcp6_initialized = false;
	s_server_unix_initialized = false;
	s_sigint_initialized = false;
	s_sigterm_initialized = false;
	s_shutdown_timer_initialized = false;
	s_accept_retry_timer_initialized = false;

	uv_walk(loop, close_walk_cb, NULL);
	uv_run(loop, UV_RUN_DEFAULT);

	uv_ret = uv_loop_close(loop);
	if (uv_ret != 0)
		LOG_ERROR("uv_loop_close failed: %s\n", uv_strerror(uv_ret));

	remove_unix_socket_file();
	s_loop = NULL;
}

errno_t server_main(const struct server_context *context)
{
	int uv_ret;
	errno_t rc;
	uv_loop_t loop;

	if (!(context->has_tcp4_transport || context->has_tcp6_transport ||
		context->has_unix_transport)) {
		LOG_ERROR("No server will be initialized\n");
		rc = -EINVAL;
		goto l_exit;
	}

#ifndef _WIN32
	/*
	 * libuv doesn't ignore SIGPIPE: without this, writing to a peer that
	 * has gone away kills the process.
	 */
	signal(SIGPIPE, SIG_IGN);
#endif

	rc = create_nghttp2_callbacks();
	CHECK_RC_NON_NEGATIVE_OR_THROW_ERRNO(rc, l_exit);

	uv_ret = uv_loop_init(&loop);
	if (uv_ret != 0) {
		LOG_ERROR("uv_loop_init failed: %s\n", uv_strerror(uv_ret));
		rc = -uv_errno_to_posix_errno(uv_ret);
		goto free_callbacks;
	}

	/* Other callbacks might need this loop */
	s_loop = &loop;

	/*
	 * Signals are handled on the loop itself: a SIGINT or SIGTERM starts
	 * the shutdown, and uv_run() returns once it is complete. Before this
	 * point, they still have their default action.
	 */
	rc = start_signal_handlers(&loop);
	CHECK_RC_NON_NEGATIVE_OR_THROW_ERRNO(rc, teardown);

	uv_ret = uv_timer_init(&loop, &s_accept_retry_timer);
	if (uv_ret != 0) {
		LOG_ERROR("uv_timer_init failed: %s\n", uv_strerror(uv_ret));
		rc = -uv_errno_to_posix_errno(uv_ret);
		goto teardown;
	}
	s_accept_retry_timer_initialized = true;

	if (context->has_tcp6_transport) {
		rc = create_tcp_server(&loop, TCP_IP_TYPE_V6, context);
		if (rc < 0) {
			LOG_ERROR(
			    "create_tcp_server failed: %s\n", strerror(-rc));
			goto teardown;
		}

		s_server_tcp6_initialized = true;
	}

	if (context->has_tcp4_transport) {
		rc = create_tcp_server(&loop, TCP_IP_TYPE_V4, context);
		if (rc < 0) {
			LOG_ERROR(
			    "create_tcp_server failed: %s\n", strerror(-rc));
			goto teardown;
		}

		s_server_tcp4_initialized = true;
	}

	if (context->has_unix_transport) {
		rc = create_unix_server(&loop, context);
		if (rc < 0) {
			LOG_ERROR(
			    "create_unix_server failed: %s\n", strerror(-rc));
			goto teardown;
		}

		s_server_unix_initialized = true;
	}

	uv_run(&loop, UV_RUN_DEFAULT);
	rc = 0;

teardown:
	teardown_loop(&loop);
free_callbacks:
	nghttp2_session_callbacks_del(s_callbacks);
	s_callbacks = NULL;
l_exit:
	return rc;
}
