#include "../launcher.h"
#include <string.h>

/* BSS $238 is the camera subject. During a handover the active
   driver's pointer at $3a74c can be null for several seconds. */
int viewed_driver(const GrandPrix *gp) {
    if (gp->broadcast.watch && gp->broadcast.watch <= STARTERS)
        return (int)gp->broadcast.watch - 1;
    if ((gp->turns.phase >= 4 || gp->turns.spectator) && (unsigned)gp->turns.view < STARTERS)
        return gp->turns.view;
    return gp->session.player < 0 ? 0 : gp->session.player;
}

/* $395f4. The input area at BSS $1b048..$1be57 follows three saved games. */
void init_replay(Replay *r, const uint8_t *program) {
    memset(r, 0, sizeof *r);
    for (unsigned i = 0; i < 4; ++i)
        r->interval = (r->interval << 8) | program[0x3a966 + i];
    r->stride = program[0x73f62] & 128 ? 4 : 2;
}

/* $396d8 and $39796 copy the mutable car and race data and the input pointer.
   Save native state here, leaving the circuit, artwork and tables in place. */
void capture_replay_state(ReplayState *p, const GrandPrix *gp, const Event *event) {
    p->session = gp->session;
    p->turns = gp->turns;
    p->event = *event;
    p->practice = gp->practice;
    p->timing = gp->timing;
    p->driving = gp->driving;
    memcpy(p->opponents, gp->opponents, sizeof p->opponents);
    memcpy(p->service, gp->service, sizeof p->service);
    p->sound = gp->sound;
    p->eye = gp->eye;
    p->signs = gp->signs;
    p->scenery = gp->scenery;
    p->finish_deadline = gp->finish_deadline;
    p->finish_poll = gp->finish_poll;
    p->controls = gp->controls;
    p->wear_cursor = gp->wear_cursor;
    p->tyre_keys = gp->tyre_keys;
    p->ticks_left = gp->ticks_left;
    p->lap = gp->cockpit.lap;
    p->position = gp->cockpit.position;
    p->runners = gp->cockpit.runners;
    p->lap_ms = gp->cockpit.lap_ms;
    p->best_ms = gp->cockpit.best_ms;
    p->frame = gp->replay.frame;
    p->record = gp->replay.record;
    p->offset = gp->replay.write;
    p->previous_assists = gp->replay.previous_assists;
    p->pit_view = gp->pit_view;
    p->viewed = (uint8_t)viewed_driver(gp);
}

void restore_replay_state(GrandPrix *gp, Event *event, const ReplayState *p) {
    gp->session = p->session;
    gp->turns = p->turns;
    *event = p->event;
    gp->practice = p->practice;
    gp->timing = p->timing;
    gp->driving = p->driving;
    memcpy(gp->opponents, p->opponents, sizeof p->opponents);
    memcpy(gp->service, p->service, sizeof p->service);
    gp->sound = p->sound;
    gp->eye = p->eye;
    gp->signs = p->signs;
    uint8_t less = gp->scenery.less_detail;
    gp->scenery = p->scenery;
    gp->scenery.less_detail = less;
    gp->finish_deadline = p->finish_deadline;
    gp->finish_poll = p->finish_poll;
    gp->controls = p->controls;
    gp->wear_cursor = p->wear_cursor;
    gp->tyre_keys = p->tyre_keys;
    /* $39796 leaves the screen counter at $128c running. */
    gp->ticks_left = p->ticks_left;
    gp->cockpit.assists = p->session.assists;
    gp->cockpit.lap = p->lap;
    gp->cockpit.position = p->position;
    gp->cockpit.runners = p->runners;
    gp->cockpit.lap_ms = p->lap_ms;
    gp->cockpit.best_ms = p->best_ms;
    gp->replay.previous_assists = p->previous_assists;
    /* $397f6 copies $3a770 and $39808 reinstalls the saved road join.
       Its layout can differ from the spectator's current camera. */
    gp->pit_view = p->pit_view;
}

void record_frame(GrandPrix *gp, Event *event) {
    Replay *r = &gp->replay;
    Session *s = &gp->session;
    if (r->playing || gp->accelerating || !r->stride)
        return;
    if (!r->count)
        r->previous_assists = s->assists;
    if (!r->count || s->elapsed >= r->next_time) {
        capture_replay_state(&r->slot[r->next], gp, event);
        r->next_time = s->elapsed + r->interval;
        if (r->count < REPLAY_SLOTS)
            ++r->count;
        r->next = (r->next + 1) % REPLAY_SLOTS;
    }
    ++r->frame;
    if (s->player < 0)
        return;

    /* $39680. Windows receives aid toggles as events. Recreate the active-low
       F1..F6 keys at $45. Return uses bit 5 at $46. */
    uint8_t *input = r->input + r->write;
    input[0] =
        (uint8_t)((0xe0 ^ (gp->controls & (PIT_REQUEST | CHANGE_DRIVER))) | (gp->controls & 31));
    input[1] = 0xff;
    for (unsigned i = 0; i < 6; ++i)
        if ((s->assists ^ r->previous_assists) & (1u << i))
            input[1] ^= (uint8_t)(0x80 >> i);
    r->previous_assists = s->assists;
    if (r->stride == 4) {
        input[2] = (uint8_t)s->cars[s->player].car.stick_x;
        input[3] = (uint8_t)s->cars[s->player].car.stick_y;
    }
    r->write = (r->write + r->stride) % REPLAY_BYTES;
    ++r->record;
}

/* $3b70a stops DMA at pause. $3b816 tries the live engine, then
   $3cc56 tries the same subject again after rewinding its car record.
   Neither the pitch registers nor the two sound seeds are in $39796. */
static void replay_sound(GrandPrix *gp, const ReplayState *live) {
    if (!live->sound.program)
        return;
    RaceSound *sound = &gp->sound;
    *sound = live->sound;
    sound->engine_stage = gp->session.engine_stage;
    sound->start_state = gp->session.start_state;
    int slot = viewed_driver(gp);
    const RaceCar *car = &gp->session.cars[slot].car;
    bool trackside = gp->broadcast.mode == TRACKSIDE_VIEW && gp->broadcast.placed;
    set_race_mute(sound, true, NULL);
    if (!live->sound.muted) {
        set_race_mute(sound, false, trackside ? NULL : &live->session.cars[slot].car);
        if (!trackside)
            set_race_mute(sound, false, car);
    }
    sound->running = (car->engine & ENGINE_ON) != 0;
}

/* $39796, $3cc02. Start at the oldest complete save. The extra live copy lets
   Windows interrupt the rerun without advancing the simulation to catch up. */
bool begin_replay(GrandPrix *gp, Event *event) {
    Replay *r = &gp->replay;
    if (r->playing || gp->accelerating || !r->count)
        return false;
    unsigned first = r->count == REPLAY_SLOTS ? r->next : 0;
    for (unsigned i = 0; i < r->count; ++i) {
        const ReplayState *p = &r->slot[(first + i) % REPLAY_SLOTS];
        if (r->record - p->record > REPLAY_BYTES / r->stride)
            continue;
        /* $3b650 and $3b7f6 retain the live subject and camera. The
           replay may switch both independently of the recorded player. */
        r->live_view = gp->broadcast;
        /* $39796 rewinds the field from $368 onwards. Keep $238
           pointing at the live subject even if the recorded turn
           belongs to an earlier driver. */
        gp->broadcast.watch = viewed_driver(gp) + 1;
        /* Retain the completed live picture and its instrument latches.
           Drawing it again on return would advance the camera and crew. */
        memcpy(gp->live_picture, gp->pixels, sizeof gp->pixels);
        r->live_display = gp->cockpit.lap_display;
        r->live_number = gp->cockpit.number;
        r->live_speed_delay = gp->cockpit.speed_delay;
        r->live_redraw = gp->cockpit.redraw;
        r->live_speed = gp->cockpit.indicated_speed;
        r->live_tachometer = gp->cockpit.tachometer_active;
        r->live_watching_other = gp->cockpit.watching_other;
        r->live_monitor_fast = gp->cockpit.monitor_fast;
        /* $3cc1c. Do not carry live lap timers into the rerun. */
        gp->cockpit.lap_display = (LapDisplay){0};
        r->first_input = !p->record || !p->session.frame_time;
        /* $3b788 does not queue a camera change. The placed stand at
           $23c and the passing-car state at $4a248 survive the rewind. */
        capture_replay_state(&r->live, gp, event);
        restore_replay_state(gp, event, p);
        /* $397ea..$397fa only rewinds $3a740..$3a7e7. The suspension
           at $3a84c and driver-change flash at $3a81e keep their phases.
           The pit clock ($3a7a0) rewinds, but the live wheel-gun
           sequencer ($3a6fe, $3a702, $3a712 and $3a714) runs on. */
        gp->eye.motion = r->live.eye.motion;
        gp->eye.rate = r->live.eye.rate;
        gp->turns.flash = r->live.turns.flash;
        /* $39796 restores the recorded stopwatch, but leaves $238 on
           the live camera. It can now point at a different car. */
        int viewed = viewed_driver(gp);
        uint32_t stopped = p->service[p->viewed].stop_time;
        for (int j = 0; j < STARTERS; ++j) {
            gp->service[j] = r->live.service[j];
            gp->service[j].stop_time = j == viewed ? stopped : 0;
            gp->service[j].gun_sound = 0;
        }
        gp->turns.pit_clock = gp->broadcast.mode == COCKPIT_VIEW && stopped != 0;
        replay_sound(gp, &r->live);
        /* $3cc42. Give the replay subject a fresh caption interval
           based on the rewound clock, independent of the live one. */
        gp->turns.last_driver = gp->session.cars[viewed_driver(gp)].driver;
        gp->turns.view_until = gp->session.elapsed + 1500;
        /* $3cc5c..$3cc66. Sample the rewound subject before the first
           movement. The tyre selector retains the old speed counter. */
        if (gp->broadcast.mode == COCKPIT_VIEW) {
            int subject = viewed_driver(gp);
            reset_instruments(&gp->cockpit, &gp->session.cars[subject].car,
                              (gp->opponents[subject].starting & 64) != 0);
        }
        gp->ticks_left = 1; /* Saved after the last vertical blank of the frame. */
        r->remaining = r->frame - p->frame;
        r->read = p->offset;
        r->playing = true;
        return true;
    }
    return false;
}

/* $3b794. Keypad zero follows the last retirement from the front.
   The notice ends after 5 seconds but the replay key works for 10. */
bool replay_retirement(GrandPrix *gp, Event *event) {
    unsigned slot = gp->turns.retired_car;
    if (!slot || slot > STARTERS || gp->session.elapsed - gp->turns.retirement_time >= 10000 ||
        !begin_replay(gp, event))
        return false;
    /* $3b7c2. The first $2ac40 still uses the live camera. $3ccf8
       applies this request after the replay cars have moved. */
    gp->broadcast.queued_car = (uint8_t)slot;
    gp->broadcast.queued_mode = FRONT_VIEW;
    return true;
}

void cancel_replay(GrandPrix *gp, Event *event) {
    Replay *r = &gp->replay;
    if (r->playing) {
        restore_replay_state(gp, event, &r->live);
        gp->broadcast = r->live_view;
        memcpy(gp->pixels, gp->live_picture, sizeof gp->pixels);
        gp->cockpit.lap_display = r->live_display;
        gp->cockpit.number = r->live_number;
        gp->cockpit.speed_delay = r->live_speed_delay;
        gp->cockpit.redraw = r->live_redraw;
        gp->cockpit.indicated_speed = r->live_speed;
        gp->cockpit.tachometer_active = r->live_tachometer;
        gp->cockpit.watching_other = r->live_watching_other;
        gp->cockpit.monitor_fast = r->live_monitor_fast;
        r->playing = false;
    }
}

/* $3bc28 and $3beb4. The Amiga records the active-low levels of
   F1..F6 and Return. A held key only toggles its switch on the edge. */
uint8_t replay_switches(const Replay *r, unsigned offset, bool first) {
    const uint8_t *input = r->input + offset;
    const uint8_t *prev = r->input + (offset ? offset : REPLAY_BYTES) - r->stride;
    unsigned keys = (first ? 255 : prev[1]) & ~input[1];
    uint8_t pressed = 0;
    for (unsigned i = 0; i < 6; ++i)
        if (keys & (0x80 >> i))
            pressed |= (uint8_t)(1u << i);
    if ((first || (prev[0] & PIT_REQUEST)) && !(input[0] & PIT_REQUEST))
        pressed |= 128;
    return pressed;
}

/* $3961e. Supply one frame of controls to the regular driving loop. */
bool replay_frame(GrandPrix *gp, Event *event) {
    Replay *r = &gp->replay;
    Session *s = &gp->session;
    if (!r->playing)
        return false;
    if (!r->remaining || s->elapsed >= r->live.session.elapsed) {
        cancel_replay(gp, event);
        /* $3ccd2 returns directly to the pause check at $3c98e.
           The last replay picture has already waited at $3cd32. */
        gp->ticks_left = 1;
        return false;
    }
    --r->remaining;
    if (s->player < 0)
        return true;
    const uint8_t *input = r->input + r->read;
    uint8_t pressed = replay_switches(r, r->read, r->first_input);
    r->first_input = false;
    gp->controls =
        (input[0] & 31) | (~input[0] & CHANGE_DRIVER) | (pressed & 128 ? PIT_REQUEST : 0);
    r->previous_assists ^= pressed & gp->cockpit.available_assists & 63;
    gp->cockpit.assists = gp->driving.frame.assists = s->assists = r->previous_assists;
    if (r->stride == 4) {
        s->cars[s->player].car.stick_x = (int8_t)input[2];
        s->cars[s->player].car.stick_y = (int8_t)input[3];
    }
    r->read = (r->read + r->stride) % REPLAY_BYTES;
    return true;
}
