/*
 * Copyright (c) 2026 Jokubas M.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/* Host test harness: a simulated flash and device around the portable
 * hapboot modules (flashbuf, image, xcp, bootctl). */

#ifndef HAPBOOT_TEST_SIM_H
#define HAPBOOT_TEST_SIM_H

#include <setjmp.h>
#include <stdbool.h>
#include <stdint.h>

#include "flashbuf.h"

enum sim_geom {
	GEOM_H7,
	GEOM_NOR
};

struct sim_flash {
	enum sim_geom geom;
	uint32_t      base, size, unit, erase;
	uint8_t      *mem;
	uint8_t      *torn;       /* per byte: 1 = unreadable (ECC) */
	bool         *programmed; /* per unit: H7 words program once */
	long          ops;        /* write and erase calls so far */
	long          cut_at;     /* power cut on this op (-1: never) */
	unsigned      violations; /* H7 word programmed twice */
	unsigned      out_of_range;
	unsigned      seed;
};

extern struct sim_flash   sim;
extern struct fb_geometry sim_geometry;

/* where a power cut or a read fault jumps: the simulated reset */
extern jmp_buf *sim_reset_env;

void sim_flash_setup(enum sim_geom geom);
void sim_flash_free(void);

/* device */
struct dev_state {
	uint32_t ret[2]; /* retained words, survive dev_reset() */
	uint32_t now;
	bool     jumped;
	int      resets;
	int      notified[8];
	uint8_t  last_nfy;
	uint32_t tx_id; /* last SET_TX_ID taken */
};
extern struct dev_state dev;

void dev_power_on(void); /* clears retained words */
void dev_reset(void);    /* reset: re-init modules, keep retained */
/* run the bootloader loop for ms, stepping 10 ms; returns true if it
 * handed over to the application */
bool dev_run(uint32_t ms);

/* host side: frames to the device, replies queued back */
void host_send(const uint8_t *frame, uint8_t len);
bool host_recv(uint8_t *frame, uint8_t *len);
void host_flush(void);

#endif
