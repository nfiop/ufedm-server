/*
 * SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 Liav A
 */

#ifndef COMMON__FILE_H
#define COMMON__FILE_H

#include <fcntl.h>
#include <sys/mman.h>

#include "common/errno.h"

static inline errno_t open_memory_backing_file(
    const char *path, int *fd, uint8_t **bufp, size_t buf_len)
{
	void *ptr;

	*fd = open(path, O_RDWR);
	if (*fd < 0)
		return -errno;

	if (ftruncate(*fd, buf_len) < 0) {
		return -errno;
	}

	ptr = mmap(NULL, buf_len, PROT_READ | PROT_WRITE, MAP_SHARED, *fd, 0);

	if (ptr == MAP_FAILED) {
		return -errno;
	}

	*bufp = ptr;
	return 0;
}

static inline void close_memory_backing_file(
    int fd, uint8_t *bufp, size_t buf_len)
{
	munmap(bufp, buf_len);

	close(fd);
}

#endif
