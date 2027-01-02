/* SPDX-License-Identifier: MPL-2.0 */
#pragma once

#include "sdcard.h"

#include <exec/devices.h>
#include <exec/io.h>

struct ExecIFace;
struct MMUIFace;

// The whole card, or one MBR partition of type 0x76 (or its GPT equivalent).
struct DiskUnit {
    struct Unit unit;
    struct DiskUnit* next;
    struct SdCard* card;
    uint32_t first, count;
    uint32_t number;
    BOOL hidden;
    BOOL writable;
    volatile BOOL abort;
    UBYTE sense[18];
};

struct SdDevice {
    struct Device device;
    struct ExecIFace* exec;
    struct SdCard card;
    struct DiskUnit* units;
    struct MsgPort* queue;
    struct IOStdReq* active;
    struct Task* caller;
    ULONG ready_signal;
    UBYTE sector[SD_BLOCK_BYTES] __attribute__((aligned(4)));
};

extern const APTR sdManagerMethods[];

BOOL mapRegisters(struct ExecIFace* exec, APTR address);
BOOL findDisks(struct SdDevice* base);
BYTE findUnit(struct SdDevice* base, ULONG number, struct DiskUnit** found);
BOOL serviceRequest(struct SdDevice* base);

void performIO(struct IOStdReq* request);
void performScsi(struct IOStdReq* request);

enum Direction { FROM_DISK, TO_DISK };
LONG moveBlocks(struct DiskUnit* unit, enum Direction direction, APTR data, uint64_t offset, ULONG length, ULONG* actual);
