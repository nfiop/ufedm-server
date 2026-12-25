/*
 * SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 Liav A
 */

#ifndef __SERVER__MAIN__H__
#define __SERVER__MAIN__H__

#include <stdatomic.h>
#include <stdbool.h>

#include "common/errno.h"

/* Imported from compiled & installed libuv */
#include "uv.h"

/* Imported from compiled & installed libnghttp2 */
#include "nghttp2/nghttp2.h"

#include "server/config/server_context.h"
#include "server/protocol.h"

struct request_body {
	char *buf;
	size_t len;
	size_t cap;
};

struct request {
	int32_t stream_id;
	char method[32];
	char raw_path[1024];
	char path[1024];
	struct imnand_request request_details;
	struct request_body body;

	/*
	 * Non-zero when the request was rejected while being received (a
	 * header too long, a body too large): it is answered with this status
	 * code and never reaches a worker.
	 */
	unsigned reject_code;
};

typedef struct request request_t;

/*
 * Per-stream state, set as the nghttp2 stream user data from the first
 * HEADERS frame until on_stream_close frees it. Event-loop thread only.
 */
typedef struct stream_ctx stream_ctx_t;
struct stream_ctx {
	int32_t stream_id;

	/*
	 * The request being received. Owned by the stream until it is handed
	 * to a worker (then NULL): on_stream_close frees it if the stream ends
	 * before that.
	 */
	request_t *request;

	/* The response body, once submitted. Read by read_response. */
	char8_t *resp_body;
	size_t resp_len;
	size_t resp_off;

	/* All open streams of a client, for cleanup when it disconnects. */
	stream_ctx_t *prev;
	stream_ctx_t *next;
};

typedef struct job job_t;
typedef struct client client_t;

enum client_conn_type {
	CLIENT_CONN_TYPE_TCP,
	CLIENT_CONN_TYPE_PIPE,
};

/*
 * Threading rules:
 *  - client_t, its nghttp2 session, its uv handle and its streams are only
 *    touched on the event-loop thread.
 *  - A worker (do_endpoint_work) only touches its own job_t and the request_t
 *    the job owns: never job->client.
 */
struct client {
	enum client_conn_type conn_type;
	union {
		uv_tcp_t tcp;
		uv_pipe_t pipe;
	};

	nghttp2_session *session;

	int closing;
	/* Reading is stopped because too much output is waiting to be sent. */
	bool read_paused;

	/*
	 * One ref for the uv handle (dropped by its close callback) and one per
	 * job in flight (dropped by after_work). All on the event-loop thread.
	 */
	atomic_uint refs;

	char *read_buf;
	stream_ctx_t *streams;
	job_t *jobs;

	/* All connected clients, for shutdown. */
	client_t *prev;
	client_t *next;
};

enum http_output_content_type {
	HTTP_OUTPUT_CONTENT_TYPE_EMPTY,
	HTTP_OUTPUT_CONTENT_TYPE_CBOR,
	HTTP_OUTPUT_CONTENT_TYPE_PLAIN_TEXT,
	HTTP_OUTPUT_CONTENT_TYPE_RAW_DATA,
};

typedef enum http_output_content_type http_output_content_type_t;

struct job {
	uv_work_t work;

	client_t *client;
	request_t *request;

	unsigned http_response_code;
	http_output_content_type_t output_content_type;
	char8_t *result;
	size_t result_len;

	/* The client's jobs in flight, so they can be cancelled. */
	job_t *prev;
	job_t *next;
};

errno_t server_main(const struct server_context *context);

#endif
