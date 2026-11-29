# hapboot

![build](https://github.com/ubis/hap-bootloader/actions/workflows/build.yml/badge.svg)

A CAN bootloader for home automation nodes, flashed over XCP. Two
generations speak the same protocol, so one host flashes both:

| | Boards | Built on | Branch | License |
|---|---|---|---|---|
| hapboot2 | STM32H723, RP2040 | Zephyr | [`main`](https://github.com/ubis/hap-bootloader/tree/main) | Apache-2.0 |
| hapboot1 | STM32F103 | OpenBLT & libopencm3 | [`hapboot1`](https://github.com/ubis/hap-bootloader/tree/hapboot1) | GPL-3.0-or-later |

# Protocol

## CAN

Classic CAN at 125 kbit/s, 29-bit ids. A node in its bootloader answers on
its boot id: the low 24 bits of a CRC-32 (zlib) over its hardware unique
id, bit 28 (bootloader mode) clear. The id is printed on the console as
`Address:`.

## XCP

Standard XCP on CAN, one 8-byte frame per packet, little-endian (Intel)
words. Answers start with FF, errors with FE and the error code.

| Command | Request | Answer |
|---|---|---|
| CONNECT | `FF 00` | `FF 10 ...`: programming only |
| DISCONNECT | `FE` | `FF` |
| GET_STATUS | `FD` | `FF 00 ...` |
| SYNCH | `FC` | `FE 00` |
| SET_MTA | `F6 00 00 00 addr32` | `FF` |
| PROGRAM_START | `D2` | `FF 00 01 08 maxbs ...`: master block mode, MAX_BS frames |
| PROGRAM_CLEAR | `D1 00 00 00 len32` | `FF`, once the sectors under [MTA, MTA + len) are erased |
| PROGRAM | `D0 n data...` | `FF`, after the whole block (see below) |
| PROGRAM_NEXT | `CA n data...` | |
| PROGRAM (commit) | `D0 00` | `FF`, or `FE 31` if the image does not check out |
| BUILD_CHECKSUM | `F3 00 00 00 len32` | `FF 09 00 00 crc32`: CRC-32 of [MTA, MTA + len) |
| PROGRAM_RESET | `CF` | `FD FE 02`, then the application starts |
| USER_CMD SET_TX_ID | `F1 01 id32` | `FF`, on the new id; bit 31 set for a 29-bit id |
| USER_CMD GET_INFO | `F1 03 00` | `FF 00 major minor patch yymm16 level` |

GET_INFO only has page 0. `yymm16` is the release month as YYMM, `level` the
protocol level: 1 for hapboot1, 4 for hapboot2. A host can tell a board
without GET_INFO (older OpenBLT, SET_TX_ID as `CD`) by the FE answer.

BUILD_CHECKSUM sees data the host has sent but the bootloader has not
committed yet, so a host can verify before it commits.

## Master block mode

PROGRAM carries the block's length (up to 255 bytes) and its first 6
bytes; PROGRAM_NEXT frames carry the rest, each with the bytes still due.
The bootloader answers once, after the last frame.

 - A frame with the wrong count gets `FE 29 due` once; the rest of the
   block is dropped and nothing after the gap is written. The host goes
   on from the first byte not written.
 - No answer: the host sends the block again, after SET_MTA.
 - Writing what flash already holds is a no-op, so resending is safe.
   Conflicting data is refused: H7 flash words program once per erase.
 - A host may instead send one PROGRAM per frame and wait for each answer.

The first 1 KB of the image (vectors and metadata) is kept in RAM and
programmed last, at commit, so an interrupted flash never leaves a
bootable half image.

## Events

Sent as XCP EV_USER, `FD FE code ...`, on the boot id while no host is
connected:

| Code | Meaning |
|---|---|
| `01` | waiting for a host: at reset and every 5 s |
| `02` | starting the application |
| `03 n` | not starting it: 0 no good image, 3 boot not confirmed, 4 the image could not be read |

hapboot1 sends `03 n` with its own reasons: 0 checksum, 1 and 2 failed
start.

## Image stamp

The application's build stamps four words into the vector table's
reserved entries 7-10 (offset 0x1C):

| Word | Value |
|---|---|
| 7 | magic `0x31494248` ("HBI1") |
| 8 | length from the image start, in bytes |
| 9 | CRC-32 (zlib) over the image, the four words read as zero |
| 10 | board: `type \| model << 8 \| 1 << 16 \| flags << 24` |

Flag 0x01: the application confirms its boots. The bootloader checks the
CRC at commit and at every boot; the board's type and model are for the
host to check.

hapboot2 commits and boots only stamped images. hapboot1 also boots
unstamped ones by OpenBLT's vector checksum, which it writes at 0xEC at
commit; in a stamped image that word counts as erased (0xFF) for the CRC.

## Application words

The application talks to the bootloader through words that survive a
reset, not a power cut:

| | hapboot2 STM32H7 | hapboot2 RP2040 | hapboot1 STM32F103 |
|---|---|---|---|
| state | RTC BKP31R | watchdog scratch[0] | BKP_DR1 (low), BKP_DR2 (high) |
| guard | RTC BKP30R | watchdog scratch[1] | |

 - `0xB007057A` STAY: wait 60 s for a host after the next reset, not 5 s.
 - `0xB007C0DE` CONFIRMED (hapboot2): the application started fine.

An image stamped with flag 0x01 gets three boots to write CONFIRMED.
After that the bootloader holds and tries again every 30 min. Images
without the flag always boot.

hapboot2 keeps `struct hapboot_info` 0x400 into its image: magic
`0xB007DA7A`, major, minor, patch, a reserved byte. hapboot1 keeps its
version at 0x08001FF4 and its date at 0x08001FF8.

# hapboot2

| Board | Flash | Application |
|---|---|---|
| TH-01 | STM32H723 internal, 128 KB sectors, 32-byte words | 0x08020000, 896 KB |
| EGW-01 | RP2040 QSPI NOR, 4 KB sectors, MCP2518FD CAN on SPI | 0x10010000, up to the file system |

 - 5 s for a host after a reset, then the application starts.
 - A host that connects and goes silent for 60 s gets a reset.
 - When CAN does not come up and there is nothing to boot, it resets
   after 30 s.
 - A fault while reading the image (H7 flash ECC) resets at once, and the
   image is not read again for 30 min or until a host asks to start it.
   A reset during the read looks the same and heals at the next try.

## Console

UART at 115200 8N1:

```
HAPBoot 2.0.0-git#e681e46 (Nov 29 2026 - 15:43:42)
CPU:    STM32H7xxx ARMv7-M Cortex-M7
CLK:    550 MHz
Flash:  1 MiB
UID:    333439323532510900130026
App 0x08020000, 896 KiB, write 32, erase 131072 bytes
CAN at 125000 bit/s initialized, ready!
Address: 8E9336
Sending boot init command...
Autoboot in 4 seconds...
```

## Building

Needs the Zephyr SDK and west. `west.yml` pins the Zephyr release and the
modules it needs:

    mkdir ws && git clone https://github.com/ubis/hap-bootloader ws/hapboot
    cd ws/hapboot && west init -l . && west update
    make

`make` builds both boards into `build/th` and `build/egw`; `make th` or
`make egw` builds one.

## Tests

`make test` builds and runs the host tests with the system compiler and
AddressSanitizer: flashing over a lossy link, a power cut at every flash
operation, read faults, trial boots and random frames.

# License

hapboot2 is licensed under the Apache License 2.0, see `LICENSE`. Keep
`NOTICE` with copies, in source or binary form. hapboot1 is licensed
under the GPL 3.0 or later, as OpenBLT is.
