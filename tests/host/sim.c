/*
 * Copyright (c) 2026 Jokubas M.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "sim.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bootctl.h"
#include "image.h"
#include "xcp.h"

int              test_verbose;
struct sim_flash sim;
jmp_buf         *sim_reset_env;
struct dev_state dev;

static bool     reset_requested;
static uint32_t last_rx;

void watchdog_feed(void)
{
}

static unsigned rnd(void)
{
	/* xorshift32: the LCG's low bits repeat across nearby seeds */
	uint32_t x = sim.seed ? sim.seed : 1;

	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	sim.seed = x;
	return (x >> 8) & 0x7FFF;
}

static void fault(void)
{
	if (sim_reset_env) {
		longjmp(*sim_reset_env, 2);
	}
	fprintf(stderr, "read fault with no reset handler\n");
	abort();
}

static bool in_range(uint32_t addr, uint32_t len)
{
	if (addr < sim.base || addr - sim.base > sim.size ||
	    len > sim.size - (addr - sim.base)) {
		sim.out_of_range++;
		return false;
	}
	return true;
}

int app_flash_read(uint32_t addr, void *buf, uint32_t len)
{
	if (!in_range(addr, len)) {
		return -1;
	}
	uint32_t off = addr - sim.base;

	if (sim.geom == GEOM_H7) {
		for (uint32_t i = 0; i < len; i++) {
			if (sim.torn[off + i]) {
				fault();
			}
		}
	}
	memcpy(buf, &sim.mem[off], len);
	return 0;
}

static void cut(void)
{
	if (sim_reset_env) {
		longjmp(*sim_reset_env, 1);
	}
	abort();
}

int app_flash_write(uint32_t addr, const void *buf, uint32_t len)
{
	const uint8_t *d = buf;
	uint32_t       off;
	long           op = sim.ops++;

	if (!in_range(addr, len)) {
		return -1;
	}
	off = addr - sim.base;
	if (off % sim.unit || len % sim.unit) {
		sim.violations++;
		return -1;
	}

	uint32_t units   = len / sim.unit;
	uint32_t upto    = units;
	bool     cutting = op == sim.cut_at;

	if (cutting) {
		upto = rnd() % units; /* units fully written before the cut */
	}

	for (uint32_t u = 0; u < upto; u++) {
		uint32_t o = off + u * sim.unit;

		if (sim.geom == GEOM_H7) {
			if (sim.programmed[o / sim.unit]) {
				sim.violations++;
			}
			sim.programmed[o / sim.unit] = true;
			memcpy(&sim.mem[o], &d[u * sim.unit], sim.unit);
		} else {
			for (uint32_t i = 0; i < sim.unit; i++) {
				sim.mem[o + i] &= d[u * sim.unit + i];
			}
		}
	}

	if (cutting) {
		uint32_t o = off + upto * sim.unit;

		if (sim.geom == GEOM_H7) {
			/* a word half programmed: unreadable from now on */
			for (uint32_t i = 0; i < sim.unit; i++) {
				sim.mem[o + i]  = (uint8_t)rnd();
				sim.torn[o + i] = 1;
			}
			sim.programmed[o / sim.unit] = true;
		} else {
			/* some bits of this byte cleared, not all */
			sim.mem[o] &= (uint8_t)(d[upto * sim.unit] | rnd());
		}
		cut();
	}
	return 0;
}

int app_flash_erase(uint32_t addr, uint32_t len)
{
	uint32_t off;
	long     op = sim.ops++;

	if (!in_range(addr, len)) {
		return -1;
	}
	off = addr - sim.base;
	if (off % sim.erase || len % sim.erase) {
		sim.violations++;
		return -1;
	}

	if (op == sim.cut_at) {
		/* some units erased, some not, in no order; on H7 one more
		 * left unreadable */
		uint32_t units = len / sim.unit;

		for (uint32_t u = 0; u < units; u++) {
			if (rnd() & 1) {
				uint32_t o = off + u * sim.unit;

				memset(&sim.mem[o], 0xFF, sim.unit);
				memset(&sim.torn[o], 0, sim.unit);
				sim.programmed[o / sim.unit] = false;
			}
		}
		if (sim.geom == GEOM_H7) {
			uint32_t o = off + (rnd() % units) * sim.unit;

			memset(&sim.torn[o], 1, sim.unit);
		}
		cut();
	}

	memset(&sim.mem[off], 0xFF, len);
	memset(&sim.torn[off], 0, len);
	for (uint32_t u = 0; u < len / sim.unit; u++) {
		sim.programmed[off / sim.unit + u] = false;
	}
	return 0;
}

struct fb_geometry sim_geometry;

void sim_flash_setup(enum sim_geom geom)
{
	sim_flash_free();
	memset(&sim, 0, sizeof(sim));
	sim.geom = geom;
	if (geom == GEOM_H7) {
		sim.base  = 0x08020000;
		sim.size  = 0xE0000;
		sim.unit  = 32;
		sim.erase = 0x20000;
	} else {
		sim.base  = 0x10010000;
		sim.size  = 0x40000;
		sim.unit  = 1;
		sim.erase = 0x1000;
	}
	sim.mem        = malloc(sim.size);
	sim.torn       = calloc(sim.size, 1);
	sim.programmed = calloc(sim.size / sim.unit, sizeof(bool));
	memset(sim.mem, 0xFF, sim.size);
	sim.cut_at = -1;
	sim.seed   = 1;

	sim_geometry.base       = sim.base;
	sim_geometry.size       = sim.size;
	sim_geometry.write_unit = sim.unit;
	sim_geometry.erase_size = sim.erase;
	sim_geometry.nor        = geom == GEOM_NOR;
}

void sim_flash_free(void)
{
	free(sim.mem);
	free(sim.torn);
	free(sim.programmed);
	sim.mem        = NULL;
	sim.torn       = NULL;
	sim.programmed = NULL;
}

/* ---- device ---- */

#define RXQ 256
static uint8_t  rxq[RXQ][8];
static uint8_t  rxq_len[RXQ];
static unsigned rxq_head, rxq_tail;

void xcp_transport_send(const uint8_t *buffer, uint8_t size)
{
	if (rxq_head - rxq_tail >= RXQ) {
		return;
	}
	memcpy(rxq[rxq_head % RXQ], buffer, size);
	rxq_len[rxq_head % RXQ] = (uint8_t)size;
	rxq_head++;
}

int xcp_transport_set_tx_id(uint32_t tx_id)
{
	uint32_t max = (tx_id >> 31) ? 0x1FFFFFFFu : 0x7FFu;

	if ((tx_id & ~(1u << 31)) > max) {
		return -EINVAL;
	}

	dev.tx_id = tx_id;
	return 0;
}

void host_send(const uint8_t *frame, uint8_t len)
{
	last_rx = dev.now;
	xcp_recv_packet(frame, len);
}

bool host_recv(uint8_t *frame, uint8_t *len)
{
	if (rxq_head == rxq_tail) {
		return false;
	}
	memcpy(frame, rxq[rxq_tail % RXQ], 8);
	*len = rxq_len[rxq_tail % RXQ];
	rxq_tail++;
	return true;
}

void host_flush(void)
{
	rxq_tail = rxq_head;
}

static uint32_t op_now(void)
{
	return dev.now;
}
static uint32_t op_ret_get(int idx)
{
	return dev.ret[idx];
}
static void op_ret_set(int idx, uint32_t v)
{
	dev.ret[idx] = v;
}
static bool op_connected(void)
{
	return xcp_connected();
}
bool        sim_can_up = true;
static bool op_can_up(void)
{
	return sim_can_up;
}
static uint32_t op_last_rx(void)
{
	return last_rx;
}
static void op_notify(uint8_t st)
{
	dev.last_nfy = st;
	if (st < 8) {
		dev.notified[st]++;
	}
}
static void op_jump(void)
{
	dev.jumped = true;
}
static void op_reset(void)
{
	reset_requested = true;
}

static const struct bootctl_cfg cfg = {
	.autoboot_ms  = 5000,
	.stay_ms      = 60000,
	.idle_ms      = 60000,
	.can_down_ms  = 30000,
	.retry_ms     = 1800000,
	.max_attempts = 3,
};

static const struct bootctl_ops ops = {
	.now_ms     = op_now,
	.ret_get    = op_ret_get,
	.ret_set    = op_ret_set,
	.connected  = op_connected,
	.can_up     = op_can_up,
	.last_rx_ms = op_last_rx,
	.notify     = op_notify,
	.jump       = op_jump,
	.reset      = op_reset,
};

void dev_reset(void)
{
	dev.now    = 0;
	dev.jumped = false;
	dev.resets++;
	reset_requested = false;
	last_rx         = 0;
	memset(dev.notified, 0, sizeof(dev.notified));
	host_flush();
	fb_init(&sim_geometry);
	xcp_init();
	bootctl_init(&cfg, &ops);
}

void dev_power_on(void)
{
	dev.ret[0] = 0;
	dev.ret[1] = 0;
	dev.resets = 0;
	dev_reset();
}

bool dev_run(uint32_t ms)
{
	for (uint32_t t = 0; t < ms; t += 10) {
		dev.now += 10;
		bootctl_task();
		if (dev.jumped || reset_requested) {
			break;
		}
	}
	return dev.jumped;
}

bool dev_reset_requested(void)
{
	return reset_requested;
}
