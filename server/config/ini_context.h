/*
 * SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 Liav A
 */

#ifndef SERVER__INI_CONFIG_CONTEXT_H
#define SERVER__INI_CONFIG_CONTEXT_H

#include <stddef.h>
#include <stdint.h>

#include "common/errno.h"
#include "server/config/server_context.h"

#include "ufedmd-common/hashmap.h"

typedef struct {
	/* A string that combines the section name and the key,
	 * delimiter is one space character.
	 */
	char *combined_name;
	int lineno;
} ini_key_locator_t;

struct ini_context {
	const char *path;
	struct server_configuration_values *values;
	int failed_lineno;
	errno_t rc;

	/* Map of already-set values (ini_key_locator_t) */
	struct hashmap *already_set_values_map;

	bool has_demo_section;
	bool has_usb_section;
	bool has_platform_section;
	bool has_ipc_section;
	bool has_tcp6_section;
	bool has_tcp4_section;
};

#endif
