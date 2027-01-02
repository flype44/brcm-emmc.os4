/* SPDX-License-Identifier: MPL-2.0 */
// The disk units and their commands, as compiled for AmigaOS 4, with a stand-in for the few Exec calls they make.
// Compiled by the OS4 compiler, called by tests/on_emu68_units.c. Expects the card of docs/STUDY.md: two 0x76 partitions.
#include "disk.h"

#include <devices/newstyle.h>
#include <devices/scsidisk.h>
#include <devices/trackdisk.h>
#include <exec/errors.h>
#include <exec/memory.h>
#include <exec/resident.h>
#include <interfaces/exec.h>

static void (*report)(const char* text, unsigned long a, unsigned long b);
static int failures;
#define CHECK(x) do { if (!(x)) { report("FAILED line %lu: " #x "\n", __LINE__, 0); ++failures; } } while (0)

static struct ExecIFace exec;
static struct MMUIFace mmu;
static UBYTE pool[4096] __attribute__((aligned(16)));
static ULONG used;

static APTR APICALL allocate(struct ExecIFace* self, ULONG size, const struct TagItem* tags)
{
    (void)self;
    (void)tags;
    APTR result = pool + used;
    used += (size + 15) & ~15UL;
    return result;
}

static struct Interface* APICALL getInterface(struct ExecIFace* self, struct Library* library, CONST_STRPTR name,
    ULONG version, const struct TagItem* tags)
{
    (void)self; (void)library; (void)name; (void)version; (void)tags;
    return (struct Interface*)&mmu;
}

static void APICALL dropInterface(struct ExecIFace* self, struct Interface* interface)
{
    (void)self; (void)interface;
}

static void APICALL debugPrint(struct ExecIFace* self, CONST_STRPTR format, ...)
{
    (void)self;
    report("driver: %s", (unsigned long)format, 0);
}

// Unit 1 is hidden: it keeps its number, and cannot be opened. Of the three asked for, only unit 2 can be written to.
static const struct Resident settings = { .rt_Init = (APTR)"; test\nHIDE 1\nWRITE 0 1 2\n" };

static struct Resident* APICALL findResident(struct ExecIFace* self, CONST_STRPTR name)
{
    (void)self;
    return name[0] == 'b' && name[10] == 'c' ? (struct Resident*)&settings : NULL;
}

static APTR APICALL superState(struct ExecIFace* self)
{
    (void)self;
    return NULL;
}

static ULONG APICALL getAttributes(struct MMUIFace* self, APTR address, ULONG flags)
{
    (void)self; (void)address; (void)flags;
    return MEMATTRF_READ_WRITE | MEMATTRF_CACHEINHIBIT | MEMATTRF_GUARDED;
}

static APTR APICALL getPhysical(struct MMUIFace* self, APTR address)
{
    (void)self;
    return address;
}

static struct SdDevice base;
static UBYTE data[4 * 512] __attribute__((aligned(4)));

static LONG run(struct DiskUnit* unit, UWORD command, ULONG offset, ULONG high, ULONG length, APTR buffer, ULONG* actual)
{
    static struct IOStdReq request;
    request = (struct IOStdReq){0};
    request.io_Unit = &unit->unit;
    request.io_Command = command;
    request.io_Offset = offset;
    request.io_Actual = high;
    request.io_Length = length;
    request.io_Data = buffer;
    performIO(&request);
    *actual = request.io_Actual;
    return request.io_Error;
}

static LONG scsi(struct DiskUnit* unit, const UBYTE* bytes, ULONG count, ULONG length, UBYTE* sense, struct SCSICmd* result)
{
    ULONG actual;
    *result = (struct SCSICmd){0};
    result->scsi_Command = (UBYTE*)bytes;
    result->scsi_CmdLength = count;
    result->scsi_Data = (UWORD*)(APTR)data;
    result->scsi_Length = length;
    result->scsi_Flags = SCSIF_READ | SCSIF_AUTOSENSE;
    result->scsi_SenseData = sense;
    result->scsi_SenseLength = 18;
    return run(unit, HD_SCSICMD, 0, 0, sizeof(*result), result, &actual);
}

int testUnits(void (*output)(const char* text, unsigned long a, unsigned long b))
{
    report = output;
    exec.AllocVecTagList = allocate;
    exec.GetInterface = getInterface;
    exec.DropInterface = dropInterface;
    exec.DebugPrintF = debugPrint;
    exec.SuperState = superState;
    exec.FindResident = findResident;
    mmu.GetMemoryAttrs = getAttributes;
    mmu.GetPhysicalAddress = getPhysical;
    base.exec = &exec;

    BOOL found = findDisks(&base);
    CHECK(found);
    if (!found) {
        return failures;
    }

    struct DiskUnit* card = base.units;
    struct DiskUnit* first = card ? card->next : NULL;
    struct DiskUnit* second = first ? first->next : NULL;
    CHECK(second && !second->next);
    if (!second) {
        return failures;
    }

    CHECK(card->number == 0 && first->number == 1 && second->number == 2);
    CHECK(first->first == 1052672 && first->count == 4197888 && second->first == 5253120);
    report("units at %lu and %lu\n", first->first, second->first);

    struct DiskUnit* unit;
    CHECK(!findUnit(&base, 0, &unit) && unit == card);
    CHECK(findUnit(&base, 1, &unit) == HFERR_SelTimeout && !unit);
    CHECK(!findUnit(&base, 2, &unit) && unit == second);
    CHECK(findUnit(&base, 3, &unit) == IOERR_OPENFAIL && !unit);

    ULONG actual;
    const ULONG* words = (const ULONG*)(APTR)data;
    for (struct DiskUnit* unit = first; unit; unit = unit->next) {
        CHECK(!run(unit, CMD_READ, 0, 0, 2048, data, &actual) && actual == 2048 && words[0] == 0x5244534b);
        data[0] = 0;
        CHECK(!run(unit, TD_READ64, 0, 0, 512, data, &actual) && actual == 512 && words[0] == 0x5244534b);
    }

    CHECK(!run(card, CMD_READ, 0, 0, 512, data, &actual) && data[510] == 0x55 && data[511] == 0xaa);
    CHECK(!run(card, NSCMD_TD_READ64, 0, 1, 512, data, &actual) && actual == 512);      // beyond 4 GiB
    CHECK(run(first, CMD_READ, first->count * 512, 0, 512, data, &actual) == TDERR_SeekError && !actual);
    CHECK(run(first, CMD_READ, 100, 0, 512, data, &actual) == IOERR_BADLENGTH);
    CHECK(run(first, CMD_WRITE, 0, 0, 512, data, &actual) == TDERR_WriteProt && !actual);
    CHECK(!run(first, TD_PROTSTATUS, 0, 0, 0, NULL, &actual) && actual);

    CHECK(!card->writable && !first->writable && second->writable);
    CHECK(run(card, CMD_WRITE, 0, 0, 512, data, &actual) == TDERR_WriteProt && !actual);
    CHECK(run(card, TD_FORMAT64, 0, 1, 512, data, &actual) == TDERR_WriteProt && !actual);
    CHECK(!run(second, TD_PROTSTATUS, 0, 0, 0, NULL, &actual) && !actual);

    // The last sector of unit 2, put back afterwards; nothing behind it.
    static UBYTE before[512], after[512];
    ULONG end = (second->count - 1) % 0x800000 * 512, high = (second->count - 1) / 0x800000;
    CHECK(!run(second, TD_READ64, end, high, 512, before, &actual));
    for (unsigned i = 0; i < 512; ++i) {
        data[i] = i * 7 + 3;
    }
    CHECK(!run(second, TD_WRITE64, end, high, 512, data, &actual) && actual == 512);
    CHECK(!run(card, TD_READ64, (second->first + second->count - 1) % 0x800000 * 512,
        (second->first + second->count - 1) / 0x800000, 512, after, &actual));
    for (unsigned i = 0; i < 512; ++i) {
        CHECK(after[i] == data[i]);
    }
    CHECK(!run(second, NSCMD_TD_WRITE64, end, high, 512, before, &actual) && actual == 512);
    CHECK(run(second, TD_WRITE64, end, high, 1024, data, &actual) == TDERR_SeekError && !actual);
    CHECK(run(second, CMD_WRITE, 100, 0, 512, data, &actual) == IOERR_BADLENGTH && !actual);

    struct DriveGeometry geometry;
    CHECK(!run(first, TD_GETGEOMETRY, 0, 0, sizeof(geometry), &geometry, &actual));
    CHECK(geometry.dg_SectorSize == 512 && geometry.dg_TotalSectors == first->count);

    struct SCSICmd result;
    UBYTE sense[18];
    static const UBYTE inquiry[6] = { 0x12, 0, 0, 0, 36 };
    static const UBYTE size[10] = { 0x25 };
    static const UBYTE read[10] = { 0x28, 0, 0, 0, 0, 0, 0, 0, 1 };
    static const UBYTE write[10] = { 0x2a, 0, 0, 0, 0, 0, 0, 0, 1 };
    CHECK(!scsi(first, inquiry, 6, 36, sense, &result) && result.scsi_Actual == 36 && data[8] == 'S' && data[9] == 'D');
    data[36] = 0;
    report((const char*)data + 8, 0, 0);
    report("\n", 0, 0);
    CHECK(!scsi(first, size, 10, 8, sense, &result) && words[0] == first->count - 1 && words[1] == 512);
    CHECK(!scsi(first, read, 10, 512, sense, &result) && result.scsi_Actual == 512 && words[0] == 0x5244534b);
    CHECK(scsi(first, write, 10, 512, sense, &result) == HFERR_BadStatus && (sense[2] & 15) == 7);
    return failures;
}
