/*
 * SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 Liav A
 */

#ifndef SERVER__CONFIG_PARSER_H
#define SERVER__CONFIG_PARSER_H

#include "server/config/ini_config.h"

#include "common/errno.h"

errno_t parse_config_file(
    const char *path, struct server_configuration *config);

#endif