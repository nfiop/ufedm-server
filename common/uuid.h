/*
 * SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 Liav A
 */

#ifndef __UUID_V4_H
#define __UUID_V4_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "common/errno.h"
#include "common/types.h"

typedef struct {
	uint8_t bytes[16];
} uuid_v4_t;

/* 36 characters + 1 null terminator */
#define UUID_V4_STRING_LEN (37)
#define UUID_V4_STRING_LEN_WITHOUT_NULL_TERMINATION (UUID_V4_STRING_LEN - 1)

typedef struct {
	char8_t chars[UUID_V4_STRING_LEN];
} uuid_v4_string_t;

typedef struct {
	char8_t chars[UUID_V4_STRING_LEN_WITHOUT_NULL_TERMINATION];
} uuid_v4_string_view_t;

int uuid_generate_new_v4(uuid_v4_t *uuid);
void uuid_v4_destroy(uuid_v4_t *uuid);
bool uuid_v4_equals(const uuid_v4_t *uuid_a, const uuid_v4_t *uuid_b);
void uuid_v4_to_string(const uuid_v4_t *uuid, uuid_v4_string_t *new_str);
void uuid_v4_to_string_view(
    const uuid_v4_t *uuid, uuid_v4_string_view_t *new_str_view);
errno_t string_to_uuid_v4(const char *s, size_t len, uuid_v4_t *out);

#endif
