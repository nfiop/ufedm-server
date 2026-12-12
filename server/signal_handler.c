/*
 * SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 Liav A
 */

#include "server/signal_handler.h"
#include "common/logger.h"

#include "ufedmd-common/macros.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

static volatile sig_atomic_t *s_flag;

#ifdef _WIN32
BOOL WINAPI console_handler(DWORD signal)
{
	if (signal == CTRL_C_EVENT) {
		LOG_REGULAR("\nCaught Ctrl+C!\n");
		*s_flag = 1;
		return TRUE; // Signal handled
	}

	return FALSE;
}
#else
static void handle_sigint(int sig)
{
	UNUSED(sig);
	LOG_REGULAR("\nCaught Ctrl+C!\n");
	*s_flag = 1;
}
#endif

void register_signal_interrupt_handler(volatile sig_atomic_t *flag)
{
	s_flag = flag;
#ifdef _WIN32
	SetConsoleCtrlHandler(console_handler, TRUE);
#else
	struct sigaction sa = {0};

	sa.sa_handler = handle_sigint;
	sigemptyset(&sa.sa_mask);
	sa.sa_flags = 0;

	sigaction(SIGINT, &sa, NULL);
#endif
}
