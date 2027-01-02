/* SPDX-License-Identifier: MPL-2.0 */
// The order of the start sequence follows Michal Schulz's brcm-emmc.device (MPL-2.0).
#include "sdcard.h"
#include "registers.h"

#include <stddef.h>

enum {
    TIMER_LOW = 0x04
};

enum {
    EMMC_BLOCKS = 0x04,
    EMMC_ARGUMENT = 0x08,
    EMMC_COMMAND = 0x0c,
    EMMC_RESPONSE = 0x10,
    EMMC_DATA = 0x20,
    EMMC_STATUS = 0x24,
    EMMC_CONTROL0 = 0x28,
    EMMC_CONTROL1 = 0x2c,
    EMMC_EVENTS = 0x30,
    EMMC_EVENT_MASK = 0x34,
    EMMC_IRQ_ENABLE = 0x38,
    EMMC_CONTROL2 = 0x3c
};

enum {
    STATUS_COMMAND_BUSY = 1 << 0,
    STATUS_DATA_BUSY = 1 << 1
};

enum {
    CONTROL0_FOUR_BITS = 1 << 1,
    CONTROL0_POWER_MASK = 0xff00,
    CONTROL0_3V3 = 0x0e00,
    CONTROL0_POWER_ON = 0x0100
};

enum {
    CONTROL1_CLOCK = 1 << 0,
    CONTROL1_STABLE = 1 << 1,
    CONTROL1_CARD_CLOCK = 1 << 2,
    CONTROL1_DIVIDER = 0xffe0,
    CONTROL1_TIMEOUT_MASK = 15 << 16,
    CONTROL1_TIMEOUT = 14 << 16,
    CONTROL1_RESET_ALL = 1 << 24,
    CONTROL1_RESET_COMMAND = 1 << 25,
    CONTROL1_RESET_DATA = 1 << 26
};

enum {
    EVENT_COMMAND_DONE = 1 << 0,
    EVENT_TRANSFER_DONE = 1 << 1,
    EVENT_WRITE_READY = 1 << 4,
    EVENT_READ_READY = 1 << 5,
    EVENT_ERROR = 1 << 15
};

#define EVENT_ERRORS 0xffff0000U
#define EVENT_DATA_TIMEOUT 0x00100000U

enum {
    AUTO_STOP = 1 << 2,
    COUNT_BLOCKS = 1 << 1,
    FROM_CARD = 1 << 4,
    MULTIPLE = 1 << 5,
    RESPONSE_LONG = 1 << 16,
    RESPONSE_SHORT = 2 << 16,
    RESPONSE_BUSY = 3 << 16,
    RESPONSE_MASK = 3 << 16,
    CHECK_CRC = 1 << 19,
    WITH_DATA = 1 << 21,
    ABORT = 3 << 22
};

#define INDEX(n) ((uint32_t)(n) << 24)
#define R1 (RESPONSE_SHORT | CHECK_CRC)
#define R1B (RESPONSE_BUSY | CHECK_CRC)
#define R2 (RESPONSE_LONG | CHECK_CRC)
#define R3 RESPONSE_SHORT

#define GO_IDLE INDEX(0)
#define ALL_SEND_CID (INDEX(2) | R2)
#define SEND_ADDRESS (INDEX(3) | R1)
#define SET_BUS_WIDTH (INDEX(6) | R1) // after APP_COMMAND
#define SELECT_CARD (INDEX(7) | R1B)
#define SEND_CONDITION (INDEX(8) | R1)
#define SEND_CSD (INDEX(9) | R2)
#define STOP (INDEX(12) | R1B | ABORT)
#define SEND_STATUS (INDEX(13) | R1)
#define SET_BLOCK_LENGTH (INDEX(16) | R1)
#define READ_SINGLE (INDEX(17) | R1 | WITH_DATA | FROM_CARD)
#define READ_MULTIPLE (INDEX(18) | R1 | WITH_DATA | FROM_CARD | MULTIPLE | COUNT_BLOCKS | AUTO_STOP)
#define WRITE_SINGLE (INDEX(24) | R1 | WITH_DATA)
#define WRITE_MULTIPLE (INDEX(25) | R1 | WITH_DATA | MULTIPLE | COUNT_BLOCKS | AUTO_STOP)
#define OPERATING_CONDITION (INDEX(41) | R3) // after APP_COMMAND
#define APP_COMMAND (INDEX(55) | R1)

#define CARD_ERRORS 0xfdf90008U // R1: every error bit of the card status
#define CARD_STATE(status) ((status) >> 9 & 15)
enum { STATE_TRANSFER = 4 };
#define CSD_WRITE_PROTECT 0x30U // permanent or temporary, in the lowest word of the response

enum {
    MILLISECOND = 1000,
    COMMAND_TIMEOUT = 500 * MILLISECOND,
    DATA_TIMEOUT = 1000 * MILLISECOND,
    ATTEMPTS = 4,
    DIVIDER_MAX = 0x3ff
};

struct Deadline {
    uint32_t start, limit, last, stuck;
};

static struct Deadline startDeadline(struct SdCard* card, uint32_t microseconds)
{
    uint32_t now = readRegister(card->timer, TIMER_LOW);
    return (struct Deadline){ now, microseconds, now, 0 };
}

// A timer which does not count must not hang the system: give up after a million equal readings.
static bool expired(struct SdCard* card, struct Deadline* deadline)
{
    uint32_t now = readRegister(card->timer, TIMER_LOW);
    if (now != deadline->last) {
        deadline->last = now;
        deadline->stuck = 0;
    } else if (++deadline->stuck > 1000000) {
        return true;
    }

    return now - deadline->start > deadline->limit;
}

static void delay(struct SdCard* card, uint32_t microseconds)
{
    struct Deadline deadline = startDeadline(card, microseconds);
    while (!expired(card, &deadline)) {
    }
}

static bool waitClear(struct SdCard* card, uint32_t offset, uint32_t mask, uint32_t microseconds)
{
    struct Deadline deadline = startDeadline(card, microseconds);
    while (readRegister(card->registers, offset) & mask) {
        if (expired(card, &deadline)) {
            return !(readRegister(card->registers, offset) & mask);
        }
    }

    return true;
}

// Wait for one event or any error. The caller acknowledges the event.
static bool waitEvent(struct SdCard* card, uint32_t event, uint32_t microseconds)
{
    struct Deadline deadline = startDeadline(card, microseconds);
    uint32_t events;
    bool last = false;

    for (;;) {
        events = readRegister(card->registers, EMMC_EVENTS);
        if ((events & (event | EVENT_ERROR)) || last) {
            break;
        }

        last = expired(card, &deadline);
    }

    // SDHCI 2.2.17: a completed transfer overrides a data timeout.
    uint32_t errors = events & EVENT_ERRORS;
    if (event == EVENT_TRANSFER_DONE && (events & event)) {
        errors &= ~EVENT_DATA_TIMEOUT;
    }

    card->error = errors;
    return (events & event) && !errors;
}

static bool resetLines(struct SdCard* card, uint32_t lines)
{
    uint32_t control = readRegister(card->registers, EMMC_CONTROL1);
    writeRegister(card->registers, EMMC_CONTROL1, control | lines);
    return waitClear(card, EMMC_CONTROL1, lines, 100 * MILLISECOND);
}

static void takeBlock(struct SdCard* card, uint8_t* data, uint32_t bytes)
{
    if (!((uintptr_t)data & 3)) {
        uint32_t* words = (uint32_t*)(void*)data;
        for (uint32_t i = 0; i < bytes / 4; ++i) {
            words[i] = readData(card->registers, EMMC_DATA);
        }
        return;
    }

    for (uint32_t i = 0; i < bytes; i += 4) {
        union { uint32_t word; uint8_t bytes[4]; } value = { readData(card->registers, EMMC_DATA) };
        for (unsigned j = 0; j < 4; ++j) {
            data[i + j] = value.bytes[j];
        }
    }
}

static void giveBlock(struct SdCard* card, const uint8_t* data, uint32_t bytes)
{
    if (!((uintptr_t)data & 3)) {
        const uint32_t* words = (const uint32_t*)(const void*)data;
        for (uint32_t i = 0; i < bytes / 4; ++i) {
            writeData(card->registers, EMMC_DATA, words[i]);
        }
        return;
    }

    for (uint32_t i = 0; i < bytes; i += 4) {
        union { uint32_t word; uint8_t bytes[4]; } value;
        for (unsigned j = 0; j < 4; ++j) {
            value.bytes[j] = data[i + j];
        }
        writeData(card->registers, EMMC_DATA, value.word);
    }
}

// The command says which of the two buffers is used: input with FROM_CARD, else output.
static bool transfer(struct SdCard* card, uint32_t command, uint32_t argument, uint8_t* input, const uint8_t* output,
    uint32_t blocks)
{
    uint32_t ready = command & FROM_CARD ? EVENT_READ_READY : EVENT_WRITE_READY;
    bool busy = (command & RESPONSE_MASK) == RESPONSE_BUSY;
    uint32_t inhibit = STATUS_COMMAND_BUSY;
    if ((command & WITH_DATA) || (busy && (command & ABORT) != ABORT)) {
        inhibit |= STATUS_DATA_BUSY;
    }

    card->error = 0;
    if (!waitClear(card, EMMC_STATUS, inhibit, COMMAND_TIMEOUT)) {
        return false;
    }

    writeRegister(card->registers, EMMC_EVENTS, 0xffffffff);
    writeRegister(card->registers, EMMC_BLOCKS, blocks << 16 | (blocks ? SD_BLOCK_BYTES : 0));
    writeRegister(card->registers, EMMC_ARGUMENT, argument);
    writeRegister(card->registers, EMMC_COMMAND, command);

    if (!waitEvent(card, EVENT_COMMAND_DONE, COMMAND_TIMEOUT)) {
        return false;
    }

    writeRegister(card->registers, EMMC_EVENTS, EVENT_COMMAND_DONE);
    for (unsigned i = 0; i < 4; ++i) {
        card->response[i] = readRegister(card->registers, EMMC_RESPONSE + 4 * i);
    }

    for (uint32_t i = 0; i < blocks; ++i) {
        if (!waitEvent(card, ready, DATA_TIMEOUT)) {
            return false;
        }

        // Acknowledge first: emptying or filling the buffer lets the next block raise the event again.
        writeRegister(card->registers, EMMC_EVENTS, ready);
        if (command & FROM_CARD) {
            takeBlock(card, input + i * SD_BLOCK_BYTES, SD_BLOCK_BYTES);
        } else {
            giveBlock(card, output + i * SD_BLOCK_BYTES, SD_BLOCK_BYTES);
        }
    }

    if (busy || blocks) {
        if (!waitEvent(card, EVENT_TRANSFER_DONE, DATA_TIMEOUT)) {
            return false;
        }
    }

    writeRegister(card->registers, EMMC_EVENTS, 0xffffffff);
    return true;
}

static bool sendCommand(struct SdCard* card, uint32_t command, uint32_t argument)
{
    if (transfer(card, command, argument, NULL, NULL, 0)) {
        return true;
    }

    uint32_t error = card->error;
    resetLines(card, CONTROL1_RESET_COMMAND | CONTROL1_RESET_DATA);
    writeRegister(card->registers, EMMC_EVENTS, 0xffffffff);
    card->error = error;
    return false;
}

static bool sendAppCommand(struct SdCard* card, uint32_t command, uint32_t argument)
{
    return sendCommand(card, APP_COMMAND, card->address) && sendCommand(card, command, argument);
}

static bool setDivider(struct SdCard* card, uint32_t divider)
{
    if (divider > DIVIDER_MAX) {
        divider = DIVIDER_MAX;
    }

    if (!waitClear(card, EMMC_STATUS, STATUS_COMMAND_BUSY | STATUS_DATA_BUSY, COMMAND_TIMEOUT)) {
        return false;
    }

    uint32_t control = readRegister(card->registers, EMMC_CONTROL1) & ~(uint32_t)CONTROL1_CARD_CLOCK;
    writeRegister(card->registers, EMMC_CONTROL1, control);
    delay(card, 2 * MILLISECOND);

    control &= ~(uint32_t)(CONTROL1_DIVIDER | CONTROL1_TIMEOUT_MASK);
    control |= (divider & 0xff) << 8 | (divider >> 8) << 6 | CONTROL1_TIMEOUT | CONTROL1_CLOCK;
    writeRegister(card->registers, EMMC_CONTROL1, control);

    struct Deadline deadline = startDeadline(card, 1000 * MILLISECOND);
    while (!(readRegister(card->registers, EMMC_CONTROL1) & CONTROL1_STABLE)) {
        if (expired(card, &deadline)) {
            return false;
        }
    }

    writeRegister(card->registers, EMMC_CONTROL1, control | CONTROL1_CARD_CLOCK);
    delay(card, 2 * MILLISECOND);
    card->divider = divider;
    return true;
}

static uint32_t inheritedDivider(struct SdCard* card)
{
    uint32_t control = readRegister(card->registers, EMMC_CONTROL1);
    return (control >> 8 & 0xff) | (control >> 6 & 3) << 8;
}

static bool resetController(struct SdCard* card)
{
    uint32_t control = readRegister(card->registers, EMMC_CONTROL1);
    writeRegister(card->registers, EMMC_IRQ_ENABLE, 0);
    control &= ~(uint32_t)(CONTROL1_CARD_CLOCK | CONTROL1_CLOCK);
    writeRegister(card->registers, EMMC_CONTROL1, control | CONTROL1_RESET_ALL);

    if (!waitClear(card, EMMC_CONTROL1, CONTROL1_RESET_ALL | CONTROL1_RESET_COMMAND | CONTROL1_RESET_DATA,
            1000 * MILLISECOND)) {
        return false;
    }

    // One bit wide, normal speed, no DMA, 3.3 V.
    writeRegister(card->registers, EMMC_CONTROL2, 0);
    writeRegister(card->registers, EMMC_CONTROL0, CONTROL0_3V3);
    delay(card, 2 * MILLISECOND);
    writeRegister(card->registers, EMMC_CONTROL0, CONTROL0_3V3 | CONTROL0_POWER_ON);
    delay(card, 2 * MILLISECOND);
    return true;
}

static uint32_t capacity(const uint32_t csd[4])
{
    // The controller drops the checksum: bit n of the CSD is bit n - 8 of the response.
    switch (csd[3] >> 22 & 3) {
        case 0: {
            uint32_t size = (csd[2] & 3) << 10 | csd[1] >> 22;
            uint32_t multiplier = (csd[1] >> 7 & 7) + 2;
            uint32_t length = csd[2] >> 8 & 15;
            return length < 9 || length > 11 ? 0 : (size + 1) << (multiplier + length - 9);
        }

        case 1: {
            uint32_t size = (csd[1] >> 8 & 0x3fffff) + 1;
            return size > UINT32_MAX >> 10 ? UINT32_MAX : size << 10;
        }

        default:
            return 0;
    }
}

static bool powerUp(struct SdCard* card)
{
    // A card older than version 2.00 does not answer this command.
    uint32_t high_capacity = 0;
    if (sendCommand(card, SEND_CONDITION, 0x1aa)) {
        if ((card->response[0] & 0xfff) != 0x1aa) {
            return false;
        }

        high_capacity = UINT32_C(1) << 30;
    }

    struct Deadline deadline = startDeadline(card, 2000 * MILLISECOND);
    for (;;) {
        if (!sendAppCommand(card, OPERATING_CONDITION, 0x00ff8000 | high_capacity)) {
            return false;
        }

        if (card->response[0] >> 31) {
            card->blocks = (card->response[0] >> 30) & 1;
            return true;
        }

        if (expired(card, &deadline)) {
            return false;
        }

        delay(card, 10 * MILLISECOND);
    }
}

bool openSdCard(struct SdCard* card)
{
    card->failed = true;
    card->address = 0;
    card->sectors = 0;

    // The 68k driver runs the card at 50 MHz or just below. Half of it is the limit of a card after a reset, and
    // 1/128 is in the identification range. Without a divider, take values for the 250 MHz it asks the firmware for.
    uint32_t inherited = inheritedDivider(card);
    uint32_t slow = inherited ? inherited * 128 : 511;
    uint32_t normal = inherited ? inherited * 2 : 5;

    card->stage = SD_STAGE_RESET;
    if (!resetController(card)) {
        return false;
    }

    card->stage = SD_STAGE_CLOCK;
    if (!setDivider(card, slow)) {
        return false;
    }

    writeRegister(card->registers, EMMC_EVENTS, 0xffffffff);
    writeRegister(card->registers, EMMC_EVENT_MASK, 0xfffffeff); // everything but the SDIO card interrupt

    card->stage = SD_STAGE_IDLE;
    if (!sendCommand(card, GO_IDLE, 0)) {
        return false;
    }

    delay(card, 2 * MILLISECOND);
    card->stage = SD_STAGE_CONDITION;
    if (!powerUp(card)) {
        return false;
    }

    card->stage = SD_STAGE_IDENTIFY;
    if (!sendCommand(card, ALL_SEND_CID, 0)) {
        return false;
    }

    for (unsigned i = 0; i < 4; ++i) {
        card->cid[i] = card->response[3 - i];
    }

    if (!sendCommand(card, SEND_ADDRESS, 0)) {
        return false;
    }

    card->address = card->response[0] & 0xffff0000U;
    card->stage = SD_STAGE_CAPACITY;
    if (!sendCommand(card, SEND_CSD, card->address)) {
        return false;
    }

    card->sectors = capacity(card->response);
    card->write_protected = (card->response[0] & CSD_WRITE_PROTECT) != 0;
    if (!card->sectors) {
        return false;
    }

    card->stage = SD_STAGE_SELECT;
    if (!setDivider(card, normal) || !sendCommand(card, SELECT_CARD, card->address) ||
        (!card->blocks && !sendCommand(card, SET_BLOCK_LENGTH, SD_BLOCK_BYTES))) {
        return false;
    }

    // Four data lines are mandatory for an SD memory card.
    card->stage = SD_STAGE_BUS;
    if (!sendAppCommand(card, SET_BUS_WIDTH, 2)) {
        return false;
    }

    uint32_t control = readRegister(card->registers, EMMC_CONTROL0);
    writeRegister(card->registers, EMMC_CONTROL0, control | CONTROL0_FOUR_BITS);
    card->stage = SD_STAGE_READY;
    card->failed = false;
    return true;
}

// Bring the card back to the transfer state, with a slower clock in case the lines were the problem.
static bool recover(struct SdCard* card)
{
    if (!resetLines(card, CONTROL1_RESET_COMMAND | CONTROL1_RESET_DATA)) {
        return false;
    }

    // Refused when the card has already stopped.
    sendCommand(card, STOP, 0);

    // A card may take 500 ms to program what it has got.
    struct Deadline deadline = startDeadline(card, 1000 * MILLISECOND);
    for (;;) {
        if (sendCommand(card, SEND_STATUS, card->address) && CARD_STATE(card->response[0]) == STATE_TRANSFER) {
            return setDivider(card, card->divider * 2);
        }

        if (expired(card, &deadline)) {
            return false;
        }

        delay(card, MILLISECOND);
    }
}

static bool readChunk(struct SdCard* card, uint32_t sector, uint32_t count, uint8_t* data)
{
    uint32_t argument = card->blocks ? sector : sector * SD_BLOCK_BYTES;

    for (unsigned attempt = 0; attempt < ATTEMPTS; ++attempt) {
        if (transfer(card, count > 1 ? READ_MULTIPLE : READ_SINGLE, argument, data, NULL, count) &&
            !(card->response[0] & CARD_ERRORS)) {
            return true;
        }

        uint32_t error = card->error;
        if (!recover(card)) {
            card->error = error;
            card->failed = true;
            return false;
        }

        card->error = error;
    }

    return false;
}

// The card takes the data first and programs it afterwards: what went wrong then is only in its status.
static bool finishWrite(struct SdCard* card, bool stopped)
{
    // The controller keeps the answer to its own STOP there. Reading the status again would not show these errors.
    if (stopped && (readRegister(card->registers, EMMC_RESPONSE + 12) & CARD_ERRORS)) {
        return false;
    }

    struct Deadline deadline = startDeadline(card, DATA_TIMEOUT);
    for (;;) {
        if (!sendCommand(card, SEND_STATUS, card->address) || (card->response[0] & CARD_ERRORS)) {
            return false;
        }

        if (CARD_STATE(card->response[0]) == STATE_TRANSFER) {
            return true;
        }

        if (expired(card, &deadline)) {
            return false;
        }
    }
}

static bool writeChunk(struct SdCard* card, uint32_t sector, uint32_t count, const uint8_t* data)
{
    uint32_t argument = card->blocks ? sector : sector * SD_BLOCK_BYTES;

    // The same data to the same place again does no harm.
    for (unsigned attempt = 0; attempt < ATTEMPTS; ++attempt) {
        if (transfer(card, count > 1 ? WRITE_MULTIPLE : WRITE_SINGLE, argument, NULL, data, count) &&
            !(card->response[0] & CARD_ERRORS) && finishWrite(card, count > 1)) {
            return true;
        }

        uint32_t error = card->error;
        if (!recover(card)) {
            card->error = error;
            card->failed = true;
            return false;
        }

        card->error = error;
    }

    return false;
}

static bool validRange(const struct SdCard* card, uint32_t sector, uint32_t count, const void* data)
{
    return !card->failed && data && sector <= card->sectors && count <= card->sectors - sector;
}

bool readSdCard(struct SdCard* card, uint32_t sector, uint32_t count, void* data)
{
    if (!validRange(card, sector, count, data)) {
        return false;
    }

    uint8_t* output = data;
    while (count) {
        uint32_t chunk = count < SD_MAX_BLOCKS ? count : SD_MAX_BLOCKS;
        if (!readChunk(card, sector, chunk, output)) {
            return false;
        }

        sector += chunk;
        count -= chunk;
        output += chunk * SD_BLOCK_BYTES;
    }

    return true;
}

bool writeSdCard(struct SdCard* card, uint32_t sector, uint32_t count, const void* data)
{
    if (!validRange(card, sector, count, data) || card->write_protected) {
        return false;
    }

    const uint8_t* input = data;
    while (count) {
        uint32_t chunk = count < SD_MAX_BLOCKS ? count : SD_MAX_BLOCKS;
        if (!writeChunk(card, sector, chunk, input)) {
            return false;
        }

        sector += chunk;
        count -= chunk;
        input += chunk * SD_BLOCK_BYTES;
    }

    return true;
}
