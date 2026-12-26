/*
 * SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 Liav A
 */

#ifndef COMMON__LOCKING__H
#define COMMON__LOCKING__H

#include <pthread.h>

#include "ufedmd-common/macros.h"

#define ASSERT_RWLOCK_IS_NOT_ACQUIRED_EXCLUSIVELY(__lockp)                     \
	do {                                                                   \
		int __lock_ret = pthread_rwlock_trywrlock(__lockp);            \
		VERIFY(__lock_ret != 0);                                       \
	} while (0)

#endif
