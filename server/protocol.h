/*
 * SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 Liav A
 */

#ifndef SERVER__PROTOCOL_CMD_H
#define SERVER__PROTOCOL_CMD_H

#include <stdint.h>

#include "common/nand.h"
#include "common/uuid.h"

#define HTTP2_RES_CODE_BAD_REQUEST (400)
#define HTTP2_RES_CODE_NOT_FOUND (404)
#define HTTP2_RES_CODE_METHOD_NOT_ALLOWED (405)
#define HTTP2_RES_CODE_INTERNAL_ERROR (500)
#define HTTP2_RES_CODE_NOT_IMPLEMENTED (501)
#define HTTP2_RES_CODE_FORBIDDEN (403)
#define HTTP2_RES_CODE_RANGE_NOT_SATISFIABLE (416)
#define HTTP2_RES_CODE_PAYLOAD_TOO_LARGE (413)
#define HTTP2_RES_CODE_URI_TOO_LONG (414)
#define HTTP2_RES_CODE_SERVICE_UNAVAILABLE (503)
#define HTTP2_RES_CODE_GONE (410)
#define HTTP2_RES_CODE_OK (200)

#define HTTP_CONTENT_TYPE_CBOR_STR "application/cbor"
#define HTTP_CONTENT_TYPE_PLAIN_TEXT_STR "text/plain"
#define HTTP_CONTENT_TYPE_RAW_DATA_STR "application/octet-stream"

typedef unsigned http_res_code_t;

enum imnand_protocol_cmd {
	/* Ping command, possibly for active keep-alives.
	 *
	 * Query platform can be used for keep-alives as well, but is mainly
	 * used for getting information on the platform that the OS connector
	 * uses.
	 */
	IMNAND_PROTOCOL_CMD_PING = 0,
	IMNAND_PROTOCOL_CMD_QUERY_PLATFORM,

	/* Generic commands for detection, etc */
	IMNAND_PROTOCOL_CMD_QUERY_DEVICES,
	IMNAND_PROTOCOL_CMD_QUERY_DEVICE,

	/* Configuration commands -
	 * Loading configuration implictly takes a lock (i.e. ownership) over
	 * a NAND device for the current TCP connection, unloading releases it.
	 * Reloading does unload and load in one command, without releasing the
	 * lock.
	 */
	IMNAND_PROTOCOL_CMD_LOAD_MTD_CONFIGURATION,
	IMNAND_PROTOCOL_CMD_UNLOAD_MTD_CONFIGURATION,
	IMNAND_PROTOCOL_CMD_RELOAD_MTD_CONFIGURATION,

	/* I/O commands */
	IMNAND_PROTOCOL_CMD_ERASE_DEVICE_ALL_BLOCKS,
	IMNAND_PROTOCOL_CMD_ERASE_DEVICE_BLOCK,
	IMNAND_PROTOCOL_CMD_WRITE_DEVICE_PAGE,
	IMNAND_PROTOCOL_CMD_READ_DEVICE_PAGE,
	IMNAND_PROTOCOL_CMD_WRITE_DEVICE_BLOCK,
	IMNAND_PROTOCOL_CMD_READ_DEVICE_BLOCK,

	__IMNAND_PROTOCOL_LAST_INDEX,
};

/* We map the following "URLs" to ImNAND requests -
 * http2://server:port/ping
 * http2://server:port/query_platform
 * http2://server:port/query_devices
 * http2://server:port/query_device/BUS_ID_LOCATOR/SLOT_ID
 *
 * http2://server:port/load_mtd/BUS_ID_LOCATOR/SLOT_ID/UUID
 * http2://server:port/unload_mtd/BUS_ID_LOCATOR/SLOT_ID/UUID
 * http2://server:port/reload_mtd/BUS_ID_LOCATOR/SLOT_ID/UUID
 *
 * http2://server:port/erase_all_blocks/BUS_ID_LOCATOR/SLOT_ID/UUID/COOKIE
 * http2://server:port/erase_block/BUS_ID_LOCATOR/SLOT_ID/UUID/COOKIE/BLOCK_ID
 * http2://server:port/write_page/BUS_ID_LOCATOR/SLOT_ID/UUID/COOKIE/PAGE_ID
 * http2://server:port/read_page/BUS_ID_LOCATOR/SLOT_ID/UUID/COOKIE/PAGE_ID
 * http2://server:port/write_block/BUS_ID_LOCATOR/SLOT_ID/UUID/COOKIE/BLOCK_ID
 * http2://server:port/read_block/BUS_ID_LOCATOR/SLOT_ID/UUID/COOKIE/BLOCK_ID
 *
 * A BUS_ID_LOCATOR is actually splitted to 2 parameters in the URL -
 * the bus type and bus number.
 *
 * A SLOT_ID is an increasing number from 0 up until the max slots on the bus.
 *
 * A UUID helps ensure that we address the correct device - in case of
 * device swapping (hot-swap/hotplug scenario), we must warn the user
 * and reject consecutive requests to avoid possible data corruption.
 *
 * A COOKIE is what load_mtd and reload_mtd return. All of the I/O commands need
 * it, so a configuration must be loaded first.
 *
 * For the erase commands, it only ensures that the client has the authority to
 * erase the device, because of the loading of a configuration. The
 * configuration doesn't change the semantics of erasing at all.
 *
 * Important note - all numerical parameters are parsed in decimal notation
 * only.
 */
struct imnand_request {
	enum imnand_protocol_cmd cmd;

	nand_bus_locator_t bus_id_locator;
	idx_t slot_idx;
	uuid_v4_t dev_uuid;

	/* Either a block or page ID */
	uint64_t index;

	/* For I/O ops that require "authentication" */
	uuid_v4_t cookie;
};

#endif
