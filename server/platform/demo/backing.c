/*
 * SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 Liav A
 */

#include "server/platform/demo/backing.h"
#include "server/platform/demo/metadata.h"
#include "server/platform/platform.h"

#include "ufedmd-common/macros.h"

#include <assert.h>
#include <fcntl.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

// FIXME: Support mmap-file functionality on Windows as well
#ifndef _WIN32
#include <sys/mman.h>
#endif

errno_t demo_backing_heap_open(struct emulated_nand_device_backing *backing,
    size_t blocks_per_chip, uint64_t nand_data_and_oob_total_size,
    const fixed_length_uint32_list_t *bad_block_list)
{
	size_t idx;
	uint32_t block_idx;
	errno_t rc;

	backing->blocks =
	    calloc(blocks_per_chip, sizeof(struct eraseblock_metadata));
	if (backing->blocks == NULL) {
		rc = -ENOMEM;
		goto exit;
	}

	if (bad_block_list) {
		for (idx = 0; idx < bad_block_list->array_size; idx++) {
			block_idx = bad_block_list->vals_arr[idx];
			if (block_idx >= blocks_per_chip) {
				rc = -EINVAL;
				goto destroy_eraseblocks;
			}
		}
	}

	backing->backing_fd = -1;
	backing->buffer = malloc(nand_data_and_oob_total_size);
	if (backing->buffer == NULL) {
		rc = -ENOMEM;
		goto destroy_eraseblocks;
	}

	memset(backing->buffer, 0xFF, nand_data_and_oob_total_size);

	backing->buf_total_size = nand_data_and_oob_total_size;
	return 0;
destroy_eraseblocks:
	free(backing->blocks);
exit:
	return rc;
}

// FIXME: Support mmap-file functionality on Windows as well
#ifndef _WIN32
int demo_backing_file_open(const char *backing_file_path,
    struct emulated_nand_device_backing *backing,
    const struct nand_device_geometry *geometry,
    uint64_t nand_data_and_oob_total_size,
    const fixed_length_uint32_list_t *bad_block_list)
{
	int fd;
	size_t idx, block_idx;
	void *addr;
	errno_t rc;
	struct stat st;
	bool new_file = false;

	/* We checked that we wouldn't overflow for each parameter size of the
	 * NAND device in nand_device_descriptor_init(...).
	 */
	rc = verify_nand_device_geometry(geometry);
	assert(rc == 0);

	fd = open(backing_file_path, O_RDWR, 0600);
	if (fd < 0) {
		if (errno != ENOENT) {
			rc = -errno;
			goto exit;
		}

		fd = open(backing_file_path, O_RDWR | O_CREAT, 0600);
		if (fd < 0) {
			rc = -errno;
			goto exit;
		}

		new_file = true;

		if (ftruncate(fd, nand_data_and_oob_total_size) < 0) {
			rc = -errno;
			goto close_fd;
		}
	}

	if (fstat(fd, &st) == -1) {
		rc = -errno;
		goto close_fd;
	}

	if ((size_t)st.st_size != nand_data_and_oob_total_size) {
		rc = -EINVAL;
		goto close_fd;
	}

	backing->blocks =
	    calloc(geometry->blocks_cnt, sizeof(struct eraseblock_metadata));
	if (backing->blocks == NULL) {
		rc = -ENOMEM;
		goto close_fd;
	}

	if (bad_block_list) {
		for (idx = 0; idx < bad_block_list->array_size; idx++) {
			block_idx = bad_block_list->vals_arr[idx];
			if (block_idx >= geometry->blocks_cnt) {
				rc = -EINVAL;
				goto free_eraseblocks;
			}
			backing->blocks[block_idx].bad = true;
		}
	}

	addr = mmap(NULL, nand_data_and_oob_total_size, PROT_READ | PROT_WRITE,
	    MAP_SHARED, fd, 0);

	if (addr == MAP_FAILED) {
		rc = -errno;
		goto free_eraseblocks;
	}

	if (new_file) {
		memset(addr, 0xFF, nand_data_and_oob_total_size);
		rc = msync(addr, nand_data_and_oob_total_size, MS_SYNC);
		if (rc < 0) {
			rc = -errno;
			goto unmap_file;
		}
	}

	backing->backing_fd = fd;
	backing->buffer = addr;
	backing->buf_total_size = nand_data_and_oob_total_size;

	return 0;
unmap_file:
	munmap(addr->buffer, nand_data_and_oob_total_size);
free_eraseblocks:
	free(backing->blocks);
close_fd:
	close(fd);
exit:
	return rc;
}

void demo_backing_file_close(struct emulated_nand_device_backing *backing)
{
	assert(!(munmap(backing->buffer, backing->buf_total_size) < 0));
	close(backing->backing_fd);
	free(backing->blocks);
}
#endif

void demo_backing_heap_close(struct emulated_nand_device_backing *backing)
{
	free(backing->buffer);
	free(backing->blocks);
}
