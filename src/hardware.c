/* SPDX-License-Identifier: MPL-2.0 */
#include "hardware.h"

#include <libraries/pcitags.h>
#define __NOLIBBASE__
#include <proto/pcie.h>

enum {
    STATUS = 0x0008,
    RAL0 = 0x5400,
    RAH0 = 0x5404
};

BOOL openI219(struct I219Hardware* nic, struct Library* PCIEBase, struct pci_dev* device)
{
    if (!nic || nic->device || !PCIEBase || !device || device->vendor != 0x8086 ||
        device->device != 0x15d7 || device->devclass != 0x020000 || !(pci_read_config_word(4, device) & 2)) {
        return FALSE;
    }

    ULONG address = 0, size = 0, flags = 0;
    struct TagItem tags[] = {
        {PRM_MemoryAddr0, (ULONG)&address}, {PRM_MemorySize0, (ULONG)&size},
        {PRM_MemoryFlags0, (ULONG)&flags}, {TAG_DONE, 0}
    };
    if (GetBoardAttrsA(device, tags) != 3 || !address || size < RAH0 + 4 || (flags & 1)) {
        return FALSE;
    }

    nic->owner.ln_Name = "i219.device";
    struct TagItem owner[] = {{PRM_BoardOwner, (ULONG)&nic->owner}, {TAG_DONE, 0}};
    if (!SetBoardAttrsA(device, owner)) {
        return FALSE;
    }
    nic->pci = PCIEBase;
    nic->device = device;
    ULONG bus = (ULONG)pci_logic_to_physic_addr((APTR)address, device);
    nic->registers = bus ? ObtainPCIRegion(device, bus, size) : NULL;
    if (!nic->registers) {
        closeI219(nic);
        return FALSE;
    }

    ULONG low = pci_inl(nic->registers + RAL0);
    ULONG high = pci_inl(nic->registers + RAH0);
    if (!(high & 0x80000000UL) || (low & 1) || !(low | (high & 0xffff))) {
        closeI219(nic);
        return FALSE;
    }
    for (unsigned i = 0; i < 4; ++i) {
        nic->mac[i] = low >> (8 * i);
    }
    nic->mac[4] = high;
    nic->mac[5] = high >> 8;
    return TRUE;
}

void closeI219(struct I219Hardware* nic)
{
    if (nic && nic->device) {
        struct Library* PCIEBase = nic->pci;
        if (nic->registers) {
            ReleasePCIRegion(nic->device, nic->registers);
        }
        struct TagItem owner[] = {{PRM_BoardOwner, 0}, {TAG_DONE, 0}};
        SetBoardAttrsA(nic->device, owner);
        nic->device = NULL;
        nic->registers = NULL;
    }
}

BOOL readI219Link(const struct I219Hardware* nic, struct I219Link* link)
{
    if (!nic || !nic->registers || !link) {
        return FALSE;
    }
    struct Library* PCIEBase = nic->pci;
    ULONG status = pci_inl(nic->registers + STATUS);
    if (status == 0xffffffffUL) {
        return FALSE;
    }

    link->up = !!(status & 2);
    link->full_duplex = link->up && (status & 1);
    link->megabits = 0;
    if (link->up) {
        link->megabits = (status & 0x80) ? 1000 : (status & 0x40) ? 100 : 10;
    }
    return TRUE;
}
