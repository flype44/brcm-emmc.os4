/* SPDX-License-Identifier: MPL-2.0 */
// Derived from sata.device, src/os4/resident.c (AmigaPorts, MPL-2.0).
#include "disk.h"

#include <dos/dos.h>
#include <exec/exec.h>
#include <interfaces/exec.h>

static const char name[] = LIBRARY_NAME;
static const char id[] = VERSION_STRING;

static const struct TagItem managerTags[] = {
    { MIT_Name, (ULONG)"__device" },
    { MIT_VectorTable, (ULONG)sdManagerMethods },
    { MIT_Version, 1 },
    { TAG_DONE, 0 }
};

static const struct TagItem* const interfaces[] = { managerTags, NULL };

static const struct TagItem deviceTags[] = {
    { CLT_DataSize, sizeof(struct SdDevice) },
    { CLT_Interfaces, (ULONG)interfaces },
    { CLT_NoLegacyIFace, TRUE },
    { TAG_DONE, 0 }
};

static void controllerTask(struct SdDevice* base)
{
    struct ExecIFace* exec = base->exec;
    struct Task* caller = base->caller;
    ULONG ready = base->ready_signal;

    // The worker must allocate its own signal port.
    struct MsgPort* queue = exec->AllocSysObject(ASOT_PORT, NULL);
    if (!queue || !findDisks(base)) {
        if (queue) {
            exec->FreeSysObject(ASOT_PORT, queue);
        }

        exec->Signal(caller, ready);
        return;
    }

    base->queue = queue;
    exec->Signal(caller, ready);

    for (;;) {
        exec->WaitPort(queue);
        while (serviceRequest(base)) {
            // Drain the queue before sleeping on the port again.
        }
    }
}

static BOOL startWorker(struct SdDevice* base)
{
    struct ExecIFace* exec = base->exec;
    BYTE signal = exec->AllocSignal(-1);
    if (signal < 0) {
        return FALSE;
    }

    base->caller = exec->FindTask(NULL);
    base->ready_signal = 1UL << signal;
    exec->SetSignal(0, base->ready_signal);

    const struct TagItem tags[] = {
        { AT_Param1, (ULONG)base },
        { TAG_DONE, 0 }
    };

    if (exec->CreateTask(name, 5, controllerTask, 16384, tags)) {
        exec->Wait(base->ready_signal);
    }

    exec->FreeSignal(signal);
    base->caller = NULL;
    return base->queue != NULL;
}

static APTR init(APTR unused, BPTR seglist, struct ExecBase* sys)
{
    (void)unused;
    (void)seglist;
    struct ExecIFace* exec = (struct ExecIFace*)sys->MainInterface;

    exec->Forbid();
    struct Node* existing = exec->FindName(&sys->DeviceList, name);
    exec->Permit();
    if (existing) {
        return existing;
    }

    struct SdDevice* base = (struct SdDevice*)exec->CreateLibrary(deviceTags);
    if (!base) {
        return NULL;
    }

    struct Library* library = &base->device.dd_Library;
    library->lib_Node.ln_Type = NT_DEVICE;
    library->lib_Node.ln_Name = (STRPTR)name;
    library->lib_Version = LIBRARY_VERSION;
    library->lib_Revision = LIBRARY_REVISION;
    library->lib_IdString = (STRPTR)id;
    base->exec = exec;

    if (!startWorker(base)) {
        while (base->units) {
            struct DiskUnit* next = base->units->next;
            exec->FreeVec(base->units);
            base->units = next;
        }

        exec->DeleteLibrary(library);
        return NULL;
    }

    exec->AddDevice(&base->device);
    return &base->device;
}

const struct Resident sdResident __attribute__((used, aligned(4))) = {
    RTC_MATCHWORD, (struct Resident*)&sdResident, (APTR)(&sdResident + 1),
    RTF_NATIVE | RTF_COLDSTART, LIBRARY_VERSION, NT_DEVICE, 20,
    (STRPTR)name, (STRPTR)id, (APTR)init
};
