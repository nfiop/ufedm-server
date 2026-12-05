/*
 * SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 Liav A
 */

#ifndef SERVER__CONFIG_INI_CONFIG_H
#define SERVER__CONFIG_INI_CONFIG_H

#include <arpa/inet.h>
#include <stddef.h>
#include <stdint.h>

#include "common/fixed_list.h"

/* A fixed-size replacement for size_t for parse_int.h functions */
typedef unsigned int size_param_t;

struct tcp6_transport {
	struct in6_addr addr;
	uint16_t port;
};

struct tcp_transport {
	struct in_addr addr;
	uint16_t port;
};

struct unix_socket {
	char *path;
};

struct platform_description {
	char *nfc_module_name;
	size_param_t nfc_chip_nr;

	/* This is a sub INI file for desecribing how hotplug
	 * sockets should behave. We handle it separately.
	 */
	char *hotplug_sockets_description_path;
};

enum nand_usb_dev_filter_mode {
	/* Use the default VID:PID */
	NAND_USB_DEV_FILTER_MODE_AUTO,

	/* Use the specified VID:PID pair, don't try to force-probe
	 * devices (on Linux - no binding of custom devices)
	 */
	NAND_USB_DEV_FILTER_MODE_MATCH,

	/* Use the specified VID:PID pair, try to force-probe
	 * devices (on Linux - force binding of custom devices)
	 * On Windows - equivalent to NAND_USB_DEV_FILTER_MODE_MATCH
	 */
	NAND_USB_DEV_FILTER_MODE_PROBE_BIND,
};

struct nand_usb_dev_filter {
	enum nand_usb_dev_filter_mode mode;
	uint16_t vid;
	uint16_t pid;
	uint16_t device_version;
	uint16_t spec_version;
	uint16_t device_class;
	uint16_t device_subclass;
	uint16_t device_proto;
};

struct nand_geometry {
	size_param_t page_data_size;
	size_param_t page_oob_size;
	size_param_t pages_per_block;
	size_param_t blocks_cnt;
};

struct demo_device_config {
	char *backing_file_path;
	fixed_length_uint32_list_t bad_block_list;
	fixed_length_uint8_list_t nand_id_bytes;
	struct nand_geometry geometry;
};

enum server_platform_mode {
	/* Demo mode, only demo device is created */
	SERVER_PLATFORM_MODE_DEMO,

	/* For Windows, Linux or other OS "native" operation */
	SERVER_PLATFORM_MODE_NATIVE,
};

enum demo_nand_geometry_mode {
	DEMO_NAND_GEOMETRY_MODE_DEFAULT,
	DEMO_NAND_GEOMETRY_MODE_BY_ID,
	DEMO_NAND_GEOMETRY_MODE_BY_SIZE_PARAMETERS,
};

struct server_configuration_values {
	struct tcp6_transport tcp6;
	struct tcp_transport tcp;
	struct unix_socket ipc;
	struct platform_description platform;
	struct nand_usb_dev_filter usb_filter;
	struct demo_device_config demo;
};

/* This structure is being created after the INI file is parsed, but now
 * we actually give the parsed configuration an actual meaning (and
 * validating no conflicting entries exist).
 */
struct server_context {
	/* This enum field is actually a boolean "mutex" - we either work in
	 * demo mode, or native mode, but not both at the same time.
	 */
	enum server_platform_mode platform_mode;

	bool has_tcp6_transport;
	bool has_tcp_transport;
	bool has_unix_transport;

	/* Only valid if we are in demo mode */
	enum demo_nand_geometry_mode demo_geometry_mode;

	struct server_configuration_values values;
	struct hashmap *locators_map;
};

#endif
