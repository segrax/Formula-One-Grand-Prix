#ifndef F1GP_CIRCUIT_H
#define F1GP_CIRCUIT_H
#include <stdbool.h>
#include "../race/powertrain.h"
#include <stdint.h>

enum { ROAD_LIMIT = 1500, ROAD_BYTES = 46, TRACK_DATA_LIMIT = 0x36b0 };

/* Original big-endian record layout. Keep the packed fields intact for the
   rendering and driving routines that interpret different bits of a word. */
typedef struct {
    uint8_t heading[2], pitch[2], x[2], y[2], z[2];
    uint8_t change, active, edge_x[2], edge_z[2];
    uint8_t flags_x, verge_x, flags_z, verge_z, curvature[2];
    /* The visibility pass reuses line_offset before the racing line is built. */
    uint8_t line_offset[2], line_angle[2], number[2], displacement[2];
    uint8_t object, markers, visibility, fractions, detail, kerb;
    uint8_t styles[2], flags, boundary, margins[2], distant, options, extra[2];
} RoadUnit;

typedef struct {
    /* count and pit_count include one closing record per road. */
    uint16_t count, laps, scaled_value, final_word, race_factor;
    int16_t pit_entry_offset; /* $6956a, before road width quantisation */
    uint32_t setting;
    uint16_t first_word, pit_entry, pit_exit, markers[4];
    /* Byte offsets below are relative to data, after the TRK header. */
    uint16_t scene_offset, object_table, object_count, stream_offset, line_offset, pit_offset,
        data_size;
    uint16_t options, grid, parameters[3], colours[16];
    uint8_t palette[4][4];
    uint8_t data[TRACK_DATA_LIMIT];
    RoadUnit road[ROAD_LIMIT];
    uint8_t car_setup[10], remap[16];
    uint16_t tuning[9], pit_count, pit_markers[6], pit_boxes;
    RoadUnit pits[220];
    Performance performance;
    /* Each road unit stores the bend index in the low six bits of extra. */
    uint16_t bend_count;
    struct {
        uint16_t turn, speed;
    } bends[64];
    int8_t marker_along[8], marker_side[8], marker_width[8]; /* $6a87c */
    uint16_t box_start, box_end;                             /* 693f8, 693fa */
} Circuit;

static inline int16_t circuit_word(const uint8_t *p) {
    return (int16_t)((p[0] << 8) | p[1]);
}
uint32_t circuit_root(uint64_t x);
/* Valid for the original 582992-byte disk 2 f1gp and disk 4 TRACKn.TRK. */
bool circuit_load(Circuit *c, const char *game_file, const char *track_file, unsigned race_percent);
#endif
