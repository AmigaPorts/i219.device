/* SPDX-License-Identifier: MPL-2.0
 * I219 queue setup and Kaby Lake transmit errata follow FreeBSD if_em.c.
 * See SOURCES.md and COPYING.BSD.
 */
#include "transport.h"

#define __NOLIBBASE__
#include <proto/pcie.h>

enum {
    CTRL = 0, STATUS = 8, CTRL_EXT = 0x18,
    ICR = 0xc0, IMS = 0xd0, IMC = 0xd8,
    RCTL = 0x100, TCTL = 0x400, TIPG = 0x410,
    IOSFPC = 0xf28, RDBAL = 0x2800, TDBAL = 0x3800,
    TARC = 0x3840, RFCTL = 0x5008, MTA = 0x5200,
    RAL = 0x5400, RAH = 0x5404,
    RING_HIGH = 4, RING_LENGTH = 8, HEAD = 0x10, TAIL = 0x18, DESC_CONTROL = 0x28,
    MASTER_DISABLE = 4, MASTER_ACTIVE = 1UL << 19,
    ENGINE_ENABLE = 2, DRIVER_LOADED = 1UL << 28,
    INTERRUPTS = 0x95, /* TXDW, LSC, RXDMT0, RXT0 */
    PCI_COMMAND = 4, PCI_BUS_MASTER = 4
};

struct Descriptor {
    ULONG address, address_high, lower, upper;
};

_Static_assert(sizeof(struct Descriptor) == 16, "Intel legacy descriptor size");

ULONG i219Read(struct I219Hardware* nic, ULONG reg)
{
    struct Library* PCIEBase = nic->pci;
    return pci_inl(nic->registers + reg);
}

static void writeRegister(struct I219Hardware* nic, ULONG reg, ULONG value)
{
    struct Library* PCIEBase = nic->pci;
    pci_outl(value, nic->registers + reg);
}

static volatile struct Descriptor* descriptor(struct I219Hardware* nic, unsigned ring, unsigned index)
{
    return (volatile struct Descriptor*)(nic->dma + ring) + index;
}

static UWORD advance(UWORD index)
{
    return (index + 1) % I219_RING_COUNT;
}

BOOL i219UpdateLink(struct I219Hardware* nic)
{
    struct I219Link link;

    if (!readI219Link(nic, &link)) {
        return FALSE;
    }

    nic->link = link.up;
    nic->speed = (ULONG)link.megabits * 1000000;
    return TRUE;
}

BOOL i219Interrupt(struct I219Hardware* nic)
{
    if (!nic->online) {
        return FALSE;
    }

    ULONG cause = i219Read(nic, ICR);
    return cause != 0xffffffffUL && (cause & INTERRUPTS);
}

BOOL i219SetAddress(struct I219Hardware* nic, const UBYTE address[6])
{
    ULONG low = (ULONG)address[3] << 24 | (ULONG)address[2] << 16 | (ULONG)address[1] << 8 | address[0];
    ULONG high = (ULONG)address[5] << 8 | address[4];

    if (!(low | high) || (low & 1)) {
        return FALSE;
    }

    if (i219Read(nic, RAL) != low || i219Read(nic, RAH) != (high | 0x80000000UL)) {
        writeRegister(nic, RAL, low);
        writeRegister(nic, RAH, high | 0x80000000UL);
    }
    return TRUE;
}

void i219Filter(struct I219Hardware* nic, BOOL promiscuous, const ULONG* hash)
{
    for (unsigned i = I219_MULTICAST_WORDS; i > 0; --i) {
        writeRegister(nic, MTA + 4 * (i - 1), hash[i - 1]);
    }

    ULONG control = i219Read(nic, RCTL) & ~0x18UL;
    writeRegister(nic, RCTL, promiscuous ? control | 0x18 : control);
}

static void setRing(struct I219Hardware* nic, ULONG base, ULONG offset)
{
    writeRegister(nic, base + RING_HIGH, 0);
    writeRegister(nic, base, nic->bus_address + offset);
    writeRegister(nic, base + RING_LENGTH, I219_RING_BYTES);
    writeRegister(nic, base + HEAD, 0);
    writeRegister(nic, base + TAIL, 0);
}

static void stopEngines(struct I219Hardware* nic)
{
    writeRegister(nic, IMC, 0xffffffffUL);
    writeRegister(nic, RCTL, i219Read(nic, RCTL) & ~ENGINE_ENABLE);
    writeRegister(nic, TCTL, i219Read(nic, TCTL) & ~ENGINE_ENABLE);
    writeRegister(nic, CTRL, i219Read(nic, CTRL) | MASTER_DISABLE);
    (void)i219Read(nic, STATUS);
}

static BOOL waitForDrain(struct I219Hardware* nic)
{
    for (unsigned i = 0; i < 800; ++i) {
        if (!(i219Read(nic, STATUS) & MASTER_ACTIVE)) {
            return TRUE;
        }
        nic->delay(nic->context, 100);
    }
    return FALSE;
}

BOOL i219Quiesce(struct I219Hardware* nic)
{
    struct Library* PCIEBase = nic->pci;

    nic->online = FALSE;
    stopEngines(nic);
    BOOL drained = waitForDrain(nic);

    UWORD command = pci_read_config_word(PCI_COMMAND, nic->device);
    if (command & PCI_BUS_MASTER) {
        pci_write_config_word(PCI_COMMAND, command & ~PCI_BUS_MASTER, nic->device);
    }
    if (!drained || (pci_read_config_word(PCI_COMMAND, nic->device) & PCI_BUS_MASTER)) {
        return FALSE;
    }

    writeRegister(nic, RDBAL + RING_LENGTH, 0);
    writeRegister(nic, TDBAL + RING_LENGTH, 0);
    writeRegister(nic, CTRL_EXT, i219Read(nic, CTRL_EXT) & ~DRIVER_LOADED);
    (void)i219Read(nic, STATUS);
    nic->engines = FALSE;
    return TRUE;
}

BOOL i219Stop(struct I219Hardware* nic)
{
    return !nic->engines || i219Quiesce(nic);
}

BOOL i219Start(struct I219Hardware* nic)
{
    struct Library* PCIEBase = nic->pci;

    if (!nic->dma || nic->engines || !i219UpdateLink(nic)) {
        return FALSE;
    }

    nic->engines = TRUE;
    writeRegister(nic, CTRL_EXT, i219Read(nic, CTRL_EXT) | DRIVER_LOADED);
    stopEngines(nic);
    if (!waitForDrain(nic)) {
        return FALSE;
    }

    nic->rx_consumer = 0;
    nic->tx_producer = 0;
    nic->tx_consumer = 0;
    nic->rx_fragment = FALSE;
    for (unsigned i = 0; i < I219_RING_COUNT; ++i) {
        volatile struct Descriptor* rx = descriptor(nic, I219_RX_RING, i);
        volatile struct Descriptor* tx = descriptor(nic, I219_TX_RING, i);

        rx->address = __builtin_bswap32(nic->bus_address + I219_RX_BUFFERS + i * I219_BUFFER_SIZE);
        tx->address = __builtin_bswap32(nic->bus_address + I219_TX_BUFFERS + i * I219_BUFFER_SIZE);
        rx->address_high = tx->address_high = 0;
        rx->lower = tx->lower = 0;
        rx->upper = tx->upper = 0;
    }

    setRing(nic, RDBAL, I219_RX_RING);
    setRing(nic, TDBAL, I219_TX_RING);
    writeRegister(nic, RFCTL, i219Read(nic, RFCTL) & ~0x8000UL);
    writeRegister(nic, TDBAL + DESC_CONTROL, (1UL << 24) | (1UL << 22) | (1UL << 16) | (1UL << 8) | 31);
    writeRegister(nic, TIPG, 8 | (8UL << 10) | (6UL << 20));

    // Kaby Lake host transmit arbitration, Intel I218/I219 specification update.
    writeRegister(nic, IOSFPC, i219Read(nic, IOSFPC) | 0x10000);
    writeRegister(nic, TARC, (i219Read(nic, TARC) & ~0x30000000UL) | 0x20000000UL);

    // Install our rings before allowing the controller to issue DMA.
    if (!pci_set_master(nic->device) || !(pci_read_config_word(PCI_COMMAND, nic->device) & PCI_BUS_MASTER)) {
        return FALSE;
    }

    writeRegister(nic, CTRL, i219Read(nic, CTRL) & ~MASTER_DISABLE);
    writeRegister(nic, RCTL, (1UL << 26) | (1UL << 15) | ENGINE_ENABLE);
    writeRegister(nic, TCTL, (i219Read(nic, TCTL) & ~0xff0UL) | 0x1100000aUL | (15 << 4));
    writeRegister(nic, RDBAL + TAIL, I219_RING_COUNT - 1);
    (void)i219Read(nic, ICR);
    nic->online = TRUE;
    writeRegister(nic, IMS, INTERRUPTS);
    return TRUE;
}

BOOL i219Transmit(struct I219Hardware* nic, unsigned length)
{
    UWORD next = advance(nic->tx_producer);

    if (!nic->online || next == nic->tx_consumer || length < 14 || length > 1518) {
        return FALSE;
    }

    volatile struct Descriptor* tx = descriptor(nic, I219_TX_RING, nic->tx_producer);
    tx->upper = 0;
    tx->lower = __builtin_bswap32((0x0bUL << 24) | length); /* EOP, IFCS, RS */
    nic->tx_producer = next;
    writeRegister(nic, TDBAL + TAIL, next);
    return TRUE;
}

unsigned i219TxCompleted(struct I219Hardware* nic)
{
    unsigned count = 0;

    for (UWORD i = nic->tx_consumer; i != nic->tx_producer; i = advance(i)) {
        if (!(__builtin_bswap32(descriptor(nic, I219_TX_RING, i)->upper) & 1)) {
            break;
        }
        ++count;
    }
    return count;
}

int i219Receive(struct I219Hardware* nic, UBYTE** packet)
{
    volatile struct Descriptor* rx = descriptor(nic, I219_RX_RING, nic->rx_consumer);
    ULONG status = __builtin_bswap32(rx->upper);

    if (!(status & 1)) {
        return -1;
    }

    BOOL discard = nic->rx_fragment || !(status & 2) || (status & 0x9700);
    nic->rx_fragment = !(status & 2);
    unsigned length = __builtin_bswap32(rx->lower) & 0xffff;
    *packet = nic->dma + I219_RX_BUFFERS + nic->rx_consumer * I219_BUFFER_SIZE;
    return discard || length < 14 || length > 1518 ? 0 : (int)length;
}

BOOL i219ReleaseReceive(struct I219Hardware* nic)
{
    volatile struct Descriptor* rx = descriptor(nic, I219_RX_RING, nic->rx_consumer);
    rx->upper = 0;
    writeRegister(nic, RDBAL + TAIL, nic->rx_consumer);
    nic->rx_consumer = advance(nic->rx_consumer);
    return TRUE;
}
