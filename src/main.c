/*
 *		      HAP-Bootoader, based on OpenBLT
 *
 *	@author		Jokubas Maciulaitis (ubis)
 *	@file		main.c
 *	@date		2019 04 19
 */

#include <string.h>
#include <boot.h>
#include <can.h>
#include <xcp.h>
#include <com.h>
#include <timer.h>
#include <nvm.h>
#include <flash.h>
#include <backdoor.h>
#include <libopencm3/stm32/rcc.h>
#include <libopencm3/stm32/flash.h>
#include <libopencm3/stm32/pwr.h>
#include <libopencm3/stm32/f1/bkp.h>
#include <libopencm3/stm32/gpio.h>
#include <libopencm3/stm32/usart.h>
#include <libopencm3/stm32/crc.h>
#include <libopencm3/stm32/iwdg.h>

#include "protodef.h"
#include "image.h"

// unique stm32f1 id 96bit
#define U_ID_1 (*((unsigned int *) 0x1FFFF7E8))
#define U_ID_LEN 12

#define WATCHDOG_PERIOD_MS 5000

#define PLL_MUL (BOOT_CPU_SYSTEM_SPEED_KHZ / BOOT_CPU_XTAL_SPEED_KHZ)

_Static_assert(PLL_MUL * BOOT_CPU_XTAL_SPEED_KHZ == BOOT_CPU_SYSTEM_SPEED_KHZ &&
	       PLL_MUL >= 2 && PLL_MUL <= 16 && BOOT_CPU_SYSTEM_SPEED_KHZ <= 72000,
	       "system speed must be 2-16 times the crystal, at most 72 MHz");

// stay request from the application
#define HAPBOOT_STATE_STAY 0xB007057Au
#define STAY_WINDOW_MS 60000

#define XCP_CMD_USER 0xF1
#define XCP_USER_SET_TX_ID 0x01
#define XCP_USER_GET_INFO 0x03
#define HAPBOOT_PROTOCOL 1

uint8_t __attribute__((used, section(".boot_version"))) g_boot_version[4] = {
	HAPBOOT_VERSION_MAJOR,
	HAPBOOT_VERSION_MINOR,
	HAPBOOT_VERSION_PATCH
};

uint8_t __attribute__((used, section(".boot_date"))) g_boot_date[8] = {
	HAPBOOT_VERSION_DATE
};

static void cpu_init(void)
{
	// HSE x PLL_MUL; AHB and APB2 undivided as after reset, APB1 halved as
	// OpenBLT's CAN timing expects
	rcc_osc_on(RCC_HSE);
	rcc_wait_for_osc_ready(RCC_HSE);
	rcc_set_ppre1(RCC_CFGR_PPRE_DIV2);
	flash_set_ws(BOOT_CPU_SYSTEM_SPEED_KHZ > 48000 ? FLASH_ACR_LATENCY_2WS :
		     BOOT_CPU_SYSTEM_SPEED_KHZ > 24000 ? FLASH_ACR_LATENCY_1WS :
		     FLASH_ACR_LATENCY_0WS);
	rcc_set_pll_multiplication_factor(PLL_MUL - 2);
	rcc_set_pll_source(RCC_CFGR_PLLSRC_HSE_CLK);
	rcc_osc_on(RCC_PLL);
	rcc_wait_for_osc_ready(RCC_PLL);
	rcc_set_sysclk_source(RCC_CFGR_SW_SYSCLKSEL_PLLCLK);
	rcc_ahb_frequency = BOOT_CPU_SYSTEM_SPEED_KHZ * 1000;
	rcc_apb1_frequency = BOOT_CPU_SYSTEM_SPEED_KHZ * 500;
	rcc_apb2_frequency = BOOT_CPU_SYSTEM_SPEED_KHZ * 1000;

	rcc_periph_clock_enable(RCC_AFIO);
	rcc_periph_clock_enable(RCC_USART1);
	rcc_periph_clock_enable(RCC_CAN1);
	rcc_periph_clock_enable(RCC_GPIOA);

	// other pins keep their reset state

	// UART TX
	gpio_set_mode(GPIOA, GPIO_MODE_OUTPUT_50_MHZ,
		      GPIO_CNF_OUTPUT_ALTFN_PUSHPULL, GPIO9);
	// UART RX
	gpio_set_mode(GPIOA, GPIO_MODE_INPUT, GPIO_CNF_INPUT_FLOAT, GPIO10);

	// CAN RX
	gpio_set_mode(GPIOA, GPIO_MODE_INPUT, GPIO_CNF_INPUT_FLOAT, GPIO11);

	// CAN TX
	gpio_set_mode(GPIOA, GPIO_MODE_OUTPUT_50_MHZ,
		      GPIO_CNF_OUTPUT_ALTFN_PUSHPULL, GPIO12);

	// Setup USART
	usart_set_baudrate(USART1, BOOT_CONSOLE_UART_BAUDRATE);
	usart_set_databits(USART1, BOOT_CONSOLE_UART_DATA_BITS);
	usart_set_stopbits(USART1, BOOT_CONSOLE_UART_STOP_BITS);
	usart_set_mode(USART1, USART_MODE_TX);
	usart_set_parity(USART1, USART_PARITY_NONE);
	usart_set_flow_control(USART1, USART_FLOWCONTROL_NONE);

	usart_enable(USART1);

	// Setup Watchdog
	rcc_osc_on(RCC_LSI);
	rcc_wait_for_osc_ready(RCC_LSI);

	iwdg_set_period_ms(WATCHDOG_PERIOD_MS);
	iwdg_start();
}

static unsigned short calc_crc16(const unsigned char *addr, size_t len)
{
	const unsigned short mask = 0x8000;
	const unsigned short poly = 0x1021;
	unsigned short crc = 0xFFFF;
	char i;

	while (len--) {
		crc ^= (*addr++) << 8;
		for (i = 0; i < 8; ++i) {
			if ((crc & mask) != 0) {
				crc = (crc << 1) ^ poly;
			} else {
				crc = (crc << 1);
			}
		}
	}

	return crc;
}

static void set_up_header(unsigned short *addr, unsigned char *ext)
{
	header_t g_header;

	// generate address from uid
	*addr = calc_crc16((const unsigned char *)&U_ID_1, U_ID_LEN);
	*ext = U_ID_1 & 0xFF;

	// set up can rx header
	g_header.mode = MODE_BOOT;
	g_header.reserved = 0;
	g_header.address = *addr;
	g_header.uid_part = *ext;
	g_header.identifier = ID_29_BIT;
	CanSetRxMsgId(g_header.id);

	// set can tx header
	CanSetTxMsgId(g_header.id);
}

static void send_boot_init(void)
{
	unsigned char buffer[3];

	buffer[0] = XCP_PID_EV;
	buffer[1] = XCP_EV_USER;
	buffer[2] = XCP_EV_USER_BOOT_ALIVE;

	CanTransmitPacket(&buffer[0], sizeof(buffer) / sizeof(buffer[0]));
}

void CpuStartUserProgramStateHook(unsigned int state)
{
	unsigned char buffer[4];

	buffer[0] = XCP_PID_EV;
	buffer[1] = XCP_EV_USER;
	buffer[2] = XCP_EV_USER_BOOT_HOLD;
	buffer[3] = BOOT_FAIL_START;

	switch (state) {
	case BLT_STATE_CHECKSUM_FAIL:
		buffer[3] = BOOT_FAIL_CHECKSUM;
		break;
	case BLT_STATE_START_HOOK_FAIL:
		buffer[3] = BOOT_FAIL_PRE_START;
		break;
	}

	// send boot fail notification
	CanTransmitPacket(&buffer[0], sizeof(buffer) / sizeof(buffer[0]));
}

unsigned char CpuUserProgramStartHook(void)
{
	unsigned char buffer[3];

	buffer[0] = XCP_PID_EV;
	buffer[1] = XCP_EV_USER;
	buffer[2] = XCP_EV_USER_BOOT_START;

	// send prepare run application
	CanTransmitPacket(&buffer[0], sizeof(buffer) / sizeof(buffer[0]));
	return 1;
}

blt_bool NvmWriteChecksumHook(void)
{
	// older loaders boot by this checksum
	return FlashWriteChecksum();
}

blt_bool NvmVerifyChecksumHook(void)
{
	const uint8_t *base = (const uint8_t *)NvmGetUserProgBaseAddress();
	uint32_t max_len = FLASH_BASE + BOOT_NVM_SIZE_KB * 1024 - (uint32_t)base;

	switch (image_check(base, max_len)) {
	case IMAGE_LEGACY:
		return FlashVerifyChecksum();
	case IMAGE_OK:
		return BLT_TRUE;
	default:
		return BLT_FALSE;
	}
}

blt_int32u XcpComputeCrc32Hook(blt_int32u address, blt_int32u length)
{
	return crc32_ieee((const uint8_t *)address, length);
}

// USER_CMD SET_TX_ID (bit 31: 29-bit id) and GET_INFO page 0
blt_bool XcpPacketReceivedHook(blt_int8u *data, blt_int8u len)
{
	blt_int8u res[8] = { XCP_PID_RES };
	blt_int8u res_len = 1;

	if (data[0] != XCP_CMD_USER || XcpIsConnected() == BLT_FALSE) {
		return BLT_FALSE;
	}

	if (len >= 6 && data[1] == XCP_USER_SET_TX_ID) {
		// answered on the new id
		CanSetTxMsgId(data[2] | (data[3] << 8) | (data[4] << 16) |
			      ((blt_int32u)data[5] << 24));
	} else if (len >= 2 && data[1] == XCP_USER_GET_INFO &&
		   (len < 3 || data[2] == 0)) {
		res[1] = 0;
		res[2] = HAPBOOT_VERSION_MAJOR;
		res[3] = HAPBOOT_VERSION_MINOR;
		res[4] = HAPBOOT_VERSION_PATCH;
		res[5] = HAPBOOT_VERSION_YYMM & 0xFF;
		res[6] = HAPBOOT_VERSION_YYMM >> 8;
		res[7] = HAPBOOT_PROTOCOL;
		res_len = 8;
	} else {
		res[0] = XCP_PID_ERR;
		res[1] = XCP_ERR_OUT_OF_RANGE;
		res_len = 2;
	}

	ComTransmitPacket(res, res_len);
	return BLT_TRUE;
}

// BKP_DR1/DR2 survive a reset, not a power cut
static int take_stay_request(void)
{
	unsigned int state;

	rcc_periph_clock_enable(RCC_PWR);
	rcc_periph_clock_enable(RCC_BKP);

	state = (BKP_DR1 & 0xFFFF) | ((BKP_DR2 & 0xFFFF) << 16);
	if (state == HAPBOOT_STATE_STAY) {
		pwr_disable_backup_domain_write_protect();
		BKP_DR1 = 0;
		BKP_DR2 = 0;
		pwr_enable_backup_domain_write_protect();
	}

	rcc_periph_clock_disable(RCC_BKP);
	rcc_periph_clock_disable(RCC_PWR);

	return state == HAPBOOT_STATE_STAY;
}

static void countdown(unsigned int elapsed_ms, unsigned int window_ms)
{
	static unsigned int next_ms;

	if (elapsed_ms >= window_ms || XcpIsConnected() == BLT_TRUE ||
	    elapsed_ms < next_ms) {
		return;
	}

	ee_printf("\rAutoboot in %u seconds...",
		  (window_ms - elapsed_ms + 999) / 1000);
	next_ms += 1000;
}

void CopInitHook(void)
{
	/* */
}

void CopServiceHook(void)
{
	iwdg_reset();
}

int main(void)
{
	unsigned short dev_addr;
	unsigned char ext_part;
	unsigned int window_ms = BOOT_BACKDOOR_ENTRY_TIMEOUT_MS;
	unsigned int start;

	// configure clock and peripherals
	cpu_init();

	// set up CAN tx/rx header
	set_up_header(&dev_addr, &ext_part);

	// initialize the bootloader
	BootInit();

	if (take_stay_request()) {
		window_ms = STAY_WINDOW_MS;
		BackDoorExtend(STAY_WINDOW_MS - BOOT_BACKDOOR_ENTRY_TIMEOUT_MS);
		ee_printf("Staying in bootloader on request\r\n");
	}

	ee_printf("\r\n");
	ee_printf("Address: %02X%04X\r\n", ext_part, dev_addr);
	ee_printf("Sending boot init command...\r\n\r\n");
	send_boot_init();

	start = TimerGet();
	while (1) {
		// run boot task
		BootTask();
		countdown(TimerGet() - start, window_ms);
	}

	return 0;
}
