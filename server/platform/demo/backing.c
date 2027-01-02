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

#ifndef _WIN32
#include <sys/mman.h>

static int file_preallocate(int fd, uint64_t size)
{
	/* POSIX fallocate returns a positive number for error or 0 */
	return -posix_fallocate(fd, 0, size);
}

#else
#include <windows.h>

#include "common/win32_posix_errno.h"

static int file_preallocate(int fd, uint64_t size)
{
	HANDLE h = (HANDLE)_get_osfhandle(fd);

	if (h == INVALID_HANDLE_VALUE)
		return -EINVAL;

	FILE_ALLOCATION_INFO info = {0};
	info.AllocationSize.QuadPart = size;

	if (!SetFileInformationByHandle(
		h, FileAllocationInfo, &info, sizeof(info))) {
		return -EIO;
	}

	FILE_END_OF_FILE_INFO eof = {0};
	eof.EndOfFile.QuadPart = size;
	if (!SetFileInformationByHandle(
		h, FileEndOfFileInfo, &eof, sizeof(eof)))
		return -EIO;

	return 0;
}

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
	CHECK_CONDITION_OR_EXIT_WITH_ERRNO(
	    backing->blocks != NULL, ENOMEM, l_exit);

	if (bad_block_list) {
		for (idx = 0; idx < bad_block_list->array_size; idx++) {
			block_idx = bad_block_list->vals_arr[idx];
			CHECK_CONDITION_OR_EXIT_WITH_ERRNO(
			    block_idx < blocks_per_chip, EINVAL,
			    destroy_eraseblocks);
		}
	}

	backing->backing_fd = -1;
	backing->buffer = malloc(nand_data_and_oob_total_size);
	CHECK_CONDITION_OR_EXIT_WITH_ERRNO(
	    backing->buffer != NULL, ENOMEM, destroy_eraseblocks);

	memset(backing->buffer, 0xFF, nand_data_and_oob_total_size);

	backing->buf_total_size = nand_data_and_oob_total_size;
	return 0;
destroy_eraseblocks:
	free(backing->blocks);
l_exit:
	return rc;
}

#ifdef _WIN32
errno_t win32_unmap_file(struct emulated_nand_device_backing *backing)
{
	if (!UnmapViewOfFile(backing->buffer)) {
		return win32_to_errno(GetLastError());
	}
	CloseHandle(backing->mapping);

	return 0;
}

errno_t win32_map_file(
    struct emulated_nand_device_backing *backing, uint64_t mapped_size)
{
	errno_t rc;
	HANDLE file = (HANDLE)_get_osfhandle(backing->backing_fd);

	backing->mapping =
	    CreateFileMappingA(file, NULL, PAGE_READWRITE, 0, 0, NULL);

	if (!backing->mapping) {
		rc = -win32_to_errno(GetLastError());
		goto l_exit;
	}

	backing->buffer =
	    MapViewOfFile(backing->mapping, FILE_MAP_WRITE, 0, 0, mapped_size);

	if (!backing->buffer) {
		rc = -win32_to_errno(GetLastError());
		goto close_mapping;
	}

	return 0;
close_mapping:
	CloseHandle(backing->mapping);
l_exit:
	return rc;
}
#endif

static void unmap_file(struct emulated_nand_device_backing *backing)
{
	errno_t rc;
	MAYBE_UNUSED(rc);
#ifndef _WIN32 /* POSIX munmap is available */
	rc = munmap(backing->buffer, backing->buf_total_size);
#else
	rc = win32_unmap_file(backing);
#endif
	assert(!(rc < 0));
}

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
		CHECK_CONDITION_OR_EXIT_WITH_ERRNO(
		    errno == ENOENT, errno, l_exit);

		/* Remove the file on failure only if it's really ours */
		fd = open(backing_file_path, O_RDWR | O_CREAT | O_EXCL, 0600);
		CHECK_CONDITION_OR_EXIT_WITH_ERRNO(fd >= 0, errno, l_exit);

		new_file = true;

		rc = file_preallocate(fd, nand_data_and_oob_total_size);
		CHECK_CONDITION_OR_EXIT_WITH_ERRNO(!(rc < 0), -rc, close_fd);
	}

	CHECK_CONDITION_OR_EXIT_WITH_ERRNO(
	    fstat(fd, &st) != -1, errno, close_fd);

	CHECK_CONDITION_OR_EXIT_WITH_ERRNO(
	    (size_t)st.st_size == nand_data_and_oob_total_size, EINVAL,
	    close_fd);

	backing->blocks =
	    calloc(geometry->blocks_cnt, sizeof(struct eraseblock_metadata));
	CHECK_CONDITION_OR_EXIT_WITH_ERRNO(
	    backing->blocks != NULL, ENOMEM, close_fd);

	if (bad_block_list) {
		for (idx = 0; idx < bad_block_list->array_size; idx++) {
			block_idx = bad_block_list->vals_arr[idx];
			CHECK_CONDITION_OR_EXIT_WITH_ERRNO(
			    block_idx < geometry->blocks_cnt, EINVAL,
			    free_eraseblocks);
			backing->blocks[block_idx].bad = true;
		}
	}

#ifndef _WIN32 /* POSIX mmap is available */
	addr = mmap(NULL, nand_data_and_oob_total_size, PROT_READ | PROT_WRITE,
	    MAP_SHARED, fd, 0);
	CHECK_CONDITION_OR_EXIT_WITH_ERRNO(
	    addr != MAP_FAILED, errno, free_eraseblocks);
#else
	rc = win32_map_file(backing, nand_data_and_oob_total_size);
	CHECK_RC_NON_NEGATIVE_OR_THROW_ERRNO(rc, free_eraseblocks);

	addr = backing->buffer;
#endif

	/* unmap_file() needs these */
	backing->buffer = addr;
	backing->buf_total_size = nand_data_and_oob_total_size;

	if (new_file) {
		memset(addr, 0xFF, nand_data_and_oob_total_size);
#ifndef _WIN32 /* POSIX msync is available */
		rc = msync(addr, nand_data_and_oob_total_size, MS_SYNC);
		if (rc < 0) {
			rc = -errno;
			unmap_file(backing);
			goto free_eraseblocks;
		}
#else
		FlushViewOfFile(addr, nand_data_and_oob_total_size);
#endif
	}

	backing->backing_fd = fd;

	return 0;
free_eraseblocks:
	free(backing->blocks);
close_fd:
	close(fd);

	/* Don't leave a new file which is empty or wasn't filled with 0xFF,
	 * because the next time we would use it as an existing NAND device.
	 * Windows can't remove an open file, so do this after closing it.
	 */
	if (new_file)
		unlink(backing_file_path);
l_exit:
	return rc;
}

void demo_backing_file_close(struct emulated_nand_device_backing *backing)
{
	unmap_file(backing);
	free(backing->blocks);
	close(backing->backing_fd);
}

void demo_backing_heap_close(struct emulated_nand_device_backing *backing)
{
	free(backing->buffer);
	free(backing->blocks);
}
