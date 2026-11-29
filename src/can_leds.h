/*
 * Copyright (c) 2026 Jokubas M.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef HAPBOOT_CAN_LEDS_H
#define HAPBOOT_CAN_LEDS_H

#ifdef CONFIG_HAPBOOT_CAN_LEDS

void can_activity_led_rx(void);
void can_activity_led_tx(void);
int  can_activity_leds_init(void);

#else

static inline void can_activity_led_rx(void)
{
}

static inline void can_activity_led_tx(void)
{
}

static inline int can_activity_leds_init(void)
{
	return 0;
}

#endif /* CONFIG_HAPBOOT_CAN_LEDS */

#endif /* HAPBOOT_CAN_LEDS_H */
