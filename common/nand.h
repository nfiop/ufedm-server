/*
 * SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 Liav A
 */

#ifndef COMMON__NAND_H
#define COMMON__NAND_H

#include "common/types.h"

#include <limits.h>
#include <stddef.h>

struct nand_device_geometry {
	size_param_t page_data_size;
	size_param_t page_oob_size;
	size_param_t pages_per_block;
	size_param_t blocks_cnt;
};

#define NAND_PAGE_GEOMETRY_TOTAL_PAGE_SIZE(__geometryp)                        \
	((__geometryp)->page_data_size + (__geometryp)->page_oob_size)
#define NAND_PAGE_GEOMETRY_ERASEBLOCK_DATA_SIZE(__geometryp)                   \
	((__geometryp)->pages_per_block * (__geometryp)->page_data_size)
#define NAND_PAGE_GEOMETRY_ERASEBLOCK_TOTAL_SIZE(__geometryp)                  \
	((__geometryp)->pages_per_block *                                      \
	    NAND_PAGE_GEOMETRY_TOTAL_PAGE_SIZE(__geometryp))

typedef uint8_t nand_bus_type_t;
enum {
	NAND_BUS_TYPE_EMULATED = 0,
	NAND_BUS_TYPE_USB = 1,
	NAND_BUS_TYPE_PLATFORM = 2,
	__NAND_BUS_TYPE_MAX,
};

typedef struct {
	nand_bus_type_t bus_type;
	idx_t bus_num;
} nand_bus_locator_t;

static inline uint64_t nand_bus_locator_to_u64(
    const nand_bus_locator_t *locator)
{
	return (uint64_t)locator->bus_num |
	       ((uint64_t)(locator->bus_type) << 32);
}

static inline void u64_to_nand_bus_locator(
    nand_bus_locator_t *locator, uint64_t value)
{
	locator->bus_num = value & UINT32_MAX;
	locator->bus_type = (value >> 32) & UINT32_MAX;
}

#endif
