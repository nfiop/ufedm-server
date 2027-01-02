/*
 * SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 Liav A
 */

#include "server/platform/nand_device.h"

#include "server/platform/nand_bus.h"

#include "ufedmd-common/ints.h"

#include "common/locking.h"

/* From libufedmd */
#include "config/file_parser.h"
#include "config/return_codes.h"
#include "config/scheme.h"
#include "pipeline/standard_pipeline.h"
#include "ufedmd-common/array.h"
#include "ufedmd_return_codes.h"

errno_t nand_device_descriptor_init(struct nand_device_descriptor *desc,
    char *chip_name, char *vendor_name,
    const struct nand_device_geometry *geometry,
    nand_device_intf_bus_type_t bus_type,
    nand_device_parallel_spec_type_t parallel_spec_type)
{
	errno_t rc;

	rc = verify_nand_device_geometry(geometry);
	CHECK_RC_NON_NEGATIVE_OR_RETURN_RC(rc);

	desc->chip_name = chip_name;
	desc->vendor_name = vendor_name;
	desc->pages_per_block = geometry->pages_per_block;
	desc->pages_count = geometry->blocks_cnt * geometry->pages_per_block;
	desc->eraseblocks_count = geometry->blocks_cnt;
	desc->page_oob_size = geometry->page_oob_size;
	desc->page_data_size = geometry->page_data_size;
	desc->bus_type = bus_type;

	if (desc->bus_type == NAND_DEVICE_INTF_BUS_TYPE_PARALLEL)
		desc->parallel_spec_type = parallel_spec_type;

	return 0;
}

errno_t nand_device_base_init(
    struct nand_device *device, const struct nand_device_descriptor *desc)
{
	errno_t rc;

	device->chip_name = strdup(desc->chip_name);
	CHECK_CONDITION_OR_EXIT_WITH_ERRNO(
	    device->chip_name != NULL, ENOMEM, l_exit);

	device->vendor_name = strdup(desc->vendor_name);
	CHECK_CONDITION_OR_EXIT_WITH_ERRNO(
	    device->vendor_name != NULL, ENOMEM, free_chip_name);

	/* All validations have been done in the descriptor init,
	 * we can just proceed here.
	 */

	/* General geometry details */
	device->total_pages_count = desc->pages_count;
	device->geometry.blocks_cnt = desc->eraseblocks_count;
	device->geometry.page_data_size = desc->page_data_size;
	device->geometry.page_oob_size = desc->page_oob_size;
	device->geometry.pages_per_block = desc->pages_per_block;

	/* Geometry details, OOB included */
	device->total_page_size = desc->page_data_size + desc->page_oob_size;
	device->total_eraseblock_size =
	    (desc->page_data_size + desc->page_oob_size) *
	    desc->pages_per_block;
	device->total_size = (uint64_t)device->total_eraseblock_size *
			     (uint64_t)desc->eraseblocks_count;

	/* Geometry details, OOB NOT included */
	device->eraseblock_data_size =
	    desc->page_data_size * desc->pages_per_block;
	device->total_data_size = (uint64_t)desc->page_data_size *
				  (uint64_t)desc->pages_per_block *
				  (uint64_t)desc->eraseblocks_count;

	device->bus_type = desc->bus_type;

	if (device->bus_type == NAND_DEVICE_INTF_BUS_TYPE_PARALLEL)
		device->parallel_spec_type = desc->parallel_spec_type;

	device->conf.owned = false;
	return 0;

free_chip_name:
	free(device->chip_name);
l_exit:
	return rc;
}

static inline bool is_power_of_2_unsigned_int(unsigned int n)
{
	return n != 0 && (n & (n - 1)) == 0;
}

errno_t verify_nand_device_geometry(const struct nand_device_geometry *geometry)
{
	if ((geometry->page_data_size == 0) || (geometry->page_oob_size == 0))
		return -EINVAL;

	if ((geometry->pages_per_block == 0) || (geometry->blocks_cnt == 0))
		return -EINVAL;

	if ((geometry->page_data_size > 16384) ||
	    (geometry->page_oob_size > geometry->page_data_size))
		return -EINVAL;

	/* This is a "strict" requirement. Any NAND chip I've seen or
	 * searched for had either 512 bytes per page (old NAND chips) or a
	 * multiply of it (2048, 4096, etc).
	 */
	if ((geometry->page_data_size % 512) != 0 ||
	    !is_power_of_2_unsigned_int(geometry->page_data_size))
		return -EINVAL;

	if (multiplication_size_t_would_overflow(
		geometry->pages_per_block, geometry->blocks_cnt))
		return -EINVAL;

	if (addition_size_t_would_overflow(
		geometry->page_data_size, geometry->page_oob_size))
		return -EINVAL;

	if (multiplication_size_t_would_overflow(
		geometry->page_data_size, geometry->pages_per_block))
		return -EINVAL;

	if (multiplication_size_t_would_overflow(
		geometry->page_data_size + geometry->page_oob_size,
		geometry->pages_per_block))
		return -EINVAL;

	/* Total NAND size, including OOB */
	if (multiplication_u64_would_overflow(
		(geometry->page_data_size + geometry->page_oob_size) *
		    geometry->pages_per_block,
		geometry->blocks_cnt))
		return -EINVAL;
	return 0;
}

void nand_device_encode_to_qcbor_map(QCBOREncodeContext *ctx,
    const struct nand_device *device, idx_t slot_idx, bool extensive)
{
	UsefulBufC name_text;
	uuid_v4_string_t uuid_output;

	name_text.ptr = device->chip_name;
	name_text.len = strlen(device->chip_name);
	QCBOREncode_AddTextToMapSZ(ctx, "chip_name", name_text);

	name_text.ptr = device->vendor_name;
	name_text.len = strlen(device->vendor_name);
	QCBOREncode_AddTextToMapSZ(ctx, "vendor_name", name_text);

	QCBOREncode_AddInt64ToMapSZ(ctx, "slot_idx", slot_idx);
	QCBOREncode_AddInt64ToMapSZ(
	    ctx, "total_pages_count", device->total_pages_count);
	QCBOREncode_AddInt64ToMapSZ(
	    ctx, "eraseblocks_count", device->geometry.blocks_cnt);
	QCBOREncode_AddInt64ToMapSZ(ctx, "page_data_size",
	    device->total_page_size - device->geometry.page_oob_size);
	QCBOREncode_AddInt64ToMapSZ(
	    ctx, "page_oob_size", device->geometry.page_oob_size);
	QCBOREncode_AddInt64ToMapSZ(
	    ctx, "total_data_size", device->total_data_size);

	if (extensive) {
		uuid_v4_to_string(&device->uuid, &uuid_output);
		name_text.ptr = uuid_output.chars;
		/* Don't include null termination */
		name_text.len =
		    STRING_VIEW_LENGTH_FROM_CHAR_BUFFER(uuid_output.chars);
		QCBOREncode_AddTextToMapSZ(ctx, "uuid", name_text);
		QCBOREncode_AddBoolToMap(ctx, "owned", device->conf.owned);
		/* No need to print this string if nobody owns the device */
		if (device->conf.owned) {
			uuid_v4_to_string(&device->conf.cookie, &uuid_output);
			name_text.ptr = uuid_output.chars;
			/* Don't include null termination */
			name_text.len = STRING_VIEW_LENGTH_FROM_CHAR_BUFFER(
			    uuid_output.chars);
			QCBOREncode_AddTextToMapSZ(ctx, "cookie", name_text);
		}
	}
}

static void destroy_queues(
    struct proxy_device_queue_state *queues, size_t array_size)
{
	size_t i;
	for (i = 0; i < array_size; i++) {
		proxy_device_destroy_queue_state(&queues[i]);
	}
}

static int __thread_priv_create(void **privp, void *udata)
{
	int ret;
	ufedmd_rc_t _ret;
	struct standard_pipeline_thread_priv *priv;
	struct nand_device *device = udata;

	priv = zalloc_obj(priv);
	if (!priv) {
		ret = -ENOMEM;
		goto exit;
	}

	priv->device = device->proxy_state;

	/* FIXME: This initializes a pipeline for read and write contexts.
	 * We should be creating a smaller scheme focused on either type.
	 */
	_ret = initialize_nand_pipeline_scheme(
	    &priv->scheme, &priv->device->mtd_info, &device->conf.scheme);
	if (UFEDMD_RC_CHECK_FAILURE(_ret)) {
		free(priv);
		ret = -EINVAL;
		goto exit;
	}

	ret = 0;
	*privp = priv;

exit:
	return ret;
}

static void __thread_priv_teardown(void *priv)
{
	struct standard_pipeline_thread_priv *_priv = priv;
	destroy_nand_pipeline_scheme(&_priv->scheme);
	free(_priv);
}

int nand_device_create_proxy_queues_locked(struct nand_device *device)
{
	ASSERT_RWLOCK_IS_NOT_ACQUIRED_EXCLUSIVELY(
	    &device->bus_slot->device_lock);

	int queues_initialized_count;
	struct proxy_queue_func_ops ops = {
	    .fatal_stop = NULL,
	    .write = standard_pipeline_write_process,
	    .read = standard_pipeline_read_process,
	};

	queues_initialized_count = proxy_device_initialize_queues(
	    device->proxy_state, device->queues, ARRAY_SIZE(device->queues),
	    &ops, __thread_priv_create, device, __thread_priv_teardown);

	if (queues_initialized_count < 0)
		return queues_initialized_count;

	if (queues_initialized_count != ARRAY_SIZE(device->queues)) {
		destroy_queues(device->queues, queues_initialized_count);
		return -EINVAL;
	}

	return 0;
}

void nand_device_unload_proxy_configuration_locked(struct nand_device *device)
{
	ASSERT_RWLOCK_IS_NOT_ACQUIRED_EXCLUSIVELY(
	    &device->bus_slot->device_lock);

	/* First, unload queues and proxy cfg */
	destroy_queues(device->queues, ARRAY_SIZE(device->queues));
	destroy_cfg_scheme(&device->conf.scheme);
	uuid_v4_destroy(&device->conf.cookie);
	device->conf.owned = false;
}
