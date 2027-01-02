/* SPDX-License-Identifier: MPL-2.0 */
// Derived from sata.device, src/io.c (AmigaPorts, MPL-2.0).
#include "disk.h"

#include <devices/newstyle.h>
#include <devices/scsidisk.h>
#include <devices/trackdisk.h>
#include <exec/errors.h>

static const UWORD supported[] = {CMD_READ, CMD_WRITE, CMD_UPDATE, CMD_CLEAR,
    TD_FORMAT, TD_CHANGENUM, TD_CHANGESTATE, TD_GETDRIVETYPE, TD_GETGEOMETRY,
    TD_PROTSTATUS, TD_MOTOR, TD_READ64, TD_WRITE64, TD_FORMAT64,
    NSCMD_DEVICEQUERY, NSCMD_TD_READ64, NSCMD_TD_WRITE64, NSCMD_TD_FORMAT64, HD_SCSICMD, 0};

LONG moveBlocks(struct DiskUnit* unit, enum Direction direction, APTR data, uint64_t offset, ULONG length, ULONG* actual)
{
    *actual = 0;
    if (direction == TO_DISK && !unit->writable) {
        return TDERR_WriteProt;
    }

    if (offset % SD_BLOCK_BYTES || length % SD_BLOCK_BYTES) {
        return IOERR_BADLENGTH;
    }

    uint64_t block = offset / SD_BLOCK_BYTES;
    ULONG count = length / SD_BLOCK_BYTES;
    if (block > unit->count || count > unit->count - block) {
        return TDERR_SeekError;
    }

    if (length && (!data || length - 1 > ~(ULONG)data)) {
        return IOERR_BADADDRESS;
    }

    while (count) {
        if (unit->abort) {
            return IOERR_ABORTED;
        }

        ULONG chunk = count < SD_MAX_BLOCKS ? count : SD_MAX_BLOCKS;
        ULONG sector = unit->first + (ULONG)block;
        UBYTE* part = (UBYTE*)data + *actual;
        if (!(direction == TO_DISK ? writeSdCard(unit->card, sector, chunk, part)
                                   : readSdCard(unit->card, sector, chunk, part))) {
            return TDERR_NotSpecified;
        }

        *actual += chunk * SD_BLOCK_BYTES;
        block += chunk;
        count -= chunk;
    }

    return 0;
}

void performIO(struct IOStdReq* request)
{
    struct DiskUnit* unit = (void*)request->io_Unit;
    ULONG high = request->io_Actual;
    ULONG command = request->io_Command;
    request->io_Actual = 0;

    switch (command) {
        case HD_SCSICMD:
            performScsi(request);
            break;
        case CMD_READ:
            request->io_Error = moveBlocks(unit, FROM_DISK, request->io_Data, request->io_Offset, request->io_Length,
                &request->io_Actual);
            break;
        case TD_READ64:
        case NSCMD_TD_READ64:
            request->io_Error = moveBlocks(unit, FROM_DISK, request->io_Data, (uint64_t)high << 32 | request->io_Offset,
                request->io_Length, &request->io_Actual);
            break;
        case CMD_WRITE:
        case TD_FORMAT:
            request->io_Error = moveBlocks(unit, TO_DISK, request->io_Data, request->io_Offset, request->io_Length,
                &request->io_Actual);
            break;
        case TD_WRITE64:
        case TD_FORMAT64:
        case NSCMD_TD_WRITE64:
        case NSCMD_TD_FORMAT64:
            request->io_Error = moveBlocks(unit, TO_DISK, request->io_Data, (uint64_t)high << 32 | request->io_Offset,
                request->io_Length, &request->io_Actual);
            break;
        case TD_PROTSTATUS:
            request->io_Actual = !unit->writable;
            break;
        case CMD_UPDATE: // Nothing is held back: a write is answered when it is on the card.
        case CMD_CLEAR:
        case TD_CHANGENUM:
        case TD_MOTOR:
            break;
        case TD_CHANGESTATE:
            request->io_Actual = unit->card->failed;
            break;
        case TD_GETDRIVETYPE:
            request->io_Actual = DG_DIRECT_ACCESS;
            break;
        case TD_GETGEOMETRY: {
            if (!request->io_Data || request->io_Length < sizeof(struct DriveGeometry)) {
                request->io_Error = IOERR_BADLENGTH;
                break;
            }

            // Linear logical geometry; RDB's partition geometry remains authoritative.
            struct DriveGeometry* geometry = request->io_Data;
            *geometry = (struct DriveGeometry){0};
            geometry->dg_SectorSize = SD_BLOCK_BYTES;
            geometry->dg_TotalSectors = geometry->dg_Cylinders = unit->count;
            geometry->dg_CylSectors = geometry->dg_Heads = geometry->dg_TrackSectors = 1;
            geometry->dg_DeviceType = DG_DIRECT_ACCESS;
            request->io_Actual = sizeof(*geometry);
            break;
        }

        case NSCMD_DEVICEQUERY: {
            struct NSDeviceQueryResult* result = request->io_Data;
            if (!result || request->io_Length < sizeof(*result)) {
                request->io_Error = IOERR_BADLENGTH;
                break;
            }

            if (result->DevQueryFormat) {
                request->io_Error = IOERR_NOCMD;
                break;
            }

            result->SizeAvailable = sizeof(*result);
            result->DeviceType = NSDEVTYPE_TRACKDISK;
            result->DeviceSubType = 0;
            result->SupportedCommands = (UWORD*)supported;
            request->io_Actual = sizeof(*result);
            break;
        }

        default:
            request->io_Error = IOERR_NOCMD;
            break;
    }
}
