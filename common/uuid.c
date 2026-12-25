/*
 * SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 Liav A
 */

#include "common/uuid.h"

#include <stdio.h>
#include <string.h>

#if defined(_WIN32)

#include <windows.h>

/* windows.h needs to be included before bcrypt.h */
#include <bcrypt.h>

static int __random_bytes(void *buffer, unsigned long size)
{
	return BCryptGenRandom(
		   NULL, buffer, size, BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0
		   ? 0
		   : -1;
}

#elif defined(__APPLE__) || defined(__FreeBSD__) || defined(__OpenBSD__) ||    \
    defined(__NetBSD__)

#include <stdlib.h>

static int __random_bytes(void *buffer, unsigned long size)
{
	arc4random_buf(buffer, size);
	return 0;
}

#elif defined(__linux__)

#include <errno.h>
#include <sys/random.h>

static int __random_bytes(void *buffer, unsigned long size)
{
	unsigned char *p = buffer;

	while (size > 0) {
		ssize_t n = getrandom(p, size, 0);

		if (n < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}

		if (n == 0)
			return -1;

		p += n;
		size -= (unsigned long)n;
	}

	return 0;
}

#else
#error "Unsupported platform: provide a secure random_bytes implementation"
#endif

int uuid_generate_new_v4(uuid_v4_t *uuid)
{
	if (!uuid)
		return -1;

	if (__random_bytes(uuid->bytes, 16) != 0)
		return -1;

	/* UUID version 4 */
	uuid->bytes[6] = (uuid->bytes[6] & 0x0F) | 0x40;

	/* RFC variant */
	uuid->bytes[8] = (uuid->bytes[8] & 0x3F) | 0x80;

	return 0;
}

void uuid_v4_to_string(const uuid_v4_t *uuid, uuid_v4_string_t *new_str)
{
	const uint8_t *b = uuid->bytes;

	snprintf((char *)new_str->chars, sizeof(new_str->chars),
	    "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x"
	    "%02x",
	    b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7], b[8], b[9], b[10],
	    b[11], b[12], b[13], b[14], b[15]);
}

void uuid_v4_to_string_view(
    const uuid_v4_t *uuid, uuid_v4_string_view_t *new_str_view)
{
	uuid_v4_string_t tmp_str;
	uuid_v4_to_string(uuid, &tmp_str);
	memcpy(new_str_view->chars, tmp_str.chars,
	    UUID_V4_STRING_LEN_WITHOUT_NULL_TERMINATION);
}

bool uuid_v4_equals(const uuid_v4_t *uuid_a, const uuid_v4_t *uuid_b)
{
	return !strncmp(
	    (const char *)uuid_a, (const char *)uuid_b, sizeof(uuid_v4_t));
}

static int hex_value(char c)
{
	if (c >= '0' && c <= '9')
		return c - '0';

	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;

	if (c >= 'A' && c <= 'F')
		return c - 'A' + 10;

	return -EINVAL;
}

errno_t string_to_uuid_v4(const char *s, size_t len, uuid_v4_t *out)
{
	size_t j, i;
	static const size_t dash_positions[] = {8, 13, 18, 23};

	/* Allow passing arrays with size of 37, if the last character is
	 * the null terminator.
	 */
	if (!s || !out || (len != 36 && !(len == 37 && s[36] == '\0'))) {
		return -EFAULT;
	}

	for (i = 0; i < 4; i++) {
		if (s[dash_positions[i]] != '-')
			return -EINVAL;
	}

	j = 0;

	for (size_t i = 0; i < 36;) {
		if (s[i] == '-') {
			i++;
			continue;
		}

		int hi = hex_value(s[i++]);
		int lo = hex_value(s[i++]);

		if (hi < 0 || lo < 0)
			return -EINVAL;

		out->bytes[j++] = (uint8_t)((hi << 4) | lo);
	}

	// UUID version must be 4.
	if ((out->bytes[6] & 0xF0) != 0x40)
		return -EINVAL;

	// RFC UUID variant must be 10xxxxxx.
	if ((out->bytes[8] & 0xC0) != 0x80)
		return -EINVAL;

	return 0;
}

void uuid_v4_destroy(uuid_v4_t *uuid)
{
	memset(uuid->bytes, 0, sizeof(uuid->bytes));
}
