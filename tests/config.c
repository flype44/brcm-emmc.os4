/* SPDX-License-Identifier: MPL-2.0 */
// The configuration text, on the PC.
#include "config.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

static void check(const char* text, bool understood, uint32_t hidden)
{
    // A copy of the exact size, for the address sanitizer.
    size_t size = strlen(text) + 1;
    char* copy = malloc(size);
    memcpy(copy, text, size);

    struct DriverConfig config = { 0 };
    bool result = readConfig(copy, &config);
    if (result != understood || config.hidden != hidden) {
        printf("FAILED \"%s\": %d, %08x\n", text, result, (unsigned)config.hidden);
        ++failures;
    }

    free(copy);
}

static void checkWritable(const char* text, bool understood, uint32_t hidden, uint32_t writable)
{
    struct DriverConfig config = { 0 };
    if (readConfig(text, &config) != understood || config.hidden != hidden || config.writable != writable) {
        printf("FAILED \"%s\": %08x %08x\n", text, (unsigned)config.hidden, (unsigned)config.writable);
        ++failures;
    }
}

int main(void)
{
    checkWritable("HIDE 0 1\nWRITE 2\n", true, 3, 4);
    checkWritable("write 2 3 ; both\n", true, 0, 12);
    checkWritable("HIDE 0 1\n; WRITE 2\n", true, 3, 0);
    checkWritable("WRITE\nWRITE 2 x\nWRITE2\nWRITES 2\nWRITE 32\n", false, 0, 0);
    check("", true, 0);
    check("; HIDE 1\n\n  \t\r\n", true, 0);
    check("HIDE 1", true, 2);
    check("HIDE 1\n", true, 2);
    check("; the card\r\n  hide\t1 3 ; not for OS4\r\nHide 31\r\n", true, 0x8000000a);
    check("HIDE 1;2", true, 2);
    check("HIDE 01", true, 2);
    check("HIDE", false, 0);
    check("HIDE ; 1", false, 0);
    check("HIDE 32", false, 0);
    check("HIDE 4294967297", false, 0);
    check("HIDE 1 x", false, 0);
    check("HIDE 1x", false, 0);
    check("HIDE -1", false, 0);
    check("HIDE1", false, 0);
    check("HID", false, 0);
    check("SHOW 1\nHIDE 2\n", false, 4);

    printf(failures ? "%d failure(s)\n" : "config: all tests passed\n", failures);
    return failures != 0;
}
