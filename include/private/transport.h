/* SPDX-License-Identifier: MPL-2.0 */
#pragma once

#include "hardware.h"
#include <stdint.h>

enum {
    I219_RING_COUNT = 64,
    I219_BUFFER_SIZE = 2048,
    I219_RING_BYTES = 16 * I219_RING_COUNT,
    I219_RX_RING = 0,
    I219_TX_RING = I219_RING_BYTES,
    I219_RX_BUFFERS = 2 * I219_RING_BYTES,
    I219_TX_BUFFERS = I219_RX_BUFFERS + I219_RING_COUNT * I219_BUFFER_SIZE,
    I219_DMA_SIZE = I219_TX_BUFFERS + I219_RING_COUNT * I219_BUFFER_SIZE,
    I219_MULTICAST_WORDS = 32,
    I219_CRCERRS = 0x4000,
    I219_MPC = 0x4010
};

ULONG i219Read(struct I219Hardware* nic, ULONG reg);
BOOL i219Start(struct I219Hardware* nic);
BOOL i219Quiesce(struct I219Hardware* nic);
BOOL i219Stop(struct I219Hardware* nic);
BOOL i219UpdateLink(struct I219Hardware* nic);
BOOL i219Interrupt(struct I219Hardware* nic);
BOOL i219SetAddress(struct I219Hardware* nic, const UBYTE address[6]);
void i219Filter(struct I219Hardware* nic, BOOL promiscuous, const ULONG* hash);
BOOL i219Transmit(struct I219Hardware* nic, unsigned length);
unsigned i219TxCompleted(struct I219Hardware* nic);
int i219Receive(struct I219Hardware* nic, UBYTE** packet);
BOOL i219ReleaseReceive(struct I219Hardware* nic);
