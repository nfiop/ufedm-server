/*
 * SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 Liav A
 */

#ifndef COMMON__FIXED_LIST_H
#define COMMON__FIXED_LIST_H

#include <stddef.h>

#include "common/errno.h"

#define FIXED_LENGTH_TYPED_LIST(__type)                                        \
	typedef struct {                                                       \
		__type##_t *vals_arr;                                          \
		size_t array_size;                                             \
	} fixed_length_##__type##_list_t

FIXED_LENGTH_TYPED_LIST(uint8);
FIXED_LENGTH_TYPED_LIST(uint32);

// A valid list is a non-empty list
#define FIXED_LIST_IS_VALID(__listp) (__listp->vals_arr != NULL)

size_t calculate_string_parts_by_delimiter(const char *value, char delimiter);

errno_t create_fixed_uint32_list(fixed_length_uint32_list_t *list,
    const char *value, char delimiter,
    errno_t (*parse_part)(const char *value, uint32_t *out));

errno_t create_fixed_uint8_list(fixed_length_uint8_list_t *list,
    const char *value, char delimiter,
    errno_t (*parse_part)(const char *value, uint8_t *out));

void destroy_fixed_list(void *list);

#endif
