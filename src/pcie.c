/* SPDX-License-Identifier: MPL-2.0 */
#include "device.h"

#include <libraries/pci_constants.h>
#include <libraries/pcitags.h>

#define __NOLIBBASE__
#include <proto/exec.h>
#include <proto/pcie.h>

static void delayMicros(void* context, ULONG micros)
{
    struct I219Unit* unit = context;
    struct ExecBase* SysBase = unit->base->exec_base;
    unit->delay_timer->tr_node.io_Command = TR_ADDREQUEST;
    unit->delay_timer->tr_time.tv_secs = micros / 1000000;
    unit->delay_timer->tr_time.tv_micro = micros % 1000000;
    DoIO(&unit->delay_timer->tr_node);
}

static ULONG interruptServer(ULONG irq asm("d0"), struct I219Unit* unit asm("a1"), struct ExecBase* SysBase asm("a6"))
{
    (void)irq;
    if (!i219Interrupt(&unit->hardware)) {
        return 0;
    }
    Signal(&unit->task, 1UL << unit->irq_signal);
    return 1;
}

BOOL closeHardware(struct I219Unit* unit)
{
    struct ExecBase* SysBase = unit->base->exec_base;
    struct Library* PCIEBase = unit->base->pci_base;
    struct I219Hardware* nic = &unit->hardware;
    if (!i219Stop(nic)) {
        return FALSE;
    }

    if (unit->server) {
        RemIntVectorServer(unit->board, 0, &unit->interrupt);
        unit->server = FALSE;
    }
    if (unit->vectors) {
        FreeIntVectors(unit->board);
        unit->vectors = FALSE;
    }
    if (unit->irq_signal >= 0) {
        FreeSignal(unit->irq_signal);
        unit->irq_signal = -1;
    }
    if (unit->allocation) {
        ReleaseDMAMemoryForBoard(unit->board, unit->allocation, I219_DMA_SIZE + 127);
        unit->allocation = NULL;
        nic->dma = NULL;
    }
    if (nic->device) {
        i219SetAddress(nic, nic->mac);
        pci_write_config_word(4, unit->saved_command, unit->board);
        closeI219(nic);
    }
    return TRUE;
}

BOOL openHardware(struct I219Unit* unit)
{
    struct ExecBase* SysBase = unit->base->exec_base;
    struct Library* PCIEBase = unit->base->pci_base;
    struct I219Hardware* nic = &unit->hardware;

    unit->irq_signal = -1;
    unit->saved_command = pci_read_config_word(4, unit->board);
    if (!openI219(nic, PCIEBase, unit->board)) {
        return FALSE;
    }

    nic->context = unit;
    nic->delay = delayMicros;
    if (!i219UpdateLink(nic)) {
        return FALSE;
    }
    unit->allocation = AllocateDMAMemoryForBoard(unit->board, I219_DMA_SIZE + 127, MEM_NONCACHEABLE);
    if (!unit->allocation) {
        return FALSE;
    }
    ULONG bus = (ULONG)pci_logic_to_physic_addr(unit->allocation, unit->board);
    ULONG adjustment = (0UL - bus) & 127;
    ULONG last = adjustment + I219_DMA_SIZE - 1;

    if (!bus || bus > ~0UL - last ||
        (ULONG)pci_logic_to_physic_addr(unit->allocation + last, unit->board) != bus + last) {
        return FALSE;
    }
    nic->dma = unit->allocation + adjustment;
    nic->bus_address = bus + adjustment;
    unit->irq_signal = AllocSignal(-1);
    if (unit->irq_signal < 0 || AllocIntVectors(unit->board, 1, 1, PCI_IRQ_MSI | PCI_IRQ_INTX) != 1) {
        return FALSE;
    }
    unit->vectors = TRUE;
    unit->interrupt.is_Node.ln_Type = NT_INTERRUPT;
    unit->interrupt.is_Node.ln_Name = (char*)deviceName;
    unit->interrupt.is_Data = unit;
    unit->interrupt.is_Code = (void*)interruptServer;
    if (AddIntVectorServer(unit->board, 0, &unit->interrupt) != PCIE_OK) {
        return FALSE;
    }
    unit->server = TRUE;
    copyBytes(unit->address, nic->mac, 6);
    return pci_set_master(unit->board);
}
