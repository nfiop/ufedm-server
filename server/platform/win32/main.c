/*
 * SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 Liav A
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "common/errno.h"
#include "common/logger.h"
#include "common/prog_opts.h"
#include "common/types.h"

#include "server/config/server_context.h"
#include "server/platform/platform.h"

#include "ufedmd-common/macros.h"

errno_t win32_platform_main(const struct server_context *context)
{
	UNUSED(context);
	return -EOPNOTSUPP;
}

void win32_platform_exit(void)
{
}
