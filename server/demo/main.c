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

#include "ufedmd-common/ints.h"
#include "ufedmd-common/macros.h"

#define DEFAULT_NAND_PAGE_DATA_SIZE 2048
#define DEFAULT_NAND_PAGE_OOB_SIZE 64
#define DEFAULT_NAND_PAGES_PER_BLOCK 64
#define DEFAULT_NAND_BLOCKS_PER_CHIP 1024

struct eraseblock_metadata {
	bool erased;
	bool bad;
};

struct emulated_nand_device {
	char *name;
	char *vendor_name;

	/* With OOB included */
	size_t eraseblock_total_size;
	/* Without OOB */
	size_t eraseblock_total_data_size;

	size_t eraseblocks_count;
	struct eraseblock_metadata **blocks;

	size_t pages_count;
	size_t page_data_size;
	size_t page_oob_size;

	/* Buffer for data+OOB for all pages*/
	uint8_t *buffer;
	int backing_fd;

	/* With OOB included */
	size_t buf_total_size;

	/* Without OOB */
	size_t buf_total_data_size;
};

static struct emulated_nand_device *s_dev;

static errno_t create_demo_nand_device(char *name, char *vendor_name,
    size_t page_data_size, size_t page_oob_size, size_t pages_per_block,
    size_t blocks_per_chip, const char *backing_file_path)
{
	errno_t rc;

	/* This is the only strict requirement. Any NAND chip I've seen or
	 * searched for had either 512 bytes per page (old NAND chips) or a
	 * multiply of it (2048, 4096, etc).
	 */
	if ((page_data_size % 512) != 0)
		return -EINVAL;

	if (addition_size_t_would_overflow(page_data_size, page_oob_size))

		if (multiplication_size_t_would_overflow(
			page_data_size, pages_per_block))

			s_dev = zalloc_obj(s_dev);
	if (!s_dev) {
		rc = -ENOMEM;
		goto exit;
	}

	s_dev->name = strdup(name);
	if (!s_dev->name) {
		rc = -ENOMEM;
		goto free_obj;
	}

	s_dev->vendor_name = strdup(vendor_name);
	if (!s_dev->vendor_name) {
		rc = -ENOMEM;
		goto free_name;
	}

	s_dev->buf_total_size = (page_data_size + page_oob_size) *
				pages_per_block * blocks_per_chip;
	if (!backing_file_path) {
		s_dev->buffer = malloc(s_dev->buf_total_size);
		if (s_dev->buffer == NULL) {
			rc = -ENOMEM;
		}
	} else {
		rc = open_memory_backing_file(backing_file_path,
		    &s_dev->backing_fd, &s_dev->buffer, s_dev->buf_total_size);
	}

	if (rc < 0)
		goto free_vendor_name;

	s_dev->eraseblocks_count = blocks_per_chip;
	s_dev->blocks =
	    calloc(blocks_per_chip, sizeof(struct eraseblock_metadata *));
	if (s_dev->blocks == NULL) {
		rc = -ENOMEM;
		goto free_buffer;
	}

	s_dev->buf_total_data_size =
	    page_data_size * pages_per_block * blocks_per_chip;
	s_dev->eraseblock_total_size =
	    (page_data_size + page_oob_size) * pages_per_block;
	s_dev->eraseblock_total_data_size = page_data_size * pages_per_block;
	return 0;

free_buffer:
	free(s_dev->buffer);
free_vendor_name:
	free(s_dev->vendor_name);
free_name:
	free(s_dev->name);
free_obj:
	free(s_dev);
exit:
	return rc;
}

static errno_t create_default_demo_nand_device(const char *backing_file_path)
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
	return create_demo_nand_device("MT29F1G08ABBDA", "Micron",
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

errno_t demo_platform_main(
    struct platform *platform, const struct server_context *context)
{
	errno_t rc;
	const struct demo_device_config *demo_config = &context->values.demo;
	const struct nand_geometry *geometry = &demo_config->geometry;
	const char *backing_file_path = demo_config->backing_file_path;

	UNUSED(platform);

	assert(context->platform_mode == SERVER_PLATFORM_MODE_DEMO);

	if (context->demo_geometry_mode == DEMO_NAND_GEOMETRY_MODE_DEFAULT) {
		rc = create_default_demo_nand_device(backing_file_path);
	} else {
		if (context->demo_geometry_mode ==
		    DEMO_NAND_GEOMETRY_MODE_BY_SIZE_PARAMETERS) {
			rc = create_demo_nand_device(
			    "Emulated NAND demo device", "nfiop",
			    geometry->page_data_size, geometry->page_oob_size,
			    geometry->pages_per_block, geometry->blocks_cnt,
			    backing_file_path);
		} else {
			assert(context->demo_geometry_mode ==
			       DEMO_NAND_GEOMETRY_MODE_BY_ID);
			rc = create_demo_nand_device_by_id(
			    &demo_config->nand_id_bytes, backing_file_path);
		}
	}

	if (rc < 0)
		goto exit;

	// TODO: Add something like `rc = platform_base_init(platform, "demo",
	// ...)`
exit:
	return rc;
}
