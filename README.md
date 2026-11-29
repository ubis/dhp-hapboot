# hapboot1

![build](https://github.com/ubis/hap-bootloader/actions/workflows/build.yml/badge.svg)

A CAN bootloader for STM32F103 nodes: OpenBLT 1.6.0 with the patches in
`patches/` and its own `main.c` on libopencm3. It takes 8 KB at
0x08000000; the application starts at 0x08002000.

The protocol is described in the
[README on `main`](https://github.com/ubis/hap-bootloader#protocol).

## What it adds to OpenBLT

* CAN id from 24 bits of a CRC-32 over the 96-bit unique id, 125 kbit/s.
* XCP master block mode, resumed after a lost frame (ERR_SEQUENCE).
* Flash writes safe to resend; the vector block is written last.
  Hosts should end blocks on 512-byte boundaries.
* Image check by the "HBI1" stamp's CRC-32, else OpenBLT's checksum.
* BUILD_CHECKSUM as CRC-32 (type 0x09).
* USER_CMD 0xF1: 0x01 SET_TX_ID, 0x03 GET_INFO.
* Boot events as XCP EV_USER (FD FE): 01 alive, 02 starting, 03 n not
  starting.
* Stays 60 s instead of 5 s when BKP_DR1/DR2 hold 0xB007057A.
* Bus-off recovery; used peripherals reset before the jump.
* Version at 0x08001FF4, date at 0x08001FF8.

## Console

USART1 (PA9/PA10), 115200 8N1. Starting an application:

```
tty enabled 115200,8N1
OpenBLT 1.6.0-hap1.7.0-git#d20f67b (Nov 28 2026 - 20:10:52)
CPU:    STM32F10xxx ARMv7-M Cortex-M3
CLK:    72 MHz
Flash:  64 KiB
UID:    0669FF575352785087132342

CAN at 125000 bit/s initialized, ready!

Address: 94FE05
Sending boot init command...

Autoboot in 1 seconds...
Preparing to boot...
## Booting kernel from flash...
	Image Name:   Embedded ARM Image
	Image Type:   arm,cortex-m3 Image
	Load Address: 08002000
	Entry Point:  08002000
	Loading Kernel Image ... OK
OK

Starting kernel ...
```

The countdown is redrawn in place each second. Without a valid image it
prints "Failed to verify checksum!" and "Unable to boot system image!"
instead and keeps waiting for a host.

Flashing (the host retried CONNECT); the boot lines above follow:

```
Connected to host
Connected to host
Connected to host
Connected to host
Programming mode started
Erasing flash at offset 0x08002000, size 0x000155c8
[####################] 100%
Flashing complete, resetting...
```

The progress bar is redrawn in place too.

## Building

Needs a GNU Arm toolchain (`arm-none-eabi-gcc`), CMake, make, patch, git
and python3.

```
git submodule update --init
cmake -B build                  # -DTOOLCHAIN_PREFIX=/path/to/arm-none-eabi-
cmake --build build
```

The patches in `patches/` are applied to a copy of the OpenBLT sources in
`build/`, and libopencm3 is built in a copy there too. Output:
`build/hapboot_stm32f10x.{elf,hex,bin}`.

## License

GPL 3.0 or later, as OpenBLT is; see `LICENSE`.
