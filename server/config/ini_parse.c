/*
 * SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 Liav A
 */

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Imported from libufedmd */
#include "ufedmd-common/macros.h"

#include "server/config/ini_map.h"
#include "server/config/ini_parse.h"

#include "common/parse_int.h"

/* INIH INI parser */
#include "ini.h"

static errno_t copy_ini_value_as_string(char **p, const char *value)
{
	*p = strdup(value);
	if (!*p)
		return -ENOMEM;
	return 0;
}

static errno_t parse_ipv4_addr(struct in_addr *addr, const char *value)
{
	errno_t rc;

	rc = inet_pton(AF_INET, value, addr);
	if (rc == 1) {
		rc = 0;
	} else if (rc == 0) {
		/* Invalid IPv4 address */
		rc = -EINVAL;
	} else {
		/* Some other error */
		rc = -errno;
	}

	return rc;
}

static errno_t parse_ipv6_addr(struct in6_addr *addr, const char *value)
{
	errno_t rc;

	rc = inet_pton(AF_INET6, value, addr);
	if (rc == 1) {
		rc = 0;
	} else if (rc == 0) {
		/* Invalid IPv6 address */
		rc = -EINVAL;
	} else {
		/* Some other error */
		rc = -errno;
	}

	return rc;
}

#define SECTION_KEY_MATCH(__key, __name) (strcmp(__key, __name) == 0)

static errno_t parse_tcp6_section_key(
    struct server_configuration_values *values, const char *key,
    const char *value)
{
	if (SECTION_KEY_MATCH(key, "host")) {
		return parse_ipv6_addr(&values->tcp6.addr, value);
	}

	if (SECTION_KEY_MATCH(key, "port")) {
		return parse_decimal_u16(value, &values->tcp6.port);
	}

	return -EINVAL;
}

static errno_t parse_tcp_section_key(struct server_configuration_values *values,
    const char *key, const char *value)
{
	if (SECTION_KEY_MATCH(key, "host")) {
		return parse_ipv4_addr(&values->tcp.addr, value);
	}

	if (SECTION_KEY_MATCH(key, "port")) {
		return parse_decimal_u16(value, &values->tcp.port);
	}

	return 0;
}

static errno_t parse_ipc_section_key(struct server_configuration_values *values,
    const char *key, const char *value)
{
	if (SECTION_KEY_MATCH(key, "path")) {
		return copy_ini_value_as_string(&values->ipc.path, value);
	}

	return -EINVAL;
}

static errno_t parse_platform_section_key(
    struct server_configuration_values *values, const char *key,
    const char *value)
{
	if (SECTION_KEY_MATCH(key, "nfc_driver_name")) {
		return copy_ini_value_as_string(
		    &values->platform.nfc_module_name, value);
	}

	if (SECTION_KEY_MATCH(key, "nfc_chips_nr")) {
		return parse_uint(value, &values->platform.nfc_chip_nr);
	}

	if (SECTION_KEY_MATCH(key, "hotplug_sockets_description")) {
		return copy_ini_value_as_string(
		    &values->platform.hotplug_sockets_description_path, value);
	}

	return -EINVAL;
}

static errno_t parse_usb_filter_mode_key(
    struct server_configuration_values *values, const char *value)
{
	if (strcmp(value, "auto") == 0) {
		values->usb_filter.mode = NAND_USB_DEV_FILTER_MODE_AUTO;
		return 0;
	}

	if (strcmp(value, "match") == 0) {
		values->usb_filter.mode = NAND_USB_DEV_FILTER_MODE_MATCH;
		return 0;
	}

	if (strcmp(value, "probe_bind") == 0) {
		values->usb_filter.mode = NAND_USB_DEV_FILTER_MODE_PROBE_BIND;
		return 0;
	}

	return -EINVAL;
}

#define TRY_PARSE_USB_FILTER_KEY(__name, __values, __key, __value)             \
	do {                                                                   \
		if (SECTION_KEY_MATCH(__key, #__name)) {                       \
			return parse_usb_filter_##__name##_key(                \
			    __values, __value);                                \
		}                                                              \
	} while (0)

#define TRY_PARSE_USB_FILTER_UINT16_KEY(__name, __config_val, __key, __value)  \
	do {                                                                   \
		if (SECTION_KEY_MATCH(__key, __name)) {                        \
			return parse_hex_u16(__value, __config_val);           \
		}                                                              \
	} while (0)

static errno_t parse_usb_section_key(struct server_configuration_values *values,
    const char *key, const char *value)
{
	TRY_PARSE_USB_FILTER_KEY(mode, values, key, value);
	TRY_PARSE_USB_FILTER_UINT16_KEY(
	    INI_USB_SECTION__VID_KEY, &values->usb_filter.vid, key, value);
	TRY_PARSE_USB_FILTER_UINT16_KEY(
	    INI_USB_SECTION__PID_KEY, &values->usb_filter.pid, key, value);
	TRY_PARSE_USB_FILTER_UINT16_KEY(INI_USB_SECTION__DEVICE_VERSION_KEY,
	    &values->usb_filter.device_version, key, value);
	TRY_PARSE_USB_FILTER_UINT16_KEY(INI_USB_SECTION__SPEC_VERSION_KEY,
	    &values->usb_filter.spec_version, key, value);
	TRY_PARSE_USB_FILTER_UINT16_KEY(INI_USB_SECTION__DEVICE_CLASS_KEY,
	    &values->usb_filter.device_class, key, value);
	TRY_PARSE_USB_FILTER_UINT16_KEY(INI_USB_SECTION__DEVICE_SUBCLASS_KEY,
	    &values->usb_filter.device_subclass, key, value);
	TRY_PARSE_USB_FILTER_UINT16_KEY(INI_USB_SECTION__DEVICE_PROTO_KEY,
	    &values->usb_filter.device_proto, key, value);
	return -EINVAL;
}

static errno_t create_bad_block_list(
    fixed_length_uint32_list_t *list, const char *value)
{
	return create_fixed_uint32_list(list, value, ',', parse_u32);
}

static errno_t create_nand_id_bytes_list(
    fixed_length_uint8_list_t *list, const char *value)
{
	return create_fixed_uint8_list(list, value, ',', parse_u8);
}

#define TRY_PARSE_DECIMAL_PARAM_KEY(__name, __config_val, __key, __value)      \
	do {                                                                   \
		if (SECTION_KEY_MATCH(__key, __name)) {                        \
			return parse_decimal_uint(__value, __config_val);      \
		}                                                              \
	} while (0)

static errno_t parse_demo_section_key(
    struct server_configuration_values *values, const char *key,
    const char *value)
{
	if (SECTION_KEY_MATCH(key, "file")) {
		return copy_ini_value_as_string(
		    &values->demo.backing_file_path, value);
	}

	if (SECTION_KEY_MATCH(key, "badblocks")) {
		return create_bad_block_list(
		    &values->demo.bad_block_list, value);
	}

	if (SECTION_KEY_MATCH(key, INI_DEMO_SECTION__ID_BYTES)) {
		return create_nand_id_bytes_list(
		    &values->demo.nand_id_bytes, value);
	}

	TRY_PARSE_DECIMAL_PARAM_KEY("page_data_size",
	    &values->demo.geometry.page_data_size, key, value);

	TRY_PARSE_DECIMAL_PARAM_KEY(
	    "page_oob_size", &values->demo.geometry.page_oob_size, key, value);

	TRY_PARSE_DECIMAL_PARAM_KEY("pages_per_block",
	    &values->demo.geometry.pages_per_block, key, value);

	TRY_PARSE_DECIMAL_PARAM_KEY(
	    "blocks_cnt", &values->demo.geometry.blocks_cnt, key, value);
	return -EINVAL;
}

#define SECTION_MATCH(__section, __name) (strcmp(__section, __name) == 0)

struct ini_section {
	char *name;
	errno_t (*handle_key)(struct server_configuration_values *values,
	    const char *key, const char *value);
	bool *defined;
};

static errno_t dispatch_section_handler(struct ini_section *sections,
    size_t sections_count, struct server_configuration_values *values,
    const char *section, const char *key, const char *value)
{
	size_t handler_idx;
	struct ini_section *section_handler;

	for (handler_idx = 0; handler_idx < sections_count; handler_idx++) {
		section_handler = &sections[handler_idx];
		if (SECTION_MATCH(section, section_handler->name)) {
			if (section_handler->defined)
				*section_handler->defined = true;
			return section_handler->handle_key(values, key, value);
		}
	}

	return -EINVAL;
}

errno_t create_combined_name_from_section_and_key(
    char *buf, size_t max_len, const char *section, const char *key)
{
	errno_t res;
	res = snprintf(buf, max_len, "%s %s", section, key);
	if (res < 0)
		return -EINVAL;
	if ((size_t)res >= max_len) {
		return -E2BIG;
	}

	return 0;
}

errno_t ini_locators_map_has_section_key(
    struct hashmap *map, const char *section, const char *key, bool *exists)
{
	errno_t rc;
	ini_key_locator_t val;
	ini_key_locator_t *found;
	char combined_name_buf[MAX_NAME_LEN];

	rc = create_combined_name_from_section_and_key(
	    combined_name_buf, sizeof(combined_name_buf), section, key);
	if (rc < 0)
		return rc;

	/* Just set combined_name so we can compare, no need to set
	 * other fields.
	 */
	val.combined_name = combined_name_buf;
	found = (ini_key_locator_t *)hashmap_get(map, &val);
	if (found) {
		*exists = true;
		return 0;
	}

	*exists = false;
	return 0;
}

static errno_t find_already_set_value_or_mark_new(
    struct hashmap *map, const char *section, const char *key, int lineno)
{
	errno_t rc;
	void *hashmap_ret;
	ini_key_locator_t val;
	ini_key_locator_t *found;
	char combined_name_buf[MAX_NAME_LEN];

	rc = create_combined_name_from_section_and_key(
	    combined_name_buf, sizeof(combined_name_buf), section, key);
	if (rc < 0)
		goto exit;

	/* Just set combined_name so we can compare, no need to set
	 * other fields.
	 */
	val.combined_name = combined_name_buf;
	found = (ini_key_locator_t *)hashmap_get(map, &val);
	if (found) {
		rc = -EEXIST;
		goto exit;
	}

	/* This is going to live out side the scope of this function
	 * stack frame, on the heap.
	 */
	val.combined_name = strdup(combined_name_buf);
	if (!val.combined_name) {
		rc = -ENOMEM;
		goto exit;
	}

	val.lineno = lineno;

	hashmap_ret = (void *)hashmap_set(map, &val);
	if (!hashmap_ret && hashmap_oom(map)) {
		rc = -ENOMEM;
	} else if (hashmap_ret) {
		/* Strange, we checked this a moment ago... fail anyway
		 * gracefully.
		 */
		rc = -EEXIST;
	}

	if (rc == 0)
		return 0;

	free(val.combined_name);
exit:
	return rc;
}

static int ini_key_value_handler(void *udata, const char *section,
    const char *key, const char *value, int lineno)
{
	errno_t rc;
	struct ini_context *context = udata;
	struct server_configuration_values *values = context->values;
	struct hashmap *map = context->already_set_values_map;

	struct ini_section sections[] = {
	    {.name = INI_TCP6_SECTION_NAME,
		.handle_key = parse_tcp6_section_key,
		.defined = &context->has_tcp6_section},
	    {.name = INI_TCP_SECTION_NAME,
		.handle_key = parse_tcp_section_key,
		.defined = &context->has_tcp_section},
	    {.name = INI_SERVER_IPC_SECTION_NAME,
		.handle_key = parse_ipc_section_key,
		.defined = &context->has_ipc_section},
	    {.name = INI_PLATFORM_SECTION_NAME,
		.handle_key = parse_platform_section_key,
		.defined = &context->has_platform_section},
	    {.name = INI_USB_SECTION_NAME,
		.handle_key = parse_usb_section_key,
		.defined = &context->has_usb_section},
	    {.name = INI_DEMO_SECTION_NAME,
		.handle_key = parse_demo_section_key,
		.defined = &context->has_demo_section},
	};

	rc = find_already_set_value_or_mark_new(map, section, key, lineno);
	if (rc < 0)
		goto exit;

	rc = dispatch_section_handler(sections,
	    sizeof(sections) / sizeof(struct ini_section), values, section, key,
	    value);
	if (rc < 0)
		goto exit;

exit:
	if (rc < 0) {
		context->failed_lineno = lineno;
		context->rc = rc;
		return 0;
	}
	return 1;
}

errno_t parse_ini_context(struct ini_context *context)
{
	errno_t rc;
	if (ini_parse(context->path, ini_key_value_handler, context) < 0) {
		rc = context->rc;
	} else {
		rc = 0;
	}
	return rc;
}
