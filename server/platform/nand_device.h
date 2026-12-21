/*
 * SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 Liav A
 */

#ifndef SERVER__PLATFORM_NAND_DEVICE_H
#define SERVER__PLATFORM_NAND_DEVICE_H

#include "common/nand.h"
#include "common/types.h"
#include "common/uuid.h"

#include <pthread.h>

/* Imported from QCBOR */
#include "qcbor/qcbor.h"

typedef enum nand_device_intf_bus_type {
	NAND_DEVICE_INTF_BUS_TYPE_SPI,
	NAND_DEVICE_INTF_BUS_TYPE_PARALLEL,

	/* For demo devices */
	NAND_DEVICE_INTF_BUS_TYPE_EMULATED,
} nand_device_intf_bus_type_t;

typedef enum nand_device_parallel_spec_type {
	/* Default value */
	NAND_DEVICE_PARALLEL_SPEC_TYPE_UNKNOWN = 0,
	/* Relevant for demo devices */
	NAND_DEVICE_PARALLEL_SPEC_TYPE_EMULATED,

	/* Legacy Async NAND interface */
	NAND_DEVICE_PARALLEL_SPEC_TYPE_LEGACY,

	NAND_DEVICE_PARALLEL_SPEC_TYPE_TOGGLE_NAND,

	NAND_DEVICE_PARALLEL_SPEC_TYPE_ONFI_1_0,
	NAND_DEVICE_PARALLEL_SPEC_TYPE_ONFI_2_0,
	NAND_DEVICE_PARALLEL_SPEC_TYPE_ONFI_2_1,
	NAND_DEVICE_PARALLEL_SPEC_TYPE_ONFI_2_2,
	NAND_DEVICE_PARALLEL_SPEC_TYPE_ONFI_2_3,
	NAND_DEVICE_PARALLEL_SPEC_TYPE_ONFI_3_0,
	NAND_DEVICE_PARALLEL_SPEC_TYPE_ONFI_3_1,
	NAND_DEVICE_PARALLEL_SPEC_TYPE_ONFI_3_2,
	NAND_DEVICE_PARALLEL_SPEC_TYPE_ONFI_4_0,
	NAND_DEVICE_PARALLEL_SPEC_TYPE_ONFI_4_1,
	NAND_DEVICE_PARALLEL_SPEC_TYPE_ONFI_4_2,
	NAND_DEVICE_PARALLEL_SPEC_TYPE_ONFI_5_0,
	NAND_DEVICE_PARALLEL_SPEC_TYPE_ONFI_5_1,
	NAND_DEVICE_PARALLEL_SPEC_TYPE_ONFI_5_2,
} nand_device_parallel_spec_type_t;

struct nand_device_descriptor {
	char *chip_name;
	char *vendor_name;
	size_t pages_count;
	size_t eraseblocks_count;
	size_t page_data_size;
	size_t page_oob_size;
	size_t pages_per_block;
	nand_device_intf_bus_type_t bus_type;
	nand_device_parallel_spec_type_t parallel_spec_type;
};

struct nand_bus_slot;
struct nand_device {
	uuid_v4_t uuid;

	char *chip_name;
	char *vendor_name;

	/* General geometry details */
	size_t pages_count;
	size_t eraseblocks_count;
	size_t page_oob_size;

	/* Geometry details, OOB included */
	size_t total_page_size;
	size_t total_eraseblock_size;
	uint64_t total_size;

	/* Geometry details, OOB NOT included */
	size_t eraseblock_data_size;
	size_t page_data_size;
	uint64_t total_data_size;

	nand_device_intf_bus_type_t bus_type;
	nand_device_parallel_spec_type_t parallel_spec_type;

	struct nand_bus_slot *bus_slot;

	/* Private data, can be used for many purposes (demo devices
	 * might put their internal buffer pointer here, etc).
	 * Private data structure is always allocated on the heap, so
	 * we must free() it.
	 */
	void *priv;
	void (*destroy_priv)(void *priv);

	/* This should be either a NULL or points to a valid object, like
	 * a TCP stream, that "owns" the device.
	 * Whoever owns the cookie token is responsbile for releasing it.
	 * Taking and releasing of the token requires a mutex acquire of the
	 * "upper" bus slot mutex.
	 */
	void *cookie;
};

errno_t nand_device_descriptor_init(struct nand_device_descriptor *desc,
    char *chip_name, char *vendor_name,
    const struct nand_device_geometry *geometry,
    nand_device_intf_bus_type_t bus_type,
    nand_device_parallel_spec_type_t parallel_spec_type);

errno_t nand_device_base_init(
    struct nand_device *device, const struct nand_device_descriptor *desc);

errno_t verify_nand_device_geometry(
    const struct nand_device_geometry *geometry);

void nand_device_encode_to_qcbor_map(QCBOREncodeContext *ctx,
    const struct nand_device *device, idx_t slot_idx, bool extensive);

#endif