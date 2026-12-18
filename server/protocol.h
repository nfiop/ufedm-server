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
#define HTTP2_RES_CODE_OK (200)

typedef unsigned http_res_code_t;

enum imnand_protocol_cmd {
	/* Ping command, possibly for active keep-alives.
	 *
	 * Query platform can be used for keep-alives as well, but is mainly
	 * used for getting information on the platform that the OS connector
	 * uses.
	 */
	IMNAND_PROTOCOL_CMD_PING = 0,
	IMNAND_PROTOCOL_CMD_QUERY_PLATFORM = 1,

	/* Generic commands for detection, etc */
	IMNAND_PROTOCOL_CMD_QUERY_DEVICES = 2,
	IMNAND_PROTOCOL_CMD_QUERY_DRIVERS = 3,
	IMNAND_PROTOCOL_CMD_QUERY_DEVICE = 4,

	/* Configuration commands -
	 * Loading configuration implictly takes a lock (i.e. ownership) over
	 * a NAND device for the current TCP connection, unloading releases it.
	 * Reloading does unload and load in one command, without releasing the
	 * lock.
	 */
	IMNAND_PROTOCOL_CMD_LOAD_MTD_CONFIGURATION = 5,
	IMNAND_PROTOCOL_CMD_UNLOAD_MTD_CONFIGURATION = 6,
	IMNAND_PROTOCOL_CMD_RELOAD_MTD_CONFIGURATION = 7,

	/* I/O commands */
	IMNAND_PROTOCOL_CMD_ERASE_DEVICE_ALL_BLOCKS = 8,
	IMNAND_PROTOCOL_CMD_ERASE_DEVICE_BLOCK = 9,
	IMNAND_PROTOCOL_CMD_WRITE_DEVICE_PAGE = 10,
	IMNAND_PROTOCOL_CMD_READ_DEVICE_PAGE = 11,

	__IMNAND_PROTOCOL_LAST_INDEX = 12,
};

/* We map the following "URLs" to ImNAND requests -
 * http2://server:port/ping
 * http2://server:port/query_platform
 * http2://server:port/query_devices
 * http2://server:port/query_drivers
 * http2://server:port/query_device/DEV_ID_LOCATOR
 *
 * http2://server:port/load_mtd/DEV_ID_LOCATOR/UUID
 * http2://server:port/unload_mtd/DEV_ID_LOCATOR/UUID
 * http2://server:port/reload_mtd/DEV_ID_LOCATOR/UUID
 *
 * http2://server:port/erase_all_blocks/DEV_ID_LOCATOR/UUID
 * http2://server:port/erase_block/DEV_ID_LOCATOR/UUID/BLOCK_ID
 * http2://server:port/write_page/DEV_ID_LOCATOR/UUID/PAGE_ID
 * http2://server:port/read_page/DEV_ID_LOCATOR/UUID/PAGE_ID
 *
 * A DEV_ID_LOCATOR is actually splitted to 2 parameters in the URL -
 * the bus type and bus number.
 *
 * A UUID helps ensure that we address the correct device - in case of
 * device swapping (hot-swap/hotplug scenario), we must warn the user
 * and reject consecutive requests to avoid possible data corruption.
 *
 * Important note - all numerical parameters are parsed in decimal notation
 * only.
 */
struct imnand_request {
	enum imnand_protocol_cmd cmd;

	nand_bus_locator_t dev_id_locator;
	uuid_v4_t dev_uuid;

	/* Either a block or page ID */
	uint64_t index;
};

#endif
