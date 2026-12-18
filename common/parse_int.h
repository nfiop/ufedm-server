/*
 * SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 Liav A
 */

#ifndef COMMON__PARSE_INT_H
#define COMMON__PARSE_INT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "common/errno.h"

errno_t parse_hex_uint(const char *s, unsigned int *out);
errno_t parse_decimal_uint(const char *s, unsigned int *out);
errno_t parse_uint(const char *s, unsigned int *out);

errno_t parse_decimal_u8(const char *s, uint8_t *out);
errno_t parse_hex_u8(const char *s, uint8_t *out);
errno_t parse_u8(const char *s, uint8_t *out);

errno_t parse_decimal_u16(const char *s, uint16_t *out);
errno_t parse_hex_u16(const char *s, uint16_t *out);
errno_t parse_u16(const char *s, uint16_t *out);

errno_t parse_decimal_u32(const char *s, uint32_t *out);
errno_t parse_hex_u32(const char *s, uint32_t *out);
errno_t parse_u32(const char *s, uint32_t *out);

errno_t parse_decimal_u64(const char *s, uint64_t *out);
errno_t parse_hex_u64(const char *s, uint64_t *out);
errno_t parse_u64(const char *s, uint64_t *out);

#endif
