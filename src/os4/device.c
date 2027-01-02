/* SPDX-License-Identifier: MPL-2.0 */
// Derived from sata.device, src/os4/device.c (AmigaPorts, MPL-2.0).
#include "disk.h"

#include <exec/errors.h>
#include <exec/exec.h>
#include <interfaces/exec.h>

static ULONG obtain(struct DeviceManagerInterface* self)
{
    return __atomic_fetch_add(&self->Data.RefCount, 1, __ATOMIC_RELAXED);
}

static ULONG release(struct DeviceManagerInterface* self)
{
    return __atomic_fetch_sub(&self->Data.RefCount, 1, __ATOMIC_RELAXED);
}

// The SDK declares no result, but diskcache.library 3.30 (used by SmartFilesystem) takes the value returned as the error.
static LONG deviceOpen(struct DeviceManagerInterface* self, struct IORequest* request, ULONG number, ULONG flags)
{
    (void)flags;
    struct SdDevice* base = (struct SdDevice*)self->Data.LibBase;
    struct ExecIFace* exec = base->exec;

    exec->Forbid();
    struct DiskUnit* unit;
    BYTE error = findUnit(base, number, &unit);
    if (unit && request->io_Message.mn_Length >= sizeof(struct IOStdReq)) {
        request->io_Unit = &unit->unit;
        request->io_Error = 0;
        ++unit->unit.unit_OpenCnt;
        ++base->device.dd_Library.lib_OpenCnt;
    } else {
        request->io_Device = (void*)-1;
        request->io_Unit = (void*)-1;
        request->io_Error = error ? error : IOERR_BADLENGTH;
    }

    const LONG result = request->io_Error;
    exec->Permit();
    return result;
}

static APTR deviceClose(struct DeviceManagerInterface* self, struct IORequest* request)
{
    struct SdDevice* base = (struct SdDevice*)self->Data.LibBase;
    struct ExecIFace* exec = base->exec;

    exec->Forbid();
    --request->io_Unit->unit_OpenCnt;
    --base->device.dd_Library.lib_OpenCnt;
    request->io_Unit = (void*)-1;
    request->io_Device = (void*)-1;
    exec->Permit();
    return NULL;
}

static APTR deviceExpunge(struct DeviceManagerInterface* self)
{
    // The task persists until reset.
    (void)self;
    return NULL;
}

static void beginIO(struct DeviceManagerInterface* self, struct IORequest* request)
{
    struct SdDevice* base = (struct SdDevice*)self->Data.LibBase;
    request->io_Error = 0;
    request->io_Flags &= ~IOF_QUICK;
    base->exec->PutMsg(base->queue, &request->io_Message);
}

static void abortIO(struct DeviceManagerInterface* self, struct IORequest* request)
{
    struct SdDevice* base = (struct SdDevice*)self->Data.LibBase;
    struct ExecIFace* exec = base->exec;

    exec->Disable();
    if (base->active == (struct IOStdReq*)request) {
        // Only the worker may finish an in-flight command and return its buffer.
        struct DiskUnit* unit = (void*)request->io_Unit;
        unit->abort = TRUE;
    } else {
        for (struct Node* node = base->queue->mp_MsgList.lh_Head; node->ln_Succ; node = node->ln_Succ) {
            if (node == &request->io_Message.mn_Node) {
                exec->Remove(node);
                request->io_Error = IOERR_ABORTED;
                ((struct IOStdReq*)request)->io_Actual = 0;
                exec->ReplyMsg(&request->io_Message);
                break;
            }
        }
    }

    exec->Enable();
}

BOOL serviceRequest(struct SdDevice* base)
{
    struct ExecIFace* exec = base->exec;

    // Pair dequeue and publication with AbortIO's critical section. Keep
    // interrupts enabled while reading the card.
    exec->Disable();
    struct IOStdReq* request = (struct IOStdReq*)exec->GetMsg(base->queue);
    if (!request) {
        exec->Enable();
        return FALSE;
    }

    struct DiskUnit* unit = (void*)request->io_Unit;
    unit->abort = FALSE;
    base->active = request;
    exec->Enable();

    performIO(request);

    exec->Disable();
    if (unit->abort) {
        request->io_Error = IOERR_ABORTED;
    }

    base->active = NULL;
    exec->ReplyMsg(&request->io_Message);
    exec->Enable();
    return TRUE;
}

const APTR sdManagerMethods[] = {
    obtain, release, NULL, NULL,
    deviceOpen, deviceClose, deviceExpunge, NULL,
    beginIO, abortIO, (APTR)-1
};
