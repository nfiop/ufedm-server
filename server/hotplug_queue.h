/*
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Liav A.
 *
 * Originally written for the sipbell project.
 * See https://github.com/supercomputer7/sipbell for more details.
 */

#ifndef HOTPLUG_QUEUE_H__
#define HOTPLUG_QUEUE_H__

#include <pthread.h>
#include <stdlib.h>

#define HOTPLUG_QUEUE_SIZE 256

#include "common/errno.h"

typedef enum {
	HOTPLUG_EVENT_NEW_ADAPTER,
	HOTPLUG_EVENT_REMOVED_ADAPTER,
	HOTPLUG_EVENT_SOCKET_ATTACH,
	HOTPLUG_EVENT_SOCKET_DETACH,
} hotplug_event_type_t;

typedef struct {
	uint16_t vid;
	uint16_t pid;

	uint8_t bus_id;
	uint8_t dev_id;
} usb_device_id_t;

typedef struct {
	hotplug_event_type_t type;

	/* Removed adapter's events should point to an existing adapter
	 * Likewise, socket detach events should point to an existing slot.
	 * Socket attach events should point to an existing slot as well.
	 *
	 * New NAND adapters are not referenced yet and we only care about
	 * detection of new USB devices and not "new" platform-builtin
	 * interfaces (relevant to Linux), hence the new_usb_dev field.
	 */
	union {
		struct nand_device_adapter_slot *slot;
		struct nand_device_adapter *adapter;
		usb_device_id_t new_usb_dev;
	} obj;
} hotplug_event_t;

typedef struct {
	hotplug_event_t items[HOTPLUG_QUEUE_SIZE];
	int head;
	int tail;
	pthread_mutex_t mutex;
	pthread_cond_t cond;
} hotplug_queue_t;

extern hotplug_queue_t g_hotplug_queue;

void hotplug_queue_init(hotplug_queue_t *q);
void hotplug_queue_destroy(hotplug_queue_t *q);
errno_t hotplug_queue_push(hotplug_queue_t *q, hotplug_event_t *queued_event);
void hotplug_queue_pop_blocking(
    hotplug_queue_t *q, hotplug_event_t *recv_event);

#define GLOBAL_HOTPLUG_QUEUE_PUSH_EVENT(__queued_event)                        \
	hotplug_queue_push(&g_hotplug_queue, __queued_event)

#define GLOBAL_HOTPLUG_QUEUE_POP_EVENT(__recv_event)                           \
	hotplug_queue_pop_blocking(&g_hotplug_queue, __recv_event)

#endif
