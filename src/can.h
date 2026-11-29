/*
 * Copyright (c) 2026 Jokubas M.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef HAPBOOT_CAN_H
#define HAPBOOT_CAN_H

#include <stdint.h>
#include <stdbool.h>

/* ids: bit 31 set for a 29-bit id */
void can_set_rx_id(uint32_t rx_id);
void can_set_tx_id(uint32_t tx_id);
int  can_transmit(const uint8_t *buffer, uint8_t size);
int  can_receive(uint8_t *buffer, uint8_t size);
int  can_init(void);
void can_shutdown(void);

/* brings the controller to a state its driver can start from */
#ifdef CONFIG_HAPBOOT_CAN_PREPARE
int can_controller_prepare(void);
#else
static inline int can_controller_prepare(void)
{
	return 0;
}
#endif

#endif /* HAPBOOT_CAN_H */
