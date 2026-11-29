/*
 * Copyright (c) 2026 Jokubas M.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * A reset in the middle of an SPI transfer can leave the MCP251XFD wedged,
 * and the driver's init then runs long enough to trip the watchdog. Reset
 * the chip by hand and wait for its oscillator before the driver starts.
 */

#include "can.h"

#include <zephyr/kernel.h>
#include <zephyr/drivers/spi.h>

/* as in the MCP251XFD driver */
#define MCP_SPI_RESET  0x0000
#define MCP_SPI_READ   0x3000
#define MCP_REG_OSC    0x0e00
#define MCP_OSC_OSCRDY BIT(10)

static const struct spi_dt_spec g_spi = SPI_DT_SPEC_GET(
        DT_CHOSEN(zephyr_canbus), SPI_WORD_SET(8) | SPI_TRANSFER_MSB);

static void mcp_reset(void)
{
	uint8_t cmd[2] = { MCP_SPI_RESET >> 8, MCP_SPI_RESET & 0xFF };
	const struct spi_buf     tx_buf = { .buf = cmd, .len = sizeof(cmd) };
	const struct spi_buf_set tx     = { .buffers = &tx_buf, .count = 1 };

	spi_write_dt(&g_spi, &tx);
	k_msleep(5);
}

/* a stopped oscillator only clears on a power cycle: give up after 200 ms */
static bool mcp_osc_ready(void)
{
	uint8_t tx[4] = { (MCP_SPI_READ | MCP_REG_OSC) >> 8,
	                  (MCP_SPI_READ | MCP_REG_OSC) & 0xFF, 0, 0 };
	uint8_t rx[4];
	const struct spi_buf     tx_buf = { .buf = tx, .len = sizeof(tx) };
	const struct spi_buf     rx_buf = { .buf = rx, .len = sizeof(rx) };
	const struct spi_buf_set tx_set = { .buffers = &tx_buf, .count = 1 };
	const struct spi_buf_set rx_set = { .buffers = &rx_buf, .count = 1 };

	for (int i = 0; i < 10; i++) {
		if (!spi_transceive_dt(&g_spi, &tx_set, &rx_set) &&
		    ((rx[2] | (rx[3] << 8)) & MCP_OSC_OSCRDY)) {
			return true;
		}

		k_msleep(20);
	}

	return false;
}

int can_controller_prepare(void)
{
	if (!spi_is_ready_dt(&g_spi)) {
		return -ENODEV;
	}

	mcp_reset();
	return (mcp_osc_ready()) ? 0 : -EIO;
}
