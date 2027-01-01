/*
 * SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 Liav A
 */

#include <dirent.h>
#include <fcntl.h>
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

#include "aux_channel/aux_channel.h"
#include "ufedmd-common/macros.h"

#define PROXY_CTL_DEVICE_PATH "/dev/ufedm_proxyctl"
#define PROXY_DEVICE_NAME_PREFIX "ufedm_proxy"

static struct aux_channel s_aux_channel;
static bool s_has_aux_channel;

errno_t is_module_loaded(const char *module_name)
{
	FILE *fp;
	char line[256];
	char name[256];

	fp = fopen("/proc/modules", "r");
	if (fp == NULL) {
		perror("Failed to open /proc/modules");
		return -ENOENT;
	}

	while (fgets(line, sizeof(line), fp)) {
		if (sscanf(line, "%255s", name) == 1) {
			if (strcmp(name, module_name) == 0) {
				fclose(fp);
				return 1; // Module is loaded
			}
		}
	}

	fclose(fp);

	// Module is not loaded
	return -ENXIO;
}

static bool is_path_existing_and_accessible(const char *path)
{
	return access(path, F_OK) == 0;
}

static errno_t check_ufedm_inserted_in_dynamic_mode()
{
	/* The ufedm_proxyctl device node is used for detaching of stale MTDs
	 * and spawning of new devices, when needed.
	 */
	if (!is_path_existing_and_accessible(PROXY_CTL_DEVICE_PATH)) {
		LOG_INFO(PROXY_CTL_DEVICE_PATH " is not accessible.\n");
		return -ENODEV;
	}

	return 0;
}

static errno_t check_ufedm_inserted_in_static_mode()
{
	/* The ufedm_proxy0 device node is guaranteed to exist in static mode,
	 * because there must be simply at least one device being attached.
	 */
	if (!is_path_existing_and_accessible("/dev/ufedm_proxy0")) {
		LOG_INFO("/dev/ufedm_proxy0 is not accessible.\n");
		return -ENODEV;
	}

	return 0;
}

static bool is_proxy_device_name(const char *name)
{
	size_t prefix_len = strlen(PROXY_DEVICE_NAME_PREFIX);

	if (strncmp(name, PROXY_DEVICE_NAME_PREFIX, prefix_len) != 0)
		return false;

	/* Only digits should follow, unlike in the name of the ctl device */
	name += prefix_len;
	return *name != '\0' && strspn(name, "0123456789") == strlen(name);
}

static errno_t add_proxy_to_aux_channel(const char *name)
{
	int fd;
	errno_t rc;
	char path[sizeof("/dev/") + sizeof(((struct dirent *)0)->d_name)];

	snprintf(path, sizeof(path), "/dev/%s", name);
	fd = open(path, O_RDWR | O_CLOEXEC);
	if (fd < 0)
		return -errno;

	rc = aux_channel_add_proxy(&s_aux_channel, fd);
	close(fd);
	return rc;
}

/* New proxy devices can only be created via the ctl device, which we hold
 * open, so it is enough to do this once.
 */
static errno_t add_all_proxies_to_aux_channel(void)
{
	errno_t rc;
	DIR *dir;
	struct dirent *entry;

	dir = opendir("/dev");
	if (!dir)
		return -errno;

	while ((entry = readdir(dir)) != NULL) {
		if (!is_proxy_device_name(entry->d_name))
			continue;

		/* Don't let one device prevent us from serving the others */
		rc = add_proxy_to_aux_channel(entry->d_name);
		if (rc < 0)
			LOG_ERROR("Can't answer bad block requests of %s: %s\n",
			    entry->d_name, strerror(-rc));
		else
			LOG_INFO("Answering bad block requests of %s\n",
			    entry->d_name);
	}

	closedir(dir);
	return 0;
}

static errno_t start_aux_channel(void)
{
	errno_t rc;

	rc = aux_channel_open(&s_aux_channel);
	CHECK_RC_NON_NEGATIVE_OR_THROW_ERRNO(rc, l_exit);

	rc = add_all_proxies_to_aux_channel();
	CHECK_RC_NON_NEGATIVE_OR_THROW_ERRNO(rc, close_channel);

	rc = aux_channel_start(&s_aux_channel);
	CHECK_RC_NON_NEGATIVE_OR_THROW_ERRNO(rc, close_channel);

	s_has_aux_channel = true;
	return 0;

close_channel:
	aux_channel_close(&s_aux_channel);
l_exit:
	LOG_ERROR(
	    "Failed to start the auxiliary channel: %s\n", strerror(-rc));
	return rc;
}

errno_t linux_platform_main(const struct server_context *context)
{
	bool static_mode;
	errno_t rc;

	UNUSED(context);

	/* Check that ufedm is inserted already */
	rc = is_module_loaded("ufedm");
	if (rc < 0) {
		if (rc == -ENXIO)
			fprintf(stderr, "Module ufedm is NOT inserted.\n");
		else
			fprintf(stderr, "Error checking module status.\n");
		return rc;
	}

	static_mode = false;

	rc = check_ufedm_inserted_in_dynamic_mode();
	if (rc < 0) {
		rc = check_ufedm_inserted_in_static_mode();
		CHECK_RC_NON_NEGATIVE_OR_RETURN_RC(rc);

		static_mode = true;
	}

	/* The auxiliary channel only exists in dynamic mode */
	if (!static_mode) {
		rc = start_aux_channel();
		CHECK_RC_NON_NEGATIVE_OR_RETURN_RC(rc);
	}

	return 0;
}

void linux_platform_exit(void)
{
	if (s_has_aux_channel)
		aux_channel_close(&s_aux_channel);
	s_has_aux_channel = false;
}
