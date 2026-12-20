/*
 * SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 Liav A
 */

#include "common/parse_int.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

static errno_t parse_uint64_base10(const char *s, uint64_t *out)
{
	char *end;
	unsigned long long val;

	errno = 0;
	val = strtoull(s, &end, 10);

	if (errno == ERANGE)
		return -ERANGE;

	if (val > UINT64_MAX)
		return -EINVAL;

	if (end == s || *end != '\0')
		return -EINVAL;

	*out = (uint64_t)val;
	return 0;
}

static int parse_uint64_base16(const char *s, uint64_t *out)
{
	char *end;
	unsigned long long val;

	errno = 0;
	val = strtoull(s, &end, 16);

	if (errno == ERANGE)
		return -ERANGE;

	if (val > UINT64_MAX)
		return -EINVAL;

	if (end == s || *end != '\0')
		return -EINVAL;

	*out = (uint64_t)val;
	return 0;
}

static errno_t parse_uint_base10(const char *s, unsigned int *out)
{
	char *end;
	unsigned long val;

	errno = 0;
	val = strtoul(s, &end, 10);

	if (errno == ERANGE)
		return -ERANGE;

	if (val > UINT_MAX)
		return -EINVAL;

	if (end == s || *end != '\0')
		return -EINVAL;

	*out = (unsigned int)val;
	return 0;
}

static int parse_uint_base16(const char *s, unsigned int *out)
{
	char *end;
	unsigned long val;

	errno = 0;
	val = strtoul(s, &end, 16);

	if (errno == ERANGE)
		return -ERANGE;

	if (val > UINT_MAX)
		return -EINVAL;

	if (end == s || *end != '\0')
		return -EINVAL;

	*out = (unsigned int)val;
	return 0;
}

errno_t parse_hex_uint(const char *s, unsigned int *out)
{
	size_t len = strlen(s);
	if (len > 2 && s[0] == '0' && s[1] == 'x')
		return parse_uint_base16(&s[2], out);
	return -EINVAL;
}

static errno_t parse_hex_uint64(const char *s, uint64_t *out)
{
	size_t len = strlen(s);
	if (len > 2 && s[0] == '0' && s[1] == 'x')
		return parse_uint64_base16(&s[2], out);
	return -EINVAL;
}

errno_t parse_decimal_uint(const char *s, unsigned int *out)
{
	return parse_uint_base10(s, out);
}

errno_t parse_uint(const char *s, unsigned int *out)
{
	errno_t rc;
	rc = parse_hex_uint(s, out);
	if (rc == 0)
		return 0;

	return parse_uint_base10(s, out);
}

errno_t parse_decimal_u64(const char *s, uint64_t *out)
{
	errno_t rc;
	uint64_t tmp;
	rc = parse_uint64_base10(s, &tmp);
	CHECK_RC_NON_NEGATIVE_OR_RETURN_RC(rc);

	if (tmp > UINT64_MAX)
		return -EINVAL;
	*out = tmp;
	return 0;
}

errno_t parse_hex_u64(const char *s, uint64_t *out)
{
	errno_t rc;
	uint64_t tmp;
	rc = parse_hex_uint64(s, &tmp);
	CHECK_RC_NON_NEGATIVE_OR_RETURN_RC(rc);

	if (tmp > UINT64_MAX)
		return -EINVAL;
	*out = tmp;
	return 0;
}

errno_t parse_u64(const char *s, uint64_t *out)
{
	errno_t rc;
	uint64_t tmp;
	rc = parse_hex_uint64(s, &tmp);
	if (rc < 0)
		return parse_decimal_u64(s, out);
	if (tmp > UINT64_MAX)
		return -EINVAL;
	*out = tmp;
	return 0;
}

errno_t parse_decimal_u16(const char *s, uint16_t *out)
{
	errno_t rc;
	unsigned int tmp;
	rc = parse_uint_base10(s, &tmp);
	CHECK_RC_NON_NEGATIVE_OR_RETURN_RC(rc);

	if (tmp > UINT16_MAX)
		return -EINVAL;
	*out = tmp;
	return 0;
}

errno_t parse_hex_u16(const char *s, uint16_t *out)
{
	errno_t rc;
	unsigned int tmp;
	rc = parse_hex_uint(s, &tmp);
	CHECK_RC_NON_NEGATIVE_OR_RETURN_RC(rc);

	if (tmp > UINT16_MAX)
		return -EINVAL;
	*out = tmp;
	return 0;
}

errno_t parse_u16(const char *s, uint16_t *out)
{
	errno_t rc;
	unsigned int tmp;
	rc = parse_hex_uint(s, &tmp);
	if (rc < 0)
		return parse_decimal_u16(s, out);
	if (tmp > UINT16_MAX)
		return -EINVAL;
	*out = tmp;
	return 0;
}

errno_t parse_decimal_u32(const char *s, uint32_t *out)
{
	errno_t rc;
	unsigned int tmp;
	rc = parse_uint_base10(s, &tmp);
	CHECK_RC_NON_NEGATIVE_OR_RETURN_RC(rc);

	if (tmp > UINT32_MAX)
		return -EINVAL;
	*out = tmp;
	return 0;
}

errno_t parse_hex_u32(const char *s, uint32_t *out)
{
	errno_t rc;
	unsigned int tmp;
	rc = parse_hex_uint(s, &tmp);
	CHECK_RC_NON_NEGATIVE_OR_RETURN_RC(rc);

	if (tmp > UINT32_MAX)
		return -EINVAL;
	*out = tmp;
	return 0;
}

errno_t parse_u32(const char *s, uint32_t *out)
{
	errno_t rc;
	unsigned int tmp;
	rc = parse_hex_uint(s, &tmp);
	if (rc < 0)
		return parse_decimal_u32(s, out);
	if (tmp > UINT32_MAX)
		return -EINVAL;
	*out = tmp;
	return 0;
}

errno_t parse_decimal_u8(const char *s, uint8_t *out)
{
	errno_t rc;
	unsigned int tmp;
	rc = parse_uint_base10(s, &tmp);
	CHECK_RC_NON_NEGATIVE_OR_RETURN_RC(rc);

	if (tmp > UINT8_MAX)
		return -EINVAL;
	*out = tmp;
	return 0;
}

errno_t parse_hex_u8(const char *s, uint8_t *out)
{
	errno_t rc;
	unsigned int tmp;
	rc = parse_hex_uint(s, &tmp);
	CHECK_RC_NON_NEGATIVE_OR_RETURN_RC(rc);

	if (tmp > UINT8_MAX)
		return -EINVAL;
	*out = tmp;
	return 0;
}

errno_t parse_u8(const char *s, uint8_t *out)
{
	errno_t rc;
	unsigned int tmp;
	rc = parse_hex_uint(s, &tmp);
	if (rc < 0)
		return parse_decimal_u8(s, out);
	if (tmp > UINT8_MAX)
		return -EINVAL;
	*out = tmp;
	return 0;
}
