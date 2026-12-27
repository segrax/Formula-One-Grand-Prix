// f1gp $7853a, $730 and $da8. Setup and race presentations share the
// intro's sprite and palette commands but use sampled sound instead.
#include "celebration.h"
#include "frontend.h"
#include <stdlib.h>
#include <string.h>

struct Celebration {
    Frontend *scene;
    const int8_t *samples;
    unsigned count, position, phase, divisor;
    unsigned rate;
    int volume;
    bool repeat, finished;
};

static unsigned word(const uint8_t *p) {
    return p[0] * 256u + p[1];
}

// $7deb0 sets AUD0LC, LEN, PER and VOL. $7df42 clears the channel flag,
// letting the current sample run to completion at the next DMA interrupt.
static bool play_sample(void *context, const uint8_t *file, size_t size) {
    Celebration *a = context;
    if (!file) {
        a->repeat = false;
        return true;
    }
    if (size < 16 || word(file) != 255 || word(file + 2) != 1)
        return false;
    unsigned count = 2 * word(file + 4);
    unsigned period = word(file + 6);
    unsigned offset = (word(file + 8) << 16) | word(file + 10);
    if (!count || !period || offset < 12 || offset > size - 4 || count > size - 4 - offset)
        return false;
    a->samples = (const int8_t *)(file + offset);
    a->count = count;
    a->position = a->phase = 0;
    a->divisor = period * 44100;
    a->repeat = true;
    return true;
}

Celebration *celebration_open(const char *directory, const uint8_t *program, unsigned scene) {
    if (!program || (scene != 23 && (scene < 27 || scene > 33)))
        return NULL;
    const uint8_t *table = program + 0x8acd2;
    unsigned first = word(table + 2 * scene), end = word(table + 2 * scene + 2);
    if (first >= end || end > 0x8b478 - 0x8acd2)
        return NULL;
    Celebration *a = calloc(1, sizeof *a);
    if (!a)
        return NULL;
    a->volume = (int)word(program + 0x81450 + 0x978);
    a->rate = word(program + 0x73f5c) == 60 ? 60 : 50;
    a->scene = frontend_scene(directory, table, first, end, a->rate, play_sample, a);
    if (!a->scene || a->volume > 64) {
        celebration_close(a);
        return NULL;
    }
    return a;
}

unsigned celebration_rate(const Celebration *a) {
    return a->rate;
}

bool celebration_tick(Celebration *a, bool click, uint32_t pixels[320 * 200]) {
    if (!a || a->finished)
        return false;
    a->finished = !frontend_tick(a->scene, click, pixels);
    return !a->finished;
}

bool celebration_audio(Celebration *a, int16_t stereo[882 * 2]) {
    if (!a || !stereo || a->finished)
        return false;
    unsigned pairs = 44100 / a->rate;
    unsigned clock = a->rate == 60 ? 3579545 : 3546895;
    memset(stereo, 0, pairs * 2 * sizeof *stereo);
    for (unsigned i = 0; i < pairs && a->samples; i++) {
        stereo[2 * i] = (int16_t)(a->samples[a->position] * a->volume * 2);
        a->phase += clock;
        while (a->phase >= a->divisor) {
            a->phase -= a->divisor;
            if (++a->position == a->count) {
                a->position = 0;
                if (!a->repeat) {
                    a->samples = NULL;
                    break;
                }
            }
        }
    }
    return true;
}

void celebration_close(Celebration *a) {
    if (a) {
        frontend_close(a->scene);
        free(a);
    }
}
