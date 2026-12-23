/*
 * SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 Liav A
 */

#include "server/platform/nand_device.h"

#include "ufedmd-common/ints.h"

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
	device->pages_count = desc->pages_count;
	device->eraseblocks_count = desc->eraseblocks_count;
	device->page_oob_size = desc->page_oob_size;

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
	device->page_data_size = desc->page_data_size;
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

errno_t verify_nand_device_geometry(const struct nand_device_geometry *geometry)
{
	/* This is the only "strict" requirement. Any NAND chip I've seen or
	 * searched for had either 512 bytes per page (old NAND chips) or a
	 * multiply of it (2048, 4096, etc).
	 */
	if ((geometry->page_data_size % 512) != 0)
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
	QCBOREncode_AddInt64ToMapSZ(ctx, "pages_count", device->pages_count);
	QCBOREncode_AddInt64ToMapSZ(
	    ctx, "eraseblocks_count", device->eraseblocks_count);
	QCBOREncode_AddInt64ToMapSZ(ctx, "page_data_size",
	    device->total_page_size - device->page_oob_size);
	QCBOREncode_AddInt64ToMapSZ(
	    ctx, "page_oob_size", device->page_oob_size);
	QCBOREncode_AddInt64ToMapSZ(
	    ctx, "total_data_size", device->total_data_size);

	if (extensive) {
		uuid_v4_to_string(&device->uuid, &uuid_output);
		name_text.ptr = uuid_output.chars;
		/* Don't include null termination */
		name_text.len = sizeof(uuid_output.chars) - 1;
		QCBOREncode_AddTextToMapSZ(ctx, "uuid", name_text);
		QCBOREncode_AddBoolToMap(ctx, "owned", device->conf.owned);
		/* No need to print this string if nobody owns the device */
		if (device->conf.owned) {
			uuid_v4_to_string(&device->conf.cookie, &uuid_output);
			name_text.ptr = uuid_output.chars;
			/* Don't include null termination */
			name_text.len = sizeof(uuid_output.chars) - 1;
			QCBOREncode_AddTextToMapSZ(ctx, "cookie", name_text);
		}
	}
}
