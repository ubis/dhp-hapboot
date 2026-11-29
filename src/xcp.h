/*
 * Copyright (c) 2026 Jokubas M.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef HAPBOOT_XCP_H
#define HAPBOOT_XCP_H

#include <stdbool.h>
#include <stdint.h>

/* classic CAN only: CAN FD would put error frames on the shared bus */
#define XCP_MAX_DATA 8

#define XCP_VERSION_PROTOCOL_LAYER  0x0100
#define XCP_VERSION_TRANSPORT_LAYER 0x0100

#define XCP_COMM_MODE_BASIC 0x00 /* Intel byte order, byte granularity */

#define XCP_PID_RES 0xFF
#define XCP_PID_ERR 0xFE
#define XCP_PID_EV  0xFD

#define XCP_ERR_CMD_SYNCH    0x00
#define XCP_ERR_CMD_UNKNOWN  0x20
#define XCP_ERR_OUT_OF_RANGE 0x22
#define XCP_ERR_SEQUENCE     0x29
#define XCP_ERR_GENERIC      0x31
#define XCP_ERR_VERIFY       0x32

#define XCP_CMD_CONNECT        0xFF
#define XCP_CMD_DISCONNECT     0xFE
#define XCP_CMD_GET_STATUS     0xFD
#define XCP_CMD_SYNCH          0xFC
#define XCP_CMD_SET_MTA        0xF6
#define XCP_CMD_BUILD_CHECKSUM 0xF3
#define XCP_CMD_USER_CMD       0xF1
#define XCP_CMD_PROGRAM_START  0xD2
#define XCP_CMD_PROGRAM_CLEAR  0xD1
#define XCP_CMD_PROGRAM        0xD0
#define XCP_CMD_PROGRAM_RESET  0xCF
#define XCP_CMD_PROGRAM_NEXT   0xCA

#define XCP_USER_SET_TX_ID 0x01
#define XCP_USER_GET_INFO  0x03

#define XCP_CHECKSUM_TYPE_CRC32 0x09

/* master block mode: up to 255 bytes, 43 frames */
#define XCP_COMM_MODE_MASTER_BLOCK 0x01
#define XCP_MAX_BS_PGM             43

/* our events go out as EV_USER (FD FE), our code in the next byte */
#define XCP_EV_USER            0xFE
#define XCP_EV_USER_BOOT_ALIVE 0x01 /* waiting for a host */
#define XCP_EV_USER_BOOT_START 0x02 /* starting the application */
#define XCP_EV_USER_BOOT_HOLD  0x03 /* not starting the application: reason */

#define XCP_CTO_PACKET_LEN XCP_MAX_DATA
#define XCP_DTO_PACKET_LEN XCP_MAX_DATA

#define XCP_RES_PGM 0x10

#define XCP_PROTOCOL_LEVEL 4

void xcp_init(void);
void xcp_recv_packet(const uint8_t *buffer, uint8_t size);
void xcp_boot_alive(void);
void xcp_boot_start(void);
void xcp_boot_hold(uint8_t reason);
bool xcp_connected(void);

/* the transport: xcp_can.c */
int      xcp_transport_init(void);
void     xcp_transport_poll(void);
void     xcp_transport_send(const uint8_t *buffer, uint8_t size);
int      xcp_transport_set_tx_id(uint32_t tx_id);
bool     xcp_transport_up(void);
uint32_t xcp_transport_last_rx(void);
void     xcp_transport_stop(void);

#endif // HAPBOOT_XCP_H
