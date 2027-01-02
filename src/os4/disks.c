/* SPDX-License-Identifier: MPL-2.0 */
// Derived from sata.device, src/os4/discovery.c (AmigaPorts, MPL-2.0).
#include "config.h"
#include "disk.h"
#include "partition.h"

#include <devices/scsidisk.h>
#include <exec/errors.h>
#include <exec/exec.h>
#include <exec/resident.h>
#include <interfaces/exec.h>

// As the 68k sees them: Emu68 maps the peripherals of the BCM2711 ($FE000000) at $F2000000. They are those of
// /emmc2bus/mmc@7e340000 and /soc/timer@7e003000 in the device tree, to be read from devicetree.resource once an
// OS4 one is part of the boot layout.
#define EMMC2_REGISTERS ((APTR)0xf2340000)
#define SYSTEM_TIMER ((APTR)0xf2003000)

// A text file of the KickLayout, like diskboot.config: the loader makes a Resident of it, rt_Init is the text.
#define CONFIG_NAME "brcm-emmc.config"

static struct DiskUnit* addUnit(struct SdDevice* base, uint32_t first, uint32_t count)
{
    const struct TagItem tags[] = {
        { AVT_Type, MEMF_SHARED },
        { AVT_ClearWithValue, 0 },
        { TAG_DONE, 0 }
    };

    struct DiskUnit* unit = base->exec->AllocVecTagList(sizeof(*unit), tags);
    if (!unit) {
        return NULL;
    }

    unit->card = &base->card;
    unit->first = first;
    unit->count = count;

    struct DiskUnit** last = &base->units;
    while (*last) {
        unit->number = (*last)->number + 1;
        last = &(*last)->next;
    }

    *last = unit;
    return unit;
}

static bool readSector(void* context, uint64_t block, void* buffer)
{
    struct SdDevice* base = context;
    return block <= UINT32_MAX && readSdCard(&base->card, block, 1, buffer);
}

static bool addContainer(void* context, uint64_t first, uint64_t count)
{
    struct SdDevice* base = context;

    // The parser bounds each range. Unit 0, the whole card, overlaps them all.
    for (struct DiskUnit* unit = base->units->next; unit; unit = unit->next) {
        if (first < (uint64_t)unit->first + unit->count && unit->first < first + count) {
            return false;
        }
    }

    return addUnit(base, first, count) != NULL;
}

static void configureUnits(struct SdDevice* base)
{
    struct ExecIFace* exec = base->exec;
    struct Resident* resident = exec->FindResident(CONFIG_NAME);
    struct DriverConfig config = { 0 };

    if (resident && resident->rt_Init && !readConfig(resident->rt_Init, &config)) {
        exec->DebugPrintF("[brcm-emmc] " CONFIG_NAME ": not fully understood\n");
    }

    for (struct DiskUnit* unit = base->units; unit; unit = unit->next) {
        unit->hidden = unit->number < 32 && (config.hidden >> unit->number & 1);

        // Never the whole card, whatever the file says: the boot partition of the Pi and the partition table are there.
        unit->writable = unit->number > 0 && unit->number < 32 && (config.writable >> unit->number & 1) &&
            !unit->hidden && !base->card.write_protected;
    }
}

// diskboot 53.11 ends its scan at the first unit that answers IOERR_OPENFAIL: this is for the numbers after the last
// one. A hidden unit answers like an address of a SCSI bus where there is nothing, and the scan goes on.
BYTE findUnit(struct SdDevice* base, ULONG number, struct DiskUnit** found)
{
    struct DiskUnit* unit = base->units;
    while (unit && unit->number != number) {
        unit = unit->next;
    }

    *found = unit && !unit->hidden ? unit : NULL;
    return *found ? 0 : unit ? HFERR_SelTimeout : IOERR_OPENFAIL;
}

BOOL findDisks(struct SdDevice* base)
{
    struct ExecIFace* exec = base->exec;
    struct SdCard* card = &base->card;

    if (!mapRegisters(exec, EMMC2_REGISTERS) || !mapRegisters(exec, SYSTEM_TIMER)) {
        return FALSE;
    }

    card->registers = EMMC2_REGISTERS;
    card->timer = SYSTEM_TIMER;
    if (!openSdCard(card)) {
        exec->DebugPrintF("[brcm-emmc] no card: stage %ld, error %08lx\n", (LONG)card->stage, card->error);
        return FALSE;
    }

    if (!addUnit(base, 0, card->sectors)) {
        return FALSE;
    }

    // A malformed table leaves the units found before it, and the whole card.
    struct PartitionDisk table = { card->sectors, SD_BLOCK_BYTES, base->sector, base, readSector, addContainer };
    if (!findAmigaPartitions(&table)) {
        exec->DebugPrintF("[brcm-emmc] partition table not fully read\n");
    }

    configureUnits(base);
    for (struct DiskUnit* unit = base->units; unit; unit = unit->next) {
        exec->DebugPrintF("[brcm-emmc] unit %ld: sector %lu, %lu sectors, %s\n", unit->number, unit->first, unit->count,
            unit->hidden ? "hidden" : unit->writable ? "read and write" : "read-only");
    }

    return TRUE;
}
