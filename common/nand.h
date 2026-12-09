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

#endif