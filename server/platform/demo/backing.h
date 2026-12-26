/*
 * SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 Liav A
 */

#ifndef SERVER__DEMO_BACKING_H
#define SERVER__DEMO_BACKING_H

#include <stdbool.h>
#include <stddef.h>

#include "common/fixed_list.h"
#include "common/nand.h"

#ifdef _WIN32
#include <windows.h>
#endif

/* From libufedm-dev */
#include "ufedm_proxy_dev.h"

struct emulated_nand_device_backing {
	struct eraseblock_metadata *blocks;

	/* Buffer for header+data+OOB for all pages*/
	uint8_t *buffer;
	size_t buf_total_size;

#ifdef _WIN32
	HANDLE mapping;
#endif

	/* Backing file, conforms to a certain format */
	int backing_fd;

	struct nand_device_geometry parent_dev_geometry;

	struct proxy_device_state proxy_state;
};

int demo_backing_file_open(const char *backing_file_path,
    struct emulated_nand_device_backing *backing,
    const struct nand_device_geometry *geometry,
    uint64_t nand_data_oob_total_size,
    const fixed_length_uint32_list_t *bad_block_list);
int demo_backing_heap_open(struct emulated_nand_device_backing *backing,
    size_t blocks_per_chip, uint64_t nand_data_oob_total_size,
    const fixed_length_uint32_list_t *bad_block_list);

void demo_backing_file_close(struct emulated_nand_device_backing *backing);
void demo_backing_heap_close(struct emulated_nand_device_backing *backing);

#endif
