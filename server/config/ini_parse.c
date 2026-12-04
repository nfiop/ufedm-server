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
    struct server_configuration *config, const char *key, const char *value)
{
	if (SECTION_KEY_MATCH(key, "host")) {
		return parse_ipv6_addr(&config->tcp6.addr, value);
	}

	if (SECTION_KEY_MATCH(key, "port")) {
		return parse_decimal_u16(value, &config->tcp6.port);
	}

	return -EINVAL;
}

static errno_t parse_tcp_section_key(
    struct server_configuration *config, const char *key, const char *value)
{
	if (SECTION_KEY_MATCH(key, "host")) {
		return parse_ipv4_addr(&config->tcp.addr, value);
	}

	if (SECTION_KEY_MATCH(key, "port")) {
		return parse_decimal_u16(value, &config->tcp.port);
	}

	return 0;
}

static errno_t parse_ipc_section_key(
    struct server_configuration *config, const char *key, const char *value)
{
	if (SECTION_KEY_MATCH(key, "path")) {
		return copy_ini_value_as_string(&config->ipc.path, value);
	}

	return -EINVAL;
}

static errno_t parse_platform_section_key(
    struct server_configuration *config, const char *key, const char *value)
{
	if (SECTION_KEY_MATCH(key, "nfc_driver_name")) {
		return copy_ini_value_as_string(
		    &config->platform.nfc_module_name, value);
	}

	if (SECTION_KEY_MATCH(key, "nfc_chips_nr")) {
		return parse_uint(value, &config->platform.nfc_chip_nr);
	}

	if (SECTION_KEY_MATCH(key, "hotplug_sockets_description")) {
		return copy_ini_value_as_string(
		    &config->platform.hotplug_sockets_description_path, value);
	}

	return -EINVAL;
}

static errno_t parse_usb_filter_mode_key(
    struct server_configuration *config, const char *value)
{
	if (strcmp(value, "auto") == 0) {
		config->usb_filter.mode = NAND_USB_DEV_FILTER_MODE_AUTO;
		return 0;
	}

	if (strcmp(value, "match") == 0) {
		config->usb_filter.mode = NAND_USB_DEV_FILTER_MODE_MATCH;
		return 0;
	}

	if (strcmp(value, "probe_bind") == 0) {
		config->usb_filter.mode = NAND_USB_DEV_FILTER_MODE_PROBE_BIND;
		return 0;
	}

	return -EINVAL;
}

#define TRY_PARSE_USB_FILTER_KEY(__name, __config, __key, __value)             \
	do {                                                                   \
		if (SECTION_KEY_MATCH(__key, #__name)) {                       \
			return parse_usb_filter_##__name##_key(                \
			    __config, __value);                                \
		}                                                              \
	} while (0)

#define TRY_PARSE_USB_FILTER_UINT16_KEY(__name, __config_val, __key, __value)  \
	do {                                                                   \
		if (SECTION_KEY_MATCH(__key, __name)) {                        \
			return parse_hex_u16(__value, __config_val);           \
		}                                                              \
	} while (0)

static errno_t parse_usb_section_key(
    struct server_configuration *config, const char *key, const char *value)
{
	TRY_PARSE_USB_FILTER_KEY(mode, config, key, value);
	TRY_PARSE_USB_FILTER_UINT16_KEY(
	    "pid", &config->usb_filter.pid, key, value);
	TRY_PARSE_USB_FILTER_UINT16_KEY(
	    "device_version", &config->usb_filter.device_version, key, value);
	TRY_PARSE_USB_FILTER_UINT16_KEY(
	    "spec_version", &config->usb_filter.spec_version, key, value);
	TRY_PARSE_USB_FILTER_UINT16_KEY(
	    "device_class", &config->usb_filter.device_class, key, value);
	TRY_PARSE_USB_FILTER_UINT16_KEY(
	    "device_subclass", &config->usb_filter.device_subclass, key, value);
	TRY_PARSE_USB_FILTER_UINT16_KEY(
	    "device_proto", &config->usb_filter.device_proto, key, value);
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
    struct server_configuration *config, const char *key, const char *value)
{
	if (SECTION_KEY_MATCH(key, "file")) {
		return copy_ini_value_as_string(
		    &config->demo.backing_file_path, value);
	}

	if (SECTION_KEY_MATCH(key, "badblocks")) {
		return create_bad_block_list(
		    &config->demo.bad_block_list, value);
	}

	if (SECTION_KEY_MATCH(key, "nand_id")) {
		return create_nand_id_bytes_list(
		    &config->demo.nand_id_bytes, value);
	}

	TRY_PARSE_DECIMAL_PARAM_KEY("page_data_size",
	    &config->demo.geometry.page_data_size, key, value);

	TRY_PARSE_DECIMAL_PARAM_KEY(
	    "page_oob_size", &config->demo.geometry.page_oob_size, key, value);

	TRY_PARSE_DECIMAL_PARAM_KEY("pages_per_block",
	    &config->demo.geometry.pages_per_block, key, value);

	TRY_PARSE_DECIMAL_PARAM_KEY(
	    "blocks_cnt", &config->demo.geometry.blocks_cnt, key, value);
	return -EINVAL;
}

#define SECTION_MATCH(__section, __name) (strcmp(__section, __name) == 0)

struct ini_section {
	char *name;
	errno_t (*handle_key)(struct server_configuration *config,
	    const char *key, const char *value);
};

static struct ini_section sections[] = {
    {.name = "server.tcp6", .handle_key = parse_tcp6_section_key},
    {.name = "server.tcp", .handle_key = parse_tcp_section_key},
    {.name = "server.ipc", .handle_key = parse_ipc_section_key},
    {.name = "platform", .handle_key = parse_platform_section_key},
    {.name = "usb", .handle_key = parse_usb_section_key},
    {.name = "demo", .handle_key = parse_demo_section_key},
};

static errno_t dispatch_section_handler(struct server_configuration *config,
    const char *section, const char *key, const char *value)
{
	size_t handler_idx;
	struct ini_section *section_handler;

	for (handler_idx = 0;
	    handler_idx < (sizeof(sections) / sizeof(struct ini_section));
	    handler_idx++) {
		section_handler = &sections[handler_idx];
		if (SECTION_MATCH(section, section_handler->name))
			return section_handler->handle_key(config, key, value);
	}

	return -EINVAL;
}

static errno_t find_already_set_value_or_mark_new(
    struct hashmap *map, const char *section, const char *key, int lineno)
{
	errno_t res;
	void *hashmap_ret;
	ini_key_locator_t val;
	ini_key_locator_t *found;
	char combined_name_buf[MAX_NAME_LEN];

	res = snprintf(combined_name_buf, sizeof(combined_name_buf), "%s %s",
	    section, key);
	if (res < 0)
		return -EINVAL;
	if ((size_t)res >= sizeof(combined_name_buf)) {
		return -E2BIG;
	}

	/* Just set combined_name so we can compare, no need to set
	 * other fields.
	 */
	val.combined_name = combined_name_buf;
	found = (ini_key_locator_t *)hashmap_get(map, &val);
	if (found) {
		res = -EEXIST;
		goto exit;
	}

	/* This is going to live out side the scope of this function
	 * stack frame, on the heap.
	 */
	val.combined_name = strdup(combined_name_buf);
	if (!val.combined_name) {
		res = -ENOMEM;
		goto exit;
	}

	val.lineno = lineno;

	hashmap_ret = (void *)hashmap_set(map, &val);
	if (!hashmap_ret && hashmap_oom(map)) {
		res = -ENOMEM;
	} else if (hashmap_ret) {
		/* Strange, we checked this a moment ago... fail anyway
		 * gracefully.
		 */
		res = -EEXIST;
	}

	if (res == 0)
		return 0;

	free(val.combined_name);
exit:
	return res;
}

static int ini_key_value_handler(void *udata, const char *section,
    const char *key, const char *value, int lineno)
{
	errno_t rc;
	struct ini_context *context = udata;
	struct server_configuration *config = context->config;
	struct hashmap *map = context->already_set_values_map;

	rc = find_already_set_value_or_mark_new(map, section, key, lineno);
	if (rc < 0)
		goto exit;

	rc = dispatch_section_handler(config, section, key, value);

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
