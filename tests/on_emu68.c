/* SPDX-License-Identifier: MPL-2.0 */
// The driver core run by Emu68's PowerPC from AmigaOS 3 (ppcrun), on the real or emulated controller, read-only.
// It takes the card away from the 68k driver: run it on a test machine with nothing else using the card.
#include "registers.h"
#include "sdcard.h"

#include <stdio.h>
#include <string.h>

static uint8_t data[256 * SD_BLOCK_BYTES + 4] __attribute__((aligned(64)));
static uint8_t again[256 * SD_BLOCK_BYTES + 4] __attribute__((aligned(64)));

static uint32_t sum(const uint8_t* bytes, uint32_t count)
{
    uint32_t a = 1, b = 0;
    while (count--) {
        a = (a + *bytes++) % 65521;
        b = (b + a) % 65521;
    }
    return b << 16 | a;
}

int main(void)
{
    static struct SdCard card;
    card.registers = (volatile uint8_t*)0xf2340000;
    card.timer = (volatile uint8_t*)0xf2003000;

    printf("version %08lx control1 %08lx\n", (unsigned long)readRegister(card.registers, 0xfc),
        (unsigned long)readRegister(card.registers, 0x2c));
    uint32_t start = readRegister(card.timer, 4);
    bool ok = openSdCard(&card);
    printf("open %d stage %d error %08lx, %lu us\n", ok, card.stage, (unsigned long)card.error,
        (unsigned long)(readRegister(card.timer, 4) - start));
    printf("sectors %lu divider %lu blocks %d cid %08lx %08lx\n", (unsigned long)card.sectors,
        (unsigned long)card.divider, card.blocks, (unsigned long)card.cid[0], (unsigned long)card.cid[1]);
    if (!ok) {
        return 20;
    }

    static const uint32_t places[] = { 0, 1052672, 5253120, 5255168 };
    for (unsigned i = 0; i < 4; ++i) {
        ok = readSdCard(&card, places[i], 256, data);
        bool second = readSdCard(&card, places[i], 1, again + 1);
        printf("%lu: %d %d adler %08lx same %d tail %02x%02x\n", (unsigned long)places[i], ok, second,
            (unsigned long)sum(data, 256 * SD_BLOCK_BYTES), !memcmp(data, again + 1, SD_BLOCK_BYTES), data[510], data[511]);
    }
    return 0;
}
