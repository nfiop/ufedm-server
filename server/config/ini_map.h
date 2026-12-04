/*
 * SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 Liav A
 */

#ifndef SERVER__CONFIG_INI_SECTIONS_H
#define SERVER__CONFIG_INI_SECTIONS_H

#include <stddef.h>

#include "ufedmd-common/hashmap.h"

#include "common/errno.h"

#define INI_TCP6_SECTION_NAME "server.tcp6"
#define INI_TCP_SECTION_NAME "server.tcp"
#define INI_SERVER_IPC_SECTION_NAME "server.ipc"
#define INI_PLATFORM_SECTION_NAME "platform"
#define INI_USB_SECTION_NAME "usb"
#define INI_DEMO_SECTION_NAME "demo"

/* demo INI section */
#define INI_DEMO_SECTION__ID_BYTES "nand_id"
#define INI_DEMO_SECTION__PAGE_DATE_SIZE "page_data_size"
#define INI_DEMO_SECTION__PAGE_OOB_SIZE "page_oob_size"
#define INI_DEMO_SECTION__PAGES_PER_BLOCK "pages_per_block"
#define INI_DEMO_SECTION__BLOCKS_COUNT "blocks_cnt"

/* USB INI section */
#define INI_USB_SECTION__VID_KEY "vid"
#define INI_USB_SECTION__PID_KEY "pid"
#define INI_USB_SECTION__DEVICE_VERSION_KEY "device_version"
#define INI_USB_SECTION__SPEC_VERSION_KEY "spec_version"
#define INI_USB_SECTION__DEVICE_CLASS_KEY "device_class"
#define INI_USB_SECTION__DEVICE_SUBCLASS_KEY "device_subclass"
#define INI_USB_SECTION__DEVICE_PROTO_KEY "device_proto"

errno_t create_combined_name_from_ini_section_and_key(
    char *buf, size_t max_len, const char *section, const char *key);

errno_t ini_locators_map_has_section_key(
    struct hashmap *map, const char *section, const char *key, bool *exists);

#endif
