/*
 * SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 Liav A
 */

#ifndef COMMON__NAND_H
#define COMMON__NAND_H

#include "common/types.h"

struct nand_device_geometry {
	size_param_t page_data_size;
	size_param_t page_oob_size;
	size_param_t pages_per_block;
	size_param_t blocks_cnt;
};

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

#endif
