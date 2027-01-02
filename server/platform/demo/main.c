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

#include "emulated-proxy-mtd/dev.h"

#include "ufedmd-common/ints.h"
#include "ufedmd-common/macros.h"

#define DEFAULT_NAND_PAGE_DATA_SIZE 2048
#define DEFAULT_NAND_PAGE_OOB_SIZE 64
#define DEFAULT_NAND_PAGES_PER_BLOCK 64
#define DEFAULT_NAND_BLOCKS_PER_CHIP 1024

static inline void do_nand_write(uint8_t *dest, const uint8_t *src, size_t len)
{
	/* NAND flash write can only turn erased bits to non-erased bits,
	 * essentially turning a bit with 1 to be 0.
	 */
	size_t byte_index;
	for (byte_index = 0; byte_index < len; byte_index++)
		dest[byte_index] &= src[byte_index];
}

static inline errno_t calculate_absolute_offset_by_parameters(
    const struct emulated_nand_device_backing *backing, idx_t eraseblock_idx,
    idx_t page_idx, off_t *offset)
{
	if (!offset)
		return -EFAULT;
	if (!(eraseblock_idx < backing->parent_dev_geometry.blocks_cnt))
		return -EINVAL;
	if (!(page_idx < backing->parent_dev_geometry.pages_per_block))
		return -EINVAL;
	*offset = NAND_PAGE_GEOMETRY_ERASEBLOCK_TOTAL_SIZE(
		      &backing->parent_dev_geometry) *
		  eraseblock_idx;
	*offset +=
	    NAND_PAGE_GEOMETRY_TOTAL_PAGE_SIZE(&backing->parent_dev_geometry) *
	    page_idx;
	return 0;
}

static inline errno_t calculate_data_offset_by_parameters(
    const struct emulated_nand_device_backing *backing, idx_t eraseblock_idx,
    idx_t page_idx, off_t *offset)
{
	if (!offset)
		return -EFAULT;
	if (!(eraseblock_idx < backing->parent_dev_geometry.blocks_cnt))
		return -EINVAL;
	if (!(page_idx < backing->parent_dev_geometry.pages_per_block))
		return -EINVAL;
	*offset = NAND_PAGE_GEOMETRY_ERASEBLOCK_DATA_SIZE(
		      &backing->parent_dev_geometry) *
		  eraseblock_idx;
	*offset += (backing->parent_dev_geometry.page_data_size * page_idx);
	return 0;
}

static inline uint8_t *page_buffer_by_parameters(
    const struct emulated_nand_device_backing *backing, idx_t eraseblock_idx,
    idx_t page_idx)
{
	off_t offset;
	uint8_t *buffer = backing->buffer;
	VERIFY(eraseblock_idx < backing->parent_dev_geometry.blocks_cnt);
	VERIFY(page_idx < backing->parent_dev_geometry.pages_per_block);
	VERIFY(calculate_absolute_offset_by_parameters(
		   backing, eraseblock_idx, page_idx, &offset) == 0);
	buffer += offset;
	return buffer;
}

static inline errno_t normalize_page_index_with_eraseblock_index(
    const struct nand_device *device, idx_t *eraseblock_idx, idx_t *page_idx)
{
	idx_t absolute_page_idx = *page_idx;
	if (!(absolute_page_idx < device->total_pages_count))
		return -EINVAL;

	*page_idx = absolute_page_idx % device->geometry.pages_per_block;
	*eraseblock_idx = absolute_page_idx / device->geometry.pages_per_block;
	return 0;
}

static errno_t demo_write_page(const struct nand_device *device, idx_t page_idx,
    const uint8_t *buf, size_t len, struct errno_message_buf *errno_buf)
{
	errno_t rc;
	off_t offset;
	idx_t eraseblock_idx;
	struct emulated_nand_device_backing *backing = device->priv;

	VERIFY(device->conf.owned);

	/* No partial writes */
	VERIFY(len == device->geometry.page_data_size);

	rc = normalize_page_index_with_eraseblock_index(
	    device, &eraseblock_idx, &page_idx);
	CHECK_RC_NON_NEGATIVE_OR_RETURN_RC_AND_MESSAGE(rc, errno_buf);

	rc = calculate_data_offset_by_parameters(
	    backing, eraseblock_idx, page_idx, &offset);
	CHECK_RC_NON_NEGATIVE_OR_RETURN_RC_AND_MESSAGE(rc, errno_buf);

	return proxy_device_write_with_offset(
	    device->proxy_state, offset, buf, len);
}

static errno_t demo_read_page(const struct nand_device *device, idx_t page_idx,
    uint8_t *buf, size_t len, struct errno_message_buf *errno_buf)
{
	errno_t rc;
	off_t offset;
	idx_t eraseblock_idx;
	struct emulated_nand_device_backing *backing = device->priv;

	VERIFY(device->conf.owned);
	CHECK_CONDITION_OR_EXIT_WITH_ERRNO_AND_MESSAGE(
	    len <= device->geometry.page_data_size, errno_buf, EINVAL, l_exit);

	rc = normalize_page_index_with_eraseblock_index(
	    device, &eraseblock_idx, &page_idx);
	CHECK_RC_NON_NEGATIVE_OR_RETURN_RC_AND_MESSAGE(rc, errno_buf);

	rc = calculate_data_offset_by_parameters(
	    backing, eraseblock_idx, page_idx, &offset);
	CHECK_RC_NON_NEGATIVE_OR_RETURN_RC_AND_MESSAGE(rc, errno_buf);

	rc = proxy_device_read_with_offset(
	    device->proxy_state, offset, buf, len);
l_exit:
	return rc;
}

static errno_t demo_erase_block(struct nand_device *device,
    idx_t eraseblock_idx, struct errno_message_buf *errno_buf)
{
	errno_t rc;
	uint8_t *page_buffer;
	idx_t page_idx;
	struct emulated_nand_device_backing *backing = device->priv;

	CHECK_CONDITION_OR_EXIT_WITH_ERRNO_AND_MESSAGE(
	    eraseblock_idx < device->geometry.blocks_cnt, errno_buf, EINVAL,
	    l_exit);

	for (page_idx = 0; page_idx < device->geometry.pages_per_block;
	    page_idx++) {
		page_buffer = page_buffer_by_parameters(
		    backing, eraseblock_idx, page_idx);
		VERIFY(page_buffer != NULL);
		memset(page_buffer, 0xFF,
		    NAND_PAGE_GEOMETRY_TOTAL_PAGE_SIZE(
			&backing->parent_dev_geometry));
	}

	return 0;
l_exit:
	return rc;
}

static errno_t demo_erase_all_blocks(
    struct nand_device *device, struct errno_message_buf *errno_buf)
{
	errno_t rc;
	idx_t eraseblock_idx;

	for (eraseblock_idx = 0; eraseblock_idx < device->geometry.blocks_cnt;
	    eraseblock_idx++) {
		rc = demo_erase_block(device, eraseblock_idx, errno_buf);
		CHECK_RC_NON_NEGATIVE_OR_THROW_ERRNO(rc, l_exit);
	}

	return 0;
l_exit:
	return rc;
}

static struct platform_io_ops demo_ops = {
    .write_page = demo_write_page,
    .read_page = demo_read_page,
    .erase_block = demo_erase_block,
    .erase_all_blocks = demo_erase_all_blocks,
};

static int on_demo_proxy_page_pipeline_write_done(void *emulated_udata,
    uint64_t eraseblock_idx, uint64_t page_idx,
    const struct shared_mem_slot *slot)
{
	/* Private data is protected normally by the device_lock of the bus slot
	 * like the rest of the nand_device structure, so we don't need a
	 * ref-count to hold it safely during I/O.
	 */
	struct emulated_nand_device_backing *backing = emulated_udata;
	uint8_t *page_buffer =
	    page_buffer_by_parameters(backing, eraseblock_idx, page_idx);
	VERIFY(page_buffer != NULL);

	do_nand_write(page_buffer, slot->buf,
	    NAND_PAGE_GEOMETRY_TOTAL_PAGE_SIZE(&backing->parent_dev_geometry));
	return 0;
}
static int demo_page_read_raw(void *emulated_udata, uint64_t eraseblock_idx,
    uint64_t page_idx, struct shared_mem_slot *slot)
{
	/* Private data is protected normally by the device_lock of the bus slot
	 * like the rest of the nand_device structure, so we don't need a
	 * ref-count to hold it safely during I/O.
	 */
	struct emulated_nand_device_backing *backing = emulated_udata;
	uint8_t *page_buffer =
	    page_buffer_by_parameters(backing, eraseblock_idx, page_idx);
	VERIFY(page_buffer != NULL);
	memcpy(slot->buf, page_buffer,
	    NAND_PAGE_GEOMETRY_TOTAL_PAGE_SIZE(&backing->parent_dev_geometry));
	return 0;
}

static void demo_backing_close(struct emulated_nand_device_backing *backing)
{
	if (backing->backing_fd != -1) {
		demo_backing_file_close(backing);
	} else {
		demo_backing_heap_close(backing);
	}
}

void destroy_demo_nand_device_private_data(void *priv)
{
	struct emulated_nand_device_backing *backing = priv;

	proxy_device_close(&backing->proxy_state);
	demo_backing_close(backing);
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
	CHECK_RC_NON_NEGATIVE_OR_THROW_ERRNO(rc, l_exit);

	priv = zalloc_obj(priv);
	CHECK_CONDITION_OR_EXIT_WITH_ERRNO(priv != NULL, ENOMEM, l_exit);

	total_eraseblock_size =
	    (geometry->page_data_size + geometry->page_oob_size) *
	    geometry->pages_per_block;
	nand_data_oob_total_size =
	    (uint64_t)total_eraseblock_size * (uint64_t)geometry->blocks_cnt;

	if (backing_file_path) {
		rc = demo_backing_file_open(backing_file_path, priv, geometry,
		    nand_data_oob_total_size, bad_block_list);
	} else {
		rc = demo_backing_heap_open(priv, geometry->blocks_cnt,
		    nand_data_oob_total_size, bad_block_list);
	}

	CHECK_RC_NON_NEGATIVE_OR_THROW_ERRNO(rc, free_priv);

	rc = proxy_device_open_emulated(geometry->page_data_size *
					    geometry->pages_per_block *
					    geometry->blocks_cnt,
	    geometry->page_data_size * geometry->pages_per_block,
	    geometry->page_data_size, geometry->page_oob_size,
	    &priv->proxy_state, on_demo_proxy_page_pipeline_write_done,
	    demo_page_read_raw, priv);
	CHECK_RC_NON_NEGATIVE_OR_THROW_ERRNO(rc, close_backing);

	/* We keep a copy of the geometry in the private data - and because
	 * the attachment of the device verifies this geometry, we are OK by
	 * using it directly later on.
	 */
	memcpy(&priv->parent_dev_geometry, geometry, sizeof(*geometry));

	/* If this fails, the destroy sequence in the attach "process" will
	 * destroy & free the private data as well.
	 */
	rc = GLOBAL_PLATFORM_ATTACH_NAND_DEVICE(locator, 0, &desc, priv,
	    destroy_demo_nand_device_private_data, &priv->proxy_state);

	return rc;
close_backing:
	/* The proxy device isn't open, so don't close it */
	demo_backing_close(priv);
free_priv:
	free(priv);
l_exit:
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
	CHECK_RC_NON_NEGATIVE_OR_THROW_ERRNO(rc, l_exit);

	rc = GLOBAL_PLATFORM_ATTACH_NAND_BUS(
	    demo_bus_locator, HOST_INTF_TYPE_PLATFORM, 1);
	CHECK_RC_NON_NEGATIVE_OR_THROW_ERRNO(rc, destroy_platform);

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

	CHECK_RC_NON_NEGATIVE_OR_THROW_ERRNO(rc, destroy_nand_bus);

	return 0;

destroy_nand_bus:
	GLOBAL_PLATFORM_DETACH_NAND_BUS(&demo_bus_locator);
destroy_platform:
	GLOBAL_PLATFORM_BASE_DESTROY();
l_exit:
	return rc;
}

void demo_platform_exit(void)
{
	/* Detach device at bus 0 slot 0 */
	GLOBAL_PLATFORM_DETACH_NAND_DEVICE(&demo_bus_locator, 0);

	GLOBAL_PLATFORM_DETACH_NAND_BUS(&demo_bus_locator);
	GLOBAL_PLATFORM_BASE_DESTROY();
}
