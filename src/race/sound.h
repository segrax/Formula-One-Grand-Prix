#ifndef F1GP_RACE_SOUND_H
#define F1GP_RACE_SOUND_H

#include "driving.h"
#include <stddef.h>

typedef struct {
    const int8_t *sample;
    unsigned length, position;
    unsigned phase; /* Time left in this byte, in chip clock ticks times 44100. */
    uint16_t period, volume;
} RaceChannel;

typedef struct RaceSound {
    const uint8_t *program;
    RaceChannel channel[4];
    uint8_t random[5], effects[5];
    int16_t rpm, increment;
    unsigned gain, clock;
    uint16_t engine_stage;
    uint8_t start_state;
    bool running, muted, stopped;
    bool winding_down; /* $2cc32 bit 5, independent of the DMA channel. */
} RaceSound;

/* $4a248, $4a24a. The stereo side and car survive a change of view. */
typedef struct {
    bool left;
    uint8_t last_car; /* slot plus one, zero when clear */
} PassingSound;

/* Keep the supplied disk 2 program loaded throughout the race. */
bool init_race_sound(RaceSound *sound, const uint8_t *program, size_t size);
/* Supply the viewed car, or NULL for the fixed trackside camera. */
void set_race_pause(RaceSound *sound, bool paused, const RaceCar *source);
void set_race_mute(RaceSound *sound, bool muted, const RaceCar *source);
void suspend_race_sound(RaceSound *sound);
void play_collision(RaceSound *sound);
void play_skid(RaceSound *sound, const RaceCar *car, const Driving *drive);
void play_wheel_gun(RaceSound *sound, unsigned channel);
void pit_gun_shake(RaceSound *sound, const SessionCar *v, int32_t *motion);
void trackside_sound(RaceSound *sound, PassingSound *pass, const Session *s, int camera_section,
                     bool active);
void update_race_sound(RaceSound *sound, const Session *s, const Driving *driving, unsigned ticks);
void update_view_sound(RaceSound *sound, Session *s, const Driving *driving, unsigned ticks,
                       const Circuit *track, const Event *event, bool trackside);
/* One vertical blank of interleaved 44100 Hz stereo, 882 PAL or 735 NTSC frames.
   With DMA paused, pass a valid output pointer and zero frames to tick pitch only. */
void race_audio(RaceSound *sound, int16_t *stereo, unsigned frames);

#endif
