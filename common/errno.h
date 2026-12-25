/*
 * SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 Liav A
 */

#ifndef COMMON__ERRNO_H
#define COMMON__ERRNO_H

#include <stddef.h>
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

struct errno_message_buf {
	char chars[256];
};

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

#define CHECK_CONDITION_OR_EXIT_WITH_ERRNO_AND_MESSAGE(                        \
    __condition, __error_message_bufp, __positive_errno, __exit_label)         \
	do {                                                                   \
		if (!(__condition)) {                                          \
			rc = -__positive_errno;                                \
			snprintf(__error_message_bufp->chars,                  \
			    sizeof(__error_message_bufp->chars),               \
			    "%s:%d: condition failed %s, error %d\n",          \
			    __FILE__, __LINE__, #__condition, rc);             \
			goto __exit_label;                                     \
		}                                                              \
	} while (0);

#define CHECK_RC_NON_NEGATIVE_OR_THROW_ERRNO_AND_MESSAGE(                      \
    __rc, __error_message_bufp, __exit_label)                                  \
	do {                                                                   \
		if (__rc < 0) {                                                \
			snprintf(__error_message_bufp->chars,                  \
			    sizeof(__error_message_bufp->chars),               \
			    "%s:%d: error %d\n", __FILE__, __LINE__, rc);      \
			goto __exit_label;                                     \
		}                                                              \
	} while (0);

#define CHECK_RC_NON_NEGATIVE_OR_RETURN_RC_AND_MESSAGE(                        \
    __rc, __error_message_bufp)                                                \
	do {                                                                   \
		if (__rc < 0) {                                                \
			snprintf(__error_message_bufp->chars,                  \
			    sizeof(__error_message_bufp->chars),               \
			    "%s:%d: error %d\n", __FILE__, __LINE__, rc);      \
			return __rc;                                           \
		}                                                              \
	} while (0);

#endif
