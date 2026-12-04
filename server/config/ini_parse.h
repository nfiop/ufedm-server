/*
 * SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 Liav A
 */

#ifndef SERVER__CONFIG_PARSE_H
#define SERVER__CONFIG_PARSE_H

#include "common/errno.h"
#include "common/logger.h"

#include "server/config/ini_context.h"

errno_t parse_ini_context(struct ini_context *context);

#endif