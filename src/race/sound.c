/* Disk 2 f1gp. Sample pointers in the sound table are relative to the
   second code hunk. Paula consumes signed bytes, in pairs per DMA word. */
#include "sound.h"
#include <string.h>

enum {
    CHIP_HUNK = 0x4990c,
    SAMPLE_TABLE = 0x670a6,
    COUNTDOWN = 0,
    PASS_LOW = 1,
    COLLISION = 2,
    PASS_HIGH = 3,
    /* Slot 4, "gp acceleratestart", has no caller in this executable. */
    WHEEL_GUN = 5,
    SKID = 6,
    STARTER = 7,
    ENGINE = 8,
    OUTPUT_RATE = 44100
};

static uint32_t longword(const uint8_t *p) {
    return (uint32_t)(uint16_t)circuit_word(p) << 16 | (uint16_t)circuit_word(p + 2);
}

/* $3495e..$349ac. The engine interpolator uses the PAL or NTSC
   vertical blank interval and half the nominal physics step. */
bool init_race_sound(RaceSound *sound, const uint8_t *program, size_t size) {
    if (!sound)
        return false;
    memset(sound, 0, sizeof *sound);
    if (!program || size < 0x73f5e)
        return false;
    for (unsigned i = 0; i <= ENGINE; ++i) {
        const uint8_t *p = program + SAMPLE_TABLE + i * 16;
        uint32_t start = longword(p), length = longword(p + 4);
        if (start > SAMPLE_TABLE - CHIP_HUNK || length > SAMPLE_TABLE - CHIP_HUNK - start ||
            length < 2 || (length & 1) || circuit_word(p + 8) < 1 ||
            (uint16_t)circuit_word(p + 10) > 64 || (uint16_t)circuit_word(p + 12) > 3)
            return false;
    }
    unsigned step = (uint16_t)circuit_word(program + 0x3438e);
    bool ntsc = circuit_word(program + 0x73f5c) == 60;
    unsigned interval = 65536 / (ntsc ? 60 : 50);
    if (step <= interval)
        return false;
    sound->program = program;
    sound->clock = ntsc ? 3579545 : 3546895;
    sound->gain = ((interval << 16) / step) >> 3;
    memcpy(sound->random, program + 0x257b8, 5);
    memcpy(sound->effects, program + 0x257f0, 5);
    return true;
}

/* $4a14c. Writing a sample's DMA pointer and length restarts its channel. */
static void play_on(RaceSound *sound, unsigned number, unsigned output) {
    if (number == ENGINE)
        sound->winding_down = sound->stopped = false; /* $4a22e precedes $4a14c. */
    if (sound->muted)
        return;
    const uint8_t *p = sound->program + SAMPLE_TABLE + 16 * number;
    RaceChannel *channel = &sound->channel[output];
    channel->sample = (const int8_t *)(sound->program + CHIP_HUNK + longword(p));
    channel->length = longword(p + 4);
    channel->position = channel->phase = 0;
    channel->period = (uint16_t)circuit_word(p + 8);
    channel->volume = (uint16_t)circuit_word(p + 10);
}

static void play(RaceSound *sound, unsigned number) {
    const uint8_t *p = sound->program + SAMPLE_TABLE + 16 * number;
    play_on(sound, number, circuit_word(p + 12));
}

/* $3b70a and $3b816, also paired at $3c480 for a change of camera.
   Stopping DMA ends all effects but leaves the pitch interrupt enabled.
   Resuming restarts only the viewed engine, from the start of sample 8. */
void set_race_pause(RaceSound *sound, bool paused, const RaceCar *source) {
    if (!sound || !sound->program)
        return;
    if (paused)
        memset(sound->channel, 0, sizeof sound->channel);
    else if (source) {
        sound->running = (source->engine & ENGINE_ON) != 0;
        if (sound->running)
            play(sound, ENGINE);
    }
}

/* $3b5cc..$3b608. The audio keys also change $4a14a, which gates
   both the pitch interrupt at $2ccd8 and sample playback at $4a14c. */
void set_race_mute(RaceSound *sound, bool muted, const RaceCar *source) {
    if (!sound || !sound->program)
        return;
    sound->muted = muted;
    set_race_pause(sound, muted, source);
}

/* $3ca42..$3ca58. Opening setup or the frozen-session menu disables
   both sample playback and the pitch interrupt. On return $3b5e0
   reapplies the driver's sound preference. Only a running engine
   clears the pitch stop bit at $4a22e. */
void suspend_race_sound(RaceSound *sound) {
    if (!sound || !sound->program)
        return;
    sound->stopped = true;
    sound->winding_down = false;
    set_race_mute(sound, true, NULL);
}

void play_collision(RaceSound *sound) {
    if (sound->program)
        play(sound, COLLISION);
}

/* 28c7c. The crew alternates the same sample between Paula 1 and 3. */
void play_wheel_gun(RaceSound *sound, unsigned channel) {
    if (sound->program && (channel == 1 || channel == 3))
        play_on(sound, WHEEL_GUN, channel);
}

/* $71968, $73bb4, $73a3a..73a5e. The wheel change shakes the race
   cockpit once per displayed frame. ADD.W targets the high word of
   the suspension position, leaving the fraction intact. The draw
   shares the wheel guns' random stream even with DMA disabled. */
void pit_gun_shake(RaceSound *sound, const SessionCar *v, int32_t *motion) {
    if (!sound || !sound->program || !v || !motion || (v->car.engine & 72) != 72 ||
        v->car.shift_phase != 3)
        return;
    int step = (int8_t)race_random(sound->effects);
    *motion = (int32_t)((uint32_t)*motion + ((uint32_t)step << 16));
}

/* $398aa, $39a36 and $67220. The fixed camera follows the first car
   on or behind its section in physical order. One random byte selects
   the recording and period. Each new pass changes stereo side. */
void trackside_sound(RaceSound *sound, PassingSound *pass, const Session *s, int camera_section,
                     bool active) {
    if (!sound || !sound->program || !pass || !s)
        return;
    sound->channel[0].volume = 0;
    if (active) {
        for (int i = 0; i < STARTERS; ++i) {
            unsigned slot = s->car_order[i];
            if (slot >= STARTERS)
                continue;
            const SessionCar *v = &s->cars[slot];
            int gap = (int16_t)(camera_section - v->section);
            if (gap < 0)
                continue;
            int speed = v->car.speed;
            if (gap > 3 || speed < 0x1255)
                break;
            if (pass->last_car == slot + 1)
                return;
            unsigned value = race_random(sound->effects);
            int period = 260 + (value & 63);
            if (speed < 0x4000)
                period += (0x4000 - speed) >> 6;
            pass->left = !pass->left;
            pass->last_car = (uint8_t)(slot + 1);
            unsigned output = pass->left ? 3 : 2;
            play_on(sound, value & 128 ? PASS_HIGH : PASS_LOW, output);
            if (!sound->muted)
                sound->channel[output].period = (uint16_t)period;
            return;
        }
    }
    pass->last_car = 0;
}

/* $370f8 and $67136. Select a new excerpt from sample 6 for each skid.
   Excess tyre force sets its volume. The skid RNG is separate from the
   engine pitch RNG and from the race simulation. */
void play_skid(RaceSound *sound, const RaceCar *car, const Driving *drive) {
    if (!sound || !sound->program || !drive || !(car->transmission & SLIDING) || car->speed < 469)
        return;
    RaceChannel *channel = &sound->channel[1];
    if (drive->frame.surface[0] == 3 || drive->frame.surface[1] == 3) {
        channel->volume = 0;
        return;
    }
    int rear = (int16_t)(drive->rear.demand - drive->rear.limit);
    int front = (int16_t)(drive->front.demand - drive->front.limit);
    int excess = (rear > 0 ? rear / 4 : 0) + (front > 0 ? front / 4 : 0);
    if (excess > 512)
        excess = 512;
    /* $6718a and $671a4 write AUD1 directly. Muting blocks the DMA
       restart at $4a14c, after these writes and all three random draws. */
    uint16_t volume = (uint16_t)((excess * 1536) >> 14);
    uint16_t period = (uint16_t)(196 + (race_random(sound->effects) & 31));
    unsigned start = race_random(sound->effects) * 8;
    unsigned fraction = (256 + race_random(sound->effects)) * 128;
    unsigned size = longword(sound->program + SAMPLE_TABLE + 16 * SKID + 4);
    unsigned length = size > start ? (((size - start) * fraction) >> 16) & ~1u : 0;
    if (!sound->muted && length >= 256) {
        play(sound, SKID);
        channel->sample += start;
        channel->length = length;
    }
    channel->volume = volume;
    channel->period = period;
}

/* $3b44e. The start signal is independent of camera selection. */
static void countdown(RaceSound *sound, const Session *s) {
    if (sound->start_state == 0x80 && s->start_state == 0xc0)
        play(sound, COUNTDOWN);
    sound->start_state = s->start_state;
}

/* $36622 and $36272. Simulated frames set the RPM slope.
   At normal speed the measured and scheduled VBlank counts are equal. */
void update_race_sound(RaceSound *sound, const Session *s, const Driving *driving, unsigned ticks) {
    if (!sound || !sound->program || !s || s->player >= STARTERS || !ticks)
        return;
    const RaceCar *car = &s->cars[s->player < 0 ? 0 : s->player].car;
    countdown(sound, s);
    if (sound->engine_stage == 2)
        play(sound, STARTER);
    /* $365ea counts down the player's starter. A different car at
       $238 keeps its own engine running throughout. $3668e explicitly
       restarts AUD0 on the last frame even if it is already audible. */
    bool started = sound->engine_stage == 3 && !s->engine_stage;
    sound->engine_stage = s->engine_stage;
    bool running = (car->engine & ENGINE_ON) != 0;
    /* $67220 leaves silent DMA running between trackside stands.
       $28fe0 can set ENGINE_ON as the car leaves the stand while
       the starter is still active. Only $3668e starts AUD0 then. */
    if (started || (running && !sound->running && !s->engine_stage))
        play(sound, ENGINE);
    else if (sound->running && !running)
        sound->winding_down = true; /* $2cc38, $2cc4e */
    /* $36694 sets ENGINE_ON on the player alone. If the viewed car is
       parked, the starter did not create a new run-to-stop transition. */
    sound->running = running;
    int error = (int16_t)(car->rpm - sound->rpm);
    sound->increment = (int16_t)((error * (int)sound->gain) >> 14);
    if (driving)
        play_skid(sound, car, driving);
}

/* $36272..$3629a. Only the viewed car needs engine revs in the simplified
   driving model. A placed trackside camera ($c0) skips this pass, the
   starter ($36622) and the skid ($37102). During placement ($80) all
   three still run before $67220 silences the engine. */
void update_view_sound(RaceSound *sound, Session *s, const Driving *driving, unsigned ticks,
                       const Circuit *track, const Event *event, bool trackside) {
    if (!sound || !sound->program || !s || s->player >= STARTERS || !ticks)
        return;
    SessionCar *v = &s->cars[s->player < 0 ? 0 : s->player];
    if (trackside) {
        countdown(sound, s);
        /* $2cc44 checks the watched car, independently of camera mode.
           $2cd1c ends even the passing samples when the engine stops. */
        bool running = (v->car.engine & ENGINE_ON) != 0;
        if (sound->running && !running)
            sound->winding_down = true;
        sound->running = running;
        sound->engine_stage = s->engine_stage;
        sound->channel[0].volume = 0;
        return;
    }
    if (!(v->car.transmission & 1) && v->car.gear <= 6) {
        CarSetup setup;
        unsigned number = v->driver & 63;
        if ((v->driver & 128) && number >= 1 && number <= 40)
            setup = event->setup[number - 1];
        else
            memcpy(&setup, track->car_setup, sizeof setup);
        update_sound_car(&v->car, &setup);
    }
    update_race_sound(sound, s, driving, ticks);
}

/* $2ccd8..$2cdca. Advance the pitch once per vertical blank. When the
   engine cuts out its period continues to increase until DMA is stopped. */
static void engine_pitch(RaceSound *sound) {
    const uint8_t *p = sound->program;
    int rpm = sound->rpm;
    if (sound->winding_down) {
        rpm += circuit_word(p + 0x4a22a);
        if (rpm < circuit_word(p + 0x4a22c)) {
            memset(sound->channel, 0, sizeof sound->channel);
            sound->winding_down = false;
            sound->stopped = true;
            return;
        }
        sound->rpm = (int16_t)rpm;
    } else {
        rpm += sound->increment;
        if (rpm < INT16_MIN || rpm > INT16_MAX)
            return;
        if (sound->increment < 0 && rpm < 500)
            rpm = 500;
        if (sound->increment >= 0 && rpm > 15000)
            rpm = 15000;
        sound->rpm = (int16_t)rpm;
        rpm += race_random(sound->random) & 127;
    }
    int period = 0x7270e0 / (rpm < 300 ? 300 : rpm);
    int idle = circuit_word(p + 0x4a244);
    if (period >= idle)
        period = idle + ((int8_t)race_random(sound->random) >> 1);
    period = (period * circuit_word(p + 0x4a228)) >> 14;
    sound->channel[0].period = (uint16_t)(period < 128 ? 128 : period);
}

/* $4a0be..$4a132. Only channel zero loops. The other three DMA
   channels stop at the interrupt following their first complete buffer. */
static int sample(RaceChannel *channel, unsigned clock, bool loop) {
    if (!channel->sample)
        return 0;
    int pcm = channel->sample[channel->position] * channel->volume;
    /* AUDxPER is the reload value. A pitch change must finish the byte
       already playing before it can shorten or extend the next one. */
    unsigned reload = channel->period * OUTPUT_RATE;
    unsigned remaining = channel->phase ? channel->phase : reload;
    while (clock >= remaining) {
        clock -= remaining;
        if (++channel->position == channel->length) {
            channel->position = 0;
            if (!loop) {
                channel->sample = NULL;
                channel->phase = 0;
                return pcm;
            }
        }
        remaining = reload;
    }
    channel->phase = remaining - clock;
    return pcm;
}

void race_audio(RaceSound *sound, int16_t *stereo, unsigned frames) {
    if (!stereo)
        return;
    if (!sound || !sound->program || sound->muted) {
        memset(stereo, 0, (size_t)frames * 2 * sizeof *stereo);
        return;
    }
    RaceChannel *c = sound->channel;
    /* $3c7c2 clears the pitch stop flag before DMA starts. Even during
       the silent countdown $2ccd8 advances RPM and the pitch random seed. */
    if (!sound->stopped)
        engine_pitch(sound);
    for (unsigned i = 0; i < frames; ++i) {
        int left = sample(c, sound->clock, true) + sample(c + 3, sound->clock, false);
        int right = sample(c + 1, sound->clock, false) + sample(c + 2, sound->clock, false);
        *stereo++ = (int16_t)(left * 2);
        *stereo++ = (int16_t)(right * 2);
    }
}
