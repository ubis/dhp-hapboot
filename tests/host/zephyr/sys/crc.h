/*
 * Copyright (c) 2026 Jokubas M.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/* crc.h for the host tests: what Zephyr's subsys/crc/crc32_sw.c needs */

#ifndef HAPBOOT_TEST_CRC_H
#define HAPBOOT_TEST_CRC_H

#include <stddef.h>
#include <stdint.h>

/* the system headers may define __weak for something else */
#undef __weak
#define __weak

uint32_t crc32_ieee_update(uint32_t crc, const uint8_t *data, size_t len);
uint32_t crc32_ieee(const uint8_t *data, size_t len);

#endif /* HAPBOOT_TEST_CRC_H */
