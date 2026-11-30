/* SPDX-License-Identifier: MPL-2.0 */
#include "hardware.h"

#include <proto/exec.h>
#include <proto/pcie.h>
#include <stdio.h>

struct Library* PCIEBase;

int main(void)
{
    PCIEBase = OpenLibrary("pcie.library", 2);
    if (!PCIEBase) {
        return 20;
    }

    struct I219Hardware nic = {0};
    struct pci_dev* device = pci_find_device(0x8086, 0x15d7, NULL);
    struct I219Link link;
    BOOL ok = openI219(&nic, PCIEBase, device) && readI219Link(&nic, &link);
    if (ok) {
        printf("8086:15d7 MAC %02x:%02x:%02x:%02x:%02x:%02x\n", nic.mac[0], nic.mac[1], nic.mac[2],
            nic.mac[3], nic.mac[4], nic.mac[5]);
        if (link.up) {
            printf("Link %u Mbit/s %s duplex\n", (unsigned)link.megabits, link.full_duplex ? "full" : "half");
        } else {
            puts("Link down");
        }
    } else {
        puts("Intel Ethernet registers or station address unavailable");
    }

    closeI219(&nic);
    CloseLibrary(PCIEBase);
    return ok ? 0 : 20;
}
