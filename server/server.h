/*
 * SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 Liav A
 */

#ifndef __SERVER__H__
#define __SERVER__H__

#include "server/config/server_context.h"

#include "common/errno.h"

errno_t server_main(const struct server_context *context);

#endif
