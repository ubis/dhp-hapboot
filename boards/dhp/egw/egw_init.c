/*
 * Copyright (c) 2026 Jokubas M.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/drivers/pwm.h>
#include <zephyr/init.h>
#include <zephyr/sys/printk.h>

/* PWM clock output for the MCP2518FD's OSC1 (GPIO20, slice 2, channel A).
 * 125 MHz / 4 = 31.25 MHz, high 2 cycles and low 2: a 32 ns period with
 * 16 ns phases and no jitter. Must match osc-freq in egw.dts. */
#define CAN_CLK_PWM_CH     4
#define CAN_CLK_PERIOD_CYC 4
#define CAN_CLK_PULSE_CYC  2

#define CAN_CLK_SRC_HZ DT_PROP(DT_NODELABEL(clk_sys), clock_frequency)
#define CAN_CLK_DIV \
	(DT_PROP_OR(DT_NODELABEL(pwm), divider_int_2, 1) * CAN_CLK_PERIOD_CYC)

BUILD_ASSERT(DT_PROP_OR(DT_NODELABEL(pwm), divider_frac_2, 0) == 0,
             "a fractional PWM divider puts jitter on OSC1");
BUILD_ASSERT(CAN_CLK_SRC_HZ % CAN_CLK_DIV == 0,
             "the PWM source clock does not divide exactly into the CAN clock");
BUILD_ASSERT(CAN_CLK_SRC_HZ / CAN_CLK_DIV ==
                     DT_PROP(DT_NODELABEL(can0), osc_freq),
             "osc-freq in egw.dts does not match the PWM clock");

static int egw_can_clock_init(void)
{
	const struct device *pwm = DEVICE_DT_GET(DT_NODELABEL(pwm));
	uint64_t             cycles_per_sec;

	if (!device_is_ready(pwm)) {
		printk("PWM device not ready\r\n");
		return -ENODEV;
	}

	if (pwm_set_cycles(pwm, CAN_CLK_PWM_CH, CAN_CLK_PERIOD_CYC,
	                   CAN_CLK_PULSE_CYC, 0)) {
		printk("Failed to start CAN clock\r\n");
		return -EIO;
	}

	if (!pwm_get_cycles_per_sec(pwm, CAN_CLK_PWM_CH, &cycles_per_sec)) {
		uint64_t clk_freq = cycles_per_sec / CAN_CLK_PERIOD_CYC;

		printk("CAN clock: %lld kHz\r\n", clk_freq / 1000);
	}

	return 0;
}
SYS_INIT(egw_can_clock_init, POST_KERNEL, 55);
