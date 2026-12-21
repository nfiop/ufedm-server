/*
 * SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 Liav A
 */

#ifndef SERVER__PLATFORM_NAND_BUS_H
#define SERVER__PLATFORM_NAND_BUS_H

#include "common/nand.h"
#include "common/types.h"

#include <pthread.h>

typedef enum host_intf_type {
	HOST_INTF_TYPE_PLATFORM,
	HOST_INTF_TYPE_USB,
} host_intf_type_t;

struct nand_device;
struct nand_device_bus_slot {
	idx_t slot_id;

	/* Parent adapter. Doesn't need a lock, because it's presumably
	 * safe to change this while the platform's adapters_lock is taken
	 * in write-mode.
	 */
	struct nand_bus *bus;

	/* Populated device. Can be NULL, if no device is populated */
	struct nand_device *device;
	pthread_rwlock_t device_lock;
};

struct nand_bus {
	/* A global unique index number */
	idx_t id;

	/* A unique name, used for the hashmap for locating a specific adapter.
	 *
	 * On Windows, a combination of WinUSB is put together like this:
	 *  WinUSB:usb_bus:device_num
	 *
	 * On Linux, for example, for USB, the name is "USB on Bus 001 Device
	 * 009": usb:0001:0009 For other drivers (platform interfaces), for
	 * example sunxi_nand platform driver, the associated kernel module is
	 * picked: sunxi_nand
	 *
	 *
	 */
	char *uniq_name;

	/* This is an hashable ID - it is built by a bus locator fields:
	 *	Lower 32 bit - Bus number
	 *  Upper 32 bit - Bus Type
	 */
	uint64_t unique_id;

	/* A platform interface is naturally not hot-pluggable (i.e. you can't
	 * remove it, as it's part of the SoC) but USB is removable, thus
	 * requiring inspection in such case.
	 */
	host_intf_type_t intf_type;

	/* Slots for populated and non-populated NAND devices */
	struct nand_device_bus_slot **slots;
	size_t slots_num;
};

#endif