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

void uuid_v4_to_string(const uuid_v4_t *uuid, char output[37])
{
	const uint8_t *b = uuid->bytes;

	snprintf(output, 37,
	    "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%"
	    "02x",
	    b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7], b[8], b[9], b[10],
	    b[11], b[12], b[13], b[14], b[15]);
}

bool uuid_v4_equals(const uuid_v4_t *uuid_a, const uuid_v4_t *uuid_b)
{
	return !strncmp(
	    (const char *)uuid_a, (const char *)uuid_b, sizeof(uuid_v4_t));
}
