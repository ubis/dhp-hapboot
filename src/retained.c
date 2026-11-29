/*
 * Copyright (c) 2026 Jokubas M.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Two words that survive a reset but not a power cut, shared with the
 * application: index 0 is the state word, 1 the guard (bootctl.h).
 *   STM32H7: RTC backup registers BKP31R (state) and BKP30R (guard).
 *   RP2040:  watchdog scratch[0] (state) and scratch[1] (guard).
 */

#include "retained.h"

#include <zephyr/kernel.h>
#include <soc.h>

#if defined(CONFIG_SOC_SERIES_STM32H7X)

void retained_init(void)
{
	/* backup registers: RTC APB clock and backup domain write access */
	RCC->APB4ENR |= RCC_APB4ENR_RTCAPBEN;
	(void)RCC->APB4ENR;
	PWR->CR1 |= PWR_CR1_DBP;

	while (!(PWR->CR1 & PWR_CR1_DBP))
		;
}

static volatile uint32_t *reg(int idx)
{
	return (!idx) ? &RTC->BKP31R : &RTC->BKP30R;
}

#elif defined(CONFIG_SOC_RP2040)

#include <hardware/structs/watchdog.h>

void retained_init(void)
{
}

/* scratch[4..7] belong to the boot ROM */
static volatile uint32_t *reg(int idx)
{
	return &watchdog_hw->scratch[(!idx) ? 0 : 1];
}

#else
#error "no retained words for this SoC"
#endif

uint32_t retained_get(int idx)
{
	return *reg(idx);
}

void retained_set(int idx, uint32_t val)
{
	*reg(idx) = val;
	__DSB();
}
