/* Disk 2 776ca..7792c: file blocks in the load/save menu.
   The last four bytes are two big-endian word sums. */
#include "menu.h"
#include <stdio.h>
#include <string.h>

static unsigned read_word(const unsigned char *p) {
    return p[0] * 256u + p[1];
}

static void write_sums(unsigned char *data, size_t length) {
    uint16_t sum = 0, rotated = 0;
    for (size_t i = 0; i < length; i++) {
        sum = (uint16_t)(sum + data[i]);                        /* 7d03e */
        rotated = (uint16_t)((rotated << 3) | (rotated >> 13)); /* 7d01e */
        rotated = (uint16_t)(rotated + data[i]);
    }
    data[length] = (unsigned char)(sum >> 8);
    data[length + 1] = (unsigned char)sum;
    data[length + 2] = (unsigned char)(rotated >> 8);
    data[length + 3] = (unsigned char)rotated;
}

/* A loaded record can improve either session independently. */
static void merge_lap_records(unsigned char *records, const unsigned char *source) {
    for (int i = 0; i < 16; i++, source += 94) {
        for (int j = 0; j < 16; j++) {
            unsigned char *dest = records + 94 * j;
            if (read_word(dest) != read_word(source))
                continue;
            for (int at = 2; at <= 48; at += 46) {
                if (memcmp(source + at + 38, dest + at + 38, 4) < 0)
                    memcpy(dest + at, source + at, 46);
            }
            break;
        }
    }
}
static bool valid_names(const unsigned char *p, int count, int width) {
    for (int i = 0; i < count; i++, p += width) {
        int j = 0;
        while (j < width && p[j]) {
            if (p[j] < 32 || p[j] > 126)
                return false;
            j++;
        }
        if (j == width)
            return false;
    }
    return true;
}

/* $784cc, $7af14. Each stored setup uses the same limits as the sliders
   in the garage. Adjacent gears can be equal when the mouse sets them. */
static bool valid_setup(const unsigned char *p) {
    if (p[0] > 64 || p[1] > 64 || p[8] > 3 || (int8_t)p[9] < -32 || (int8_t)p[9] > 32)
        return false;
    for (int i = 2; i < 8; ++i)
        if (p[i] < 16 || p[i] > 80 || (i > 2 && p[i] < p[i - 1]))
            return false;
    return true;
}

bool transfer_data(FILE *stream, bool save, FileGroup group, Drivers *drivers,
                   unsigned char *game) {
    unsigned char bytes[0x8054], trailer[4];
    unsigned char *block = NULL;
    size_t size = 0;
    switch (group) {
    case LAP_RECORDS:
        block = game + 0x11e6;
        size = 0x5e0;
        break;
    case LIVE_GAME:
        block = game;
        size = 0x8050;
        break;
    case SEASON_GAME:
        block = game;
        size = 0xdee;
        break;
    case SINGLE_SETUP:
        block = game;
        size = 10;
        break;
    case CAR_SETUPS:
        block = game + 0x2f8;
        size = 0x142;
        break;
    case NAMES:
        size = 0x5c8;
        break;
    default:
        return false;
    }
    if (save) {
        if (group == NAMES) {
            memcpy(bytes, drivers->name, sizeof drivers->name);
            memcpy(bytes + 960, drivers->team, sizeof drivers->team);
            memcpy(bytes + 1220, drivers->engine, sizeof drivers->engine);
        } else
            memcpy(bytes, block, size);
        write_sums(bytes, size);
        return fwrite(bytes, 1, size + 4, stream) == size + 4 && !fflush(stream);
    }
    if (fread(bytes, 1, size + 4, stream) != size + 4 || fgetc(stream) != EOF || ferror(stream))
        return false;
    memcpy(trailer, bytes + size, 4);
    write_sums(bytes, size);
    if (memcmp(trailer, bytes + size, 4))
        return false;
    if (group == SINGLE_SETUP && !valid_setup(bytes))
        return false;
    if (group == CAR_SETUPS) {
        /* $77848. Check both banks before replacing either one. */
        for (int i = 0; i < 32; ++i)
            if (!valid_setup(bytes + 2 + i * 10))
                return false;
    }
    if (group == NAMES) {
        if (!valid_names(bytes, 40, 24) || !valid_names(bytes + 960, 40, 13))
            return false;
        memcpy(drivers->name, bytes, sizeof drivers->name);
        memcpy(drivers->team, bytes + 960, sizeof drivers->team);
        memcpy(drivers->engine, bytes + 1220, sizeof drivers->engine);
    } else if (group == LAP_RECORDS) {
        for (int i = 0; i < 16; i++)
            for (int at = 2; at <= 48; at += 46) {
                const unsigned char *p = bytes + 94 * i + at;
                if (!valid_names(p, 1, 24) || !valid_names(p + 24, 1, 14))
                    return false;
            }
        merge_lap_records(block, bytes);
    } else
        memcpy(block, bytes, size);
    return true;
}
