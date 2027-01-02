/* SPDX-License-Identifier: MPL-2.0 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

struct DriverConfig {
    uint32_t hidden;   // one bit per unit, 0 to 31
    uint32_t writable;
};

// NUL-terminated text, one option per line, ';' starts a comment. Lines that
// are not understood are left out, and the result is false.
bool readConfig(const char* text, struct DriverConfig* config);
