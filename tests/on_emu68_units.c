/* SPDX-License-Identifier: MPL-2.0 */
// Runs tests/units.c under AmigaOS 3 with ppcrun. Same warning as on_emu68.c: it takes the card away from AmigaOS 3.
#include <stdio.h>

int testUnits(void (*output)(const char* text, unsigned long a, unsigned long b));

static void output(const char* text, unsigned long a, unsigned long b)
{
    printf(text, a, b);
}

int main(void)
{
    int failures = testUnits(output);
    printf(failures ? "%d failure(s)\n" : "units: all tests passed\n", failures);
    return failures ? 20 : 0;
}
