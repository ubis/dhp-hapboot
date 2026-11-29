/*
 * Copyright (c) 2026 Jokubas M.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef HAPBOOT_BOOTCTL_H
#define HAPBOOT_BOOTCTL_H

#include <stdbool.h>
#include <stdint.h>

#include "image.h"

/* state word values; the application writes STAY and CONFIRMED */
#define HAPBOOT_STATE_STAY          0xB007057Au
#define HAPBOOT_STATE_CONFIRMED     0xB007C0DEu
#define HAPBOOT_STATE_ATTEMPT(n)    (0xB007A700u | ((n) & 0xFFu))
#define HAPBOOT_STATE_IS_ATTEMPT(v) (((v) & 0xFFFFFF00u) == 0xB007A700u)

/* guard word: set while hapboot reads the application image */
#define HAPBOOT_GUARD_READING 0xB0076AADu

/* why the bootloader is not starting the application */
enum bootctl_hold {
	BOOTCTL_RUNNING        = 0, /* counting down to autoboot */
	BOOTCTL_HOLD_NO_IMAGE  = 1,
	BOOTCTL_HOLD_BAD_IMAGE = 2,
	/* 3: reserved */
	BOOTCTL_HOLD_FAULT    = 4, /* reading the image faulted (ECC) */
	BOOTCTL_HOLD_ATTEMPTS = 5, /* the image failed to confirm too often */
};

/* boot-state notifications (EV_USER FD FE 03 n) */
enum bootctl_nfy {
	BOOTCTL_NFY_CHECKSUM_FAIL = 0,
	/* 1, 2: reserved */
	BOOTCTL_NFY_ATTEMPTS = 3,
	BOOTCTL_NFY_FAULT    = 4,
	/* 5: reserved */
};

struct bootctl_cfg {
	uint32_t autoboot_ms; /* window for a host to connect after reset */
	uint32_t stay_ms;     /* how long a STAY request keeps us here */
	uint32_t idle_ms;     /* connected but silent this long: reset */
	uint32_t can_down_ms; /* CAN down, nothing to boot: reset */
	uint32_t retry_ms;    /* after too many failed attempts, try again */
	uint8_t  max_attempts;
};

struct bootctl_ops {
	uint32_t (*now_ms)(void);
	uint32_t (*ret_get)(int idx);
	void (*ret_set)(int idx, uint32_t val);
	bool (*connected)(void);
	bool (*can_up)(void);
	uint32_t (*last_rx_ms)(void);
	void (*notify)(uint8_t state);
	/* hand over; returns only on the host (tests) */
	void (*jump)(void);
	void (*reset)(void);
};

#define BOOTCTL_RET_STATE 0
#define BOOTCTL_RET_GUARD 1

void bootctl_init(const struct bootctl_cfg *cfg, const struct bootctl_ops *ops);
void bootctl_task(void);

/* image check with the read guard around it */
enum image_status bootctl_check_image(struct image_info *info);

/* bracket any other read of the image (commit, BUILD_CHECKSUM) */
void bootctl_guard(bool reading);

/* the host asked to start the application (PROGRAM_RESET); returns
 * nonzero if there is nothing it may start */
int bootctl_start_requested(void);

void bootctl_disconnected(void);
void bootctl_image_changed(void); /* erase or commit: forget holds */

enum bootctl_hold bootctl_hold(void);
bool              bootctl_staying(void);

/* for tests: the last status found by a check */
enum image_status bootctl_last_status(void);

#endif /* HAPBOOT_BOOTCTL_H */
