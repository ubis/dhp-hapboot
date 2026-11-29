/*
 * Copyright (c) 2026 Jokubas M.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "handover.h"

#include <zephyr/kernel.h>
#include <zephyr/cache.h>
#include <zephyr/storage/flash_map.h>
#include <cmsis_core.h>

#include "xcp.h"

#define APP_LOAD_OFFSET \
	(DT_REG_ADDR(DT_NODELABEL(flash0)) + PARTITION_OFFSET(app_partition))

static FUNC_NORETURN void jump(uint32_t sp, uint32_t pc)
{
	/* main stack, privileged thread mode, as after a reset */
	__asm volatile("msr msp, %0\n"
	               "movs r2, #0\n"
	               "msr control, r2\n"
	               "isb\n"
	               "bx %1\n"
	               :
	               : "r"(sp), "r"(pc)
	               : "r2", "memory");
	CODE_UNREACHABLE;
}

/*
 * Hand the core over as close to reset state as we can: the application
 * builds with CONFIG_INIT_ARCH_HW_AT_BOOT=n and would otherwise inherit
 * enabled and pending interrupts, a running SysTick and enabled caches
 * (it enables the D-cache after it has copied .data, so a cache it finds
 * already on may hold lines it never expects).
 */
FUNC_NORETURN static void handover(uint32_t app_addr)
{
	const uint32_t *vt = (const uint32_t *)app_addr;
	uint32_t        sp = vt[0];
	uint32_t        pc = vt[1];

	xcp_transport_stop();
	k_msleep(5); /* let the console drain */

	__disable_irq();

	SysTick->CTRL = 0;
	SCB->ICSR     = SCB_ICSR_PENDSTCLR_Msk | SCB_ICSR_PENDSVCLR_Msk;

	for (size_t i = 0; i < ARRAY_SIZE(NVIC->ICER); i++) {
		NVIC->ICER[i] = 0xFFFFFFFF;
		NVIC->ICPR[i] = 0xFFFFFFFF;
	}

#if defined(__MPU_PRESENT) && __MPU_PRESENT
	MPU->CTRL = 0;
#endif

#if defined(CONFIG_DCACHE)
	sys_cache_data_disable(); /* cleans first */
#endif
#if defined(CONFIG_ICACHE)
	sys_cache_instr_disable();
#endif

	SCB->VTOR = app_addr;
	__DSB();
	__ISB();

	/* nothing is enabled any more, so this lets no interrupt in; the
	 * application masks with BASEPRI and would never clear PRIMASK itself */
	__enable_irq();

	jump(sp, pc);
}

void handover_start_app(void)
{
	printk("## Booting kernel from flash...\r\n");
	printk("\tImage Name:   Embedded ARM Image\r\n");
	printk("\tImage Type:   " DT_PROP_BY_IDX(DT_PATH(cpus, cpu_0),
	                                         compatible, 0) " Image\r\n");
	printk("\tLoad Address: %08X\r\n", (unsigned)APP_LOAD_OFFSET);
	printk("\tEntry Point:  %08X\r\n", (unsigned)APP_LOAD_OFFSET);
	printk("\tLoading Kernel Image ... OK\r\n");
	printk("OK\r\n\r\nStarting kernel ...\r\n\r\n");
	handover(APP_LOAD_OFFSET);
}
