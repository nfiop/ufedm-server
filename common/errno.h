/*
 * SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 Liav A
 */

#ifndef COMMON__ERRNO_H
#define COMMON__ERRNO_H

#include <stdint.h>

/* POSIX errno for errno_t type */
#include <errno.h>

/* Used for functions that return errno number -
 * either zero or a negative number (for POSIX error).
 * for example -
 * ```
 *	return -ENOMEM;
 * ```
 */
typedef int errno_t;

#define CHECK_CONDITION_OR_EXIT_WITH_ERRNO(                                    \
    __condition, __positive_errno, __exit_label)                               \
	do {                                                                   \
		if (!(__condition)) {                                          \
			rc = -__positive_errno;                                \
			goto __exit_label;                                     \
		}                                                              \
	} while (0);

#define CHECK_RC_NON_NEGATIVE_OR_THROW_ERRNO(__rc, __exit_label)               \
	do {                                                                   \
		if (__rc < 0) {                                                \
			goto __exit_label;                                     \
		}                                                              \
	} while (0);

#define CHECK_RC_NON_NEGATIVE_OR_RETURN_RC(__rc)                               \
	do {                                                                   \
		if (__rc < 0) {                                                \
			return __rc;                                           \
		}                                                              \
	} while (0);

#endif
