/* SPDX-License-Identifier: MPL-2.0 */
#pragma once

#include <exec/libraries.h>
#include <libraries/openpci.h>

struct I219Hardware {
    struct Library* pci;
    struct pci_dev* device;
    struct Node owner;
    UBYTE* registers;
    UBYTE mac[6];
};

struct I219Link {
    BOOL up;
    BOOL full_duplex;
    UWORD megabits;
};

BOOL openI219(struct I219Hardware* nic, struct Library* pci, struct pci_dev* device);
void closeI219(struct I219Hardware* nic);
BOOL readI219Link(const struct I219Hardware* nic, struct I219Link* link);
