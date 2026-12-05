/*
 * SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 Liav A
 */

#include "server/platform.h"

#include "platform.h"
#include "ufedmd-common/ints.h"
#include "ufedmd-common/macros.h"

#include <asm-generic/errno-base.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

static idx_t get_new_bus_index(struct platform* platform)
{
	idx_t tmp;

	pthread_mutex_lock(&platform->bus_id_counter_mutex);
	tmp = global_bus_id_counter;
	global_bus_id_counter++;
	pthread_mutex_unlock(&platform->bus_id_counter_mutex);

	return tmp;
}

#define GLOBAL_PLATFORM_GET_NEW_BUS_INDEX()                        \
	get_new_bus_index(&g_platform, )

static int nand_bus_compare(const void *a, const void *b, void *udata)
{
	UNUSED(udata);
	const struct nand_bus *ua = a;
	const struct nand_bus *ub = b;
	return strcmp(ua->uniq_name, ub->uniq_name);
}

static uint64_t nand_bus_hash(
    const void *item, uint64_t seed0, uint64_t seed1)
{
	const struct nand_bus *val = item;
	return hashmap_sip(
	    val->uniq_name, strlen(val->uniq_name), seed0, seed1);
}

static void nand_bus_slot_destroy(struct nand_device_bus_slot *bus_slot)
{
	pthread_rwlock_wrlock(&bus_slot->device_lock);
	if (bus_slot->device != NULL)
		free()
	pthread_rwlock_unlock(&bus_slot->device_lock);

	bus_slot->bus = NULL;
	pthread_rwlock_destroy(&bus_slot->device_lock);
}

static void nand_bus_slots_destroy(struct nand_bus *bus, size_t max_idx)
{
	size_t idx;
	for (idx = 0; idx < max_idx; idx++) {
		nand_bus_slot_destroy(bus->slots[idx])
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
			assert(false);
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

static errno_t nand_bus_slot_init(struct nand_bus *bus, idx_t slot_id, struct nand_device_bus_slot **bus_slotp)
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

static errno_t nand_bus_base_init(
    struct nand_bus *bus, nand_bus_type_t bus_type, idx_t bus_num, host_intf_type_t intf_type,
	size_t slots_count)
{
	size_t idx;
	errno_t rc;

	char uniq_name[MAX_NAME_LEN];
	rc = generate_unique_bus_name(uniq_name, sizeof(uniq_name), bus_type,  bus_num);
	if (rc < 0)
		goto exit;

	bus->uniq_name = strdup(uniq_name);
	if (!bus->uniq_name) {
		rc = -ENOMEM;
		goto exit;
	}

	bus->slots_num = slots_count;
	bus->slots =
	    calloc(slots_count, sizeof(struct nand_device_bus_slot *));
	if (bus->slots == NULL) {
		rc = -ENOMEM;
		goto free_name;
	}

	for (idx = 0; idx < slots_count; idx++) {
		rc = nand_bus_slot_init(bus, idx, &bus->slots[idx]);
		if (rc < 0)
			goto free_bus_slots;
	}

	bus->intf_type = intf_type;
	bus->id = GLOBAL_PLATFORM_GET_NEW_BUS_INDEX();

	return 0;
free_bus_slots:
	nand_bus_slots_destroy(bus, idx);
free_name:
	free(bus->uniq_name);
exit:
	return rc;
}

void platform_detach_nand_bus(struct platform *platform, nand_bus_type_t bus_type, idx_t bus_num)
{
	struct nand_bus bus;
	char uniq_name[MAX_NAME_LEN];
	void *hashmap_ret;

	rc = generate_unique_bus_name(uniq_name, sizeof(uniq_name), bus_type,  bus_num);

	/* We cannot fail here. */
	assert(rc != 0);

	bus.uniq_name = uniq_name;

	pthread_rwlock_wrlock(&platform->bus_adapters_lock);

	hashmap_ret =
		(void *)hashmap_delete(platform->bus_adapters, &bus);
	assert(hashmap_ret != NULL);

	pthread_rwlock_unlock(&platform->bus_adapters_lock);
}

errno_t platform_attach_nand_bus(struct platform *platform, 
	nand_bus_type_t bus_type, idx_t bus_num, host_intf_type_t intf_type,
	size_t slots_count);
{
	void *hashmap_ret;
	struct nand_bus bus;
	rc = nand_bus_base_init(&bus, bus_type, bus_num, intf_type, slots_count);
	if (rc < 0)
		goto exit;

	pthread_rwlock_wrlock(&platform->bus_adapters_lock);

	hashmap_ret = (void *)hashmap_set(platform->bus_adapters, &bus);
	if (!hashmap_ret && hashmap_oom(platform->bus_adapters)) {
		rc = -ENOMEM;
	} else if (hashmap_ret) {
		rc = -EEXIST;
	} else {
		rc = 0;
	}

    pthread_rwlock_unlock(&platform->bus_adapters_lock);

	/* We were not able to enlist this object on the hashmap, hence we must
	 * clear it ourselves.
	 */
	if (rc < 0)
		goto destroy_bus;

	return 0;
destroy_bus:
	nand_bus_destroy(&bus);
exit:
	return rc;
}

void platform_base_destroy(struct platform *platform)
{
	hashmap_free(platform->bus_adapters);
	free(platform->name);
	pthread_mutex_destroy(&platform->bus_id_counter_mutex);
	pthread_rwlock_destroy(&platform->bus_adapters_lock);
}

errno_t platform_base_init(
    struct platform *platform, char *name, const struct platform_io_ops *ops)
{
	errno_t rc;

	rc = pthread_rwlock_init(&platform->bus_adapters_lock, NULL);
	if (rc != 0)
		goto exit;

	rc = pthread_mutex_init(&platform->bus_id_counter_mutex, NULL);
	if (rc != 0)
		goto destroy_bus_adapters_lock;

	platform->name = strdup(name);
	if (!platform->name) {
		rc = -ENOMEM;
		goto destroy_bus_id_counter_lock;
	}

	platform->bus_adapters = hashmap_new(sizeof(struct nand_bus), 1,
		0, 0, nand_bus_hash, nand_bus_compare, nand_bus_destroy, NULL);
	if (!platform->bus_adapters) {
		rc = -ENOMEM;
		goto free_name;
	}

	platform->io_ops = ops;
	return 0;

free_name:
	free(platform->name);
destroy_bus_id_counter_lock:
	pthread_mutex_destroy(&platform->bus_id_counter_mutex);
destroy_bus_adapters_lock:
	pthread_rwlock_destroy(&platform->bus_adapters_lock);
exit:
	return rc;
}

void nand_device_base_destroy(struct nand_device *device)
{
	free(device->vendor_name);
	free(device->chip_name);

	pthread_mutex_destroy(&device->token.mutex);
}

errno_t nand_device_base_init(struct nand_device *device, 
    char *bus_name, char *chip_name, char *vendor_name, size_t pages_count, 
    size_t eraseblocks_count, size_t page_data_size , size_t page_oob_size, 
    size_t pages_per_block, nand_device_intf_bus_type_t bus_type, 
	nand_device_parallel_spec_type_t parallel_spec_type)
{
	errno_t rc;

	/* This is the only strict requirement. Any NAND chip I've seen or
	 * searched for had either 512 bytes per page (old NAND chips) or a
	 * multiply of it (2048, 4096, etc).
	 */
	if ((page_data_size % 512) != 0)
		return -EINVAL;

	if (addition_size_t_would_overflow(page_data_size, page_oob_size))
		return -EINVAL;

	if (multiplication_size_t_would_overflow(page_data_size, pages_per_block))
		return -EINVAL;

	if (multiplication_size_t_would_overflow(page_data_size + page_oob_size, pages_per_block))
		return -EINVAL;

	if (multiplication_u64_would_overflow((page_data_size + page_oob_size) * pages_per_block, eraseblocks_count))
		return -EINVAL;

	device->chip_name = strdup(chip_name);
	if (!device->chip_name) {
		rc = -ENOMEM;
		goto exit;
	}

	device->vendor_name = strdup(vendor_name);
	if (!device->vendor_name) {
		rc = -ENOMEM;
		goto free_chip_name;
	}

	/* General geometry details */
	device->pages_count = pages_count;
	device->eraseblocks_count = eraseblocks_count;
	device->page_oob_size = page_oob_size;

	/* Geometry details, OOB included */
	device->total_page_size = page_data_size + page_oob_size;
	device->total_eraseblock_size = (page_data_size + page_oob_size) * pages_per_block;
	device->total_size = (uint64_t)device->total_eraseblock_size * (uint64_t)eraseblocks_count;

	/* Geometry details, OOB NOT included */
	device->eraseblock_data_size = page_data_size * pages_per_block;
	device->page_data_size = page_data_size;
	device->total_data_size = (uint64_t)page_data_size * (uint64_t)pages_per_block * (uint64_t)eraseblocks_count;

	device->bus_type = bus_type;

	if (device->bus_type == NAND_DEVICE_INTF_BUS_TYPE_PARALLEL)
		device->parallel_spec_type = parallel_spec_type;

	pthread_mutex_init(&device->token.mutex, NULL);
	return 0;

free_chip_name:
	free(device->chip_name);
exit:
	return rc;
}
