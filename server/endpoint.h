/*
 * SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 Liav A
 */

#ifndef __SERVER__ENDPOINT__H__
#define __SERVER__ENDPOINT__H__

#include "server/server.h"

/* Imported from compiled & installed libuv */
#include "uv.h"

void do_endpoint_work(uv_work_t *work);

#endif
