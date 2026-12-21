/*
 * SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 Liav A
 */

#ifndef SERVER__PLATFORM_BASE_H
#define SERVER__PLATFORM_BASE_H

#include "common/errno.h"
#include "common/nand.h"
#include "common/types.h"

/* Needed for platform pthread_mutex_t and pthread_rwlock_t */
#include <pthread.h>

#ifdef _WIN32
#include "server/platform/win32/base_version.h"
#endif

/* Used in struct platform */
#include "ufedmd-common/byte_buffer.h"
#include "ufedmd-common/hashmap.h"

/* For loading of MTD configuration, we simply use Jansson directly */
#include "jansson.h"

#include "server/platform/nand_bus.h"
#include "server/platform/nand_device.h"

/* Imported from QCBOR */
#include "qcbor/qcbor.h"

struct nand_device_descriptor {
	char *chip_name;
	char *vendor_name;
	size_t pages_count;
	size_t eraseblocks_count;
	size_t page_data_size;
	size_t page_oob_size;
	size_t pages_per_block;
	nand_device_intf_bus_type_t bus_type;
	nand_device_parallel_spec_type_t parallel_spec_type;
};

typedef enum {
	IO_CMD_RC_SUCCESS,

	/* Incorrect I/O settings, device not reachable, device status needs
	 * refresh after hot swap, etc.
	 */
	IO_CMD_RC_DEVICE_UNAVAILABLE,
	IO_CMD_RC_DEVICE_ADDRESS_NOT_REACHABLE,
	IO_CMD_RC_DEVICE_SELECTED_ADDRESS_OUT_OF_BOUNDS,
	IO_CMD_RC_DEVICE_STATUS_NOT_COHERENT,

	/* ECC status and errors */
	IO_CMD_RC_DEVICE_INCORRECT_ECC_STATUS,
	IO_CMD_RC_DEVICE_ECC_STRENGTH_NOT_RECOGNIZED,
	IO_CMD_RC_DEVICE_ECC_FAILED,

	/* Some safety guards */
	IO_CMD_RC_DEVICE_SCRUB_DISALLOWED,
	IO_CMD_RC_DEVICE_VALIDATION_NOT_PASSED,
} io_cmd_rc_t;

/* Strictly used as a vtable for server handling of commands */
struct platform_io_ops {
	io_cmd_rc_t (*write_page)(struct nand_device *device,
	    size_t eraseblock_idx, size_t page_idx, const uint8_t *buf,
	    size_t len);
	io_cmd_rc_t (*read_page)(struct nand_device *device,
	    size_t eraseblock_idx, size_t page_idx, uint8_t *buf,
	    size_t maxlen);
	io_cmd_rc_t (*erase_block)(
	    struct nand_device *device, size_t eraseblock_idx);
	io_cmd_rc_t (*erase_all_blocks)(struct nand_device *device);

	io_cmd_rc_t (*load_mtd_configuration)(
	    struct nand_device *device, json_t *root_document);
	io_cmd_rc_t (*unload_mtd_configuration)(struct nand_device *device);
};

struct platform {
	char *name;

	/* Windows, Linux, etc */
	char *os_name;
	/* Either 32 or 64 bit */
	size_t os_bitness;
	/* x86-64, arm64, riscv, etc */
	char *cpu_arch_name;

	/* Hashmap of NAND device adapters, specifically a hashmap to handle
	 * hotplug cases of USB adapters, for example.
	 * The hashmap is normally guarded by a RW-lock, as multiple
	 * concurrent clients might read it, but only the hotplug code
	 * might acquire it for "write" purposes (such as updating it).
	 */
	struct hashmap *bus_adapters;
	pthread_rwlock_t bus_adapters_lock;

	const struct platform_io_ops *io_ops;

	idx_t global_bus_id_counter;
	pthread_mutex_t bus_id_counter_mutex;
};

extern struct platform g_platform;
#define GLOBAL_PLATFORM_FIELD(__name) (g_platform.__name)

void platform_base_destroy(struct platform *platform);

errno_t platform_base_init(
    struct platform *platform, char *name, const struct platform_io_ops *ops);

#define GLOBAL_PLATFORM_BASE_INIT(__name, __ops)                               \
	platform_base_init(&g_platform, __name, __ops)

#define GLOBAL_PLATFORM_BASE_DESTROY() platform_base_destroy(&g_platform)

errno_t verify_nand_device_geometry(
    const struct nand_device_geometry *geometry);

errno_t nand_bus_attach_device(struct platform *platform,
    const nand_bus_locator_t *locator, idx_t slot_id,
    const struct nand_device_descriptor *new_device, void *priv,
    void (*destroy_priv)(void *priv));

errno_t nand_bus_detach_device(struct platform *platform,
    const nand_bus_locator_t *locator, idx_t slot_id);

errno_t nand_bus_locate_device(struct platform *platform,
    const nand_bus_locator_t *locator, idx_t slot_id, void *udata,
    errno_t (*on_find)(const struct nand_device *device, void *udata));

errno_t nand_bus_locate_mutable_device(struct platform *platform,
    const nand_bus_locator_t *locator, idx_t slot_id, void *udata,
    errno_t (*on_find)(struct nand_device *device, void *udata));

void nand_device_encode_to_qcbor_map(QCBOREncodeContext *ctx,
    const struct nand_device *device, idx_t slot_idx, bool extensive);

errno_t platform_attach_nand_bus(struct platform *platform,
    nand_bus_locator_t locator, host_intf_type_t intf_type, size_t slots_count);

void platform_detach_nand_bus(
    struct platform *platform, const nand_bus_locator_t *locator);

errno_t platform_encode_qcbor_devices_map(
    struct platform *platform, struct byte_buffer *buf);

errno_t nand_device_descriptor_init(struct nand_device_descriptor *descriptor,
    char *chip_name, char *vendor_name,
    const struct nand_device_geometry *geometry,
    nand_device_intf_bus_type_t bus_type,
    nand_device_parallel_spec_type_t parallel_spec_type);

#define GLOBAL_PLATFORM_ATTACH_NAND_BUS(                                       \
    __bus_locator, __intf_type, __slots_count)                                 \
	platform_attach_nand_bus(                                              \
	    &g_platform, __bus_locator, __intf_type, __slots_count)

#define GLOBAL_PLATFORM_DETACH_NAND_BUS(__bus_locator)                         \
	platform_detach_nand_bus(&g_platform, __bus_locator)

#define GLOBAL_PLATFORM_DETACH_NAND_DEVICE(__bus_locator, __slot_id)           \
	nand_bus_detach_device(&g_platform, __bus_locator, __slot_id)

#define GLOBAL_PLATFORM_LOCATE_NAND_DEVICE(                                    \
    __bus_locator, __slot_id, __udata, __on_find_cb)                           \
	nand_bus_locate_device(                                                \
	    &g_platform, __bus_locator, __slot_id, __udata, __on_find_cb)

#define GLOBAL_PLATFORM_LOCATE_NAND_DEVICE_AS_MUTABLE(                         \
    __bus_locator, __slot_id, __udata, __on_find_cb)                           \
	nand_bus_locate_mutable_device(                                        \
	    &g_platform, __bus_locator, __slot_id, __udata, __on_find_cb)

#define GLOBAL_PLATFORM_ATTACH_NAND_DEVICE(                                    \
    __bus_locator, __slot_id, __new_device, __priv, __priv_destroy)            \
	nand_bus_attach_device(&g_platform, __bus_locator, __slot_id,          \
	    __new_device, __priv, __priv_destroy)

#define GLOBAL_PLATFORM_ENCODE_DEVICES_MAP(__buf)                              \
	platform_encode_qcbor_devices_map(&g_platform, __buf)

#endif
