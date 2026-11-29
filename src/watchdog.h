/*
 * Copyright (c) 2026 Jokubas M.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef HAPBOOT_WATCHDOG_H
#define HAPBOOT_WATCHDOG_H

int  watchdog_init(void);
void watchdog_feed(void);

#endif // HAPBOOT_WATCHDOG_H
