/* SPDX-License-Identifier: MPL-2.0 */
#include "device.h"

#include <devices/newstyle.h>
#include <exec/errors.h>

#define __NOLIBBASE__
#include <proto/exec.h>
#include <proto/utility.h>
#include <proto/timer.h>

static const UWORD commands[] = {NSCMD_DEVICEQUERY, CMD_READ, CMD_WRITE, CMD_FLUSH, S2_DEVICEQUERY,
    S2_GETSTATIONADDRESS, S2_CONFIGINTERFACE, S2_ADDMULTICASTADDRESS, S2_DELMULTICASTADDRESS, S2_ADDMULTICASTADDRESSES,
    S2_DELMULTICASTADDRESSES, S2_MULTICAST, S2_BROADCAST, S2_TRACKTYPE, S2_UNTRACKTYPE, S2_GETTYPESTATS,
    S2_GETSPECIALSTATS, S2_GETGLOBALSTATS, S2_ONEVENT, S2_READORPHAN, S2_ONLINE, S2_OFFLINE, 0};

void collectStatistics(struct I219Unit* unit)
{
    if (!unit->hardware.online) {
        return;
    }
    unit->stats.BadData += i219Read(&unit->hardware, I219_CRCERRS);
    unit->stats.Overruns += i219Read(&unit->hardware, I219_MPC);
}

static int compareAddress(const UBYTE* left, const UBYTE* right)
{
    for (unsigned i = 0; i < 6; ++i) {
        if (left[i] != right[i]) {
            return left[i] < right[i] ? -1 : 1;
        }
    }
    return 0;
}

static ULONG packetType(ULONG type)
{
    return type <= 1500 ? 0 : type;
}

static struct I219Type* findType(struct I219Opener* opener, ULONG type)
{
    for (struct Node* node = opener->types.lh_Head; node->ln_Succ; node = node->ln_Succ) {
        struct I219Type* entry = (void*)node;

        if (entry->type == packetType(type)) {
            return entry;
        }
    }
    return NULL;
}

static void accountPacket(struct I219Unit* unit, ULONG type, ULONG bytes, BOOL sent, BOOL dropped)
{
    for (struct Node* node = unit->openers.lh_Head; node->ln_Succ; node = node->ln_Succ) {
        struct I219Type* entry = findType((void*)node, type);

        if (!entry) {
            continue;
        }
        if (dropped) {
            ++entry->stats.PacketsDropped;
        } else if (sent) {
            ++entry->stats.PacketsSent;
            entry->stats.BytesSent += bytes;
        } else {
            ++entry->stats.PacketsReceived;
            entry->stats.BytesReceived += bytes;
        }
    }
}

void reportEvents(struct I219Unit* unit, ULONG events)
{
    struct ExecBase* SysBase = unit->base->exec_base;

    Disable();
    struct Node* next;

    for (struct Node* node = unit->events.lh_Head; node->ln_Succ; node = next) {
        next = node->ln_Succ;
        struct IOSana2Req* request = (void*)node;
        ULONG matched = request->ios2_WireError & events;

        if (!matched) {
            continue;
        }
        Remove(node);
        replyRequest(unit, request, 0, matched);
    }
    Enable();
}

void updateFilter(struct I219Unit* unit)
{
    ULONG hash[I219_MULTICAST_WORDS] = {0};
    BOOL promiscuous = FALSE;

    for (struct Node* node = unit->openers.lh_Head; node->ln_Succ; node = node->ln_Succ) {
        struct I219Opener* opener = (void*)node;

        if (opener->flags & SANA2OPF_PROM) {
            promiscuous = TRUE;
        }
        for (struct Node* m = opener->multicast.lh_Head; m->ln_Succ; m = m->ln_Succ) {
            struct I219Multicast* range = (void*)m;

            if (compareAddress(range->first, range->last)) {
                for (unsigned i = 0; i < I219_MULTICAST_WORDS; ++i) {
                    hash[i] = UINT32_MAX;
                }
            } else {
                ULONG bit = ((ULONG)range->first[5] << 2) | (range->first[4] >> 6);
                hash[bit / 32] |= 1UL << (bit & 31);
            }
        }
    }
    i219Filter(&unit->hardware, promiscuous, hash);
}

static BOOL multicastCommand(struct I219Unit* unit, struct IOSana2Req* request)
{
    struct ExecBase* SysBase = unit->base->exec_base;
    struct I219Opener* opener = request->ios2_BufferManagement;
    UWORD command = request->ios2_Req.io_Command;
    BOOL range = command == S2_ADDMULTICASTADDRESSES || command == S2_DELMULTICASTADDRESSES;
    BOOL add = command == S2_ADDMULTICASTADDRESS || command == S2_ADDMULTICASTADDRESSES;
    // Range commands use SrcAddr as lower bound, DstAddr as upper bound.
    const UBYTE* first = request->ios2_SrcAddr;
    const UBYTE* last = range ? request->ios2_DstAddr : first;

    if (!(first[0] & 1) || !(last[0] & 1) || compareAddress(first, last) > 0) {
        request->ios2_Req.io_Error = S2ERR_BAD_ADDRESS;
        request->ios2_WireError = S2WERR_BAD_MULTICAST;
        return TRUE;
    }
    struct I219Multicast* found = NULL;

    for (struct Node* node = opener->multicast.lh_Head; node->ln_Succ; node = node->ln_Succ) {
        struct I219Multicast* item = (void*)node;

        if (!compareAddress(first, item->first) && !compareAddress(last, item->last)) {
            found = item;
            break;
        }
    }
    if (add) {
        if (!found) {
            found = AllocMem(sizeof(*found), MEMF_PUBLIC | MEMF_CLEAR);
            if (!found) {
                request->ios2_Req.io_Error = S2ERR_NO_RESOURCES;
                request->ios2_WireError = S2WERR_MULTICAST_FULL;
                return TRUE;
            }
            copyBytes(found->first, first, 6);
            copyBytes(found->last, last, 6);
            AddTail(&opener->multicast, &found->node);
        }
        ++found->references;
    } else if (!found) {
        request->ios2_Req.io_Error = S2ERR_BAD_ADDRESS;
        request->ios2_WireError = S2WERR_BAD_MULTICAST;
    } else if (!--found->references) {
        Remove(&found->node);
        FreeMem(found, sizeof(*found));
    }
    if (unit->hardware.online) {
        updateFilter(unit);
    }
    return TRUE;
}

static BOOL bringOnline(struct I219Unit* unit, struct IOSana2Req* request)
{
    struct ExecBase* SysBase = unit->base->exec_base;

    if (!unit->configured) {
        request->ios2_Req.io_Error = S2ERR_BAD_STATE;
        request->ios2_WireError = S2WERR_NOT_CONFIGURED;
        return TRUE;
    }
    if (unit->hardware.online) {
        return TRUE;
    }
    if (unit->failed || !i219Start(&unit->hardware)) {
        i219Stop(&unit->hardware);
        request->ios2_Req.io_Error = S2ERR_OUTOFSERVICE;
        request->ios2_WireError = S2WERR_RCVREL_HDW_ERR;
        return TRUE;
    }
    updateFilter(unit);
    struct Library* TimerBase = (void*)unit->timer->tr_node.io_Device;

    for (unsigned i = 0; i < sizeof(unit->stats); ++i) {
        ((UBYTE*)&unit->stats)[i] = 0;
    }
    GetSysTime(&unit->stats.LastStart);
    for (struct Node* node = unit->openers.lh_Head; node->ln_Succ; node = node->ln_Succ) {
        struct I219Opener* opener = (void*)node;

        for (struct Node* t = opener->types.lh_Head; t->ln_Succ; t = t->ln_Succ) {
            struct I219Type* type = (void*)t;

            for (unsigned i = 0; i < sizeof(type->stats); ++i) {
                ((UBYTE*)&type->stats)[i] = 0;
            }
        }
    }
    unit->transmit_age = 0;
    reportEvents(unit, S2EVENT_ONLINE);
    if (unit->hardware.link) {
        reportEvents(unit, S2EVENT_CONNECT);
    }
    (void)SysBase;
    return TRUE;
}

BOOL performIO(struct I219Unit* unit, struct IOSana2Req* request)
{
    struct ExecBase* SysBase = unit->base->exec_base;

    if (request->ios2_Req.io_Command == NSCMD_DEVICEQUERY) {
        struct IOStdReq* standard = (void*)request;

        if (!standard->io_Data || standard->io_Length < sizeof(struct NSDeviceQueryResult)) {
            standard->io_Error = IOERR_BADLENGTH;
            return TRUE;
        }
        static const struct NSDeviceQueryResult result = {0, sizeof(result), NSDEVTYPE_SANA2, 0, (UWORD*)commands};

        copyBytes(standard->io_Data, &result, sizeof(result));
        standard->io_Actual = sizeof(result);
        return TRUE;
    }
    if (request->ios2_Req.io_Message.mn_Length < sizeof(*request)) {
        request->ios2_Req.io_Error = IOERR_BADLENGTH;
        return TRUE;
    }
    ULONG event_mask = request->ios2_WireError;

    request->ios2_WireError = 0;
    struct I219Opener* opener = request->ios2_BufferManagement;

    if (!opener) {
        request->ios2_Req.io_Error = S2ERR_BAD_ARGUMENT;
        return TRUE;
    }
    struct List* pending = NULL;

    switch (request->ios2_Req.io_Command) {
        case S2_DEVICEQUERY: {
            struct Sana2DeviceQuery* query = request->ios2_StatData;

            if (!query || query->SizeAvailable < 8) {
                goto bad_stat;
            }
            // The level-zero query ends at HardwareType. Some SDKs append RawMTU.
            const ULONG supported = offsetof(struct Sana2DeviceQuery, HardwareType) + sizeof(query->HardwareType);
            ULONG length = query->SizeAvailable < supported ? query->SizeAvailable : supported;
            struct Sana2DeviceQuery result = {
                .SizeAvailable = query->SizeAvailable,
                .SizeSupplied = length,
                .AddrFieldSize = 48,
                .MTU = 1500,
                .BPS = unit->hardware.speed ? unit->hardware.speed : 1000000000,
                .HardwareType = S2WireType_Ethernet,
            };

            copyBytes(query, &result, length);
            break;
        }
        case S2_GETSTATIONADDRESS:
            copyBytes(request->ios2_SrcAddr, unit->address, 6);
            copyBytes(request->ios2_DstAddr, unit->hardware.mac, 6);
            break;
        case S2_CONFIGINTERFACE:
            if (unit->configured) {
                request->ios2_Req.io_Error = S2ERR_BAD_STATE;
                request->ios2_WireError = S2WERR_IS_CONFIGURED;
                break;
            }
            if (!i219SetAddress(&unit->hardware, request->ios2_SrcAddr)) {
                request->ios2_Req.io_Error = S2ERR_BAD_ADDRESS;
                request->ios2_WireError = S2WERR_SRC_ADDRESS;
                break;
            }
            copyBytes(unit->address, request->ios2_SrcAddr, 6);
            unit->configured = TRUE;
            return bringOnline(unit, request);
        case S2_ONLINE:
            return bringOnline(unit, request);
        case S2_OFFLINE:
            collectStatistics(unit);
            if (!i219Stop(&unit->hardware)) {
                unit->failed = TRUE;
                request->ios2_Req.io_Error = S2ERR_OUTOFSERVICE;
                request->ios2_WireError = S2WERR_RCVREL_HDW_ERR;
            }
            reportEvents(unit, S2EVENT_OFFLINE);
            flushRequests(unit, NULL, S2ERR_OUTOFSERVICE);
            break;
        case CMD_FLUSH:
            flushRequests(unit, NULL, IOERR_ABORTED);
            break;
        case CMD_READ:
        case S2_READORPHAN:
            if (!unit->hardware.online) {
                goto offline;
            }
            if (!opener->receive || !request->ios2_Data) {
                goto bad_buffer;
            }
            pending = request->ios2_Req.io_Command == CMD_READ ? &unit->reads : &unit->orphans;
            break;
        case CMD_WRITE:
        case S2_BROADCAST:
        case S2_MULTICAST:
            if (!unit->hardware.online) {
                goto offline;
            }
            if (!opener->transmit || !request->ios2_Data) {
                goto bad_buffer;
            }
            if ((request->ios2_Req.io_Flags & SANA2IOF_RAW)
                    ? request->ios2_DataLength < 14 || request->ios2_DataLength > 1518
                    : request->ios2_DataLength > 1500) {
                request->ios2_Req.io_Error = S2ERR_MTU_EXCEEDED;
                break;
            }
            if (request->ios2_PacketType > 65535) {
                request->ios2_Req.io_Error = S2ERR_BAD_ARGUMENT;
                break;
            }
            if (request->ios2_Req.io_Command == S2_MULTICAST && !(request->ios2_DstAddr[0] & 1)) {
                request->ios2_Req.io_Error = S2ERR_BAD_ADDRESS;
                request->ios2_WireError = S2WERR_BAD_MULTICAST;
                break;
            }
            if (request->ios2_Req.io_Command == S2_BROADCAST) {
                for (unsigned i = 0; i < 6; ++i) {
                    request->ios2_DstAddr[i] = 255;
                }
            }
            pending = &unit->writes;
            break;
        case S2_ADDMULTICASTADDRESS:
        case S2_DELMULTICASTADDRESS:
        case S2_ADDMULTICASTADDRESSES:
        case S2_DELMULTICASTADDRESSES:
            return multicastCommand(unit, request);
        case S2_TRACKTYPE:
        case S2_UNTRACKTYPE:
        case S2_GETTYPESTATS: {
            struct I219Type* type = findType(opener, request->ios2_PacketType);

            if (request->ios2_Req.io_Command == S2_TRACKTYPE) {
                if (type) {
                    request->ios2_Req.io_Error = S2ERR_BAD_STATE;
                    request->ios2_WireError = S2WERR_ALREADY_TRACKED;
                    break;
                }
                type = AllocMem(sizeof(*type), MEMF_PUBLIC | MEMF_CLEAR);
                if (!type) {
                    request->ios2_Req.io_Error = S2ERR_NO_RESOURCES;
                    break;
                }
                type->type = packetType(request->ios2_PacketType);
                AddTail(&opener->types, &type->node);
            } else if (!type) {
                request->ios2_Req.io_Error = S2ERR_BAD_STATE;
                request->ios2_WireError = S2WERR_NOT_TRACKED;
            } else if (request->ios2_Req.io_Command == S2_UNTRACKTYPE) {
                Remove(&type->node);
                FreeMem(type, sizeof(*type));
            } else if (!request->ios2_StatData) {
                goto bad_stat;
            } else {
                copyBytes(request->ios2_StatData, &type->stats, sizeof(type->stats));
            }
            break;
        }
        case S2_GETGLOBALSTATS:
            if (!request->ios2_StatData) {
                goto bad_stat;
            }
            collectStatistics(unit);
            copyBytes(request->ios2_StatData, &unit->stats, sizeof(unit->stats));
            break;
        case S2_GETSPECIALSTATS:
            if (!request->ios2_StatData) {
                goto bad_stat;
            }
            ((struct Sana2SpecialStatHeader*)request->ios2_StatData)->RecordCountSupplied = 0;
            break;
        case S2_ONEVENT: {
            ULONG supported = 0xff | S2EVENT_CONNECT | S2EVENT_DISCONNECT;

            if (!event_mask || (event_mask & ~supported)) {
                request->ios2_Req.io_Error = S2ERR_NOT_SUPPORTED;
                request->ios2_WireError = S2WERR_BAD_EVENT;
                break;
            }
            ULONG state = unit->hardware.online ? S2EVENT_ONLINE : S2EVENT_OFFLINE;

            if (event_mask & state) {
                request->ios2_WireError = event_mask & state;
                break;
            }
            request->ios2_WireError = event_mask;
            pending = &unit->events;
            break;
        }
        default:
            request->ios2_Req.io_Error = IOERR_NOCMD;
            break;
    }
    if (pending) {
        Disable();
        AddTail(pending, &request->ios2_Req.io_Message.mn_Node);
        Enable();
        return FALSE;
    }
    return TRUE;
offline:
    request->ios2_Req.io_Error = S2ERR_OUTOFSERVICE;
    request->ios2_WireError = S2WERR_UNIT_OFFLINE;
    return TRUE;
bad_buffer:
    request->ios2_Req.io_Error = S2ERR_BAD_ARGUMENT;
    request->ios2_WireError = S2WERR_BUFF_ERROR;
    return TRUE;
bad_stat:
    request->ios2_Req.io_Error = S2ERR_BAD_ARGUMENT;
    request->ios2_WireError = S2WERR_BAD_STATDATA;
    return TRUE;
}

static BOOL acceptsAddress(struct I219Unit* unit, struct I219Opener* opener, const UBYTE* address)
{
    static const UBYTE broadcast[] = {255, 255, 255, 255, 255, 255};

    if ((opener->flags & SANA2OPF_PROM) || !compareAddress(address, broadcast) ||
        !compareAddress(address, unit->address)) {
        return TRUE;
    }
    if (!(address[0] & 1)) {
        return FALSE;
    }
    for (struct Node* node = opener->multicast.lh_Head; node->ln_Succ; node = node->ln_Succ) {
        struct I219Multicast* range = (void*)node;

        if (compareAddress(address, range->first) >= 0 && compareAddress(address, range->last) <= 0) {
            return TRUE;
        }
    }
    return FALSE;
}

static BOOL deliverPacket(struct I219Unit* unit, struct I219Opener* opener, struct List* list, UBYTE* packet,
    unsigned length, ULONG type, BOOL orphan)
{
    struct ExecBase* SysBase = unit->base->exec_base;
    struct Library* UtilityBase = unit->base->utility_base;
    unsigned remaining = 0;

    Disable();
    for (struct Node* node = list->lh_Head; node->ln_Succ; node = node->ln_Succ) {
        ++remaining;
    }
    Enable();
    while (remaining--) {
        Disable();
        struct Node* node = RemHead(list);

        if (!node) {
            Enable();
            break;
        }
        struct IOSana2Req* request = (void*)node;

        if (request->ios2_BufferManagement != opener ||
            (!orphan && packetType(request->ios2_PacketType) != packetType(type))) {
            AddTail(list, node);
            Enable();
            continue;
        }
        unit->active = request;
        unit->aborted = FALSE;
        Enable();
        BOOL raw = request->ios2_Req.io_Flags & SANA2IOF_RAW;

        request->ios2_Req.io_Flags &= ~(SANA2IOF_BCAST | SANA2IOF_MCAST);
        if (packet[0] & 1) {
            BOOL broadcast = TRUE;

            for (unsigned i = 0; i < 6; ++i) {
                if (packet[i] != 255) {
                    broadcast = FALSE;
                }
            }
            request->ios2_Req.io_Flags |= broadcast ? SANA2IOF_BCAST : SANA2IOF_MCAST;
        }
        copyBytes(request->ios2_DstAddr, packet, 6);
        copyBytes(request->ios2_SrcAddr, packet + 6, 6);
        request->ios2_PacketType = type;
        request->ios2_DataLength = raw ? length : type <= 1500 ? type : length - 14;
        UBYTE* data = packet + (raw ? 0 : 14);
        BOOL accepted = orphan || !opener->filter || CallHookPkt(opener->filter, request, data);
        BOOL copied = accepted && opener->receive(request->ios2_Data, data, request->ios2_DataLength);

        Disable();
        unit->active = NULL;
        if (unit->aborted) {
            replyRequest(unit, request, IOERR_ABORTED, 0);
        } else if (!accepted) {
            AddTail(list, node);
        } else {
            replyRequest(unit, request, copied ? 0 : S2ERR_NO_RESOURCES, copied ? 0 : S2WERR_BUFF_ERROR);
        }
        Enable();
        if (accepted) {
            if (!copied) {
                reportEvents(unit, S2EVENT_ERROR | S2EVENT_RX | S2EVENT_BUFF);
            }
            return TRUE;
        }
    }
    return FALSE;
}

void receivePackets(struct I219Unit* unit)
{
    struct I219Hardware* nic = &unit->hardware;
    // Bound each batch so a saturated link cannot starve control/abort requests.
    for (unsigned i = 0; i < I219_RING_COUNT; ++i) {
        UBYTE* packet;
        int length = i219Receive(nic, &packet);

        if (length < 0) {
            if (length == -2) {
                unit->failed = TRUE;
            }
            break;
        }
        if (!length) {
            ++unit->stats.BadData;
        } else {
            ULONG type = (ULONG)packet[12] << 8 | packet[13];

            if (type <= 1500 && type > (ULONG)length - 14) {
                ++unit->stats.BadData;
            } else {
                ++unit->stats.PacketsReceived;
                BOOL known = FALSE;

                for (struct Node* node = unit->openers.lh_Head; node->ln_Succ; node = node->ln_Succ) {
                    struct I219Opener* opener = (void*)node;

                    if (acceptsAddress(unit, opener, packet) &&
                        deliverPacket(unit, opener, &unit->reads, packet, length, type, FALSE)) {
                        known = TRUE;
                    }
                }
                accountPacket(unit, type, length, FALSE, !known);
                if (!known) {
                    ++unit->stats.UnknownTypesReceived;
                    for (struct Node* node = unit->openers.lh_Head; node->ln_Succ; node = node->ln_Succ) {
                        struct I219Opener* opener = (void*)node;

                        if (acceptsAddress(unit, opener, packet) &&
                            deliverPacket(unit, opener, &unit->orphans, packet, length, type, TRUE)) {
                            known = TRUE;
                            break;
                        }
                    }
                }
            }
        }
        if (!i219ReleaseReceive(nic)) {
            unit->failed = TRUE;
            break;
        }
    }
}

void transmitPackets(struct I219Unit* unit)
{
    struct ExecBase* SysBase = unit->base->exec_base;
    struct I219Hardware* nic = &unit->hardware;
    unsigned completed = i219TxCompleted(nic);

    if (completed) {
        unit->transmit_age = 0;
    }
    while (completed--) {
        Disable();
        struct IOSana2Req* request = unit->transmit[nic->tx_consumer];

        unit->transmit[nic->tx_consumer] = NULL;
        nic->tx_consumer = (nic->tx_consumer + 1) & (I219_RING_COUNT - 1);
        if (request) {
            ++unit->stats.PacketsSent;
            accountPacket(unit, request->ios2_PacketType,
                request->ios2_DataLength + ((request->ios2_Req.io_Flags & SANA2IOF_RAW) ? 0 : 14), TRUE, FALSE);
            replyRequest(unit, request, 0, 0);
        }
        Enable();
    }
    while (nic->link && ((nic->tx_producer + 1) & (I219_RING_COUNT - 1)) != nic->tx_consumer) {
        Disable();
        struct IOSana2Req* request = (void*)RemHead(&unit->writes);

        unit->active = request;
        unit->aborted = FALSE;
        Enable();
        if (!request) {
            break;
        }
        struct I219Opener* opener = request->ios2_BufferManagement;
        UBYTE* packet = nic->dma + I219_TX_BUFFERS + nic->tx_producer * I219_BUFFER_SIZE;
        BOOL raw = request->ios2_Req.io_Flags & SANA2IOF_RAW;

        if (!raw) {
            copyBytes(packet, request->ios2_DstAddr, 6);
            copyBytes(packet + 6, unit->address, 6);
            ULONG type = request->ios2_PacketType <= 1500 ? request->ios2_DataLength : request->ios2_PacketType;
            packet[12] = type >> 8;
            packet[13] = type;
        }
        BOOL copied = opener->transmit(packet + (raw ? 0 : 14), request->ios2_Data, request->ios2_DataLength);

        Disable();
        unit->active = NULL;
        unsigned index = nic->tx_producer;

        if (unit->aborted) {
            replyRequest(unit, request, IOERR_ABORTED, 0);
        } else if (!copied) {
            replyRequest(unit, request, S2ERR_NO_RESOURCES, S2WERR_BUFF_ERROR);
        } else {
            unit->transmit[index] = request;
            if (!i219Transmit(nic, request->ios2_DataLength + (raw ? 0 : 14))) {
                unit->transmit[index] = NULL;
                replyRequest(unit, request, S2ERR_TX_FAILURE, S2WERR_RCVREL_HDW_ERR);
            }
        }
        Enable();
    }
}
