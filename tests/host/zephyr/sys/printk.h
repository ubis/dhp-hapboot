/*
 * Copyright (c) 2026 Jokubas M.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/* printk() for the host tests: quiet unless VERBOSE is set */

#ifndef HAPBOOT_TEST_PRINTK_H
#define HAPBOOT_TEST_PRINTK_H

#include <stdio.h>

extern int test_verbose;

#define printk(...) \
	do { \
		if (test_verbose) { \
			printf(__VA_ARGS__); \
		} \
	} while (0)

#endif /* HAPBOOT_TEST_PRINTK_H */
