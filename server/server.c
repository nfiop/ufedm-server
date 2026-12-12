/*
 * SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 Liav A
 */

#include "server/server.h"
#include <pthread.h>
#include <signal.h>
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

#include "common/logger.h"

#define MAX_BODY (1024 * 1024)

static uv_loop_t s_loop;
static uv_async_t s_stop_async;
static pthread_t s_worker;
static uv_tcp_t s_server;
static volatile sig_atomic_t s_exit;

typedef struct client client_t;
typedef struct request request_t;
typedef struct response_context response_context_t;

struct request {
	int32_t stream_id;
	char method[32];
	char path[1024];

	char *body;
	size_t body_len;
};

struct response_context {
	int32_t stream_id;

	char *body;
	size_t body_len;
	size_t offset;

	response_context_t *next;
};

struct client {
	uv_tcp_t tcp;
	nghttp2_session *session;

	int closing;
	int tcp_closed;
	int jobs;

	response_context_t *responses;
};

typedef struct {
	uv_work_t work;

	client_t *client;
	request_t *request;

	char *result;
	size_t result_len;
} job_t;

static void handle_sigint(int sig)
{
	UNUSED(sig);
	LOG_REGULAR("\nCaught Ctrl+C!\n");
	s_exit = 1;
}

static void maybe_free_client(client_t *c)
{
	if (!c->tcp_closed || c->jobs != 0)
		return;

	if (c->session)
		nghttp2_session_del(c->session);

	response_context_t *r = c->responses;

	while (r) {
		response_context_t *next = r->next;
		free(r->body);
		free(r);
		r = next;
	}

	free(c);
}

static void on_tcp_closed(uv_handle_t *handle)
{
	client_t *c = handle->data;

	c->tcp_closed = 1;
	maybe_free_client(c);
}

static void close_client(client_t *c)
{
	if (c->closing)
		return;

	c->closing = 1;

	uv_read_stop((uv_stream_t *)&c->tcp);

	uv_close((uv_handle_t *)&c->tcp, on_tcp_closed);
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
	if (c->closing)
		return;

	const uint8_t *data;

	nghttp2_ssize len;

	while ((len = nghttp2_session_mem_send2(c->session, &data)) > 0) {

		write_request_t *wr = calloc(1, sizeof(*wr));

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

		int rv = uv_write(
		    &wr->req, (uv_stream_t *)&c->tcp, &buf, 1, on_write_done);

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
static void submit_response(
    client_t *c, int32_t stream_id, char *body, size_t body_len)
{
	static uint8_t status_name[] = ":status";
	static uint8_t status_value[] = "200";

	static uint8_t type_name[] = "content-type";
	static uint8_t type_value[] = "text/plain";

	nghttp2_nv headers[] = {
	    {status_name, status_value, 7, 3, NGHTTP2_NV_FLAG_NONE},
	    {type_name, type_value, 12, 10, NGHTTP2_NV_FLAG_NONE}};

	response_context_t *r = calloc(1, sizeof(*r));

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

/*
 * Runs in a worker thread.
 * Never access nghttp2_session here.
 */
static void do_work(uv_work_t *work)
{
	job_t *job = (job_t *)work->data;

	request_t *r = job->request;

	char buffer[2048];

	snprintf(buffer, sizeof(buffer),
	    "Hello from worker thread!\n"
	    "Method: %s\n"
	    "Path: %s\n"
	    "Body size: %zu\n",
	    r->method, r->path, r->body_len);

	job->result = strdup(buffer);
	job->result_len = job->result ? strlen(job->result) : 0;
}

/*
 * Runs on the libuv event-loop thread.
 */
static void after_work(uv_work_t *work, int status)
{
	job_t *job = (job_t *)work->data;

	client_t *c = job->client;

	if (status == 0 && !c->closing && job->result) {
		submit_response(
		    c, job->request->stream_id, job->result, job->result_len);

		job->result = NULL;
	}

	free(job->result);
	free_request(job->request);

	free(job);

	c->jobs--;

	maybe_free_client(c);
}

static void dispatch_request(client_t *c, request_t *r)
{
	int rv;
	job_t *job = calloc(1, sizeof(*job));

	if (!job) {
		free_request(r);
		close_client(c);
		return;
	}

	job->client = c;
	job->request = r;

	job->work.data = job;

	c->jobs++;

	rv = uv_queue_work(&s_loop, &job->work, do_work, after_work);

	if (rv < 0) {
		c->jobs--;
		free_request(r);
		free(job);
		close_client(c);
	}
}

static int on_begin_headers(
    nghttp2_session *session, const nghttp2_frame *frame, void *user_data)
{
	UNUSED(user_data);
	if (frame->hd.type != NGHTTP2_HEADERS)
		return 0;

	request_t *r = calloc(1, sizeof(*r));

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
		n = valuelen < sizeof(r->path) - 1 ? valuelen
						   : sizeof(r->path) - 1;

		memcpy(r->path, value, n);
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

static void on_connection(uv_stream_t *server, int status)
{
	int rv;
	client_t *c;
	nghttp2_session_callbacks *callbacks;

	if (status < 0)
		return;

	c = calloc(1, sizeof(*c));
	if (!c)
		return;

	uv_tcp_init(server->loop, &c->tcp);

	c->tcp.data = c;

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

static void close_tcp_callback(uv_handle_t *handle)
{
	UNUSED(handle);
}

static void stop_callback(uv_async_t *handle)
{
	LOG_REGULAR("Stopping server!\n");
	uv_close((uv_handle_t *)&s_server, close_tcp_callback);
	uv_close((uv_handle_t *)handle, NULL);
	uv_stop(&s_loop);
}

void server_exit(void)
{
	// Request event loop shutdown
	uv_async_send(&s_stop_async);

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
	uv_run(&s_loop, UV_RUN_DEFAULT);

	/* Close everything elegantly (we are handling the close of the TCP
	 * server gracefully as well).
	 */
	uv_run(&s_loop, UV_RUN_DEFAULT);
	uv_loop_close(&s_loop);

	return NULL;
}

static int create_server(const struct server_context *context)
{
	uv_loop_init(&s_loop);

	uv_tcp_init(&s_loop, &s_server);

	struct sockaddr_in addr;

	uv_ip4_addr("0.0.0.0", context->values.tcp.port, &addr);

	uv_tcp_bind(&s_server, (const struct sockaddr *)&addr, 0);

	int rv = uv_listen((uv_stream_t *)&s_server, 128, on_connection);

	if (rv != 0) {
		LOG_ERROR("Listen failed: %s\n", uv_strerror(rv));
		return -EIO;
	}

	uv_async_init(&s_loop, &s_stop_async, stop_callback);

	pthread_create(&s_worker, NULL, loop_thread, NULL);
	return 0;
}

errno_t server_main(const struct server_context *context)
{
	errno_t rc;
	struct sigaction sa = {0};

	sa.sa_handler = handle_sigint;
	sigemptyset(&sa.sa_mask);
	sa.sa_flags = 0;

	sigaction(SIGINT, &sa, NULL);

	rc = create_server(context);
	if (rc < 0) {
		return rc;
	}

	s_exit = 0;

	while (1) {
		if (s_exit == 1)
			break;
		sleep(1);
	}

	server_exit();

	return 0;
}
