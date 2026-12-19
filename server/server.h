/*
 * SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 Liav A
 */

#ifndef __SERVER__MAIN__H__
#define __SERVER__MAIN__H__

#include <stdatomic.h>

#include "common/errno.h"

/* Imported from compiled & installed libuv */
#include "uv.h"

/* Imported from compiled & installed libnghttp2 */
#include "nghttp2/nghttp2.h"

#include "server/config/server_context.h"
#include "server/protocol.h"

struct request {
	int32_t stream_id;
	char method[32];
	char raw_path[1024];
	char path[1024];
	struct imnand_request request_details;

	char *body;
	size_t body_len;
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

	stream_ctx_t *streams;
};

typedef struct client client_t;

typedef struct {
	uv_work_t work;

	client_t *client;
	request_t *request;

	unsigned http_response_code;
	char8_t *result;
	size_t result_len;
} job_t;

errno_t server_main(const struct server_context *context);

#endif
