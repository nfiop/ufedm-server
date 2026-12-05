/*
 * SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 Liav A
 */

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "common/errno.h"
#include "common/file.h"
#include "common/logger.h"
#include "common/prog_opts.h"
#include "common/types.h"

#include "server/config/server_context.h"
#include "server/platform.h"

#include "ufedmd-common/macros.h"
#include "ufedmd-common/ints.h"

#define DEFAULT_NAND_PAGE_DATA_SIZE 2048
#define DEFAULT_NAND_PAGE_OOB_SIZE 64
#define DEFAULT_NAND_PAGES_PER_BLOCK 64
#define DEFAULT_NAND_BLOCKS_PER_CHIP 1024

struct eraseblock_metadata {
	bool erased;
	bool bad;
};

struct emulated_nand_device_priv {
	struct eraseblock_metadata **blocks;

	/* Buffer for data+OOB for all pages*/
	uint8_t *buffer;
	int backing_fd;
};

static io_cmd_rc_t demo_write_page(struct nand_device *device,
	    size_t erase_block_idx, size_t page_idx, const uint8_t *buf,
	    size_t len)
{
	UNUSED(device);
	UNUSED(erase_block_idx);
	UNUSED(page_idx);
	UNUSED(buf);
	UNUSED(len);
	
	return IO_CMD_RC_DEVICE_UNAVAILABLE;
}

static io_cmd_rc_t demo_read_page(struct nand_device *device,
	    size_t erase_block_idx, size_t page_idx, uint8_t *buf,
	    size_t len)
{
	UNUSED(device);
	UNUSED(erase_block_idx);
	UNUSED(page_idx);
	UNUSED(buf);
	UNUSED(len);
	
	return IO_CMD_RC_DEVICE_UNAVAILABLE;
}

static io_cmd_rc_t demo_erase_block(struct nand_device *device, size_t erase_block_idx)
{
	UNUSED(device);
	UNUSED(erase_block_idx);
	
	return IO_CMD_RC_DEVICE_UNAVAILABLE;
}

static io_cmd_rc_t demo_erase_all_blocks(struct nand_device *device)
{
	UNUSED(device);
	
	return IO_CMD_RC_DEVICE_UNAVAILABLE;
}

// TODO: Implement actual effective handlers
static struct platform_io_ops demo_ops = {
	.write_page = demo_write_page,
	.read_page = demo_read_page,
	.erase_block = demo_erase_block,
	.erase_all_blocks = demo_erase_all_blocks,
	.load_mtd_configuration = NULL,
	.unload_mtd_configuration = NULL,
};

static void destroy_demo_nand_device()
{
	if (s_dev.backing_fd != -1)
		close_memory_backing_file(s_dev.backing_fd, s_dev.buffer, s_dev.base.total_size);
	else
		free(s_dev.buffer);

	nand_device_base_destroy(&s_dev.base);
}

static errno_t create_demo_nand_device(nand_bus_type_t bus_type, idx_t bus_num,
	char *name, char *vendor_name,
    size_t page_data_size, size_t page_oob_size, size_t pages_per_block,
    size_t blocks_per_chip, const char *backing_file_path)
{
	errno_t rc;

	if (multiplication_size_t_would_overflow(pages_per_block, blocks_per_chip))
		return -EINVAL;

	rc = nand_device_base_init(&s_dev.base, "demo", name, vendor_name, 
		pages_per_block * blocks_per_chip, blocks_per_chip, page_data_size, page_oob_size, 
		pages_per_block, NAND_DEVICE_INTF_BUS_TYPE_EMULATED, NAND_DEVICE_PARALLEL_SPEC_TYPE_EMULATED);
	if (rc < 0)
		return rc;

	s_dev.base.eraseblocks_count = blocks_per_chip;
	s_dev.blocks =
	    calloc(blocks_per_chip, sizeof(struct eraseblock_metadata *));
	if (s_dev.blocks == NULL) {
		rc = -ENOMEM;
		goto exit;
	}

	if (!backing_file_path) {
		s_dev.backing_fd = -1;
		s_dev.buffer = malloc(s_dev.base.total_size);
		if (s_dev.buffer == NULL) {
			rc = -ENOMEM;
		}
	} else {
		rc = open_memory_backing_file(backing_file_path,
		    &s_dev.backing_fd, &s_dev.buffer, s_dev.base.total_size);
	}

	if (rc < 0)
		goto free_eraseblocks;

	return 0;

free_eraseblocks:
	free(s_dev.blocks);
exit:
	return rc;
}

static errno_t create_default_demo_nand_device(nand_bus_type_t bus_type, idx_t bus_num, const char *backing_file_path)
{
	/* We create a default NAND flash demo device based on this parameters;
	 * which are sane enough to have - Vendor	Part
	 * ID Code	Full ID		 MB	 Page OOB Block	 ONFI Micron
	 * MT29F1G08ABBDA	0xA1	0x2CA1801502 128 2048 64  128 KB 1.0
	 *
	 * The actual buffer size is calculated -
	 * (PAGE_SIZE + OOB_SIZE_PER_PAGE) * PAGES_PER_BLOCK * BLOCKS_PER_IC
	 *
	 */
	return create_demo_nand_device(bus_type, bus_num, "MT29F1G08ABBDA", "Micron",
	    DEFAULT_NAND_PAGE_DATA_SIZE, DEFAULT_NAND_PAGE_OOB_SIZE,
	    DEFAULT_NAND_PAGES_PER_BLOCK, DEFAULT_NAND_BLOCKS_PER_CHIP,
	    backing_file_path);
}

errno_t create_demo_nand_device_by_id(
    const fixed_length_uint8_list_t *nand_id_bytes, const char *path)
{
	UNUSED(nand_id_bytes);
	UNUSED(path);

	// TODO: Implement this feature.
	return -EOPNOTSUPP;
}

errno_t demo_main(const struct server_context *context)
{
	errno_t rc;
	const char *backing_file_path;
	const struct nand_geometry *geometry;
	const struct demo_device_config *demo_config;
	idx_t bus_id;

	rc = GLOBAL_PLATFORM_BASE_INIT("demo", &demo_ops);
	if (rc < 0)
		goto exit;

	rc = GLOBAL_PLATFORM_ATTACH_NAND_BUS(&bus_id, NAND_BUS_TYPE_EMULATED, 0, HOST_INTF_TYPE_PLATFORM, 1);
	if (rc < 0)
		goto destroy_platform;

	demo_config = &context->values.demo;
	geometry = &demo_config->geometry;
	backing_file_path = demo_config->backing_file_path;

	assert(context->platform_mode == SERVER_PLATFORM_MODE_DEMO);

	if (context->demo_geometry_mode == DEMO_NAND_GEOMETRY_MODE_DEFAULT) {
		rc = create_default_demo_nand_device(NAND_BUS_TYPE_EMULATED, 0, backing_file_path);
	} else {
		if (context->demo_geometry_mode ==
		    DEMO_NAND_GEOMETRY_MODE_BY_SIZE_PARAMETERS) {
			rc = create_demo_nand_device(NAND_BUS_TYPE_EMULATED, 0,
			    "Emulated NAND demo device", "nfiop",
			    geometry->page_data_size, geometry->page_oob_size,
			    geometry->pages_per_block, geometry->blocks_cnt,
			    backing_file_path);
		} else {
			assert(context->demo_geometry_mode ==
			       DEMO_NAND_GEOMETRY_MODE_BY_ID);
			rc = create_demo_nand_device_by_id(NAND_BUS_TYPE_EMULATED, 0,
			    &demo_config->nand_id_bytes, backing_file_path);
		}
	}

	if (rc < 0)
		goto destroy_nand_bus;

	rc = nand_bus_attach_device_by_bus_id(bus_id, 0, &s_dev.base);
	if (rc < 0)
		goto destroy_nand_device;

	return 0;

destroy_nand_device:
 	destroy_demo_nand_device();
destroy_nand_bus:
	GLOBAL_PLATFORM_DETACH_NAND_BUS(NAND_BUS_TYPE_EMULATED, 0);
destroy_platform:
	GLOBAL_PLATFORM_BASE_DESTROY();
exit: 
	return rc;
}
