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
#define non_demo_main win32_platform_main
#define non_demo_platform_exit win32_platform_exit
#elif defined(__linux__)
#define non_demo_main linux_platform_main
#define non_demo_platform_exit linux_platform_exit
#elif defined(__APPLE__) && defined(__MACH__)
#error "MacOS is not supported currently"
#else
#error "Not a supported OS"
#endif

#include "common/errno.h"
#include "common/logger.h"
#include "common/prog_opts.h"
#include "common/types.h"

#include "server/config/parser.h"
#include "server/hotplug_queue.h"
#include "server/platform/pid_lock.h"
#include "server/platform/platform.h"
#include "server/server.h"

extern errno_t non_demo_main(const struct server_context *context);
extern void non_demo_platform_exit(void);
extern errno_t demo_main(const struct server_context *context);
extern void demo_platform_exit(void);
extern errno_t parse_args(int argc, char **argv, bool *should_exit);

static struct server_context s_context;
struct platform g_platform;
hotplug_queue_t g_hotplug_queue;

/* Needed for ufedmd library */
int verbose_level;

static void (*platform_exit)(void);

struct options g_opts = {
    .config = NULL,
    .verbose = 0,
};

static errno_t initialize_platform()
{
	errno_t rc;

	if (s_context.platform_mode != SERVER_PLATFORM_MODE_DEMO) {
		rc = non_demo_main(&s_context);
		platform_exit = non_demo_platform_exit;
	} else {
#if defined(__linux__)
		LOG_INFO("using demo mode, consider using nandsim for "
			 "MTD integration with other non-emulated devices.\n");
#endif
		rc = demo_main(&s_context);
		platform_exit = demo_platform_exit;
	}

	return rc;
}

#ifdef _WIN32
static WSADATA wsa;
#endif

static errno_t platform_specific_init(void)
{
	/* NOTE: This is crucial. Otherwise, we can't use inet_pton or similar
	 * functions on Windows.
	 */
#ifdef _WIN32
	if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
		return -EINVAL;
	}
#endif

	return 0;
}

static void platform_specific_exit(void)
{
#ifdef _WIN32
	WSACleanup();
#endif
}

int main(int argc, char **argv)
{
	errno_t rc;
	bool should_exit;

	rc = platform_specific_init();
	if (rc != 0)
		return EXIT_FAILURE;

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
			LOG_ERROR(
			    "Error while trying to acquire PID lock: %s\n",
			    strerror(-rc));
		}

		goto l_exit;
	}

	/* Initialize a POSIX-based hotplug queue for delivering hot-plug events
	 * from the platform.
	 */
	hotplug_queue_init(&g_hotplug_queue);

	rc = create_config_locators_map(&s_context.locators_map);
	CHECK_RC_NON_NEGATIVE_OR_THROW_ERRNO(rc, free_hotplug_queue);

	rc = parse_config_file(g_opts.config, &s_context);
	CHECK_RC_NON_NEGATIVE_OR_THROW_ERRNO(rc, free_locators_map);

	/* Initialize platform I/O ops vtable and platform-specific structures
	 */
	rc = initialize_platform();
	if (rc < 0) {
		LOG_ERROR(
		    "Failed to initialize the platform: %s\n", strerror(-rc));
		goto free_locators_map;
	}

	/* The heart of the program. When this exits, we are done. */
	rc = server_main(&s_context);
	if (rc < 0) {
		LOG_ERROR("Unclean server exit: rc=%d\n", rc);
	}

	/* De-initialize platform before exiting. */
	platform_exit();

free_locators_map:
	hashmap_free(s_context.locators_map);
free_hotplug_queue:
	hotplug_queue_destroy(&g_hotplug_queue);
l_exit:
	platform_specific_exit();
	if (rc < 0)
		return EXIT_FAILURE;
	return EXIT_SUCCESS;
}
