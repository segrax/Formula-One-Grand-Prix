// Game data files. The Amiga loads them by name from four AmigaDOS floppies.
// A file missing from the data directory is found on a floppy image instead:
// any .adf in that directory, in ../Orig or in .. is searched by name.
#include "data_file.h"
#include "patches.h"
#include <ctype.h>
#include <io.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    BLOCK = 512,
    MOST_BLOCKS = 3520,              // high density floppy
    MOST_IMAGES = 16,
    MOST_DIRECTORIES = 8,
    MOST_FILE = 16 * 1024 * 1024,
    PATH_LENGTH = 520,
    HASH_SIZE = 72,
    T_HEADER = 2,
    T_DATA = 8,
    T_LIST = 16,
    ST_ROOT = 1,
    ST_FILE = -3,
};

typedef struct {
    uint8_t *bytes;
    uint32_t blocks;
    bool fast;                       // FFS: data blocks carry no header
} Image;

static Image images[MOST_IMAGES];
static int image_count;
static char searched[MOST_DIRECTORIES][PATH_LENGTH];
static int searched_count;

static uint32_t long_at(const uint8_t *p) {
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static uint8_t *read_host(const char *path, size_t *size) {
    FILE *file = fopen(path, "rb");
    if (!file) return NULL;
    uint8_t *bytes = NULL;
    long length = -1;
    if (fseek(file, 0, SEEK_END) == 0) length = ftell(file);
    if (length >= 0 && length <= MOST_FILE && fseek(file, 0, SEEK_SET) == 0) {
        bytes = malloc(length ? (size_t)length : 1);
        if (bytes && fread(bytes, 1, (size_t)length, file) != (size_t)length) {
            free(bytes);
            bytes = NULL;
        }
    }
    fclose(file);
    if (bytes) *size = (size_t)length;
    return bytes;
}

// Header, list and OFS data blocks sum to zero over their 128 longs.
static const uint8_t *block(const Image *image, uint32_t number, uint32_t type) {
    if (number < 2 || number >= image->blocks) return NULL;
    const uint8_t *b = image->bytes + (size_t)number * BLOCK;
    uint32_t sum = 0;
    for (int i = 0; i < BLOCK; i += 4) sum += long_at(b + i);
    return sum == 0 && long_at(b) == type ? b : NULL;
}

static int32_t secondary(const uint8_t *b) {
    return (int32_t)long_at(b + BLOCK - 4);
}

static void mount(const char *path) {
    if (image_count == MOST_IMAGES) return;
    size_t size = 0;
    uint8_t *bytes = read_host(path, &size);
    if (!bytes) return;
    Image image = {bytes, (uint32_t)(size / BLOCK), false};
    const uint8_t *root = NULL;
    if (size % BLOCK == 0 && size / BLOCK <= MOST_BLOCKS && size >= 4 * BLOCK &&
        memcmp(bytes, "DOS", 3) == 0 && bytes[3] <= 1) {
        image.fast = bytes[3] == 1;
        root = block(&image, image.blocks / 2, T_HEADER);
    }
    if (root && secondary(root) == ST_ROOT)
        images[image_count++] = image;
    else
        free(bytes);
}

static void search(const char *directory) {
    for (int i = 0; i < searched_count; i++)
        if (_stricmp(searched[i], directory) == 0) return;
    if (searched_count == MOST_DIRECTORIES) return;
    snprintf(searched[searched_count++], PATH_LENGTH, "%s", directory);

    char pattern[PATH_LENGTH], path[PATH_LENGTH];
    snprintf(pattern, sizeof pattern, "%s/*.adf", directory);
    struct _finddata_t found;
    intptr_t handle = _findfirst(pattern, &found);
    if (handle == -1) return;
    do {
        if (!(found.attrib & _A_SUBDIR)) {
            snprintf(path, sizeof path, "%s/%s", directory, found.name);
            mount(path);
        }
    } while (_findnext(handle, &found) == 0);
    _findclose(handle);
}

// AmigaDOS compares names without regard to case.
static bool same_name(const uint8_t *entry, const char *name) {
    size_t length = entry[432];
    if (length > 30 || strlen(name) != length) return false;
    for (size_t i = 0; i < length; i++)
        if (toupper(entry[433 + i]) != toupper((unsigned char)name[i])) return false;
    return true;
}

static const uint8_t *find(const Image *image, const char *name) {
    const uint8_t *root = block(image, image->blocks / 2, T_HEADER);
    for (int slot = 0; root && slot < HASH_SIZE; slot++) {
        uint32_t next = long_at(root + 24 + 4 * slot);
        for (uint32_t steps = 0; next && steps < image->blocks; steps++) {
            const uint8_t *entry = block(image, next, T_HEADER);
            if (!entry) break;
            if (secondary(entry) == ST_FILE && same_name(entry, name)) return entry;
            next = long_at(entry + 496);
        }
    }
    return NULL;
}

// The data blocks are listed in reverse at the start of the file header and
// of each extension block after it.
static uint8_t *extract(const Image *image, const uint8_t *entry, size_t *size) {
    uint32_t length = long_at(entry + 324);
    if (length > MOST_FILE) return NULL;
    uint8_t *bytes = malloc(length ? length : 1);
    if (!bytes) return NULL;
    uint32_t done = 0;
    const uint8_t *list = entry;
    for (uint32_t steps = 0; list && done < length && steps < image->blocks; steps++) {
        uint32_t count = long_at(list + 8);
        for (uint32_t i = 0; i < count && i < HASH_SIZE && done < length; i++) {
            uint32_t number = long_at(list + 24 + 4 * (HASH_SIZE - 1 - i));
            const uint8_t *data;
            uint32_t part;
            if (image->fast) {
                if (number < 2 || number >= image->blocks) goto fail;
                data = image->bytes + (size_t)number * BLOCK;
                part = BLOCK;
            } else {
                const uint8_t *b = block(image, number, T_DATA);
                if (!b) goto fail;
                data = b + 24;
                part = long_at(b + 12);
                if (part > BLOCK - 24) goto fail;
            }
            if (part > length - done) part = length - done;
            memcpy(bytes + done, data, part);
            done += part;
        }
        uint32_t extension = long_at(list + 504);
        list = NULL;
        if (extension) {
            list = block(image, extension, T_LIST);
            if (list && secondary(list) != ST_FILE) list = NULL;
        }
    }
    if (done == length) {
        *size = length;
        return bytes;
    }
fail:
    free(bytes);
    return NULL;
}

// F1GP-Ed 3.44 season datafiles. F1GP-Ed loads one at $13de6 over its
// defaults ($3e62) and writes it into the f1gp binary at $11c90 ("Save to
// F1GP binary", version A). Comments cite F1GP-Ed's code and a4 variables
// by "Ed"; plain offsets are in f1gp. --season repeats those writes when
// f1gp is read, apart from F1GP-Ed's code hooks, which the port has no use
// for. Settings that F1GP-Ed only patches into memory are read and ignored.
enum {
    SEASON_SIZE = 6275,              // "Vddd\0", then the V1.00 layout
    SEASON_V100 = 5716,              // V1.00 has no header
    PROGRAM_A = 582992,
    TEAM_BLOCK = 0x74836,            // datafile 5, Ed $119f2
    TEAM_BYTES = 0x1502,             // to $75d38
    DEFAULT_VERSION = 100,
};

// Ed variables. Each datafile byte or word sets one from a version on.
typedef enum {
    FAST_WINDOWS, ANIMATIONS, ANALOG, CALIBRATED, // Ed $3dee.., $83e01..
    OPTION_44, OPTION_4A, OPTION_4C, OPTION_50, OPTION_52, OPTION_54,
    OPTION_56, MPH, ALL_AIDS, Q_PRACTICE, WET_CHANCE, PREF_3F3C,
    QUICK_LAPS, PREF_3F34, PREF_3F38, PLAYER_HP, SPEED_FACTOR, PREF_3F4C,
    SHOT_LENGTH, HEIGHT, ZOOM, TRACKING, CHEAT_3FB2, CHEAT_3FB6, PREF_3F50,
    SPLIT_3E82, RIDE_HEIGHT, CAMERA, DETAIL, PIT_3E86, PREF_3F54,
    DEGRADE_HP, FINISH_HP, ORIGINAL_RATE, FRAME_TICKS, NTSC, YELLOW_FLAG,
    REMOVAL, PREF_3F64, QUAL_LAPS, TYRE_3E8E, PREF_3F68, WET_PHOENIX,
    TYRE_3D58, SETUP_2AD0, RISK, RACE_RISK, TYRE_3D5C, FUEL_LAPS, TYRE_3E8A,
    PREF_3F6C, DEFAULT_PLACE, DISPLAY_X, DISPLAY_Y, PREF_3F70, PIT_STOP,
    REPAIR, ALL_WET, SEASON_WET, PREF_3F74, PREF_3F78, SKY, DESIGN, NOSE,
    NOSE_TEAM, SETTINGS
} Setting;

static const struct {
    uint16_t at;                     // datafile offset of a V344 file
    uint8_t setting, bytes;
    uint16_t version, preset;        // Ed $3e62 default
} fields[] = {
    {0x165a, FAST_WINDOWS, 1, 200, 0},   {0x165b, ANIMATIONS, 1, 200, 1},
    {0x165c, ANALOG, 1, 200, 0},         {0x165d, CALIBRATED, 1, 200, 0},
    {0x166a, OPTION_44, 2, 200, 2},      {0x166c, OPTION_4A, 2, 200, 0x1f00},
    {0x166e, OPTION_4C, 2, 200, 0},      {0x1670, OPTION_50, 2, 200, 1},
    {0x1672, OPTION_52, 2, 200, 10},     {0x1674, OPTION_54, 2, 200, 15},
    {0x1676, OPTION_56, 2, 200, 5},      {0x1678, MPH, 1, 200, 1},
    {0x1679, ALL_AIDS, 1, 200, 0},       {0x167a, Q_PRACTICE, 1, 200, 0},
    {0x167b, WET_CHANCE, 2, 200, 3},     {0x167d, PREF_3F3C, 1, 200, 0},
    {0x167e, QUICK_LAPS, 1, 200, 3},     {0x167f, PREF_3F34, 1, 200, 0},
    {0x1680, PREF_3F38, 1, 200, 0},      {0x168b, PLAYER_HP, 2, 200, 716},
    {0x168d, SPEED_FACTOR, 2, 200, 0x4000}, {0x168f, PREF_3F4C, 1, 202, 0},
    {0x16c2, SHOT_LENGTH, 1, 222, 0},    {0x16c3, HEIGHT, 2, 222, 0},
    {0x16c5, ZOOM, 2, 222, 0},           {0x16c7, TRACKING, 1, 222, 0},
    {0x16c8, CHEAT_3FB2, 1, 240, 0},     {0x16c9, CHEAT_3FB6, 1, 240, 0},
    {0x16ca, PREF_3F50, 1, 240, 0},      {0x16cb, SPLIT_3E82, 1, 242, 0},
    {0x16cc, RIDE_HEIGHT, 1, 299, 0},    {0x16cd, CAMERA, 1, 299, 1},
    {0x16cf, DETAIL, 1, 299, 2},         {0x16d4, PIT_3E86, 1, 299, 0},
    {0x16d5, PREF_3F54, 1, 299, 0},      {0x16d6, DEGRADE_HP, 1, 299, 1},
    {0x16d7, FINISH_HP, 2, 299, 95},
    {0x16da, ORIGINAL_RATE, 1, 299, 1},  // the frame rate is not used
    {0x16db, FRAME_TICKS, 1, 299, 6},    {0x16dc, NTSC, 1, 299, 0},
    {0x16f7, YELLOW_FLAG, 1, 300, 20},   {0x16f8, REMOVAL, 1, 300, 15},
    {0x1720, PREF_3F64, 1, 300, 0},      {0x1721, QUAL_LAPS, 1, 301, 1},
    {0x172f, TYRE_3E8E, 1, 311, 1},      {0x1732, PREF_3F68, 1, 314, 0},
    {0x1733, WET_PHOENIX, 1, 320, 0},    {0x1734, TYRE_3D58, 1, 320, 0},
    {0x1735, SETUP_2AD0, 1, 320, 1},     {0x1736, RISK, 2, 320, 0x4580},
    {0x1738, RACE_RISK, 2, 320, 0x4100}, {0x177a, TYRE_3D5C, 1, 320, 2},
    {0x177d, FUEL_LAPS, 1, 322, 5},      {0x177e, TYRE_3E8A, 1, 323, 1},
    {0x17c0, PREF_3F6C, 1, 330, 0},      {0x17c1, DEFAULT_PLACE, 1, 330, 1},
    {0x17c2, DISPLAY_X, 1, 330, 0x81},   {0x17c3, DISPLAY_Y, 1, 330, 0x2c},
    {0x17c5, PREF_3F70, 1, 332, 0},      {0x17c6, PIT_STOP, 1, 332, 6},
    {0x17c7, REPAIR, 1, 332, 14},        {0x17ca, ALL_WET, 1, 334, 0},
    {0x17d0, SEASON_WET, 1, 340, 0},     {0x17d1, PREF_3F74, 1, 340, 0},
    {0x17d3, PREF_3F78, 1, 343, 0},      {0x17d4, SKY, 1, 343, 13},
    {0x17d5, DESIGN, 1, 343, 0},         {0x17d6, NOSE, 1, 343, 0},
    {0x17d7, NOSE_TEAM, 1, 343, 1},
};
enum { FIELDS = sizeof fields / sizeof *fields };

// Byte arrays, with their Ed defaults.
static const uint8_t default_level[12] = "1991 Levels";          // Ed $3f40
static const uint8_t default_directory[50] = "DF0:";             // Ed $3f02
static const uint8_t default_calibration[12] = {0};              // Ed $3e76
static const uint8_t default_fragility[10] = {0x1d, 0, 0x20, 0, 0x10, 0, 7, 0, 7, 0};
static const uint8_t default_key[4] = {'9', '8', '1', ' '};      // Ed $3e72
static const uint8_t default_name[7] = {0x5f, 0x3d, 0x46, 0x4c, 0x4d, 0x4f, 0x4e};
static const uint8_t default_palette[32] = {                     // Ed $396
    0x00, 0x00, 0x05, 0x55, 0x07, 0x77, 0x09, 0x99, 0x0b, 0xbb, 0x0d, 0xdd, 0x0f, 0xff,
    0x0b, 0xb9, 0x0b, 0x33, 0x0f, 0x33, 0x00, 0x50, 0x00, 0x70, 0x00, 0x90, 0x03, 0x09,
    0x05, 0x9f, 0x0f, 0xf0};

typedef struct {
    unsigned version;
    const uint8_t *teams, *setups, *level, *directory, *calibration;
    const uint8_t *fragility, *key, *name, *palette;
    int32_t value[SETTINGS];
} Season;

// Camera presets 1-5, Ed -$29ae, -$2966, -$297e, -$2996 and -$294e. Preset 0
// is the datafile's own.
static const uint16_t camera_presets[5][5] = {
    {0x10, 0x180, 0x7880, 0x40, 0xa0}, {0x10, 0x11d, 0x7d20, 0x40, 0xa0},
    {0x10, 0x37, 0x7f64, 0x7f, 0xa0},  {0x10, 0x5dc, 0x64ce, 0x7f, 0xa0},
    {0x17, 0x64, 0x7afa, 0x17, 0xa0},
};

// Ed $1392/$13ad, $13c8/$1405, $1442/$1469, $14a0/$14b5, $14ca/$14d8,
// $1528/$1557 with $1586, $151e/$1523, $1aa: code and data F1GP-Ed writes
// for each choice. Ed $11c0a fills in the version A bytes marked.
static const uint8_t code_7fd07[2][27] = {
    {0x6e, 0x07, 0xcc, 0x32, 0x28, 0x00, 0x1c, 0x0c, 0x41, 0x00, 0x32, 0x67, 0x00, 0x00,
     0x0e, 0x0c, 0x41, 0x00, 0x3c, 0x67, 0x00, 0x00, 0x06, 0x32, 0x3c, 0x00, 0x32},
    {0x78, 0x00, 0x04, 0x72, 0x00, 0x12, 0x28, 0x02, 0x12, 0x20, 0x6e, 0x07, 0xcc, 0x31,
     0x41, 0x00, 0x1c, 0x4e, 0x71, 0x4e, 0x71, 0x4e, 0x71, 0x4e, 0x71, 0x4e, 0x71}};
static const uint8_t code_34e31[2][61] = {
    {0x00, 0x00, 0x14, 0x0c, 0x00, 0x00, 0xc0, 0x6c, 0x00, 0x00, 0x1a, 0x08, 0xe8, 0x00,
     0x01, 0x00, 0x7f, 0x60, 0x00, 0x00, 0x10, 0x0c, 0x00, 0x00, 0x40, 0x6d, 0x00, 0x00,
     0x08, 0x08, 0xe8, 0x00, 0x00, 0x00, 0x7f, 0x30, 0x39, 0x00, 0xdf, 0xf0, 0x0c, 0x08,
     0x00, 0x00, 0x09, 0x66, 0x00, 0x00, 0x0a, 0x08, 0x00, 0x00, 0x01, 0x67, 0x00, 0x00,
     0x08, 0x08, 0xe8, 0x00, 0x04},
    {0x0e, 0x0c, 0x00, 0x00, 0x0c, 0x6c, 0x14, 0x08, 0xe8, 0x00, 0x01, 0x00, 0x7f, 0x60,
     0x0c, 0x0c, 0x00, 0x00, 0x40, 0x6d, 0x06, 0x08, 0xe8, 0x00, 0x00, 0x00, 0x7f, 0x30,
     0x39, 0x00, 0xdf, 0xf0, 0x0c, 0x08, 0x00, 0x00, 0x09, 0x67, 0x06, 0x00, 0x28, 0x00,
     0x30, 0x00, 0x7f, 0x08, 0x00, 0x00, 0x01, 0x67, 0x06, 0x08, 0xe8, 0x00, 0x04, 0x00,
     0x7f, 0x08, 0xe8, 0x00, 0x06}};
static const uint8_t code_364e9[2][39] = {
    {0x00, 0x00, 0x72, 0x66, 0x00, 0x00, 0x0c, 0x08, 0x28, 0x00, 0x00, 0x00, 0x7f, 0x67,
     0x00, 0x00, 0x44, 0x10, 0x28, 0x00, 0x24, 0x0c, 0x00, 0x00, 0x01, 0x66, 0x00, 0x00,
     0x0c, 0x08, 0x28, 0x00, 0x04, 0x00, 0x7e, 0x66, 0x00, 0x00, 0x24},
    {0x72, 0x66, 0x12, 0x42, 0x80, 0x08, 0x28, 0x00, 0x06, 0x00, 0x7f, 0x67, 0x02, 0x70,
     0x05, 0x01, 0x28, 0x00, 0x7f, 0x67, 0x3e, 0x10, 0x28, 0x00, 0x24, 0x0c, 0x00, 0x00,
     0x01, 0x66, 0x08, 0x08, 0x28, 0x00, 0x04, 0x00, 0x7e, 0x66, 0x22}};
static const uint8_t code_26d33[2][21] = {
    {0x00, 0x00, 0x26, 0x10, 0x3c, 0x00, 0x03, 0xb0, 0x28, 0x00, 0x22, 0x6e, 0x00, 0x00,
     0x1a, 0x08, 0xe8, 0x00, 0x07, 0x00, 0x23},
    {0x26, 0x70, 0x03, 0xb0, 0x28, 0x00, 0x22, 0x6e, 0x1e, 0x08, 0xe8, 0x00, 0x07, 0x00,
     0x23, 0x4a, 0x28, 0x00, 0xac, 0x6b, 0x06}};
static const uint8_t code_36b52[2][14] = {
    {0x66, 0x06, 0x4a, 0x28, 0x00, 0x24, 0x6a, 0x06, 0x61, 0x00, 0xfc, 0x74, 0x60, 0x06},
    {0x67, 0x00, 0x00, 0x0c, 0x4e, 0xb9, 0x00, 0x03, 0x67, 0xa4, 0x60, 0x00, 0x00, 0x08}};
static const uint8_t shape_bytes[2][47] = {
    {0x9a, 0xe8, 0x0c, 0x24, 0x26, 0x50, 0x0c, 0x26, 0x84, 0x5c, 0x5c, 0x5c, 0x80, 0x11,
     0x00, 0x5c, 0xf0, 0xc2, 0xf0, 0x68, 0x0c, 0x04, 0x06, 0x50, 0x0c, 0x06, 0x84, 0x5c,
     0x5c, 0x5c, 0x80, 0x28, 0x00, 0x5c, 0xf0, 0xc2, 0xf0, 0x68, 0x84, 0x84, 0x19, 0xd8,
     0x30, 0xd8, 0xa0, 0x70, 0xa6},
    {0x84, 0xf0, 0x50, 0x00, 0x28, 0x5c, 0x0e, 0x28, 0x94, 0x6a, 0x6a, 0x5f, 0x00, 0x2a,
     0x36, 0x5f, 0xe0, 0xbf, 0xe0, 0x50, 0x50, 0x00, 0x08, 0x5c, 0x0e, 0x08, 0x94, 0x6a,
     0x6a, 0x5f, 0x00, 0x0a, 0x36, 0x5f, 0xe0, 0xbf, 0xe0, 0x50, 0x94, 0x94, 0x16, 0xc2,
     0x2d, 0xc2, 0x94, 0x8a, 0x9c}};
static const uint16_t shape_offsets[47] = {
    0x005, 0x015, 0x025, 0x029, 0x049, 0x055, 0x05d, 0x061, 0x065, 0x06d, 0x07d, 0x08d,
    0x090, 0x091, 0x093, 0x0ad, 0x0b5, 0x0bd, 0x0cd, 0x0d5, 0x0dd, 0x0e1, 0x101, 0x10d,
    0x115, 0x119, 0x11d, 0x125, 0x135, 0x145, 0x148, 0x149, 0x14b, 0x165, 0x16d, 0x175,
    0x185, 0x18d, 0x1c5, 0x1cd, 0x1d1, 0x1d5, 0x1d9, 0x1dd, 0x205, 0x20d, 0x29d};
static const uint8_t aid_levels[2][5] = {{0x3f, 0x3e, 0x3c, 0x30, 0}, {0x3f, 0x3f, 0x3f, 0x3f, 0x3f}};
static const uint8_t palette_order[16] = {0, 7, 8, 15, 12, 13, 14, 2, 6, 9, 1, 10, 3, 4, 5, 11};
// Ed $11c90's subroutine calls at $776c0.., each after a gap from the last.
static const struct { uint16_t gap; uint32_t call; } announcer[12] = {
    {0, 0x61005374},     {0x42, 0x6100532e},  {0x52, 0x610052d8},  {0x52, 0x61005282},
    {0x52, 0x6100522c},  {0x52, 0x610051d6},  {0x52, 0x61005180},  {0xdce, 0x610043ae},
    {0x4c, 0x6100435e},  {0x46, 0x61004314},  {0x46, 0x610042ca},  {0x4a, 0x6100427c},
};

static char season_message[160];

static unsigned word_at(const uint8_t *p) { return (unsigned)p[0] << 8 | p[1]; }

static void put_word(uint8_t *f, uint32_t at, unsigned value) {
    f[at] = (uint8_t)(value >> 8);
    f[at + 1] = (uint8_t)value;
}

static void put_long(uint8_t *f, uint32_t at, uint32_t value) {
    put_word(f, at, value >> 16);
    put_word(f, at + 2, value & 0xffff);
}

static void put_bytes(uint8_t *f, uint32_t at, const uint8_t *p, size_t n) {
    memcpy(f + at, p, n);
}

static const char *season_fail(const char *path, const char *why) {
    const char *name = path;
    for (const char *p = path; *p; p++)
        if (*p == '/' || *p == '\\') name = p + 1;
    snprintf(season_message, sizeof season_message, "Cannot use the --season file %s: %s",
             name, why);
    return season_message;
}

// Ed $14e30 takes 5716 or 6275 bytes, and $13de6 needs "V" and a NUL around
// the version. A version below 2.00 reads from the start, as V1.00 files.
static const char *season_parse(Season *s, const uint8_t *d, size_t size, const char *path) {
    if (size != SEASON_SIZE && size != SEASON_V100)
        return season_fail(path, "an F1GP-Ed datafile is 6275 bytes (5716 for V1.00).");
    s->version = DEFAULT_VERSION;
    if (size == SEASON_SIZE) {
        if (d[0] != 'V' || d[4] || !isdigit(d[1]) || !isdigit(d[2]) || !isdigit(d[3]))
            return season_fail(path, "it appears to be corrupt (no F1GP-Ed version).");
        s->version = (d[1] - '0') * 100u + (d[2] - '0') * 10u + (d[3] - '0');
        if (s->version < 200)
            return season_fail(path, "6275-byte datafiles are V2.00 or later.");
    }
    const uint8_t *base = size == SEASON_SIZE ? d + 5 : d;
    s->teams = base;
    s->setups = base + TEAM_BYTES;
    s->level = base + TEAM_BYTES + 0x142 + 4;
    bool v2 = s->version >= 200;
    s->calibration = v2 ? d + 0x165e : default_calibration;
    s->fragility = v2 ? d + 0x1681 : default_fragility;
    s->directory = s->version >= 210 ? d + 0x1690 : default_directory;
    s->key = s->version >= 299 ? d + 0x16f3 : default_key;
    s->name = s->version >= 300 ? d + 0x16f9 : default_name;
    s->palette = s->version >= 330 ? d + 0x177f : default_palette;
    for (int i = 0; i < FIELDS; i++) {
        const uint8_t *p = d + fields[i].at;
        s->value[fields[i].setting] = s->version < fields[i].version ? fields[i].preset
                                      : fields[i].bytes == 2      ? (int32_t)word_at(p)
                                                                  : p[0];
    }
    // Ed $13f42: before V2.10 the wet chance is stored as $3bba0.
    if (v2 && s->version < 210)
        s->value[WET_CHANCE] = (0x100 - s->value[WET_CHANCE]) * 100 / 0x100;
    // Ed indexes tables with these.
    unsigned count = word_at(s->teams + 0xef0);
    if (count < 1 || count > 20 || s->value[CAMERA] > 5 || s->value[NOSE] > 2)
        return season_fail(path, "it appears to be corrupt (a setting is out of range).");
    return NULL;
}

// Ed $119f2 for the binary: teams past the count lose their drivers, a
// driver flagged in any seat is flagged in all, points stop at the first 0.
// $74e26 and $75cb8 are only kept in the datafile.
static void season_teams(const Season *s, uint8_t *f) {
    const uint8_t *t = s->teams;
    unsigned count = t[0xef1];
    bool flagged[40] = {0};
    for (int i = 0; i < 40; i++) {
        uint8_t seat = t[i];
        if (seat > 40) {
            seat -= 0x80;
            if (seat >= 1 && seat <= 40) flagged[seat - 1] = true;
        }
    }
    for (unsigned team = 0; team < 20; team++)
        for (int b = 0; b < 2; b++) {
            uint8_t seat = t[2 * team + b];
            if (seat > 40) seat -= 0x80;
            if (team >= count) seat = 0;
            if (seat >= 1 && seat <= 40 && flagged[seat - 1]) seat |= 0x80;
            f[TEAM_BLOCK + 2 * team + b] = seat;
        }
    put_bytes(f, 0x7485e, t + 0x28, 0x5c8);         // drivers, teams, engines
    put_bytes(f, 0x75126, t + 0x8f0, 0x5e2);        // lap records, Ed $2054
    bool scoring = true;
    for (int i = 0; i < 10; i++) {
        scoring = scoring && t[0xed2 + i];
        f[0x75708 + i] = scoring ? t[0xed2 + i] : 0;
    }
    put_bytes(f, 0x75712, t + 0xedc, 0x5a6);
    // Ed $119f2 sets the last team $75729 to the count less 1 and the last
    // driver $7572b to $27. One that covers every seat is kept, so 1991's
    // $23 stays.
    f[0x75729] = (uint8_t)(count - 1);
    unsigned last = 0;
    for (unsigned i = 0; i < 2 * count; i++)
        if ((unsigned)(t[i] & 0x7f) > last) last = t[i] & 0x7fu;
    if (word_at(t + 0xef4) + 1 < last || word_at(t + 0xef4) >= 40) put_word(f, 0x7572a, 0x27);
}

// Ed $86fe, from a power word back to HP.
static unsigned horsepower(unsigned power) {
    return (power * 0x2cc + 0x3fff) / 0x4000;
}

static void season_write(const Season *s, uint8_t *f) {
    const int32_t *v = s->value;
    unsigned count = s->teams[0xef1], seats = 0;
    for (unsigned team = 0; team < count; team++)   // Ed $5538
        seats += (s->teams[2 * team] != 0) + (s->teams[2 * team + 1] != 0);
    if (seats > 26) seats = 26;
    bool split = v[SPLIT_3E82] != 0, wide = v[DESIGN] != 0;

    put_bytes(f, 0x54, s->key, 4);
    put_bytes(f, 0x5d, s->name, 7);
    f[0x145] = v[SEASON_WET] ? 2 : 0xc;
    f[0x174] = v[WET_PHOENIX] ? 0x60 : 0x67;
    put_long(f, 0x52c, v[ALL_WET] ? 0x110 : 0x3bb9a);
    put_long(f, 0x56e, v[ALL_WET] ? 0x110 : 0x3bb9a);
    f[0x7df] = v[PREF_3F34] ? 0xc : 0xd;
    f[0x80d] = (uint8_t)v[QUICK_LAPS];
    f[0x9db] = v[PREF_3F38] ? 0x2d : 0x2a;
    f[0x9f3] = v[PREF_3F34] ? 0 : 0x80;
    // Ed's frame rate at $1286, $128e and $3438e is left as the original.
    // Ed's HP units lose the original $888 here, so an equal HP keeps it.
    for (uint32_t at = 0x26b40; at <= 0x26b72; at += 0x32)
        if (horsepower(word_at(f + at)) != (unsigned)v[FINISH_HP])
            put_word(f, at, ((unsigned)v[FINISH_HP] << 14) / 0x2cc);
    bool q = v[PREF_3F64] != 0;
    f[0x26d03] = q ? 0x34 : 0x38;
    f[0x26d0f] = q ? 0x26 : 0x28;
    f[0x26d27] = q ? 0x0e : 0x10;
    put_bytes(f, 0x26d33, code_26d33[q], 21);
    f[0x26d33 + (q ? 2 : 6)] = (uint8_t)(v[QUAL_LAPS] + 2); // Ed $11c0a
    put_word(f, 0x289ec, v[PIT_STOP] * 1000u);
    put_word(f, 0x289fc, v[REPAIR] * 1000u);
    f[0x291a9] = (uint8_t)(seats - 1);
    f[0x291fb] = (uint8_t)(seats - 2);
    f[0x29251] = (uint8_t)(seats - 1);
    f[0x29509] = (uint8_t)(seats - 1);
    put_word(f, 0x29908, ((unsigned)v[PLAYER_HP] << 14) / 0x2cc);
    put_word(f, 0x2992a, v[DEGRADE_HP] ? 0x9840 : 0x4e71);
    f[0x2993e] = v[Q_PRACTICE] ? 0x60 : 0x6a;
    put_word(f, 0x29980, v[DEGRADE_HP] ? 0x9840 : 0x4e71);
    put_word(f, 0x29aaa, v[SPEED_FACTOR]);
    f[0x29d45] = (uint8_t)(seats - 1);
    f[0x29fb5] = (uint8_t)seats;
    bool cheat = v[CHEAT_3FB6] || v[CHEAT_3FB2];
    put_long(f, 0x2a100, cheat ? 0x4e714e71 : 0x6c000018);
    put_word(f, 0x2a97c, v[YELLOW_FLAG] * 1000u);
    put_word(f, 0x2a9f6, v[REMOVAL] * 1000u);
    f[0x2ab34] = v[FUEL_LAPS] == 5 ? 0x32 : 0x30;
    f[0x2ab3a] = v[FUEL_LAPS] == 5 ? 0x34 : 0x30;
    put_word(f, 0x2ab40, v[FUEL_LAPS]);
    f[0x2c931] = (uint8_t)v[TYRE_3D5C];
    for (int i = 0; i < 47; i++)
        f[0x31d26 + shape_offsets[i]] = shape_bytes[wide][i];
    f[0x32013] = wide ? 0x1e : 5;
    f[0x32015] = wide ? 0x1d : 4;
    put_word(f, 0x3201c, wide ? 0x1e1d : 0x0504);
    put_long(f, 0x32056, wide ? 0x0b22040b : 0x1c1e1b1d);
    put_word(f, 0x3205a, wide ? 0x1b22 : 0x1e1d);
    put_word(f, 0x32060, wide ? 0x041b : 0x1c1b);
    put_long(f, 0x2c9ce, cheat ? 0x4e714e71 : 0x6c000010);
    put_bytes(f, 0x32b34, s->fragility, 10);
    put_bytes(f, 0x34e31, code_34e31[split], 61);
    if (split) {                                      // Ed $11c0a
        f[0x34e55] = v[SPLIT_3E82] == 2 ? 1 : 9;
        f[0x34e61] = v[SPLIT_3E82] == 2 ? 9 : 1;
    }
    f[0x3577e] = v[TYRE_3E8A] ? 0x67 : 0x60;
    put_bytes(f, 0x364e9, code_364e9[split], 39);
    f[0x3655b] = split ? 0xa4 : 0xa0;
    f[0x36577] = split ? 0x88 : 0x84;
    put_bytes(f, 0x36b52, code_36b52[v[TYRE_3E8E] != 0], 14);
    put_long(f, 0x3a6be, 0x3cd12 + 2 * (uint32_t)v[SKY]);
    f[0x3a7d8] = v[PIT_3E86] ? 0x20 : 0;
    int c = v[CAMERA];
    const uint16_t *preset = c ? camera_presets[c - 1] : NULL;
    f[0x3a823] = (uint8_t)(preset ? preset[4] : v[RIDE_HEIGHT]);
    f[0x3a926] = (uint8_t)(preset ? preset[0] : v[SHOT_LENGTH]);
    put_word(f, 0x3a936, preset ? preset[1] : (unsigned)v[HEIGHT]);
    put_word(f, 0x3a938, 0x8000 + (preset ? preset[2] : (unsigned)v[ZOOM]));
    f[0x3a93a] = v[PIT_3E86] ? 0x19 : 0x40;
    f[0x3a93c] = (uint8_t)v[DETAIL];
    put_bytes(f, 0x3a960, aid_levels[v[ALL_AIDS] != 0], 5);
    f[0x3a980] = (uint8_t)(preset ? preset[3] : v[TRACKING]);
    put_long(f, 0x3b182, v[Q_PRACTICE] ? 0x4e714e71 : 0x314000a8);
    put_long(f, 0x3b1e6, v[Q_PRACTICE] ? 0x4e714e71 : 0x314000a8);
    f[0x3bb1c] = v[CHEAT_3FB2] ? 0x60 : 0x66;
    f[0x3bb6c] = v[CHEAT_3FB2] ? 0x60 : 0x66;
    put_word(f, 0x3bba0, (unsigned)((100 - v[WET_CHANCE]) * 256 / 100));
    for (int i = 0; i < 16; i++) {                    // Ed $c706, 4 bits to 3
        unsigned rgb = word_at(s->palette + 2 * palette_order[i]);
        put_word(f, 0x3cd3e + 2 * i, (rgb >> 1 & 7) | (rgb >> 5 & 7) << 4 | (rgb >> 9 & 7) << 8);
    }
    put_long(f, 0x46e8c, v[TYRE_3E8E] ? 0x36b2c : 0xc8);
    unsigned y = (v[DISPLAY_X] - 0x11) & 15;          // Ed $89a4
    put_word(f, 0x49ad0, v[DEFAULT_PLACE] ? 0 : y | y << 4);
    put_long(f, 0x6ab42, v[TYRE_3D58] ? 0x103bffff + (uint32_t)v[TYRE_3D58] : 0x04000034);
    if (v[SETUP_2AD0]) {
        for (uint32_t i = 0; i < 3; i++) {
            put_word(f, 0x6ab4a + 6 * i, 0x33d9);
            put_long(f, 0x6ab4c + 6 * i, 0x1fb78 + 2 * i);
        }
    } else {
        put_long(f, 0x6ab4a, 0x30d930fc);
        put_word(f, 0x6ab4e, v[RISK]);
        put_word(f, 0x6ab50, 0x30fc);
        put_word(f, 0x6ab52, v[RACE_RISK]);
        put_long(f, 0x6ab54, 0xd2fc0004);
        put_long(f, 0x6ab58, 0x4e714e71);
    }
    put_word(f, 0x73372, v[NOSE_TEAM]);
    static const uint32_t nose[3] = {0x6600000a, 0x4e714e71, 0x6000000a};
    put_long(f, 0x73374, nose[wide ? 2 : v[NOSE]]);
    if (!v[DEFAULT_PLACE]) {
        f[0x73f54] = (uint8_t)v[DISPLAY_Y];
        f[0x73f55] = (uint8_t)v[DISPLAY_X];
        f[0x73f56] = (uint8_t)(0xc8 + v[DISPLAY_Y]);
        f[0x73f57] = (uint8_t)(0x140 + v[DISPLAY_X]);
        unsigned left = ((uint32_t)(v[DISPLAY_X] - 0x11) >> 1) & 0xfff8;
        put_word(f, 0x73f58, left);
        put_word(f, 0x73f5a, left + 0x98);
    }
    // Ed writes $4000 without analogue control; only bit 15 is read, so an
    // equal bit keeps the original $0000.
    if (!(f[0x73f62] & 0x80) != !v[ANALOG]) put_word(f, 0x73f62, v[ANALOG] ? 0xc100 : 0x4000);
    static const int8_t calibration[6] = {2, 0, 4, 8, 10, 6}; // Ed $3e78, $3e76..
    for (int i = 0; i < 6; i++)
        put_bytes(f, 0x73f64 + 2 * i, s->calibration + calibration[i], 2);
    put_word(f, 0x74044, v[OPTION_44]);
    put_word(f, 0x7404a, v[OPTION_4A]);
    put_word(f, 0x7404c, v[OPTION_4C]);
    put_word(f, 0x74050, v[OPTION_50]);
    put_word(f, 0x74052, v[OPTION_52]);
    put_word(f, 0x74054, v[OPTION_54]);
    put_word(f, 0x74056, v[OPTION_56]);
    put_word(f, 0x74058, v[MPH] ? 0 : 0xffff);
    put_bytes(f, 0x74238, s->setups, 0x142);
    season_teams(s, f);
    put_long(f, 0x761ee, v[DEFAULT_PLACE] ? 0x66000018 : 0x60000076);
    put_long(f, 0x76934, v[PREF_3F3C] ? 0x4e717000 + (uint32_t)v[PREF_3F3C] - 1 : 0x610040c6);
    f[0x77131] = v[PREF_3F70] ? 0x24 : 0x10;
    uint32_t at = 0x776c0;
    for (int i = 0; i < 12; i++) {
        at += announcer[i].gap;
        put_long(f, at, v[PREF_3F74] ? 0x4e714e71 : announcer[i].call);
        at += 4;
    }
    f[0x78c67] = (uint8_t)seats;
    put_word(f, 0x792c2, seats + 1);
    f[0x7a8c0] = v[PREF_3F6C] ? 0x60 : 0x65;
    put_long(f, 0x7bda8, v[PREF_3F78] ? 0x4e714e71 : 0x67000008);
    put_word(f, 0x7d592, v[PREF_3F68] ? 0 : 0x780);
    f[0x7d599] = v[PREF_3F68] ? 0 : 0xf;
    put_long(f, 0x7dae4, v[PREF_3F50] ? 0x4e714e71 : 0x4eaefef2);
    put_bytes(f, 0x7fd07, code_7fd07[v[PREF_3F4C] != 0], 27);
    f[v[PREF_3F4C] ? 0x7fd17 : 0x7fd0d] = 0x1c;       // Ed $11c0a
    put_long(f, 0x7fd24, v[PREF_3F50] ? 0x70024e71 : 0x80fc0032);
    f[0x81f46] = v[PREF_3F54] ? 0xff : 0;
    put_bytes(f, 0x81fba, s->directory, 50);
    f[0x83e01] = v[FAST_WINDOWS] ? 0xff : 0;
    f[0x83e02] = v[ANIMATIONS] ? 0xff : 0;
    f[0x83e04] = v[ANALOG] ? 0xff : 0;
    f[0x83e05] = v[CALIBRATED] ? 0xff : 0;
    put_bytes(f, 0x84ec6, s->level, 4);
    size_t length = strnlen((const char *)s->level, 12);   // Ed centres it
    uint8_t centred[12] = {0};
    size_t pad = length < 11 ? (11 - length) / 2 : 0;
    memset(centred, ' ', 11);
    memcpy(centred + pad, s->level, length);
    put_bytes(f, 0x87c50, centred, 12);
    for (uint32_t i = 0; i < 3; i++)
        put_long(f, 0x8c9a4 + 4 * i, v[SETUP_2AD0] ? 0x21240 + 6 * i : 0x52c);
}

// Applies a --season file to the bytes of f1gp. NULL when it worked.
static const char *season_apply(const char *path, uint8_t *program, size_t size) {
    size_t length = 0;
    uint8_t *data = read_host(path, &length);
    if (!data) return season_fail(path, "the file cannot be read.");
    Season season;
    const char *error = season_parse(&season, data, length, path);
    if (!error && size != PROGRAM_A)
        error = season_fail(path, "F1GP-Ed's offsets need the 582992-byte f1gp.");
    if (!error) season_write(&season, program);
    free(data);
    return error;
}

const char *season_check(void) {
    if (!patches.season) return NULL;
    size_t length = 0;
    uint8_t *data = read_host(patches.season, &length);
    if (!data) return season_fail(patches.season, "the file cannot be read.");
    Season season;
    const char *error = season_parse(&season, data, length, patches.season);
    free(data);
    return error;
}

static bool is_program(const char *path) {
    const char *slash = strrchr(path, '/'), *back = strrchr(path, '\\');
    if (back && (!slash || back > slash)) slash = back;
    return _stricmp(slash ? slash + 1 : path, "f1gp") == 0;
}

static uint8_t *read_game_file(const char *path, size_t *size);

uint8_t *read_data_file(const char *path, size_t *size) {
    uint8_t *bytes = read_game_file(path, size);
    if (bytes && patches.season && is_program(path) &&
        season_apply(patches.season, bytes, *size)) {
        free(bytes);
        return NULL;
    }
    return bytes;
}

static uint8_t *read_game_file(const char *path, size_t *size) {
    uint8_t *bytes = read_host(path, size);
    if (bytes) return bytes;

    char directory[PATH_LENGTH], other[PATH_LENGTH];
    snprintf(directory, sizeof directory, "%s", path);
    char *slash = strrchr(directory, '/'), *back = strrchr(directory, '\\');
    if (back && (!slash || back > slash)) slash = back;
    const char *name = path + (slash ? slash - directory + 1 : 0);
    if (slash) *slash = 0; else snprintf(directory, sizeof directory, ".");

    search(directory);
    snprintf(other, sizeof other, "%s/../Orig", directory);
    search(other);
    snprintf(other, sizeof other, "%s/..", directory);
    search(other);

    for (int i = 0; i < image_count; i++) {
        const uint8_t *entry = find(&images[i], name);
        if (entry) return extract(&images[i], entry, size);
    }
    return NULL;
}

bool read_data_file_into(const char *path, void *buffer, size_t capacity,
                         size_t *copied, size_t *total) {
    size_t size = 0;
    uint8_t *bytes = read_data_file(path, &size);
    if (!bytes) return false;
    size_t part = size < capacity ? size : capacity;
    memcpy(buffer, bytes, part);
    free(bytes);
    if (copied) *copied = part;
    if (total) *total = size;
    return true;
}
