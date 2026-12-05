/*
 * SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 Liav A
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#error "Windows is not supported yet"
#elif defined(__APPLE__) && defined(__MACH__)
#error "MacOS is not supported currently"
#elif defined(__linux__)
#define platform_main linux_platform_main
#else
#error "Not a supported OS"
#endif

#include "common/errno.h"
#include "common/logger.h"
#include "common/prog_opts.h"
#include "common/types.h"
#include "server/config/parser.h"
#include "server/hotplug_queue.h"
#include "server/pid_lock.h"

extern errno_t platform_main(
    struct platform *, const struct server_context *context);
extern errno_t demo_platform_main(
    struct platform *, const struct server_context *context);
extern errno_t parse_args(int argc, char **argv, bool *should_exit);

static struct server_context s_context;

hotplug_queue_t g_hotplug_queue;
struct platform g_platform;

struct options g_opts = {
    .config = NULL,
    .verbose = 0,
};

static int initialize_platform()
{
	int rc;

	/* NOTE: A configuration can still include demo NAND devices.
	 * The options is merely to bypass the need for a configuration file
	 * altogether.
	 */
	if (s_context.platform_mode != SERVER_PLATFORM_MODE_DEMO) {
		rc = platform_main(&g_platform, &s_context);
	} else {
#if defined(__linux__)
		LOG_INFO("info: using demo mode, consider using nandsim for "
			 "MTD integration with other non-emulated devices.\n");
#endif
		rc = demo_platform_main(&g_platform, &s_context);
	}

	return rc;
}

int main(int argc, char **argv)
{
	errno_t rc;
	bool should_exit;
	rc = parse_args(argc, argv, &should_exit);
	if (rc != 0)
		return EXIT_FAILURE;
	/* Maybe we still need to exit (we were asked to print the
	 * version, etc).
	 */
	if (should_exit)
		return EXIT_SUCCESS;

	/* Now is the real deal. We have to acquire the PID lock.
	 * Main reason for this is the fact that we don't want to
	 * to rely merely on the ufedm-proxy open lock - we want
	 * there would be one instance running with full control
	 * of all ufedm-proxy devices and MTDs.
	 *
	 * On Windows and any other non-Linux OS, this is considerably
	 * more important - everything is "emulated", and nothing guarantees
	 * proper locking on USB NAND adapters besides this PID lock.
	 */
	rc = acquire_pid_file_lock();
	if (rc < 0) {
		if (rc == -EBUSY) {
			LOG_ERROR("Another instance is running\n");
		} else {
			LOG_INFO("Error while trying to acquire PID lock: %s\n",
			    strerror(-rc));
		}

		goto exit;
	}

	/* Initialize a POSIX-based hotplug queue for delivering hot-plug events
	 * from the platform.
	 */
	hotplug_queue_init(&g_hotplug_queue);

	rc = create_config_locators_map(&s_context.locators_map);
	if (rc < 0) {
		goto free_hotplug_queue;
	}

	rc = parse_config_file(g_opts.config, &s_context);
	if (rc < 0) {
		goto free_locators_map;
	}

	/* Initialize platform I/O ops vtable and platform-specific structures
	 */
	rc = initialize_platform();
	if (rc != EXIT_SUCCESS) {
		goto free_locators_map;
	}

	/* TODO: Initialize server with libuv, prepare to defer execution to its
	 * threads
	 */

free_locators_map:
	hashmap_free(s_context.locators_map);
free_hotplug_queue:
	hotplug_queue_destroy(&g_hotplug_queue);
exit:
	if (rc < 0)
		return EXIT_FAILURE;
	return EXIT_SUCCESS;
}
