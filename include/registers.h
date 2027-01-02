/* SPDX-License-Identifier: MPL-2.0 */
#pragma once

#include <stdint.h>

#ifdef SD_TEST
uint32_t readRegister(volatile uint8_t* base, uint32_t offset);
void writeRegister(volatile uint8_t* base, uint32_t offset, uint32_t value);
uint32_t readData(volatile uint8_t* base, uint32_t offset);
void writeData(volatile uint8_t* base, uint32_t offset, uint32_t value);
#else
// The registers are little-endian. eieio keeps the accesses in order.
static inline uint32_t readRegister(volatile uint8_t* base, uint32_t offset)
{
    uint32_t value;
    __asm__ volatile ("lwbrx %0,%y1\n\teieio" : "=r"(value) : "Z"(*(volatile uint32_t*)(base + offset)));
    return value;
}

static inline void writeRegister(volatile uint8_t* base, uint32_t offset, uint32_t value)
{
    __asm__ volatile ("stwbrx %1,%y0\n\teieio" : "=Z"(*(volatile uint32_t*)(base + offset)) : "r"(value));
}

// The data port has the bytes in the order of the card: no swap.
static inline uint32_t readData(volatile uint8_t* base, uint32_t offset)
{
    uint32_t value = *(volatile uint32_t*)(base + offset);
    __asm__ volatile ("eieio");
    return value;
}

static inline void writeData(volatile uint8_t* base, uint32_t offset, uint32_t value)
{
    *(volatile uint32_t*)(base + offset) = value;
    __asm__ volatile ("eieio");
}
#endif
