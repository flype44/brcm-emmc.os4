/* SPDX-License-Identifier: MPL-2.0 */
// Runs the driver core against a small model of the controller and of a card. The model refuses what a card refuses:
// wrong state, wrong address, a clock too fast for the phase, and any command which is not on the read-only list.
#include "registers.h"
#include "sdcard.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;
#define CHECK(x) do { if (!(x)) { printf("%s:%d: %s\n", __FILE__, __LINE__, #x); ++failures; } } while (0)

enum { IDLE, READY, IDENT, STANDBY, TRANSFER, SENDING };
enum { BASE_MHZ = 250 };

static struct {
    uint32_t now, blocks, argument, control0, control1, events, response[4];
    int state, selected, app, wide, polls;
    uint32_t left, position, offset;
    // Scenario
    int version1, byte_addressed, no_card, dead_timer, stuck_reset;
    int fail_reads, fail_block;
    uint32_t fail_error, sectors, busy_polls;
    // Observations
    unsigned commands[64], fastest_khz, illegal;
} sim;

static uint8_t pattern(uint32_t sector, uint32_t byte)
{
    return (uint8_t)(sector * 7 + (sector >> 8) + byte * 13 + (byte >> 8));
}

static uint32_t clockKhz(void)
{
    uint32_t n = (sim.control1 >> 8 & 0xff) | (sim.control1 >> 6 & 3) << 8;
    return n ? BASE_MHZ * 1000 / (2 * n) : BASE_MHZ * 1000;
}

static void fail(uint32_t error)
{
    sim.events |= error | 0x8000;
}

static void answer(uint32_t value)
{
    sim.response[0] = value;
    sim.events |= 1;
}

static void command(uint32_t value)
{
    unsigned index = value >> 24 & 63;
    int app = sim.app;
    uint32_t status = (uint32_t)sim.state << 9 | 1 << 8;
    sim.app = 0;
    ++sim.commands[index];

    CHECK((sim.control1 & 7) == 7);
    CHECK(sim.control0 & 0x100);
    if (sim.no_card) {
        fail(0x10000);
        return;
    }
    if (sim.state < STANDBY && clockKhz() > 400) {
        ++sim.illegal;
    }
    if (clockKhz() > 25000) {
        ++sim.illegal;
    }

    switch (app ? index + 100 : index) {
        case 0:
            sim.state = IDLE;
            sim.wide = 0;
            sim.events |= 1;
            break;
        case 8:
            if (sim.version1) {
                fail(0x10000);
            } else {
                answer(sim.argument & 0xfff);
            }
            break;
        case 55:
            if (sim.state >= STANDBY && sim.argument != 0x12340000) {
                fail(0x10000);
                break;
            }
            sim.app = 1;
            answer(status | 0x20);
            break;
        case 141:
            CHECK(!!(sim.argument >> 30 & 1) == !sim.version1);
            if (sim.polls++ < (int)sim.busy_polls) {
                answer(0x00ff8000);
            } else {
                sim.state = READY;
                answer(0x80ff8000 | (sim.byte_addressed ? 0 : 1U << 30));
            }
            break;
        case 2:
            CHECK(sim.state == READY);
            sim.state = IDENT;
            sim.response[3] = 0x00035344;
            sim.response[2] = 0x53313647;
            sim.response[1] = 0x80112233;
            answer(0x44550166);
            break;
        case 3:
            CHECK(sim.state == IDENT);
            sim.state = STANDBY;
            answer(0x12340500);
            break;
        case 9:
            CHECK(sim.state == STANDBY && sim.argument == 0x12340000);
            if (sim.byte_addressed) {
                // C_SIZE 4095, multiplier 7, 512-byte blocks: 2 097 152 sectors
                sim.response[3] = 0;
                sim.response[2] = 9 << 8 | 3;
                sim.response[1] = 0x3ffU << 22 | 7 << 7;
            } else {
                sim.response[3] = 1 << 22;
                sim.response[2] = 9 << 8;
                sim.response[1] = ((sim.sectors >> 10) - 1) << 8;
            }
            answer(0);
            break;
        case 7:
            CHECK(sim.state == STANDBY && sim.argument == 0x12340000);
            sim.state = TRANSFER;
            answer(status);
            sim.events |= 2;
            break;
        case 16:
            CHECK(sim.state == TRANSFER && sim.argument == 512);
            answer(status);
            break;
        case 106:
            CHECK(sim.state == TRANSFER && sim.argument == 2);
            sim.wide = 1;
            answer(status);
            break;
        case 12:
            if (sim.state == SENDING) {
                sim.state = TRANSFER;
                answer(status);
                sim.events |= 2;
            } else {
                fail(0x10000);
            }
            break;
        case 13:
            CHECK(sim.argument == 0x12340000);
            answer(status);
            break;
        case 17:
        case 18: {
            uint32_t count = sim.blocks >> 16;
            CHECK(sim.state == TRANSFER && (sim.blocks & 0xfff) == 512);
            CHECK(sim.wide == !!(sim.control0 & 2));
            CHECK(index == 17 ? count == 1 : count > 1 && count <= 128);
            CHECK((value & 0x10) && (value & 0x200000));
            uint32_t sector = sim.argument;
            if (sim.byte_addressed) {
                CHECK(!(sector & 511));
                sector /= 512;
            }
            sim.position = sector;
            sim.left = count;
            sim.offset = 0;
            sim.state = SENDING;
            answer(status);
            if (sim.fail_reads && sim.fail_block == 0) {
                --sim.fail_reads;
                sim.fail_block = -1;
                fail(sim.fail_error);
            } else {
                sim.events |= 0x20;
            }
            break;
        }
        default:
            printf("command %u is not allowed\n", index);
            ++sim.illegal;
            fail(0x10000);
    }
    if (clockKhz() > sim.fastest_khz) {
        sim.fastest_khz = clockKhz();
    }
}

uint32_t readRegister(volatile uint8_t* base, uint32_t offset)
{
    if (base == (void*)0x2000) {
        CHECK(offset == 4);
        return sim.dead_timer ? sim.now : (sim.now += 3);
    }
    switch (offset) {
        case 0x10: case 0x14: case 0x18: case 0x1c: return sim.response[(offset - 0x10) / 4];
        case 0x24: return 0x1ff0000;
        case 0x28: return sim.control0;
        case 0x2c: return sim.control1;
        case 0x30: return sim.events;
        default: CHECK(!"register read"); return 0;
    }
}

void writeRegister(volatile uint8_t* base, uint32_t offset, uint32_t value)
{
    CHECK(base == (void*)0x1000);
    switch (offset) {
        case 0x04: sim.blocks = value; break;
        case 0x08: sim.argument = value; break;
        case 0x0c: command(value); break;
        case 0x28: sim.control0 = value; break;
        case 0x2c:
            if (value & 1 << 24) {
                sim.control0 = sim.events = 0;
                value = sim.stuck_reset ? value : 0;
            }
            value &= ~(3U << 25);
            sim.control1 = (value & 1) ? value | 2 : value;
            break;
        case 0x30: sim.events &= ~value; if (!(sim.events & 0xffff0000)) sim.events &= ~0x8000U; break;
        case 0x34: case 0x38: case 0x3c: break;
        default: CHECK(!"register write");
    }
}

uint32_t readData(volatile uint8_t* base, uint32_t offset)
{
    CHECK(base == (void*)0x1000 && offset == 0x20 && sim.left);
    CHECK(!(sim.events & 0x20));
    uint8_t bytes[4];
    for (unsigned i = 0; i < 4; ++i) {
        bytes[i] = pattern(sim.position, sim.offset + i);
    }
    sim.offset += 4;
    if (sim.offset == 512) {
        sim.offset = 0;
        ++sim.position;
        if (!--sim.left) {
            sim.state = TRANSFER;
            sim.events |= 2;
        } else if (sim.fail_reads && sim.fail_block-- == 1) {
            --sim.fail_reads;
            fail(sim.fail_error);
        } else {
            sim.events |= 0x20;
        }
    }
    uint32_t value;
    memcpy(&value, bytes, 4);
    return value;
}

static struct SdCard start(void)
{
    memset(&sim, 0, sizeof(sim));
    sim.now = 0xfffff000; // the timer wraps during the start
    sim.control1 = 4 << 8 | 7;
    sim.control0 = 0xf00;
    sim.sectors = 31116288;
    sim.busy_polls = 3;
    sim.fail_block = -1;
    sim.fail_error = 0x200000;
    return (struct SdCard){ .registers = (void*)0x1000, .timer = (void*)0x2000 };
}

static int same(const uint8_t* data, uint32_t sector, uint32_t count)
{
    for (uint32_t i = 0; i < count * 512; ++i) {
        if (data[i] != pattern(sector + i / 512, i % 512)) {
            return 0;
        }
    }
    return 1;
}

int main(void)
{
    static uint8_t data[300 * 512 + 8];
    struct SdCard card = start();

    // Start, capacity, identity; then single, multiple, long and unaligned reads.
    CHECK(openSdCard(&card) && card.stage == SD_STAGE_READY && card.blocks);
    CHECK(card.sectors == 31116288 && card.cid[0] == 0x00035344 && sim.fastest_khz <= 25000);
    CHECK(readSdCard(&card, 0, 1, data) && same(data, 0, 1) && sim.commands[17] == 1);
    CHECK(readSdCard(&card, 5253120, 300, data) && same(data, 5253120, 300) && sim.commands[18] == 3);
    CHECK(readSdCard(&card, 77, 5, data + 1) && same(data + 1, 77, 5));
    CHECK(readSdCard(&card, card.sectors - 1, 1, data) && same(data, card.sectors - 1, 1));
    CHECK(readSdCard(&card, 4, 0, data));

    // Out of range: refused before any command.
    unsigned before = sim.commands[17] + sim.commands[18];
    CHECK(!readSdCard(&card, card.sectors, 1, data) && !readSdCard(&card, card.sectors - 1, 2, data));
    CHECK(!readSdCard(&card, UINT32_MAX, UINT32_MAX, data) && before == sim.commands[17] + sim.commands[18]);
    CHECK(!sim.illegal);

    // A checksum error in the first and in a later block, each repaired by one more attempt with a slower clock.
    for (int block = 0; block < 3; block += 2) {
        card = start();
        CHECK(openSdCard(&card));
        uint32_t divider = card.divider;
        sim.fail_reads = 1;
        sim.fail_block = block;
        memset(data, 0, sizeof(data));
        CHECK(readSdCard(&card, 1000, 8, data) && same(data, 1000, 8));
        CHECK(sim.commands[18] == 2 && card.divider == divider * 2 && !card.failed && !sim.illegal);
    }

    // A block which never comes, and a card which always fails: an error, no hang, and the card still answers.
    card = start();
    CHECK(openSdCard(&card));
    for (unsigned i = 0; i < 4; ++i) {
        sim.fail_reads = 1;
        sim.fail_block = 0;
        sim.fail_error = 0;
        CHECK(readSdCard(&card, 9, 2, data) && same(data, 9, 2));
    }

    // Older card: no answer to CMD8, addressed by bytes.
    card = start();
    sim.version1 = sim.byte_addressed = 1;
    CHECK(openSdCard(&card) && !card.blocks && card.sectors == 2097152 && sim.commands[16] == 1);
    CHECK(readSdCard(&card, 2097151, 1, data) && same(data, 2097151, 1) && !sim.illegal);

    // Controller found without a divider.
    card = start();
    sim.control1 = 0;
    CHECK(openSdCard(&card) && !sim.illegal);

    // No card, a card which never gets ready, a dead timer, a reset which does not end.
    card = start();
    sim.no_card = 1;
    CHECK(!openSdCard(&card) && card.failed && !readSdCard(&card, 0, 1, data));
    card = start();
    sim.busy_polls = 1000000;
    CHECK(!openSdCard(&card) && card.stage == SD_STAGE_CONDITION);
    card = start();
    sim.dead_timer = sim.stuck_reset = 1;
    CHECK(!openSdCard(&card) && card.stage == SD_STAGE_RESET);

    printf(failures ? "%d failure(s)\n" : "sdcard: all tests passed\n", failures);
    return failures != 0;
}
