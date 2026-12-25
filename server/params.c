/*
 * SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 Liav A
 */

#include <errno.h>
#include <getopt.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "common/errno.h"
#include "common/logger.h"
#include "common/prog_opts.h"

#include "server/version.h"

extern int verbose_level;

static void print_usage(const char *prog)
{
	printf("Usage: %s [OPTIONS]\n"
	       "\n"
	       "Options:\n"
	       "  -c, --config FILE                JSON mapping configuration "
	       "file\n"
	       "  -v, --verbose                    Increase verbosity "
	       "(repeatable)\n"
	       "  -V, --version                    Print version and exit\n"
	       "  -h, --help                       Show this help\n"
	       "\n"
	       "Examples:\n"
	       "  %s -c config.ini\n"
	       "  %s --verbose\n"
	       "  %s --version\n",
	    prog, prog, prog, prog);
}

static void print_options(const struct options *opts)
{
	printf("Configuration:\n");
	printf("  config:                    %s\n",
	    opts->config ? opts->config : "(none)");
	printf("  verbose:                   %u\n", opts->verbose);
}

errno_t parse_args(int argc, char **argv, bool *should_exit)
{
	static const struct option long_options[] = {
	    {"config", required_argument, NULL, 'c'},
	    {"verbose", no_argument, NULL, 'v'},
	    {"version", no_argument, NULL, 'V'},
	    {"help", no_argument, NULL, 'h'}, {NULL, 0, NULL, 0}};

	int opt;

	while ((opt = getopt_long(argc, argv, "c:vVh", long_options, NULL)) !=
	       -1) {
		switch (opt) {
		case 'c':
			g_opts.config = optarg;
			break;

		case 'v':
			verbose_level++;
			g_opts.verbose++;
			break;

		case 'V':
			printf(VERSION_STRING "\n", VERSION_PROGRAM_NAME,
			    VERSION_MAJOR_NUM, VERSION_SUBMAJOR_NUM,
			    VERSION_MINOR_NUM);
			*should_exit = true;
			return 0;

		case 'h':
			print_usage(argv[0]);
			*should_exit = true;
			return 0;

		default:
			print_usage(argv[0]);
			*should_exit = true;
			return -EINVAL;
		}
	}

	/* Reject unexpected positional arguments. */
	if (optind < argc) {
		fprintf(stderr, "Unexpected argument: %s\n", argv[optind]);
		print_usage(argv[0]);
		*should_exit = true;
		return -EINVAL;
	}

	LOG_IF(1, print_options(&g_opts));

	*should_exit = false;
	return 0;
}
