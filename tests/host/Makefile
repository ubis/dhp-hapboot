# Copyright (c) 2026 Jokubas M.
# SPDX-License-Identifier: Apache-2.0

# Host tests for the portable hapboot modules. Plain C, runs on macOS and
# Linux with the system compiler; takes Zephyr's CRC-32 from the workspace.
#   make            build and run every test
#   make run T=test_power_cut_h7_block

ROOT	:= $(abspath ../..)
ZEPHYR_BASE ?= $(firstword $(wildcard $(ROOT)/../zephyr $(ROOT)/../../zephyr))
OUT	:= build
CC	?= cc
CFLAGS	:= -std=c11 -g -O1 -Wall -Wextra -Werror -Wno-unused-parameter \
	   -fsanitize=address,undefined -fno-omit-frame-pointer \
	   -I$(ROOT)/src -I.
SRCS	:= $(ROOT)/src/flashbuf.c $(ROOT)/src/image.c $(ROOT)/src/xcp.c \
	   $(ROOT)/src/bootctl.c $(ZEPHYR_BASE)/subsys/crc/crc32_sw.c \
	   sim.c test_hapboot.c

all: run

$(OUT)/test_hapboot: $(SRCS) $(wildcard $(ROOT)/src/*.h) sim.h
	@mkdir -p $(OUT)
	$(CC) $(CFLAGS) $(SRCS) -o $@

run: $(OUT)/test_hapboot
	./$(OUT)/test_hapboot $(T)

clean:
	rm -rf $(OUT)

.PHONY: all run clean
