/*
 * Copyright (c) 2026 Jokubas M.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * When to start the application, and when not to.
 *
 * - After a reset a host has autoboot_ms to connect, then the checked
 *   image starts.
 * - HAPBOOT_STATE_STAY from the application makes it wait stay_ms.
 * - An image stamped HAPBOOT_FLAG_CONFIRMS gets max_attempts boots to
 *   write HAPBOOT_STATE_CONFIRMED, then it holds and retries every
 *   retry_ms.
 * - A fault while reading the image leaves the guard word set: the image
 *   is not read again for retry_ms, or until it is replaced.
 * - With CAN down and nothing to boot, reset every can_down_ms; with CAN
 *   down and no attempts left, boot the application anyway.
 * - A connected host silent for idle_ms gets a reset.
 */

#include "bootctl.h"

#include <zephyr/sys/printk.h>

#include "flashbuf.h"

static const struct bootctl_cfg *cfg;
static const struct bootctl_ops *ops;

static enum bootctl_hold hold;
static enum image_status last_status;
static uint8_t           attempts;
static bool              fault_seen;
static bool              staying;
static uint32_t          stay_until;
static uint32_t          autoboot_at;
static uint32_t          retry_at;
static uint32_t          next_print;

void bootctl_init(const struct bootctl_cfg *c, const struct bootctl_ops *o)
{
	uint32_t state, guard, now;

	cfg = c;
	ops = o;

	hold        = BOOTCTL_RUNNING;
	last_status = IMAGE_NONE;
	attempts    = 0;
	fault_seen  = false;
	staying     = false;

	now         = ops->now_ms();
	autoboot_at = now + cfg->autoboot_ms;
	next_print  = now;

	guard = ops->ret_get(BOOTCTL_RET_GUARD);
	if (guard == HAPBOOT_GUARD_READING) {
		/* the last read of the image never finished */
		fault_seen = true;
		ops->ret_set(BOOTCTL_RET_GUARD, 0);
		printk("Reading the image faulted last time\r\n");
	}

	state = ops->ret_get(BOOTCTL_RET_STATE);
	if (state == HAPBOOT_STATE_STAY) {
		staying    = true;
		stay_until = now + cfg->stay_ms;
		ops->ret_set(BOOTCTL_RET_STATE, 0);
		printk("Staying in bootloader on request\r\n");
	} else if (HAPBOOT_STATE_IS_ATTEMPT(state)) {
		attempts = (uint8_t)(state & 0xFF);
	}
}

enum image_status bootctl_check_image(struct image_info *info)
{
	struct image_info local;
	enum image_status st;

	if (fault_seen) {
		if (info) {
			*info        = (struct image_info){ 0 };
			info->status = IMAGE_FAULT;
		}

		return last_status = IMAGE_FAULT;
	}

	ops->ret_set(BOOTCTL_RET_GUARD, HAPBOOT_GUARD_READING);
	st = image_check((info) ? info : &local);
	ops->ret_set(BOOTCTL_RET_GUARD, 0);

	return last_status = st;
}

void bootctl_guard(bool reading)
{
	ops->ret_set(BOOTCTL_RET_GUARD, (reading) ? HAPBOOT_GUARD_READING : 0);
}

static const char *const hold_reason[] = {
	[BOOTCTL_HOLD_NO_IMAGE]  = "Failed to verify checksum!",
	[BOOTCTL_HOLD_BAD_IMAGE] = "Failed to verify checksum!",
	[BOOTCTL_HOLD_FAULT]     = "Reading the image faulted",
	[BOOTCTL_HOLD_ATTEMPTS]  = "The application did not confirm its boot",
};

static void set_hold(enum bootctl_hold h, uint8_t nfy)
{
	printk("%s\r\nUnable to boot system image!\r\n", hold_reason[h]);

	if (hold != h) {
		ops->notify(nfy);
	}

	hold = h;
}

/* returns nonzero when it did not hand over */
static int try_start(void)
{
	struct image_info info;
	enum image_status st;

	printk("\r\nPreparing to boot...\r\n");
	st = bootctl_check_image(&info);

	switch (st) {
	case IMAGE_OK:
		break;
	case IMAGE_FAULT:
		set_hold(BOOTCTL_HOLD_FAULT, BOOTCTL_NFY_FAULT);
		retry_at = ops->now_ms() + cfg->retry_ms;
		return -1;
	case IMAGE_NONE:
		set_hold(BOOTCTL_HOLD_NO_IMAGE, BOOTCTL_NFY_CHECKSUM_FAIL);
		return -1;
	default:
		set_hold(BOOTCTL_HOLD_BAD_IMAGE, BOOTCTL_NFY_CHECKSUM_FAIL);
		return -1;
	}

	if (info.flags & HAPBOOT_FLAG_CONFIRMS) {
		if (attempts >= cfg->max_attempts) {
			set_hold(BOOTCTL_HOLD_ATTEMPTS, BOOTCTL_NFY_ATTEMPTS);
			retry_at = ops->now_ms() + cfg->retry_ms;
			return -1;
		}

		attempts++;
		ops->ret_set(BOOTCTL_RET_STATE,
		             HAPBOOT_STATE_ATTEMPT(attempts));
	} else {
		ops->ret_set(BOOTCTL_RET_STATE, 0);
	}

	hold = BOOTCTL_RUNNING;
	ops->jump();
	return 0;
}

void bootctl_task(void)
{
	uint32_t now = ops->now_ms();

	if (!ops->can_up()) {
		/* nobody can reach us: waiting only helps an application */
		staying = false;

		if (now >= cfg->can_down_ms) {
			if (hold == BOOTCTL_HOLD_ATTEMPTS) {
				/* the attempt count outlives resets, so the
				 * 30 min retry would never come: give the
				 * application its chance, it may heat on its
				 * own without CAN */
				attempts = cfg->max_attempts - 1;
				hold     = BOOTCTL_RUNNING;
				try_start();
				return;
			}

			if (hold != BOOTCTL_RUNNING) {
				printk("CAN is down and there is nothing to "
				       "boot, resetting\r\n");
				ops->reset();
				return;
			}
		}
	}

	if (ops->connected()) {
		if (now - ops->last_rx_ms() >= cfg->idle_ms) {
			printk("Host silent, resetting\r\n");
			ops->reset();
		}

		return;
	}

	if (hold == BOOTCTL_HOLD_ATTEMPTS) {
		if ((int32_t)(now - retry_at) >= 0) {
			/* one more try, a fault may have been transient */
			attempts = cfg->max_attempts - 1;
			hold     = BOOTCTL_RUNNING;
			try_start();
		}

		return;
	}

	if (hold == BOOTCTL_HOLD_FAULT) {
		/* the guard also stays set when the board was merely reset
		 * while reading a good image: read it again now and then. A
		 * real ECC fault costs one reset per retry_ms. */
		if ((int32_t)(now - retry_at) >= 0) {
			fault_seen = false;
			hold       = BOOTCTL_RUNNING;
			try_start();
		}

		return;
	}

	if (hold != BOOTCTL_RUNNING) {
		return;
	}

	if (staying) {
		if ((int32_t)(now - stay_until) < 0) {
			return;
		}

		staying     = false;
		autoboot_at = now;
	}

	if ((int32_t)(now - autoboot_at) >= 0) {
		try_start();
		return;
	}

	if ((int32_t)(now - next_print) >= 0) {
		printk("\rAutoboot in %u seconds...",
		       (unsigned)((autoboot_at - now + 999) / 1000));
		next_print = now + 1000;
	}
}

int bootctl_start_requested(void)
{
	/* the host decided: count from zero again, read the image again */
	attempts   = 0;
	fault_seen = false;
	staying    = false;
	return try_start();
}

void bootctl_disconnected(void)
{
	autoboot_at = ops->now_ms() + cfg->autoboot_ms;
	staying     = false;
}

void bootctl_image_changed(void)
{
	hold       = BOOTCTL_RUNNING;
	attempts   = 0;
	fault_seen = false;
	ops->ret_set(BOOTCTL_RET_STATE, 0);
	ops->ret_set(BOOTCTL_RET_GUARD, 0);
}

enum bootctl_hold bootctl_hold(void)
{
	return hold;
}

bool bootctl_staying(void)
{
	return staying;
}

enum image_status bootctl_last_status(void)
{
	return last_status;
}
