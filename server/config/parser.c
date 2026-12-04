/*
 * SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 Liav A
 */

#include <stdlib.h>
#include <string.h>

#include "server/config/ini_parse.h"
#include "server/config/parser.h"

/* Imported from libufedmd */
#include "ufedmd-common/macros.h"

static void print_error_based_on_context(struct ini_context *context)
{
	int rc = -context->rc;
	switch (rc) {
	case EEXIST:
		LOG_ERROR("%s: key at line %d already exists\n", context->path,
		    context->failed_lineno);
		break;
	case ENOMEM:
		LOG_ERROR("Failed allocating memory when parsing %s: line %d\n",
		    context->path, context->failed_lineno);
		break;
	case EINVAL:
		LOG_ERROR("Invalid line at %s: line %d\n", context->path,
		    context->failed_lineno);
		break;
	case E2BIG:
		LOG_ERROR("%s: line %d - combination of section and key are "
			  "truncated\n",
		    context->path, context->failed_lineno);
		break;
	default:
		LOG_ERROR("%s: line %d - errno was set to %d "
			  "(%s)\n",
		    context->path, context->failed_lineno, context->rc,
		    strerror(-context->rc));
		break;
	}
}

static int ini_key_value_compare(const void *a, const void *b, void *udata)
{
	UNUSED(udata);
	const ini_key_locator_t *ua = a;
	const ini_key_locator_t *ub = b;
	return strcmp(ua->combined_name, ub->combined_name);
}

static uint64_t ini_key_value_hash(
    const void *item, uint64_t seed0, uint64_t seed1)
{
	const ini_key_locator_t *val = item;
	return hashmap_sip(
	    val->combined_name, strlen(val->combined_name), seed0, seed1);
}

static void ini_key_value_destroy(void *item)
{
	ini_key_locator_t *val = item;
	free(val->combined_name);
}

static errno_t create_map(struct ini_context *context)
{
	context->already_set_values_map =
	    hashmap_new(sizeof(ini_key_locator_t), 0, 0, 0, ini_key_value_hash,
		ini_key_value_compare, ini_key_value_destroy, NULL);
	if (!context->already_set_values_map)
		return -ENOMEM;

	return 0;
}

errno_t parse_config_file(const char *path, struct server_configuration *config)
{
	errno_t rc;
	struct ini_context context;
	context.config = config;
	context.path = path;

	rc = create_map(&context);
	if (rc < 0) {
		goto exit;
	}

	rc = parse_ini_context(&context);
	if (rc < 0) {
		print_error_based_on_context(&context);
		goto free_map;
	}

	// TODO: Add contextual parsing on the actual hashmap and the config
	// structure, based on what is parsed by the INI parser.

free_map:
	hashmap_free(context.already_set_values_map);
exit:
	return rc;
}
