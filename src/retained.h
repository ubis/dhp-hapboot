/*
 * Copyright (c) 2026 Jokubas M.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef HAPBOOT_RETAINED_H
#define HAPBOOT_RETAINED_H

#include <stdint.h>

/* two words that survive a reset (retained.c) */
void     retained_init(void);
uint32_t retained_get(int idx);
void     retained_set(int idx, uint32_t val);

#endif /* HAPBOOT_RETAINED_H */
