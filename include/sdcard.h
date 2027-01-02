/* SPDX-License-Identifier: MPL-2.0 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

// SD card behind the SDHCI controller of the BCM2711 (EMMC2), polled, one block of CPU copies at a time.
// writeSdCard() is the only function that changes the card.

enum { SD_BLOCK_BYTES = 512, SD_MAX_BLOCKS = 128 };

enum SdStage {
    SD_STAGE_NONE, SD_STAGE_RESET, SD_STAGE_CLOCK, SD_STAGE_IDLE, SD_STAGE_CONDITION, SD_STAGE_IDENTIFY,
    SD_STAGE_CAPACITY, SD_STAGE_SELECT, SD_STAGE_BUS, SD_STAGE_READY
};

struct SdCard {
    volatile uint8_t* registers; // EMMC2
    volatile uint8_t* timer;     // BCM system timer, 1 MHz
    uint32_t response[4];
    uint32_t cid[4];             // most significant word first, without its checksum
    uint32_t sectors;
    uint32_t address;            // relative card address, in the upper half
    uint32_t divider;            // the base clock is divided by twice this value
    uint32_t error;              // last interrupt status with an error, zero after a timeout
    enum SdStage stage;          // how far openSdCard() came
    bool blocks;                 // addressed by blocks (SDHC, SDXC), not by bytes
    bool write_protected;        // by the card itself
    bool failed;
};

// Set registers and timer, leave the rest at zero. The previous system must have left the card powered, at 3.3 V,
// with its clock running: the clock divider found here is the only hint of the base clock.
bool openSdCard(struct SdCard* card);
bool readSdCard(struct SdCard* card, uint32_t sector, uint32_t count, void* data);
// True once the card has programmed everything and reports no error. After a failure the sectors may hold the old data,
// the new data, or neither.
bool writeSdCard(struct SdCard* card, uint32_t sector, uint32_t count, const void* data);
