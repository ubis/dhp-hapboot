/*
 * Copyright (c) 2026 Jokubas M.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/* hapboot_info (main.c) right after the vector table */
. = 0x400;
KEEP(*(.hapboot_info))
