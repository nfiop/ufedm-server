/*
 * SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 Liav A
 */

#include <assert.h>
#include <stdlib.h>
#include <string.h>

#include "server/config/ini_context.h"
#include "server/config/ini_map.h"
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

#define CHECK_SECTION_KEY_EXISTENCE(map, section, key, flag_p)                 \
	do {                                                                   \
		errno_t rc;                                                    \
		bool tmp;                                                      \
		rc =                                                           \
		    ini_locators_map_has_section_key(map, section, key, &tmp); \
		if (rc < 0)                                                    \
			return rc;                                             \
		if (tmp) {                                                     \
			*flag_p = true;                                        \
			return 0;                                              \
		}                                                              \
	} while (0)

static errno_t find_any_usb_filter_detail_existence(
    struct ini_context *context, bool *any_flag)
{
	CHECK_SECTION_KEY_EXISTENCE(context->already_set_values_map,
	    INI_USB_SECTION_NAME, INI_USB_SECTION__VID_KEY, any_flag);
	CHECK_SECTION_KEY_EXISTENCE(context->already_set_values_map,
	    INI_USB_SECTION_NAME, INI_USB_SECTION__PID_KEY, any_flag);
	CHECK_SECTION_KEY_EXISTENCE(context->already_set_values_map,
	    INI_USB_SECTION_NAME, INI_USB_SECTION__DEVICE_VERSION_KEY,
	    any_flag);
	CHECK_SECTION_KEY_EXISTENCE(context->already_set_values_map,
	    INI_USB_SECTION_NAME, INI_USB_SECTION__SPEC_VERSION_KEY, any_flag);
	CHECK_SECTION_KEY_EXISTENCE(context->already_set_values_map,
	    INI_USB_SECTION_NAME, INI_USB_SECTION__DEVICE_CLASS_KEY, any_flag);
	CHECK_SECTION_KEY_EXISTENCE(context->already_set_values_map,
	    INI_USB_SECTION_NAME, INI_USB_SECTION__DEVICE_SUBCLASS_KEY,
	    any_flag);
	CHECK_SECTION_KEY_EXISTENCE(context->already_set_values_map,
	    INI_USB_SECTION_NAME, INI_USB_SECTION__DEVICE_PROTO_KEY, any_flag);

	*any_flag = false;
	return 0;
}

static errno_t validate_non_conflicting_values_in_usb_section(
    struct ini_context *parsing_context)
{
	errno_t rc;
	bool has_any_filter_detail;

	rc = find_any_usb_filter_detail_existence(
	    parsing_context, &has_any_filter_detail);
	CHECK_RC_NON_NEGATIVE_OR_RETURN_RC(rc);

	if (has_any_filter_detail && parsing_context->values->usb_filter.mode ==
					 NAND_USB_DEV_FILTER_MODE_AUTO) {
		LOG_ERROR("%s: USB cannot be set to auto with filter details\n",
		    parsing_context->path);
		return -EINVAL;
	}

	return 0;
}

static errno_t find_any_demo_geometry_detail_existence(
    struct ini_context *context, bool *any_flag)
{
	CHECK_SECTION_KEY_EXISTENCE(context->already_set_values_map,
	    INI_DEMO_SECTION_NAME, INI_DEMO_SECTION__PAGE_DATE_SIZE, any_flag);
	CHECK_SECTION_KEY_EXISTENCE(context->already_set_values_map,
	    INI_DEMO_SECTION_NAME, INI_DEMO_SECTION__PAGE_OOB_SIZE, any_flag);
	CHECK_SECTION_KEY_EXISTENCE(context->already_set_values_map,
	    INI_DEMO_SECTION_NAME, INI_DEMO_SECTION__PAGES_PER_BLOCK, any_flag);
	CHECK_SECTION_KEY_EXISTENCE(context->already_set_values_map,
	    INI_DEMO_SECTION_NAME, INI_DEMO_SECTION__BLOCKS_COUNT, any_flag);

	*any_flag = false;
	return 0;
}

#define CHECK_SECTION_KEY_NO_EXISTENCE(map, section, key, flag_p)              \
	do {                                                                   \
		errno_t rc;                                                    \
		bool tmp;                                                      \
		rc =                                                           \
		    ini_locators_map_has_section_key(map, section, key, &tmp); \
		if (rc < 0)                                                    \
			return rc;                                             \
		if (!tmp) {                                                    \
			*flag_p = true;                                        \
			return 0;                                              \
		}                                                              \
	} while (0)

static errno_t find_any_demo_geometry_detail_missing(
    struct ini_context *context, bool *any_flag)
{
	CHECK_SECTION_KEY_NO_EXISTENCE(context->already_set_values_map,
	    INI_DEMO_SECTION_NAME, INI_DEMO_SECTION__PAGE_DATE_SIZE, any_flag);
	CHECK_SECTION_KEY_NO_EXISTENCE(context->already_set_values_map,
	    INI_DEMO_SECTION_NAME, INI_DEMO_SECTION__PAGE_OOB_SIZE, any_flag);
	CHECK_SECTION_KEY_NO_EXISTENCE(context->already_set_values_map,
	    INI_DEMO_SECTION_NAME, INI_DEMO_SECTION__PAGES_PER_BLOCK, any_flag);
	CHECK_SECTION_KEY_NO_EXISTENCE(context->already_set_values_map,
	    INI_DEMO_SECTION_NAME, INI_DEMO_SECTION__BLOCKS_COUNT, any_flag);

	*any_flag = false;
	return 0;
}

static errno_t validate_non_conflicting_values_in_demo_section(
    struct server_context *context, struct ini_context *parsing_context)
{
	errno_t rc;
	bool any_specific_geometry_detail_missing;
	bool has_id_bytes_detail;
	bool has_any_specific_geometry_detail;

	/* First, check if the ID bytes field is defined */
	rc = ini_locators_map_has_section_key(
	    parsing_context->already_set_values_map, INI_DEMO_SECTION_NAME,
	    INI_DEMO_SECTION__ID_BYTES, &has_id_bytes_detail);
	CHECK_RC_NON_NEGATIVE_OR_RETURN_RC(rc);

	rc = find_any_demo_geometry_detail_existence(
	    parsing_context, &has_any_specific_geometry_detail);
	CHECK_RC_NON_NEGATIVE_OR_RETURN_RC(rc);

	if (!has_id_bytes_detail && !has_any_specific_geometry_detail) {
		context->demo_geometry_mode = DEMO_NAND_GEOMETRY_MODE_DEFAULT;
		return 0;
	}

	if (has_any_specific_geometry_detail) {
		if (has_id_bytes_detail) {
			LOG_ERROR("%s: Demo NAND device cannot be set with "
				  "NAND ID bytes and geometry details\n",
			    parsing_context->path);
			return -EINVAL;
		}

		rc = find_any_demo_geometry_detail_missing(
		    parsing_context, &any_specific_geometry_detail_missing);
		CHECK_RC_NON_NEGATIVE_OR_RETURN_RC(rc);

		if (any_specific_geometry_detail_missing) {
			LOG_ERROR("%s: Demo NAND device set with geometry "
				  "details must define %s, %s, %s and %s\n",
			    parsing_context->path,
			    INI_DEMO_SECTION__PAGE_DATE_SIZE,
			    INI_DEMO_SECTION__PAGE_OOB_SIZE,
			    INI_DEMO_SECTION__PAGES_PER_BLOCK,
			    INI_DEMO_SECTION__BLOCKS_COUNT);
			return -EINVAL;
		}

		context->demo_geometry_mode =
		    DEMO_NAND_GEOMETRY_MODE_BY_SIZE_PARAMETERS;

		return 0;
	}

	/* has_id_bytes_detail must be true */
	assert(has_id_bytes_detail == true);
	context->demo_geometry_mode = DEMO_NAND_GEOMETRY_MODE_BY_ID;
	return 0;
}

static errno_t validate_non_conflicting_values_in_context(
    struct server_context *context, struct ini_context *parsing_context)
{
	if (!parsing_context->has_demo_section) {
		context->platform_mode = SERVER_PLATFORM_MODE_NATIVE;
		if (parsing_context->has_usb_section)
			return validate_non_conflicting_values_in_usb_section(
			    parsing_context);
		return 0;
	}

	if (parsing_context->has_usb_section ||
	    parsing_context->has_platform_section) {
		LOG_ERROR("%s: demo mode cannot be defined with platform or "
			  "USB section\n",
		    parsing_context->path);
		return -EINVAL;
	}

	context->platform_mode = SERVER_PLATFORM_MODE_DEMO;
	return validate_non_conflicting_values_in_demo_section(
	    context, parsing_context);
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

errno_t create_config_locators_map(struct hashmap **config_locators_map)
{
	*config_locators_map =
	    hashmap_new(sizeof(ini_key_locator_t), 0, 0, 0, ini_key_value_hash,
		ini_key_value_compare, ini_key_value_destroy, NULL);
	if (!*config_locators_map)
		return -ENOMEM;

	return 0;
}

void set_default_configuration_values(
    struct server_configuration_values *values)
{
	values->usb_filter.mode = NAND_USB_DEV_FILTER_MODE_AUTO;
}

errno_t parse_config_file(const char *path, struct server_context *context)
{
	errno_t rc;
	struct ini_context parsing_context;
	/* Set everything to be "default" */
	memset(&parsing_context, 0, sizeof(parsing_context));

	context->demo_geometry_mode = DEMO_NAND_GEOMETRY_MODE_DEFAULT;
	set_default_configuration_values(&context->values);

	parsing_context.values = &context->values;
	parsing_context.path = path;
	parsing_context.already_set_values_map = context->locators_map;

	rc = parse_ini_context(&parsing_context);
	if (rc < 0) {
		print_error_based_on_context(&parsing_context);
		goto l_exit;
	}

	rc = validate_non_conflicting_values_in_context(
	    context, &parsing_context);
	CHECK_RC_NON_NEGATIVE_OR_THROW_ERRNO(rc, l_exit);

	context->has_tcp6_transport = parsing_context.has_tcp6_section;
	context->has_tcp4_transport = parsing_context.has_tcp4_section;
	context->has_unix_transport = parsing_context.has_ipc_section;

l_exit:
	return rc;
}
