/*
 * SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 Liav A
 */

#ifndef SERVER__CONFIG_PARSER_H
#define SERVER__CONFIG_PARSER_H

#include "server/config/server_context.h"

#include "common/errno.h"

errno_t create_config_locators_map(struct hashmap **config_locators_map);

errno_t parse_config_file(const char *path, struct server_context *context);

#endif
