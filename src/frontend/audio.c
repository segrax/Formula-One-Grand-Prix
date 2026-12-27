#include "frontend_internal.h"
#include <string.h>

/* music.unit uses offsets relative to the start of the code Hunk. */
enum { CHIP_CODE = 0x60, AUDIO_RATE = 44100, AUDIO_BLOCK = AUDIO_RATE / 50 };

// Commands index the longword jump table at 0xaca0.
enum MusicCommand {
    SET_INSTRUMENT = 4,
    NEXT_PATTERN = 8,
    SET_ENVELOPE = 12,
    PITCH_SLIDE = 16,
    VIBRATO = 20,
    END_SLIDE = 24,
    END_VIBRATO = 28,
    REST = 32,
    FILTER_ON = 44,
    FILTER_OFF = 48,
    VOLUME_BOOST = 52,
    PATTERN_JUMP = 56
};

static bool audio_range(const File *file, unsigned at, unsigned len) {
    return at <= file->size && len <= file->size - at;
}

static unsigned audio_address(const Byte *p) {
    return CHIP_CODE + be32(p);
}

// 0xad38. A null pattern entry returns to the first list entry.
static bool read_pattern(const File *file, Voice *v) {
    if (!audio_range(file, v->list, 4))
        return false;
    if (!be32(file->bytes + v->list))
        v->list = v->start;
    if (!audio_range(file, v->list, 4))
        return false;
    v->pattern = audio_address(file->bytes + v->list);
    v->list += 4;
    return true;
}

// 0xad08. Paula lengths count words, while the sample buffer is signed bytes.
static bool instrument(const File *file, Voice *v, unsigned at) {
    if (!audio_range(file, at, 8))
        return false;
    const Byte *p = file->bytes + at;
    v->sample = audio_address(p + 2);
    v->size = 2u * be16(p + 6);
    v->looped = be16(p) != 0;
    v->pending_repeat = false;
    if (v->looped) {
        if (!audio_range(file, at, 14))
            return false;
        v->repeat = audio_address(p + 8);
        v->repeat_size = 2u * be16(p + 12);
    } else {
        v->reload = v->sample;
        v->reload_size = v->size;
        return v->size && audio_range(file, v->sample, v->size);
    }
    return v->size && v->repeat_size && audio_range(file, v->sample, v->size) &&
           audio_range(file, v->repeat, v->repeat_size);
}

// 0xac0e..0xadae. Operands in the original stream are big-endian.
// Bound the dispatch loop so damaged inputs cannot hang the audio thread.
static bool start_event(const File *file, Voice *v) {
    v->boost = false;
    for (int i = 0; i < 128; i++) {
        if (!audio_range(file, v->pattern, 16))
            return false;
        const Byte *p = file->bytes + v->pattern;
        unsigned op = be16(p);
        p += 2;
        v->pattern += 2;
        if (op > 100 || op == REST) {
            v->duration = be16(p) - 1;
            v->pattern += 2;
            if (op == REST) {
                v->volume_at = 0x1eb2a;
            } else {
                v->period = (int)op;
                v->volume_at = v->envelope;
                v->wait = v->lead;
                if (v->vibrato)
                    v->vibrato = 1;
                if (v->looped) {
                    v->reload = v->sample;
                    v->reload_size = v->size;
                    v->pending_repeat = true;
                }
            }
            return v->duration >= 0;
        }
        switch (op) {
        case SET_INSTRUMENT:
            if (!instrument(file, v, audio_address(p)))
                return false;
            v->pattern += 4;
            break;
        case NEXT_PATTERN:
            if (!read_pattern(file, v))
                return false;
            break;
        case SET_ENVELOPE: {
            unsigned at = audio_address(p);
            if (!audio_range(file, at, 6))
                return false;
            v->volume_boost = (int16_t)be16(file->bytes + at + 2);
            v->envelope = at + 4;
            v->pattern += 4;
            break;
        }
        case PITCH_SLIDE:
            v->slide = be16(p);
            v->amount = be16(p + 2);
            v->target = be16(p + 4);
            v->delay = be16(p + 6);
            v->pattern += 8;
            break;
        case VIBRATO:
            v->vibrato = 1;
            v->counter = be16(p);
            v->interval = be16(p + 2);
            v->up = be16(p + 4);
            v->down = be16(p + 6);
            v->wait = be16(p + 8);
            v->lead = be16(p + 10);
            v->pattern += 12;
            break;
        case END_SLIDE:
            v->slide = 0;
            break;
        case END_VIBRATO:
            v->vibrato = 0;
            break;
        case FILTER_ON:
        case FILTER_OFF:
            break; // external analogue low-pass filter switch
        case VOLUME_BOOST:
            v->boost = true;
            break;
        case PATTERN_JUMP:
            v->pattern = audio_address(p);
            break;
        default:
            return false;
        }
    }
    return false;
}

// 0xaa60..0xabde. The player updates periods and envelopes at VBlank.
static bool audio_tick(const File *file, Voice *v) {
    bool enabled = true;
    if (!v->duration) {
        if (!start_event(file, v))
            return false;
    } else {
        if (v->duration == 1 && v->looped)
            enabled = false;
        else if (v->pending_repeat && v->duration > 1) {
            /* $abf6 programs the sustain buffer one tick after the attack. */
            v->reload = v->repeat;
            v->reload_size = v->repeat_size;
            v->pending_repeat = false;
        }
        v->duration--;
        if (v->slide) {
            if (v->delay)
                v->delay--;
            else {
                v->period += v->slide == 1 ? v->amount : -v->amount;
                if (v->slide == 1 ? v->period > v->target : v->period < v->target) {
                    v->period = v->target;
                    v->slide = 0;
                }
            }
        }
        if (v->vibrato) {
            if (v->wait)
                v->wait--;
            else if (v->counter)
                v->counter--;
            else {
                v->counter = v->interval;
                v->period += v->vibrato < 3 ? -v->down : v->up;
                if (++v->vibrato == 5)
                    v->vibrato = 1;
            }
        }
    }
    if (!audio_range(file, v->volume_at, 2))
        return false;
    int level = be16(file->bytes + v->volume_at);
    if (level == 255) {
        if (v->volume_at < 2)
            return false;
        level = be16(file->bytes + v->volume_at - 2);
    } else {
        if (v->boost)
            level += v->volume_boost;
        v->volume_at += 2;
    }
    v->volume = level < 0 ? 0 : level > 64 ? 64 : level;
    /* $ac62 also enables DMA during silent rests. Writes to AUDxLC/LEN
       take effect on a fresh DMA start or at the next buffer boundary. */
    if (!enabled)
        v->playing = false;
    else if (!v->playing && v->reload_size) {
        v->position = v->phase = 0;
        v->playing_at = v->reload;
        v->remaining = v->reload_size;
        v->playing = true;
    }
    return !v->playing || (v->period > 0 && v->period <= 65535 && v->size);
}

static int sample(const File *file, Voice *v) {
    if (!v->playing)
        return 0;
    int pcm = (int8_t)file->bytes[v->playing_at + v->position] * v->volume;
    /* AUDxPER sets the next reload. Finish the byte already in the
       counter at its old rate, including across a VBlank pitch change. */
    unsigned reload = (unsigned)v->period * AUDIO_RATE;
    unsigned remaining = v->phase ? v->phase : reload;
    unsigned clock = 3546895;
    while (clock >= remaining) {
        clock -= remaining;
        v->position++;
        if (--v->remaining == 0) {
            v->position = 0;
            v->playing_at = v->reload;
            v->remaining = v->reload_size;
        }
        remaining = reload;
    }
    v->phase = remaining - clock;
    return pcm;
}

bool frontend_audio(Frontend *intro, int16_t stereo[882 * 2]) {
    if (!intro || !intro->program.bytes || !stereo)
        return false;
    memset(stereo, 0, AUDIO_BLOCK * 2 * sizeof(*stereo));
    const File *file = &intro->program;
    Voice *v = intro->channel;
    if (!intro->audio_started) {
        unsigned index = be32(file->bytes + 0xa80e);
        if (index != 1)
            return false;
        for (int i = 0; i < 4; i++) {
            v[i].list = v[i].start = audio_address(file->bytes + 0xada6 + 16 * index + 4 * i);
            if (!read_pattern(file, v + i))
                return false;
        }
        intro->audio_started = true;
    }
    for (int i = 0; i < 4; i++)
        if (!audio_tick(file, v + i))
            return false;
    for (int i = 0; i < AUDIO_BLOCK; i++) {
        stereo[2 * i] = (int16_t)(2 * (sample(file, v) + sample(file, v + 3)));
        stereo[2 * i + 1] = (int16_t)(2 * (sample(file, v + 1) + sample(file, v + 2)));
    }
    return true;
}
