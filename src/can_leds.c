/*
 * Copyright (c) 2026 Jokubas M.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * CAN RX/TX activity LEDs: a frame flips the LED away from its idle level
 * for blink-period-ms, then holds it at idle as long again; frames that
 * arrive meanwhile give one more blink after that.
 */

#include "can_leds.h"

#include <zephyr/drivers/gpio.h>
#include <zephyr/kernel.h>

#define LEDS_NODE DT_PATH(can_activity_leds)

struct can_led {
	struct gpio_dt_spec     gpio;
	uint32_t                blink_ms;
	bool                    idle_state;
	struct k_work_delayable work;
	bool                    busy; /* in a blink or the gap after it */
	bool                    flipped;
	bool                    again; /* activity during the blink */
};

#define CAN_LED(node) \
	{ \
		.gpio       = GPIO_DT_SPEC_GET(node, gpios), \
		.blink_ms   = DT_PROP(node, blink_period_ms), \
		.idle_state = DT_PROP(node, idle_state), \
	},

static struct can_led g_leds[] = { DT_FOREACH_CHILD(LEDS_NODE, CAN_LED) };

#define RX_LED (&g_leds[DT_NODE_CHILD_IDX(DT_CHILD(LEDS_NODE, rx_led))])
#define TX_LED (&g_leds[DT_NODE_CHILD_IDX(DT_CHILD(LEDS_NODE, tx_led))])

static void blink_start(struct can_led *led)
{
	led->busy    = true;
	led->again   = false;
	led->flipped = true;
	gpio_pin_set_dt(&led->gpio, !led->idle_state);
	k_work_schedule(&led->work, K_MSEC(led->blink_ms));
}

static void blink_step(struct k_work *work)
{
	struct can_led *led = CONTAINER_OF(k_work_delayable_from_work(work),
	                                   struct can_led, work);

	if (led->flipped) {
		led->flipped = false;
		gpio_pin_set_dt(&led->gpio, led->idle_state);
		k_work_schedule(&led->work, K_MSEC(led->blink_ms));
		return;
	}

	if (led->again) {
		blink_start(led);
		return;
	}

	led->busy = false;
}

static void activity(struct can_led *led)
{
	if (led->busy) {
		led->again = true;
		return;
	}

	blink_start(led);
}

void can_activity_led_rx(void)
{
	activity(RX_LED);
}

void can_activity_led_tx(void)
{
	activity(TX_LED);
}

int can_activity_leds_init(void)
{
	for (size_t i = 0; i < ARRAY_SIZE(g_leds); i++) {
		struct can_led *led = &g_leds[i];
		int             ret;

		if (!gpio_is_ready_dt(&led->gpio)) {
			printk("CAN LED GPIO not ready\r\n");
			return -ENODEV;
		}

		ret = gpio_pin_configure_dt(
		        &led->gpio, (led->idle_state) ? GPIO_OUTPUT_ACTIVE :
		                                        GPIO_OUTPUT_INACTIVE);
		if (ret) {
			return ret;
		}

		k_work_init_delayable(&led->work, blink_step);
	}

	printk("CAN activity LEDs initialized\r\n");
	return 0;
}
