/*
 * SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 Liav A
 */

#ifndef __SERVER__SIGNAL_HANDLER__H__
#define __SERVER__SIGNAL_HANDLER__H__

#include <signal.h>
#include <stddef.h>

void register_signal_interrupt_handler(volatile sig_atomic_t *flag);

#endif
