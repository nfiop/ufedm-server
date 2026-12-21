/*
 * SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 Liav A
 */

#ifndef COMMON__TYPES_H
#define COMMON__TYPES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Used for Indexed objects, without worrying about overflow */
typedef uint64_t idx_t;

/* A fixed-size replacement for size_t for parse_int.h functions */
typedef unsigned int size_param_t;

typedef uint8_t char8_t;

#endif
