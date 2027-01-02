/* SPDX-License-Identifier: MPL-2.0 */
// HIDE <unit> [<unit> ...]    these units cannot be opened
// WRITE <unit> [<unit> ...]   these units can be written to, all others are read-only
#include "config.h"

#include <stddef.h>

static bool isBlank(char c)
{
    return c == ' ' || c == '\t' || c == '\r';
}

static bool isEnd(char c)
{
    return !c || c == '\n' || c == ';';
}

static const char* skipBlanks(const char* text)
{
    while (isBlank(*text)) {
        ++text;
    }

    return text;
}

static bool readKeyword(const char** text, const char* keyword)
{
    const char* at = *text;

    while (*keyword) {
        char c = *at++;
        if (c >= 'a' && c <= 'z') {
            c -= 'a' - 'A';
        }

        if (c != *keyword++) {
            return false;
        }
    }

    if (!isBlank(*at) && !isEnd(*at)) {
        return false;
    }

    *text = at;
    return true;
}

static bool readUnits(const char* text, uint32_t* units)
{
    uint32_t found = 0;

    text = skipBlanks(text);
    while (!isEnd(*text)) {
        uint32_t number = 0;
        const char* start = text;

        while (*text >= '0' && *text <= '9' && number < 32) {
            number = number * 10 + (uint32_t)(*text++ - '0');
        }

        if (text == start || number > 31 || (!isBlank(*text) && !isEnd(*text))) {
            return false;
        }

        found |= 1U << number;
        text = skipBlanks(text);
    }

    *units |= found;
    return found != 0;
}

bool readConfig(const char* text, struct DriverConfig* config)
{
    bool understood = true;

    while (*text) {
        text = skipBlanks(text);
        if (!isEnd(*text)) {
            uint32_t* units = readKeyword(&text, "HIDE") ? &config->hidden :
                readKeyword(&text, "WRITE") ? &config->writable : NULL;
            if (!units || !readUnits(text, units)) {
                understood = false;
            }
        }

        while (*text && *text != '\n') {
            ++text;
        }

        if (*text) {
            ++text;
        }
    }

    return understood;
}
