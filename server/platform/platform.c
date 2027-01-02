/*
 * SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 Liav A
 */

#include "server/platform/platform.h"

#include "ufedmd-common/ints.h"
#include "ufedmd-common/macros.h"

#include <assert.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

#include "common/locking.h"

static idx_t get_new_bus_index(struct platform *platform)
{
	idx_t tmp;

	pthread_mutex_lock(&platform->bus_id_counter_mutex);
	tmp = platform->global_bus_id_counter;
	platform->global_bus_id_counter++;
	pthread_mutex_unlock(&platform->bus_id_counter_mutex);

	return tmp;
}

#define GLOBAL_PLATFORM_GET_NEW_BUS_INDEX() get_new_bus_index(&g_platform)

static int nand_bus_compare(const void *a, const void *b, void *udata)
{
	UNUSED(udata);
	const struct nand_bus *ua = a;
	const struct nand_bus *ub = b;
	/* Like strcmp */
	if (ua->unique_id == ub->unique_id)
		return 0;
	return 1;
}

static uint64_t nand_bus_hash(const void *item, uint64_t seed0, uint64_t seed1)
{
	const struct nand_bus *val = item;
	return hashmap_sip(
	    &val->unique_id, sizeof(val->unique_id), seed0, seed1);
}

static void destroy_nand_device_object(struct nand_device *dev)
{
	dev->destroy_priv(dev->priv);
	free(dev->priv);
	free(dev->chip_name);
	free(dev->vendor_name);
	dev->bus_slot = NULL;
	dev->proxy_state = NULL;
	free(dev);
}

static void destroy_nand_device(struct nand_device *dev)
{
	ASSERT_RWLOCK_IS_NOT_ACQUIRED_EXCLUSIVELY(&dev->bus_slot->device_lock);
	if (dev->conf.owned)
		nand_device_unload_proxy_configuration_locked(dev);

	/* Now we should be able to retire everything else.
	 * The private data contains the actual proxy state too, so it
	 * should be gone in that call.
	 */
	destroy_nand_device_object(dev);
}

/* slot->device_lock should be locked */
static void release_nand_bus_slot_from_device_locked(
    struct nand_device_bus_slot *slot)
{
	destroy_nand_device(slot->device);
	slot->device = NULL;
}

static void nand_bus_slot_destroy(struct nand_device_bus_slot *bus_slot)
{
	pthread_rwlock_wrlock(&bus_slot->device_lock);
	if (bus_slot->device)
		release_nand_bus_slot_from_device_locked(bus_slot);
	pthread_rwlock_unlock(&bus_slot->device_lock);

	bus_slot->bus = NULL;
	pthread_rwlock_destroy(&bus_slot->device_lock);
}

static void nand_bus_slots_destroy(struct nand_bus *bus, size_t max_idx)
{
	size_t idx;
	for (idx = 0; idx < max_idx; idx++) {
		nand_bus_slot_destroy(bus->slots[idx]);
		free(bus->slots[idx]);
	}
}

static void nand_bus_destroy(void *item)
{
	struct nand_bus *bus = item;
	free(bus->uniq_name);

	nand_bus_slots_destroy(bus, bus->slots_num);

	free(bus->slots);
}

static errno_t generate_unique_bus_name(
    char *buf, size_t max_len, nand_bus_type_t bus_type, idx_t bus_num)
{
	errno_t res;

	const char *bus_name;

	switch (bus_type) {
	case NAND_BUS_TYPE_EMULATED:
		bus_name = "emulated";
		break;

	case NAND_BUS_TYPE_USB:
		bus_name = "usb";
		break;

	case NAND_BUS_TYPE_PLATFORM:
		bus_name = "platform";
		break;

	default:
		ASSERTION_NOT_REACHED();
	}

	// FIXME: Use u64 formatting for bus_num
	res = snprintf(buf, max_len, "%s:%zu", bus_name, (size_t)bus_num);
	if (res < 0)
		return -EINVAL;
	if ((size_t)res >= max_len) {
		return -E2BIG;
	}

	return 0;
}

static errno_t nand_bus_slot_init(struct nand_bus *bus, idx_t slot_id,
    struct nand_device_bus_slot **bus_slotp)
{
	struct nand_device_bus_slot *obj = zalloc_obj(obj);
	if (!obj)
		return -ENOMEM;

	obj->bus = bus;
	obj->slot_id = slot_id;
	pthread_rwlock_init(&obj->device_lock, NULL);

	*bus_slotp = obj;
	return 0;
}

static errno_t nand_bus_base_init(struct nand_bus *bus,
    nand_bus_locator_t locator, host_intf_type_t intf_type, size_t slots_count)
{
	size_t idx;
	errno_t rc;

	char uniq_name[MAX_NAME_LEN];
	rc = generate_unique_bus_name(
	    uniq_name, sizeof(uniq_name), locator.bus_type, locator.bus_num);
	CHECK_RC_NON_NEGATIVE_OR_THROW_ERRNO(rc, l_exit);

	bus->uniq_name = strdup(uniq_name);
	CHECK_CONDITION_OR_EXIT_WITH_ERRNO(
	    bus->uniq_name != NULL, ENOMEM, l_exit);

	bus->slots_num = slots_count;
	bus->slots = calloc(slots_count, sizeof(struct nand_device_bus_slot *));
	CHECK_CONDITION_OR_EXIT_WITH_ERRNO(
	    bus->slots != NULL, ENOMEM, free_name);

	for (idx = 0; idx < slots_count; idx++) {
		rc = nand_bus_slot_init(bus, idx, &bus->slots[idx]);
		CHECK_RC_NON_NEGATIVE_OR_THROW_ERRNO(rc, free_bus_slots);
	}

	bus->intf_type = intf_type;
	bus->id = GLOBAL_PLATFORM_GET_NEW_BUS_INDEX();
	bus->unique_id = nand_bus_locator_to_u64(&locator);

	return 0;
free_bus_slots:
	nand_bus_slots_destroy(bus, idx);
free_name:
	free(bus->uniq_name);
l_exit:
	return rc;
}

void platform_detach_nand_bus(
    struct platform *platform, const nand_bus_locator_t *locator)
{
	struct nand_bus bus;
	void *hashmap_ret;
	MAYBE_UNUSED(hashmap_ret);

	bus.unique_id = nand_bus_locator_to_u64(locator);

	pthread_rwlock_wrlock(&platform->bus_adapters_lock);

	hashmap_ret = (void *)hashmap_delete(platform->bus_adapters, &bus);
	assert(hashmap_ret != NULL);

	pthread_rwlock_unlock(&platform->bus_adapters_lock);
}

errno_t platform_attach_nand_bus(struct platform *platform,
    nand_bus_locator_t locator, host_intf_type_t intf_type, size_t slots_count)
{
	errno_t rc;
	void *hashmap_ret;
	struct nand_bus bus;
	rc = nand_bus_base_init(&bus, locator, intf_type, slots_count);
	CHECK_RC_NON_NEGATIVE_OR_THROW_ERRNO(rc, l_exit);

	pthread_rwlock_wrlock(&platform->bus_adapters_lock);

	hashmap_ret = (void *)hashmap_get(platform->bus_adapters, &bus);
	if (hashmap_ret) {
		rc = -EEXIST;
		goto unlock;
	}

	hashmap_ret = (void *)hashmap_set(platform->bus_adapters, &bus);
	rc = hashmap_oom(platform->bus_adapters) ? -ENOMEM : 0;

unlock:
	pthread_rwlock_unlock(&platform->bus_adapters_lock);

	/* We were not able to enlist this object on the hashmap, hence we must
	 * clear it ourselves.
	 */
	CHECK_RC_NON_NEGATIVE_OR_THROW_ERRNO(rc, destroy_bus);

	return 0;
destroy_bus:
	nand_bus_destroy(&bus);
l_exit:
	return rc;
}

void platform_base_destroy(struct platform *platform)
{
	hashmap_free(platform->bus_adapters);
	free(platform->name);
	pthread_mutex_destroy(&platform->bus_id_counter_mutex);
	pthread_rwlock_destroy(&platform->bus_adapters_lock);
}

static void platform_os_env_details_init(struct platform *platform)
{
#if defined(_WIN32)
	platform->os_name = "Microsoft Windows";
#elif defined(__linux__)
	platform->os_name = "Linux";
#else
#error "Unsupported platform: provide a platform implementation"
#endif

#if defined(_M_X64) || defined(__x86_64__)
	platform->cpu_arch_name = "x86-64";
#elif defined(_M_IX86) || defined(__i386__)
	platform->cpu_arch_name = "i686";
#elif defined(_M_ARM64) || defined(__aarch64__)
	platform->cpu_arch_name = "aarch64";
#elif defined(_M_ARM) || defined(__arm__)
	platform->cpu_arch_name = "aarch32";
#else
#error "Unsupported CPU architecture"
#endif

#if INTPTR_MAX == INT64_MAX
	platform->os_bitness = 64;
#elif INTPTR_MAX == INT32_MAX
	platform->os_bitness = 32;
#else
#error "Unknown pointer size"
#endif
}

errno_t platform_base_init(
    struct platform *platform, char *name, const struct platform_io_ops *ops)
{
	errno_t rc;

	rc = pthread_rwlock_init(&platform->bus_adapters_lock, NULL);
	if (rc != 0)
		goto l_exit;

	rc = pthread_mutex_init(&platform->bus_id_counter_mutex, NULL);
	if (rc != 0)
		goto destroy_bus_adapters_lock;

	platform->name = strdup(name);
	CHECK_CONDITION_OR_EXIT_WITH_ERRNO(
	    platform->name != NULL, ENOMEM, destroy_bus_id_counter_lock);

	platform->bus_adapters = hashmap_new(sizeof(struct nand_bus), 1, 0, 0,
	    nand_bus_hash, nand_bus_compare, nand_bus_destroy, NULL);
	CHECK_CONDITION_OR_EXIT_WITH_ERRNO(
	    platform->bus_adapters != NULL, ENOMEM, free_name);

	platform_os_env_details_init(platform);
	platform->io_ops = ops;
	return 0;

free_name:
	free(platform->name);
destroy_bus_id_counter_lock:
	pthread_mutex_destroy(&platform->bus_id_counter_mutex);
destroy_bus_adapters_lock:
	pthread_rwlock_destroy(&platform->bus_adapters_lock);
l_exit:
	return rc;
}

/* platform->bus_adapters_lock should be locked */
static errno_t find_nand_bus_locked(struct platform *platform,
    const nand_bus_locator_t *locator, struct nand_bus **busp)
{
	struct nand_bus bus;
	void *hashmap_ret;

	bus.unique_id = nand_bus_locator_to_u64(locator);

	hashmap_ret = (void *)hashmap_get(platform->bus_adapters, &bus);
	if (!hashmap_ret)
		return -ENXIO;

	*busp = hashmap_ret;
	return 0;
}

errno_t platform_nand_bus_detach_device(
    struct platform *platform, const nand_bus_locator_t *locator, idx_t slot_id)
{
	errno_t rc;
	struct nand_bus *bus;
	struct nand_device_bus_slot *slot;

	pthread_rwlock_wrlock(&platform->bus_adapters_lock);

	rc = find_nand_bus_locked(platform, locator, &bus);
	CHECK_RC_NON_NEGATIVE_OR_THROW_ERRNO(rc, l_exit);
	CHECK_CONDITION_OR_EXIT_WITH_ERRNO(
	    slot_id < bus->slots_num, EINVAL, l_exit);

	slot = bus->slots[slot_id];

	pthread_rwlock_wrlock(&slot->device_lock);
	if (slot->device)
		release_nand_bus_slot_from_device_locked(slot);
	pthread_rwlock_unlock(&slot->device_lock);

	rc = 0;

l_exit:
	pthread_rwlock_unlock(&platform->bus_adapters_lock);
	return rc;
}

struct on_find_cb_param {
	errno_t (*on_find_mutable)(struct nand_device *device, void *udata);
	errno_t (*on_find_non_mutable)(
	    const struct nand_device *device, void *udata);
	bool use_mutable;
};

static errno_t __nand_bus_locate_device(struct platform *platform,
    const nand_bus_locator_t *locator, idx_t slot_id, void *udata,
    struct on_find_cb_param *cb_func)
{
	errno_t rc;
	struct nand_bus *bus;
	struct nand_device_bus_slot *slot;

	pthread_rwlock_rdlock(&platform->bus_adapters_lock);

	rc = find_nand_bus_locked(platform, locator, &bus);
	CHECK_RC_NON_NEGATIVE_OR_THROW_ERRNO(rc, l_exit);
	CHECK_CONDITION_OR_EXIT_WITH_ERRNO(
	    slot_id < bus->slots_num, ERANGE, l_exit);

	slot = bus->slots[slot_id];

	/* We might change the device, as required, so acquire the lock in
	 * write mode when use_mutable is set to true.
	 */
	if (cb_func->use_mutable) {
		pthread_rwlock_wrlock(&slot->device_lock);
		CHECK_CONDITION_OR_EXIT_WITH_ERRNO(
		    slot->device != NULL, ENOENT, unlock);

		rc = cb_func->on_find_mutable(slot->device, udata);
	} else {
		pthread_rwlock_rdlock(&slot->device_lock);
		CHECK_CONDITION_OR_EXIT_WITH_ERRNO(
		    slot->device != NULL, ENOENT, unlock);

		rc = cb_func->on_find_non_mutable(slot->device, udata);
	}

	/* Finally, unlock the lock - this is a shared pattern for both modes.
	 */
unlock:
	pthread_rwlock_unlock(&slot->device_lock);

l_exit:
	pthread_rwlock_unlock(&platform->bus_adapters_lock);
	return rc;
}

errno_t platform_nand_bus_locate_device(struct platform *platform,
    const nand_bus_locator_t *locator, idx_t slot_id, void *udata,
    errno_t (*on_find)(const struct nand_device *device, void *udata))
{
	struct on_find_cb_param cb_param;
	cb_param.use_mutable = false;
	cb_param.on_find_non_mutable = on_find;
	cb_param.on_find_mutable = NULL;

	return __nand_bus_locate_device(
	    platform, locator, slot_id, udata, &cb_param);
}

errno_t platform_nand_bus_locate_mutable_device(struct platform *platform,
    const nand_bus_locator_t *locator, idx_t slot_id, void *udata,
    errno_t (*on_find)(struct nand_device *device, void *udata))
{
	struct on_find_cb_param cb_param;
	cb_param.use_mutable = true;
	cb_param.on_find_mutable = on_find;
	cb_param.on_find_non_mutable = NULL;

	return __nand_bus_locate_device(
	    platform, locator, slot_id, udata, &cb_param);
}

static errno_t attach_device_to_bus_slot(
    struct nand_device_bus_slot *slot, struct nand_device *dev)
{
	errno_t rc = 0;

	pthread_rwlock_wrlock(&slot->device_lock);
	if (!slot->device) {
		dev->bus_slot = slot;
		slot->device = dev;
	} else {
		rc = -EEXIST;
	}
	pthread_rwlock_unlock(&slot->device_lock);

	return rc;
}

static errno_t create_new_nand_device(struct nand_device **devp,
    const struct nand_device_descriptor *new_device_descriptor, void *priv,
    void (*destroy_priv)(void *priv))
{
	errno_t rc;
	struct nand_device *new_dev;

	new_dev = zalloc_obj(new_dev);
	CHECK_CONDITION_OR_EXIT_WITH_ERRNO(new_dev != NULL, ENOMEM, l_exit);

	rc = nand_device_base_init(new_dev, new_device_descriptor);
	CHECK_RC_NON_NEGATIVE_OR_THROW_ERRNO(rc, free_dev);

	uuid_generate_new_v4(&new_dev->uuid);

	new_dev->priv = priv;
	new_dev->destroy_priv = destroy_priv;

	*devp = new_dev;
	return 0;
free_dev:
	free(new_dev);
l_exit:
	return rc;
}

static errno_t find_bus_and_attach_device_to_slot(struct platform *platform,
    const nand_bus_locator_t *locator, idx_t slot_id, struct nand_device *dev)
{
	errno_t rc;
	struct nand_bus *bus;
	struct nand_device_bus_slot *slot;

	pthread_rwlock_wrlock(&platform->bus_adapters_lock);

	rc = find_nand_bus_locked(platform, locator, &bus);
	CHECK_RC_NON_NEGATIVE_OR_THROW_ERRNO(rc, l_exit);
	CHECK_CONDITION_OR_EXIT_WITH_ERRNO(
	    slot_id < bus->slots_num, EINVAL, l_exit);

	slot = bus->slots[slot_id];

	rc = attach_device_to_bus_slot(slot, dev);

l_exit:
	pthread_rwlock_unlock(&platform->bus_adapters_lock);
	return rc;
}

errno_t platform_nand_bus_attach_device(struct platform *platform,
    const nand_bus_locator_t *locator, idx_t slot_id,
    const struct nand_device_descriptor *new_device_descriptor, void *priv,
    void (*destroy_priv)(void *priv), struct proxy_device_state *proxy_state)
{
	errno_t rc;
	struct nand_device *new_dev;

	rc = create_new_nand_device(
	    &new_dev, new_device_descriptor, priv, destroy_priv);
	CHECK_RC_NON_NEGATIVE_OR_THROW_ERRNO(rc, l_exit);

	new_dev->proxy_state = proxy_state;

	rc = find_bus_and_attach_device_to_slot(
	    platform, locator, slot_id, new_dev);
	CHECK_RC_NON_NEGATIVE_OR_THROW_ERRNO(rc, destroy_device_unattached);

	return 0;

destroy_device_unattached:
	destroy_nand_device_object(new_dev);
l_exit:
	return rc;
}

static bool scan_adapters_map_entries(const void *item, void *udata)
{
	size_t slot_idx;
	UsefulBufC name_text;
	nand_bus_locator_t locator;
	struct nand_device_bus_slot *slot;
	QCBOREncodeContext *ctx = udata;
	const struct nand_bus *bus = item;

	QCBOREncode_OpenMap(ctx);

	u64_to_nand_bus_locator(&locator, bus->unique_id);

	/* Add fields to the nested object */
	QCBOREncode_AddInt64ToMapSZ(ctx, "id", bus->id);
	name_text.ptr = bus->uniq_name;
	name_text.len = strlen(bus->uniq_name);
	QCBOREncode_AddTextToMapSZ(ctx, "name", name_text);
	QCBOREncode_AddInt64ToMapSZ(
	    ctx, "bus_type", (uint64_t)locator.bus_type);
	QCBOREncode_AddInt64ToMapSZ(ctx, "bus_num", (uint64_t)locator.bus_num);

	QCBOREncode_AddInt64ToMapSZ(ctx, "slots_num", bus->slots_num);

	QCBOREncode_OpenArrayInMapSZ(ctx, "devices");
	for (slot_idx = 0; slot_idx < bus->slots_num; slot_idx++) {
		slot = bus->slots[slot_idx];
		pthread_rwlock_rdlock(&slot->device_lock);
		if (slot->device) {
			QCBOREncode_OpenMap(ctx);
			nand_device_encode_to_qcbor_map(
			    ctx, slot->device, slot_idx, false);
			/* Close the nested object */
			QCBOREncode_CloseMap(ctx);
		}
		pthread_rwlock_unlock(&slot->device_lock);
	}
	QCBOREncode_CloseArray(ctx);

	/* Close the nested object */
	QCBOREncode_CloseMap(ctx);

	return true;
}

static void encode_adapters_map_locked(
    QCBOREncodeContext *ctx, const struct hashmap *bus_adapters)
{
	QCBOREncode_OpenMap(ctx);
	QCBOREncode_OpenArrayInMapSZ(ctx, "adapters");

	/* This visits all adapters */
	hashmap_scan((struct hashmap *)bus_adapters, scan_adapters_map_entries,
	    ctx);

	QCBOREncode_CloseArray(ctx);
	QCBOREncode_CloseMap(ctx);
}

errno_t platform_encode_qcbor_devices_map(
    struct platform *platform, struct byte_buffer *outbuf)
{
	errno_t rc;
	QCBOREncodeContext ctx;
	QCBORError err;
	size_t required_size = 0;
	UsefulBufC encoded;
	UsefulBuf output;

	outbuf->buf = NULL;
	outbuf->length = 0;

	pthread_rwlock_rdlock(&platform->bus_adapters_lock);

	/* First pass - calculate a size */
	QCBOREncode_Init(&ctx, SizeCalculateUsefulBuf);

	encode_adapters_map_locked(&ctx, platform->bus_adapters);
	err = QCBOREncode_FinishGetSize(&ctx, &required_size);
	// FIXME: Is this errno correct?
	CHECK_CONDITION_OR_EXIT_WITH_ERRNO(
	    err == QCBOR_SUCCESS, EFAULT, l_exit);

	/* Second pass - actually encode to a known buffer */
	outbuf->buf = malloc(required_size);
	CHECK_CONDITION_OR_EXIT_WITH_ERRNO(outbuf->buf != NULL, ENOMEM, l_exit);

	output.ptr = outbuf->buf;
	output.len = required_size;
	QCBOREncode_Init(&ctx, output);
	encode_adapters_map_locked(&ctx, platform->bus_adapters);

	err = QCBOREncode_Finish(&ctx, &encoded);

	if (err != QCBOR_SUCCESS) {
		free(outbuf->buf);
		rc = -EFAULT; // FIXME: Is this correct?
		goto l_exit;
	}

	outbuf->length = required_size;
	rc = 0;

l_exit:
	pthread_rwlock_unlock(&platform->bus_adapters_lock);
	return rc;
}
