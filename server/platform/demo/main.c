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
#include "common/logger.h"
#include "common/prog_opts.h"
#include "common/types.h"

#include "server/config/server_context.h"
#include "server/platform/demo/backing.h"
#include "server/platform/platform.h"

#include "ufedmd-common/ints.h"
#include "ufedmd-common/macros.h"

// FIXME: Support mmap-file functionality on Windows as well
#ifndef _WIN32
#include "common/memfile.h"
#endif

#define DEFAULT_NAND_PAGE_DATA_SIZE 2048
#define DEFAULT_NAND_PAGE_OOB_SIZE 64
#define DEFAULT_NAND_PAGES_PER_BLOCK 64
#define DEFAULT_NAND_BLOCKS_PER_CHIP 1024


static io_cmd_rc_t demo_write_page(struct nand_device *device,
    size_t eraseblock_idx, size_t page_idx, const uint8_t *buf, size_t len)
{
	UNUSED(device);
	UNUSED(eraseblock_idx);
	UNUSED(page_idx);
	UNUSED(buf);
	UNUSED(len);

	return IO_CMD_RC_DEVICE_UNAVAILABLE;
}

static io_cmd_rc_t demo_read_page(struct nand_device *device,
    size_t eraseblock_idx, size_t page_idx, uint8_t *buf, size_t len)
{
	UNUSED(device);
	UNUSED(eraseblock_idx);
	UNUSED(page_idx);
	UNUSED(buf);
	UNUSED(len);

	return IO_CMD_RC_DEVICE_UNAVAILABLE;
}

static io_cmd_rc_t demo_erase_block(
    struct nand_device *device, size_t eraseblock_idx)
{
	UNUSED(device);
	UNUSED(eraseblock_idx);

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

void destroy_demo_nand_device_private_data(void *priv)
{
	struct emulated_nand_device_backing *backing = priv;

	// FIXME: Support mmap-file functionality on Windows as well
#ifndef _WIN32
	if (backing->backing_fd != -1) {
		demo_backing_file_close(backing);
	} else {
		demo_backing_heap_close(backing);
	}
#else
	demo_backing_heap_close(backing);
#endif
}

static errno_t create_demo_nand_device(nand_bus_locator_t *locator, char *name,
    char *vendor_name, const struct nand_device_geometry *geometry,
    const char *backing_file_path,
    const fixed_length_uint32_list_t *bad_block_list)
{
	errno_t rc;
	struct nand_device_descriptor desc;
	struct emulated_nand_device_backing *priv;
	uint64_t total_eraseblock_size;
	uint64_t nand_data_oob_total_size;

	rc = nand_device_descriptor_init(&desc, name, vendor_name, geometry,
	    NAND_DEVICE_INTF_BUS_TYPE_EMULATED,
	    NAND_DEVICE_PARALLEL_SPEC_TYPE_EMULATED);
	if (rc < 0)
		goto exit;

	priv = zalloc_obj(priv);
	if (!priv) {
		rc = -ENOMEM;
		goto exit;
	}

	total_eraseblock_size =
	    (geometry->page_data_size + geometry->page_oob_size) *
	    geometry->pages_per_block;
	nand_data_oob_total_size =
	    (uint64_t)total_eraseblock_size * (uint64_t)geometry->blocks_cnt;

// FIXME: Support mmap-file functionality on Windows as well for demo backing
#ifndef _WIN32
	if (backing_file_path) {
		rc = demo_backing_file_open(backing_file_path, priv, geometry,
		    nand_data_oob_total_size, bad_block_list);
	} else {
		rc = demo_backing_heap_open(priv, geometry->blocks_cnt,
		    nand_data_oob_total_size, bad_block_list);
	}
#else
	if (backing_file_path) {
		LOG_REGULAR(
		    "Backing file option is ignored on Windows currently");
	}

	rc = demo_backing_heap_open(priv, geometry->blocks_cnt,
	    nand_data_oob_total_size, bad_block_list);
#endif

	if (rc < 0)
		goto free_priv;

	/* If this fails, the destroy sequence in the attach "process" will
	 * destroy & free the private data as well.
	 */
	rc = GLOBAL_PLATFORM_ATTACH_NAND_DEVICE(
	    locator, 0, &desc, priv, destroy_demo_nand_device_private_data);

	return rc;
free_priv:
	free(priv);
exit:
	return rc;
}

static errno_t create_default_demo_nand_device(
    nand_bus_locator_t *locator, const char *backing_file_path)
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
	struct nand_device_geometry default_geometry = {
	    .page_data_size = DEFAULT_NAND_PAGE_DATA_SIZE,
	    .page_oob_size = DEFAULT_NAND_PAGE_OOB_SIZE,
	    .pages_per_block = DEFAULT_NAND_PAGES_PER_BLOCK,
	    .blocks_cnt = DEFAULT_NAND_BLOCKS_PER_CHIP,
	};
	return create_demo_nand_device(locator, "MT29F1G08ABBDA", "Micron",
	    &default_geometry, backing_file_path, NULL);
}

errno_t create_demo_nand_device_by_id(nand_bus_locator_t *locator,
    const fixed_length_uint8_list_t *nand_id_bytes,
    const char *backing_file_path,
    const fixed_length_uint32_list_t *bad_block_list)
{
	UNUSED(locator);
	UNUSED(nand_id_bytes);
	UNUSED(backing_file_path);
	UNUSED(bad_block_list);

	// TODO: Implement this feature.
	return -EOPNOTSUPP;
}

static nand_bus_locator_t demo_bus_locator = {
    .bus_type = NAND_BUS_TYPE_EMULATED, .bus_num = 0};

errno_t demo_main(const struct server_context *context)
{
	errno_t rc;
	const char *backing_file_path;
	const struct demo_device_config *demo_config;
	const fixed_length_uint32_list_t *bad_block_list;

	rc = GLOBAL_PLATFORM_BASE_INIT("demo", &demo_ops);
	if (rc < 0)
		goto exit;

	rc = GLOBAL_PLATFORM_ATTACH_NAND_BUS(
	    demo_bus_locator, HOST_INTF_TYPE_PLATFORM, 1);
	if (rc < 0)
		goto destroy_platform;

	demo_config = &context->values.demo;
	backing_file_path = demo_config->backing_file_path;
	bad_block_list = &demo_config->bad_block_list;
	if (!FIXED_LIST_IS_VALID(bad_block_list))
		bad_block_list = NULL;

	assert(context->platform_mode == SERVER_PLATFORM_MODE_DEMO);

	if (context->demo_geometry_mode == DEMO_NAND_GEOMETRY_MODE_DEFAULT) {
		rc = create_default_demo_nand_device(
		    &demo_bus_locator, backing_file_path);
	} else {
		if (context->demo_geometry_mode ==
		    DEMO_NAND_GEOMETRY_MODE_BY_SIZE_PARAMETERS) {
			rc = create_demo_nand_device(&demo_bus_locator,
			    "Emulated NAND demo device", "nfiop",
			    &demo_config->geometry, backing_file_path,
			    bad_block_list);
		} else {
			assert(context->demo_geometry_mode ==
			       DEMO_NAND_GEOMETRY_MODE_BY_ID);
			rc = create_demo_nand_device_by_id(&demo_bus_locator,
			    &demo_config->nand_id_bytes, backing_file_path,
			    bad_block_list);
		}
	}

	if (rc < 0)
		goto destroy_nand_bus;

	return 0;

destroy_nand_bus:
	GLOBAL_PLATFORM_DETACH_NAND_BUS(&demo_bus_locator);
destroy_platform:
	GLOBAL_PLATFORM_BASE_DESTROY();
exit:
	return rc;
}

void demo_platform_exit(void)
{
	/* Detach device at bus 0 slot 0 */
	GLOBAL_PLATFORM_DETACH_NAND_DEVICE(&demo_bus_locator, 0);

	GLOBAL_PLATFORM_DETACH_NAND_BUS(&demo_bus_locator);
	GLOBAL_PLATFORM_BASE_DESTROY();
}
