/*
 * SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 Liav A
 */

#include "common/fixed_list.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

size_t count_delimiters(const char *value, char delimiter)
{
	size_t idx;
	size_t count = 0;
	for (idx = 0; idx < strlen(value); idx++) {
		if (value[idx] == delimiter)
			count++;
	}
	return count;
}

#define CREATE_FIXED_TYPED_LIST(__type)                                        \
	errno_t create_fixed_##__type##_list(                                  \
	    fixed_length_##__type##_list_t *list, const char *value,           \
	    char delimiter,                                                    \
	    errno_t (*parse_part)(const char *value, __type##_t *out))         \
	{                                                                      \
		errno_t rc;                                                    \
		size_t idx;                                                    \
		size_t parts;                                                  \
		char *token;                                                   \
		__type##_t tmp;                                                \
		char *saveptr;                                                 \
		char delim_str[] = {delimiter, '\0'};                          \
		char *duped_value_str;                                         \
                                                                               \
		parts = count_delimiters(value, delimiter) + 1;                \
                                                                               \
		list->vals_arr = calloc(parts, sizeof(tmp));                   \
		if (!list->vals_arr) {                                         \
			rc = -ENOMEM;                                          \
			goto exit;                                             \
		}                                                              \
                                                                               \
		duped_value_str = strdup(value);                               \
		if (!duped_value_str) {                                        \
			rc = -ENOMEM;                                          \
			goto free_array;                                       \
		}                                                              \
                                                                               \
		token = strtok_r(duped_value_str, delim_str, &saveptr);        \
		idx = 0;                                                       \
		while (token != NULL) {                                        \
			assert(idx <= parts);                                  \
			rc = parse_part(token, &tmp);                          \
			if (rc < 0) {                                          \
				goto free_duped_value_str;                     \
			}                                                      \
			list->vals_arr[idx] = tmp;                             \
			token = strtok_r(NULL, delim_str, &saveptr);           \
			idx++;                                                 \
		}                                                              \
                                                                               \
		list->array_size = parts;                                      \
		free(duped_value_str);                                         \
		return 0;                                                      \
	free_duped_value_str:                                                  \
		free(duped_value_str);                                         \
	free_array:                                                            \
		free(list->vals_arr);                                          \
	exit:                                                                  \
		return rc;                                                     \
	}

CREATE_FIXED_TYPED_LIST(uint32)
CREATE_FIXED_TYPED_LIST(uint8)

void destroy_fixed_list(void *list)
{
	/* We give it a type, so we can get to the first field which is a
	 * pointer */
	fixed_length_uint8_list_t *p = list;
	free(p->vals_arr);
}
