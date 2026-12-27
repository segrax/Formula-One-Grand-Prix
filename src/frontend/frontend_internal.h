#ifndef F1GP_FRONTEND_INTERNAL_H
#define F1GP_FRONTEND_INTERNAL_H

// Shared by the scene interpreter in frontend.c and the music.unit player
// in audio.c.
#include "frontend.h"

enum { WIDTH = 320, HEIGHT = 200, PLANES = 5, ROW = 40, OBJECTS = 32, FILES = 5 };
typedef unsigned char Byte;
typedef uint16_t Word;
typedef struct {
    Byte *bytes;
    size_t size;
} File;
typedef struct {
    const Byte *p, *end;
} Stream;
typedef struct {
    int x, y, dx, dy, frames;
} Motion; // 10.6 fixed-point
typedef struct {
    unsigned list, start, pattern, envelope, volume_at;
    unsigned sample, size, repeat, repeat_size, position, phase;
    unsigned playing_at, remaining, reload, reload_size;
    int duration, period, volume, volume_boost;
    int slide, amount, target, delay;
    int vibrato, down, up, interval, counter, lead, wait;
    bool playing, looped, boost, pending_repeat;
} Voice;
typedef struct {
    unsigned priority, kind, image, file, colour, ink, flags;
    Motion position, corner;
    Stream sequence, content;
    int countdown, interval, rows;
    bool changed;
} Object;

struct Frontend {
    char *directory;
    File program, assets[FILES];
    Stream script, credits;
    int scene, frame_period, wait, frames;
    int rate;
    bool copy_screen, background, credits_running;
    const char *error;
    unsigned paper;
    Object object[OBJECTS];
    int order[OBJECTS];
    Motion origin;
    Word palette[32], saved[32], from[32], to[32];
    int fade_step, fade_period, fade_wait;
    int credit_row, credit_height;
    int title_wait;
    uint32_t *title;
    Voice channel[4];
    bool audio_started;
    SampleCommand sample;
    void *context;
    Byte screen[WIDTH * HEIGHT], backdrop[WIDTH * HEIGHT];
};

static inline Word be16(const Byte *p) {
    return (Word)(p[0] * 256 + p[1]);
}
static inline unsigned be32(const Byte *p) {
    return ((unsigned)be16(p) << 16) | be16(p + 2);
}

#endif
