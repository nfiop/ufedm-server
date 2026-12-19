/*
 * SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 Liav A
 */

#ifndef COMMON__WIN32_POSIX_ERRNO_H
#define COMMON__WIN32_POSIX_ERRNO_H

#include <windows.h>

#include <errno.h>

static inline int win32_to_errno(DWORD err)
{
	switch (err) {
	case ERROR_SUCCESS:
		return 0;

	case ERROR_FILE_NOT_FOUND:
	case ERROR_PATH_NOT_FOUND:
		return ENOENT;

	case ERROR_ACCESS_DENIED:
	case ERROR_SHARING_VIOLATION:
		return EACCES;

	case ERROR_INVALID_HANDLE:
		return EBADF;

	case ERROR_INVALID_PARAMETER:
		return EINVAL;

	case ERROR_NOT_ENOUGH_MEMORY:
	case ERROR_OUTOFMEMORY:
		return ENOMEM;

	case ERROR_DISK_FULL:
		return ENOSPC;

	case ERROR_ALREADY_EXISTS:
	case ERROR_FILE_EXISTS:
		return EEXIST;

	case ERROR_WRITE_PROTECT:
		return EROFS;

	case ERROR_OPERATION_ABORTED:
		return EINTR;

	case ERROR_NOT_SUPPORTED:
		return ENOSYS;

	default:
		return EIO;
	}
}

#endif
