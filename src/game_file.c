/* $f88..$10f0. Five consecutive blocks, followed by the two disk checksums.
   Keep offsets relative to the saved images. No host pointer goes on disk. */
#include "launcher.h"
#include "race/car_file.h"
#include "season_file.h"
#include <stdlib.h>
#include <string.h>

enum {
    DATA = 0xdee,
    GLOBALS = DATA + 0x18b6,
    CLOCKS = GLOBALS + 0x152,
    HISTORY = CLOCKS + 0xa8,
    LENGTH = HISTORY + 0x57b2,
    BSS = 0x100000,
    CAR_BASE = 0x5d6,
    STRIDE = 192,
    SNAPSHOT = 0x16c4a,
    SNAPSHOT_BYTES = 0x1696,
    LEGACY_SNAPSHOT_BYTES = 0x166a,
    SNAPSHOT_CARS = 0x1956 - 0x368,
    SLOT_TABLE = 0x1b03c,
    INPUT = 0x1b048,
    PERFORMANCE = 0x1be5c
};
_Static_assert(INPUT + REPLAY_BYTES <= PERFORMANCE, "Input recording");
_Static_assert(HISTORY + PERFORMANCE - SNAPSHOT + 2 * 360 * 2 == LENGTH, "Speed tables");
_Static_assert(LENGTH == 0x8050, "Disk 2 session size");
_Static_assert(SNAPSHOT + REPLAY_SLOTS * SNAPSHOT_BYTES <= SLOT_TABLE, "Checkpoint table");
_Static_assert(SNAPSHOT_CARS + HISTORY - CLOCKS == SNAPSHOT_BYTES, "Saved clocks");

static uint32_t get32(const uint8_t *p) {
    return (uint32_t)(uint16_t)circuit_word(p) << 16 | (uint16_t)circuit_word(p + 2);
}

static void put16(uint8_t *p, unsigned value) {
    p[0] = (uint8_t)(value >> 8);
    p[1] = (uint8_t)value;
}

static void put32(uint8_t *p, uint32_t value) {
    put16(p, value >> 16);
    put16(p + 2, value);
}

static uint32_t car_address(int index) {
    return (unsigned)index < STARTERS ? BSS + CAR_BASE + STRIDE * index : 0;
}

/* $111e. Recover a slot only from a pointer to a complete car record. */
static int slot_at(uint32_t pointer, uint32_t base) {
    uint32_t delta = pointer - base - CAR_BASE;
    if (!pointer)
        return -1;
    return delta < STRIDE * STARTERS && delta % STRIDE == 0 ? (int)(delta / STRIDE) : -2;
}

/* $6b0b4..6b11e. The pit camera swaps the two roads at both ends
   of the start straight. Reverse normalize_road for the disk image.
   A car may cross the join before its direction flag changes. */
static uint32_t pit_view_address(const Circuit *c, const SessionCar *v) {
    unsigned unit = v->unit;
    unsigned road_tail = c->count - 1 - c->pit_entry;
    unsigned pit_tail = c->pit_count - 1 - c->pit_exit;
    if (v->pit_lane)
        unit = unit < pit_tail ? c->pit_entry + unit : unit - pit_tail;
    else if (unit < c->pit_exit)
        return BSS + 0x2bfa + (road_tail + unit) * ROAD_BYTES;
    else if (unit >= c->pit_entry)
        return BSS + 0x2bfa + (unit - c->pit_entry) * ROAD_BYTES;
    return BSS + 0x53de + unit * ROAD_BYTES;
}

static bool store_frame(GrandPrix *gp, const Event *e, uint8_t aids, uint8_t *data) {
    Session *s = &gp->session;
    Timing *t = &gp->timing;
    if (!pack_session_menu(gp->menus, s, t, &gp->practice, data))
        return false;
    uint8_t *b = data + DATA - 0x220;
    uint8_t *g = data + GLOBALS;
    uint8_t *clock = data + CLOCKS;
    size_t size;
    const uint8_t *program = menu_program(gp->menus, &size);
    memcpy(g, program + 0x3a7e8, 0x152);
    memcpy(clock, program + 0x3a740, 0xa8);
    memset(clock, 0, 28);
    put32(b + 0x220, BSS + 0x220);
    int view = viewed_driver(gp);
    if ((unsigned)view >= STARTERS || gp->turns.warning_slot >= STARTERS)
        return false;
    put32(b + 0x228, car_address(view));
    put32(b + 0x234, car_address(view));
    put32(b + 0x238, car_address(view));
    /* $3c542. The auxiliary camera occupies one car-sized record.
       The subject remains a normal car at $238. */
    put16(b + 0x240, gp->broadcast.fixed ? 0x8001 : 0);
    if (gp->broadcast.mode) {
        const SessionCar *eye = &gp->broadcast.eye;
        put32(b + 0x234, BSS + 0x256);
        b[0x23c] = (uint8_t)gp->broadcast.mode;
        if (gp->broadcast.mode == TRACKSIDE_VIEW && gp->broadcast.placed)
            b[0x23c] |= 64;
        uint8_t *camera = b + 0x256;
        put16(camera, eye->car.heading);
        put16(camera + 4, eye->pitch);
        put16(camera + 8, eye->elevation);
        put16(camera + 10, eye->lateral);
        put32(camera + 0x12, BSS + 0x53de + eye->unit * ROAD_BYTES);
        put16(camera + 0x1a, eye->car.heading);
        put16(camera + 0x1c, eye->distance);
        put16(camera + 0x1e, eye->fraction);
        put32(camera + 0x28, eye->car.x);
        put32(camera + 0x2c, eye->car.z);
        camera[0x7e] = 1;
    }
    /* $39c3a..39c90. The previous distance decides when to move the
       trackside camera to the next wall. */
    put16(g + 0x13c, gp->broadcast.speed);
    put16(g + 0x142, gp->broadcast.range);
    put16(g + 0x14a, gp->broadcast.distance);
    put16(g + 0x14c, gp->broadcast.distance);
    for (int i = 0; i < 40; ++i)
        put16(b + 0x316 + 2 * i, e->team_power[i]);
    put16(b + 0x366, e->max_power);
    put16(b + 0x368, s->count);
    put16(b + 0x36a, s->active_limit);
    memcpy(b + 0x36c, s->entrants, s->count);
    memcpy(b + 0x394, gp->practice.runs, 40);
    /* $294b4. The first table uses stand numbers, the second team numbers. */
    memset(b + 0x3bc, 255, (18 + 20) * 4);
    put16(b + 0x51e, 0xffff);
    put16(b + 0x554, 0xffff);
    for (int i = 0; i < STARTERS; ++i) {
        SessionCar *v = &s->cars[i];
        uint8_t *record = b + CAR_BASE + i * STRIDE;
        Opponent ai = gp->opponents[i];
        ai.practice = s->phase != 3;
        /* $35796. The live driver uses the same +8e word as an opponent. */
        if (i == s->player && !(v->car.transmission & COMPUTER_CONTROL))
            ai.steering_blend = gp->driving.steering.blend;
        if (!transfer_car_record(true, record, v, &ai, &t->cars[i], &gp->circuit, BSS, s->elapsed,
                                 &gp->turns.count[i]))
            return false;
        if (gp->pit_view)
            put32(record + 0x12, pit_view_address(&gp->circuit, v));
        if (t->cars[i].finished)
            record[0x5e] |= 1;
        if (gp->turns.retired_mask & (1u << i))
            record[0x5e] |= 2;
        put16(b + 0x520 + 2 * i, STRIDE * s->car_order[i]);

        if (i == s->player)
            put16(record + 0x9c, gp->driving.steering.centring);
        if (!v->team || v->team > 20 || v->box >= 18)
            return false;
        if (!(v->car.status & 0xc0)) {
            uint8_t *stand = b + 0x3bc + 4 * v->box;
            put16(stand + (circuit_word(stand) == -1 ? 0 : 2), STRIDE * i);
        }
        if (s->phase == 3) {
            ++b[0x242 + v->team - 1];
            uint8_t *team = b + 0x404 + 4 * (v->team - 1);
            put16(team + (circuit_word(team) == -1 ? 0 : 2), STRIDE * i);
        }
    }
    for (int i = 0; i < STARTERS; ++i)
        b[CAR_BASE + STRIDE * s->car_order[i] + 0x66] = (uint8_t)(2 * i);
    put32(g, 0x3a7e8);
    put32(g + 6, s->duration);
    put16(g + 0x0e, 0);
    put16(g + 0x10, 0xffff);
    put32(g + 0x16, 0);
    /* $2586c stores each increment as a long of whole milliseconds
       and a separate fractional word. $2d48e uses the unscaled tick. */
    uint32_t tick = (uint16_t)circuit_word(program + 0x34394) * 1000u;
    put32(g + 0x22, s->elapsed_step >> 16);
    put16(g + 0x26, (uint16_t)s->elapsed_step);
    put32(g + 0x28, tick >> 16);
    put16(g + 0x2c, (uint16_t)tick);
    put32(g + 0x2e, tick >> 16);
    put32(g + 0x32, s->hold_time);
    put16(g + 0x36, gp->turns.flash);
    /* $36796 integrates two signed 16.16 values at $3a84c and
       $3a850. Dropping their low words shifts the horizon on resume. */
    put32(g + 0x64, gp->eye.motion);
    put32(g + 0x68, gp->eye.rate);
    transfer_driving(true, g, &gp->driving);
    g[0x38] = gp->cockpit.available_assists;
    put16(g + 0x1c, s->phase >= 2 ? e->weather[e->track] : 0);
    put16(g + 0x1e, s->cars[0].error_threshold);
    put16(g + 0x20, circuit_word(program + 0x29b52 + 2 * gp->cockpit.level));
    put32(clock + 4, car_address((int)gp->turns.retired_car - 1));
    /* $3aa72, $3b192. The next camera target outlives the outgoing
       driver's pointer, which is cleared during the handover. */
    if (s->phase == 3 && gp->turns.driver)
        put32(clock + 8, car_address(gp->turns.next));
    put32(clock + 0x0c, car_address(s->player));
    put32(clock + 0x10, car_address((int)t->winner - 1));
    put32(clock + 0x14, BSS + INPUT + gp->replay.write);
    put16(clock + 0x26, s->start_frames);
    put16(clock + 0x28, gp->finish_poll & 15);
    clock[0x2a] = gp->finish_deadline ? 128 : 0;
    clock[0x2c] = gp->finish_deadline || gp->finish_poll == 16 ? 128 : 0;
    put32(data + 0x34, gp->finish_deadline);
    clock[0x2e] = gp->scenery.finish_flag;
    clock[0x90] = t->position_tick;
    clock[0x92] = gp->scenery.flag_tick;
    clock[0x30] = gp->pit_view ? 128 : 0;
    put16(clock + 0x32, gp->signs.travel);
    put16(clock + 0x34, gp->signs.angle);
    put16(clock + 0x36, s->monitor_angle == 0x800 ? 0x8000 : s->monitor_angle);
    /* $73cda. The crew steps away from the car over several frames
       after lowering the jack. Keep the same offset across a resume. */
    put16(clock + 0x38, gp->scenery.crew_offset);
    put16(clock + 0x3a, s->origin);
    clock[0x3c] = s->start_state;
    put16(clock + 0x3e, gp->wear_cursor);
    put16(clock + 0x40, gp->scenery.marshals.sector);
    put16(clock + 0x42, gp->scenery.marshals.driver * STRIDE);
    for (int i = 0; i < (gp->circuit.count - 1) / 32; ++i) {
        uint8_t *record = b + 0x456 + 4 * i;
        const Marshal *post = &gp->scenery.marshals.post[i];
        record[0] = post->position;
        record[1] = post->colour;
        put16(record + 2, post->offset);
    }
    put32(clock + 0x44, s->race_start);
    put32(clock + 0x48, s->change_time);
    put32(clock + 0x4c, gp->turns.countdown);
    put32(clock + 0x50, s->start_deadline);
    put32(clock + 0x54, s->engine_deadline);
    put32(clock + 0x58, gp->turns.retirement_until);
    put32(clock + 0x5c, gp->scenery.debris.until);
    put32(clock + 0x60, gp->service[view].stop_time);
    put32(clock + 0x64, gp->turns.retirement_time);
    put32(clock + 0x68, s->elapsed);
    put16(clock + 0x6c, s->fraction);
    put32(clock + 0x6e, s->frame_time);
    put16(clock + 0x72, s->frame_fraction);
    put16(clock + 0x78, gp->turns.qualifying_turns);
    /* $3b176 clears the pointer but $3b1b8 only replaces the driver's
       number when the second countdown has finished. */
    clock[0x7a] = s->player < 0 ? gp->turns.outgoing : s->cars[s->player].driver;
    clock[0x7b] = gp->turns.driver;
    put16(clock + 0x7c, gp->turns.phase);
    /* $29d56 refreshes both totals when scheduling the next turn.
       Saving between a retirement and that point keeps the old counts. */
    put16(clock + 0x7e, s->human_count);
    put16(clock + 0x80, s->remaining);
    clock[0x82] = s->player >= 0 && (s->cars[s->player].car.drive_flags & 4) ? 128 : 0;
    clock[0x84] = gp->tyre_keys;
    clock[0x85] = gp->broadcast.mode == COCKPIT_VIEW && view_monitor_visible(s, view)
                      ? 128 : 0;
    /* $3aed6, $3aee2 and $3b0a2. Q is edge-triggered even across a save. */
    clock[0x86] = gp->turns.pressed ? 128 : 0;
    clock[0x88] = gp->turns.alternate ? 128 : 0;
    put16(clock + 0x8a, s->engine_stage);
    put16(clock + 0x8c, gp->turns.warning_slot * STRIDE);
    clock[0x8e] = gp->turns.spectator ? 128 : 0;
    clock[0x96] = s->assists;
    /* $34e78 and $3b5b0 select the driving device and pause key. */
    clock[0x98] = (uint8_t)((clock[0x98] & ~32) | (gp->digital_joystick ? 0 : 32));
    /* $396fe. Retain the difficulty-independent switches at the
       most recent checkpoint for the original $397fe restore. */
    uint8_t available = gp->cockpit.available_assists;
    clock[0x9a] = (uint8_t)((program[0x7404a] & ~available) | (aids & available));
    clock[0x9b] = program[0x7404b];
    memcpy(clock + 0x9c, e->random, 5);
    put16(clock + 0xa2, gp->practice.sequence);
    clock[0xa4] = (uint8_t)t->leader_lap;
    put16(clock + 0xa6, s->minutes_bcd);
    return true;
}

/* $39746. The immediate $3a7bc is relocated by $2c. Each slot
   contains the cars followed by the entire $3a740..$3a7e7 block. */
static bool store_game(GrandPrix *gp, uint8_t *data) {
    const Replay *r = &gp->replay;
    unsigned recent = (r->next + REPLAY_SLOTS - 1) % REPLAY_SLOTS;
    uint8_t aids = r->count ? r->slot[recent].previous_assists : gp->session.assists;
    if (!store_frame(gp, menu_event(gp->menus), aids, data))
        return false;
    uint8_t *history = data + HISTORY;
    for (unsigned i = 0; i < REPLAY_SLOTS; ++i)
        put32(history + (SLOT_TABLE - SNAPSHOT) + 4 * i, BSS + SNAPSHOT + i * SNAPSHOT_BYTES);
    /* $11be5c. The final 720 words belong to the setup car.
       Its RPM variation depends on the random state at session start. */
    uint8_t *tables = history + (PERFORMANCE - SNAPSHOT);
    for (int i = 0; i < 360; ++i) {
        put16(tables + 2 * i, gp->circuit.performance.acceleration[i]);
        put16(tables + 2 * (360 + i), gp->circuit.performance.braking[i]);
    }
    if (!r->count)
        return true;
    put16(data + GLOBALS + 0x0e, r->next);
    put16(data + GLOBALS + 0x10, r->count - 1);
    put32(data + GLOBALS + 0x16, r->next_time);
    memcpy(history + (INPUT - SNAPSHOT), r->input, REPLAY_BYTES);
    GrandPrix *work = malloc(sizeof *work);
    uint8_t *frame = malloc(HISTORY);
    bool ok = work && frame;
    if (ok)
        *work = *gp;
    for (unsigned i = 0; ok && i < r->count; ++i) {
        Event event;
        restore_replay_state(work, &event, &r->slot[i]);
        /* $3a7a0 belongs to the cockpit at the checkpoint. $238 in
           the live file can have changed since this slot was made. */
        work->broadcast.watch = r->slot[i].viewed + 1;
        work->replay.write = r->slot[i].offset;
        memset(frame, 0, HISTORY);
        ok = store_frame(work, &event, r->slot[i].previous_assists, frame);
        uint8_t *dest = history + i * SNAPSHOT_BYTES;
        memcpy(dest, frame + DATA + (0x368 - 0x220), SNAPSHOT_CARS);
        memcpy(dest + SNAPSHOT_CARS, frame + CLOCKS, HISTORY - CLOCKS);
    }
    free(frame);
    free(work);
    return ok;
}

static bool restore_frame(GrandPrix *gp, Event *e, uint8_t *data, uint32_t base) {
    uint8_t *b = data + DATA - 0x220, *g = data + GLOBALS, *clock = data + CLOCKS;
    if (!e->max_power)
        return false;
    Session *s = &gp->session;
    Timing *t = &gp->timing;
    int player = slot_at(get32(clock + 12), base);
    int view = slot_at(get32(b + (get32(b + 0x234) == base + 0x256 ? 0x238 : 0x234)), base);
    int winner = slot_at(get32(clock + 16), base);
    if (player < -1 || view < 0 || winner < -1 || circuit_word(b + 0x368) != s->count)
        return false;
    s->player = player;
    gp->turns.view = view;
    gp->turns.outgoing = player < 0 ? clock[0x7a] : 0;
    unsigned mode = get32(b + 0x234) == base + 0x256 ? b[0x23c] & 0xb0 : 0;
    if (mode == CHASE_VIEW || mode == FRONT_VIEW || mode == TRACKSIDE_VIEW)
        gp->broadcast.mode = mode;
    gp->pit_view = (clock[0x30] & 128) != 0;
    gp->signs = (PitSigns){.travel = circuit_word(clock + 0x32),
                           .angle = circuit_word(clock + 0x34)};
    s->monitor_angle = (uint16_t)circuit_word(clock + 0x36);
    if (s->monitor_angle > 0x800 && s->monitor_angle != 0x8000)
        return false;
    gp->broadcast.fixed = mode == TRACKSIDE_VIEW && (uint16_t)circuit_word(b + 0x240) == 0x8001;
    gp->broadcast.speed = circuit_word(g + 0x13c);
    gp->broadcast.range = circuit_word(g + 0x142);
    gp->broadcast.distance = circuit_word(g + 0x14c);
    /* $39824 skips camera placement while bit 6 is set. The next
       frame projects this fixed point onto the road again. */
    if (mode == TRACKSIDE_VIEW && (b[0x23c] & 64)) {
        const uint8_t *camera = b + 0x256;
        uint32_t offset = get32(camera + 0x12) - base - 0x53de;
        if (offset % ROAD_BYTES || offset / ROAD_BYTES + 1 >= gp->circuit.count)
            return false;
        SessionCar *eye = &gp->broadcast.eye;
        eye->unit = (uint16_t)(offset / ROAD_BYTES);
        eye->car.x = (int32_t)get32(camera + 0x28);
        eye->car.z = (int32_t)get32(camera + 0x2c);
        eye->car.heading = (uint16_t)circuit_word(camera + 0x1a);
        eye->pitch = circuit_word(camera + 4);
        eye->elevation = circuit_word(camera + 8);
        eye->lateral = circuit_word(camera + 10);
        eye->distance = circuit_word(camera + 0x1c);
        eye->fraction = circuit_word(camera + 0x1e);
        gp->broadcast.placed = true;
    }
    gp->turns.driver = clock[0x7b];
    gp->turns.pressed = (clock[0x86] & 128) != 0;
    gp->turns.alternate = (clock[0x88] & 128) != 0;
    gp->turns.spectator = (clock[0x8e] & 128) != 0;
    gp->turns.phase = (uint16_t)circuit_word(clock + 0x7c);
    if (gp->turns.phase > 7 || (s->phase != 3 && gp->turns.phase > 2))
        return false;
    gp->turns.countdown = get32(clock + 0x4c);
    gp->turns.qualifying_turns = (uint16_t)circuit_word(clock + 0x78);
    unsigned humans = (uint16_t)circuit_word(clock + 0x7e);
    if (humans > s->count)
        return false;
    s->human_count = (uint8_t)humans;
    gp->finish_poll = (s->phase != 3 && (clock[0x2c] & 128)) ? 16 : (clock[0x29] & 15);
    gp->finish_deadline = (clock[0x2a] & 128) ? get32(data + 0x34) : 0;
    gp->scenery.finish_flag = clock[0x2e];
    t->position_tick = clock[0x90];
    gp->scenery.flag_tick = clock[0x92];
    gp->turns.retirement_until = get32(clock + 0x58);
    gp->scenery.debris = (Debris){.until = get32(clock + 0x5c)};
    int retired = slot_at(get32(clock + 4), base);
    gp->turns.retired_car = retired < 0 ? 0 : (uint8_t)(retired + 1);
    gp->turns.retirement_time = get32(clock + 0x64);
    int offset_warning = circuit_word(clock + 0x8c);
    if (offset_warning >= 0 && offset_warning < STARTERS * STRIDE && !(offset_warning % STRIDE))
        gp->turns.warning_slot = (uint8_t)(offset_warning / STRIDE);
    gp->service[view].stop_time = get32(clock + 0x60);
    gp->turns.pit_clock = s->phase == 3 && gp->service[view].stop_time != 0;
    gp->tyre_keys = clock[0x84];
    gp->digital_joystick = !gp->driving.frame.analogue && !(clock[0x98] & 32);
    gp->turns.flash = (uint16_t)circuit_word(g + 0x36);
    gp->eye.motion = (int32_t)get32(g + 0x64);
    gp->eye.rate = (int32_t)get32(g + 0x68);
    transfer_driving(false, g, &gp->driving);
    /* Older Windows files put a 16.16 step in the first four bytes
       of the 32.16 field and never wrote the replay tick. Their
       projection word is the executable's uninitialised $8000. */
    if (get32(g + 0x22) == s->elapsed_step && !get32(g + 0x28))
        gp->driving.steering.projection_sign = 0;
    t->winner = winner + 1;
    t->leader_lap = clock[0xa4];
    s->remaining = (uint16_t)circuit_word(clock + 0x80);
    if (s->remaining > STARTERS)
        return false;
    s->start_frames = (uint16_t)circuit_word(clock + 0x26);
    gp->scenery.crew_offset = (uint16_t)circuit_word(clock + 0x38);
    if (gp->scenery.crew_offset > 448)
        return false;
    s->origin = circuit_word(clock + 0x3a);
    s->start_state = clock[0x3c];
    gp->wear_cursor = (uint16_t)circuit_word(clock + 0x3e);
    if (gp->wear_cursor >= STARTERS * STRIDE || gp->wear_cursor % STRIDE)
        return false;
    int sectors = (gp->circuit.count - 1) / 32;
    int sector = circuit_word(clock + 0x40), driver = circuit_word(clock + 0x42);
    if (sector < 0 || sector >= sectors || driver < 0 || driver >= STARTERS * STRIDE ||
        driver % STRIDE)
        return false;
    gp->scenery.marshals.sector = (uint16_t)sector;
    gp->scenery.marshals.driver = (uint16_t)(driver / STRIDE);
    for (int i = 0; i < sectors; ++i) {
        const uint8_t *record = b + 0x456 + 4 * i;
        int16_t offset = circuit_word(record + 2);
        if (offset && (record[1] >= 16 || offset < -376 || offset > 376))
            return false;
        gp->scenery.marshals.post[i] = (Marshal){record[0], record[1], offset};
    }
    s->race_start = get32(clock + 0x44);
    s->change_time = get32(clock + 0x48);
    s->start_deadline = get32(clock + 0x50);
    s->engine_deadline = get32(clock + 0x54);
    s->elapsed = get32(clock + 0x68);
    s->fraction = (uint16_t)circuit_word(clock + 0x6c);
    s->frame_time = get32(clock + 0x6e);
    s->frame_fraction = (uint16_t)circuit_word(clock + 0x72);
    s->engine_stage = (uint16_t)circuit_word(clock + 0x8a);
    s->assists = clock[0x96] & gp->cockpit.available_assists;
    gp->driving.frame.assists = gp->cockpit.assists = s->assists;
    s->minutes_bcd = (uint16_t)circuit_word(clock + 0xa6);
    s->hold_time = get32(g + 0x32);
    memcpy(e->random, clock + 0x9c, 5);
    gp->practice.sequence = (uint16_t)circuit_word(clock + 0xa2);
    memcpy(gp->practice.runs, b + 0x394, 40);
    for (int i = 0; i < 40; ++i)
        gp->practice.best[i] = get32(data + 0x5ea + 4 * i);
    if (s->phase != 3) {
        /* The sorted list at $745fa is distinct from the entry list
           at $10036c used to schedule runs. Validate the saved permutation. */
        const uint8_t *order = data + 0x5c2;
        for (unsigned i = 0; i < s->count; ++i)
            if (!memchr(s->entrants, order[i], s->count) || memchr(order, order[i], i))
                return false;
        memcpy(gp->practice.order, order, s->count);
    }
    size_t size;
    const uint8_t *program = menu_program(gp->menus, &size);
    bool seen[STARTERS] = {false}, placed[STARTERS] = {false};
    for (int i = 0; i < STARTERS; ++i) {
        int offset = circuit_word(b + 0x520 + 2 * i);
        if (offset < 0 || offset >= STRIDE * STARTERS || offset % STRIDE || seen[offset / STRIDE])
            return false;
        seen[offset / STRIDE] = true;
        s->car_order[i] = (uint8_t)(offset / STRIDE);
        uint8_t *record = b + CAR_BASE + STRIDE * i;
        SessionCar *v = &s->cars[i];
        Opponent *ai = &gp->opponents[i];
        Lap *lap = &t->cars[i];
        ai->practice = s->phase != 3;
        if ((clock[0x30] & 128) && !normalize_road(record, &gp->circuit, base))
            return false;
        if (!transfer_car_record(false, record, v, ai, lap, &gp->circuit, base, s->elapsed,
                                 &gp->turns.count[i]))
            return false;
        unsigned number = v->driver & 63;
        if (!number || number > 40 || v->place >= 52 || (v->place & 1))
            return false;
        if (v->driver == gp->turns.driver)
            gp->turns.next = i;
        if (v->driver == gp->turns.outgoing && gp->turns.phase < 6)
            gp->turns.view = i;
        v->error_threshold = (uint16_t)circuit_word(program + 0x29b48 + 2 * gp->cockpit.level);
        ai->index = (uint8_t)i;
        ai->origin = s->origin;
        ai->start_state = s->start_state;
        ai->elapsed = s->elapsed;
        ai->in_traffic = 1;
        if (i == player) {
            gp->driving.steering.centring = circuit_word(record + 0x9c);
            gp->driving.steering.blend = ai->steering_blend;
        }
        lap->elapsed = get32(data + 0x75e + 4 * (number - 1));
        lap->finished = (v->flags & 1) != 0;
        if (v->flags & 2)
            gp->turns.retired_mask |= 1u << i;
        if (s->phase == 3) {
            if (placed[v->place / 2])
                return false;
            placed[v->place / 2] = true;
            t->order[v->place / 2] = (uint8_t)i;
        }
        int j = i;
        while (j && t->cars[t->fastest[j - 1]].best > lap->best) {
            t->fastest[j] = t->fastest[j - 1];
            --j;
        }
        t->fastest[j] = (uint8_t)i;
    }
    /* Early Windows saves taken before the first traffic pass linked
       all 26 cars to slot zero in both lanes. Only repair that exact
       uninitialized pattern, including when found in a replay slot. */
    if (!s->frame_time && !s->elapsed) {
        int i = 0;
        while (i < STARTERS && !gp->opponents[i].paired && !gp->opponents[i].outer &&
               !gp->opponents[i].starting)
            ++i;
        if (i == STARTERS)
            for (i = 0; i < STARTERS; ++i)
                init_traffic_slot(s, gp->opponents + i, i);
    }
    /* $3b192 switches the default view halfway through the transfer.
       $100238 can still designate a manually selected third car, both
       before that switch and during the incoming driver's countdown. */
    if (s->phase == 3 && gp->turns.phase >= 6)
        gp->turns.view = gp->turns.next;
    else if (gp->turns.phase < 4 && !gp->turns.spectator && player >= 0)
        gp->turns.view = player;
    gp->broadcast.watch = 0;
    if (viewed_driver(gp) != view)
        gp->broadcast.watch = view + 1;
    /* The first Windows paint precedes the next simulation tick. $73a06
       uses the old angle, $73aaa uses the new travel. Recreate the
       visible pair without advancing either saved counter. */
    const RaceCar *car = &s->cars[view].car;
    if (!mode && (car->engine & 72) == 72) {
        int step = circuit_word(program + 0x34394);
        int16_t angle = gp->signs.angle, travel = gp->signs.travel;
        if (angle != INT16_MIN && (angle != 64 || car->shift_phase == 7))
            gp->signs.angle -= (int16_t)(circuit_word(program + 0x3a978) * step >> 16);
        if (travel != INT16_MIN)
            gp->signs.travel -= (int16_t)(circuit_word(program + 0x3a976) * step >> 16);
        advance_pit_signs(&gp->signs, car, program, gp->eye.motion);
        gp->signs.angle = angle;
        gp->signs.travel = travel;
    }
    return true;
}

/* $111e and $39796. The three checkpoint pointers refer to the saved
   Amiga address space. Validate each offset before using it on Windows. */
static bool restore_history(GrandPrix *gp, const Event *e, const uint8_t *data, uint32_t base) {
    const uint8_t *g = data + GLOBALS, *history = data + HISTORY;
    int last = circuit_word(g + 0x10);
    if (last < 0)
        return true;
    Replay *r = &gp->replay;
    unsigned next = (uint16_t)circuit_word(g + 0x0e);
    unsigned write = get32(data + CLOCKS + 0x14) - base - INPUT;
    if (last >= REPLAY_SLOTS || next >= REPLAY_SLOTS || write >= REPLAY_BYTES ||
        write % r->stride || (last < REPLAY_SLOTS - 1 && next != (unsigned)last + 1))
        return false;
    GrandPrix *work = malloc(sizeof *work);
    uint8_t *frame = malloc(HISTORY);
    bool ok = work && frame;
    memcpy(r->input, history + (INPUT - SNAPSHOT), REPLAY_BYTES);
    /* Earlier Windows builds stored only $7c clock bytes. Their
       second slot pointer identifies the shorter layout even when
       only the first checkpoint has been filled. */
    bool legacy = get32(history + (SLOT_TABLE - SNAPSHOT) + 4) - base - SNAPSHOT ==
                  LEGACY_SNAPSHOT_BYTES;
    unsigned stride = legacy ? LEGACY_SNAPSHOT_BYTES : SNAPSHOT_BYTES;
    unsigned capacity = REPLAY_BYTES / r->stride;
    for (int i = 0; ok && i <= last; ++i) {
        unsigned pos = get32(history + (SLOT_TABLE - SNAPSHOT) + 4 * i) - base - SNAPSHOT;
        if (pos != (unsigned)i * stride) {
            ok = false;
            break;
        }
        *work = *gp;
        work->turns = (DriverTurns){0};
        Event event = *e;
        memcpy(frame, data, HISTORY);
        memcpy(frame + DATA + (0x368 - 0x220), history + pos, SNAPSHOT_CARS);
        memcpy(frame + CLOCKS, history + pos + SNAPSHOT_CARS, stride - SNAPSHOT_CARS);
        unsigned read = get32(frame + CLOCKS + 0x14) - base - INPUT;
        if (read >= REPLAY_BYTES || read % r->stride || !restore_frame(work, &event, frame, base)) {
            ok = false;
            break;
        }
        unsigned dt = gp->session.frame_time - work->session.frame_time;
        unsigned records = ((write + REPLAY_BYTES - read) % REPLAY_BYTES) / r->stride;
        if (dt % 125 || dt / 125 > capacity || records > dt / 125 ||
            work->session.elapsed > gp->session.elapsed) {
            ok = false;
            break;
        }
        /* $397fe restores the switches from this checkpoint. Only
           legacy recordings require working back from the live state. */
        uint8_t aids = frame[CLOCKS + 0x9a] & gp->cockpit.available_assists;
        if (legacy) {
            aids = gp->session.assists;
            for (unsigned j = read; j != write; j = (j + r->stride) % REPLAY_BYTES)
                aids ^= replay_switches(r, j, j == read && !work->session.frame_time) &
                        gp->cockpit.available_assists & 63;
            work->driving.frame.assists = work->session.assists = aids;
        }
        ReplayState *p = &r->slot[i];
        capture_replay_state(p, work, &event);
        p->frame = capacity - dt / 125;
        p->record = capacity - records;
        p->previous_assists = aids;
        p->offset = read;
    }
    free(frame);
    free(work);
    if (!ok)
        return false;
    r->count = last + 1;
    r->next = next;
    r->write = write;
    r->next_time = get32(g + 0x16);
    r->previous_assists = gp->session.assists;
    r->frame = r->record = capacity;
    return true;
}

/* $10c0 leaves the pitch registers, sound seeds and last trackside
   pass outside the five disk blocks. Discard the temporary formation's
   DMA and pitch. Keep live values only, never the old sample addresses. */
static bool restore_sound(GrandPrix *gp, const GrandPrix *previous) {
    RaceSound *sound = &gp->sound;
    size_t size;
    const uint8_t *program = menu_program(gp->menus, &size);
    if (!init_race_sound(sound, program, size))
        return false;
    if (previous->menus && previous->sound.program) {
        sound->rpm = previous->sound.rpm;
        sound->increment = previous->sound.increment;
        memcpy(sound->random, previous->sound.random, sizeof sound->random);
        memcpy(sound->effects, previous->sound.effects, sizeof sound->effects);
        gp->broadcast.pass = previous->broadcast.pass;
    }
    /* $3ca42 sets $2cc32 to $80. $3c690 only restarts the pitch
       interrupt if the camera subject has a running engine. */
    suspend_race_sound(sound);
    sound->engine_stage = gp->session.engine_stage;
    sound->start_state = gp->session.start_state;
    mute_session(gp, false);
    return true;
}

static bool restore_game(GrandPrix *gp, uint8_t *data, const GrandPrix *previous) {
    gp->menus = open_menus("data");
    if (gp->menus && previous->menus)
        inherit_local_settings(gp->menus, previous->menus);
    if (!gp->menus || !unpack_session_menu(gp->menus, data) || !load_selected_track(gp))
        return false;
    Event *e = menu_event(gp->menus);
    uint8_t *b = data + DATA - 0x220, *g = data + GLOBALS;
    uint32_t base = get32(b + 0x220) - 0x220;
    int wet = circuit_word(g + 0x1c);
    if ((wet != 0 && wet != 96) || base > UINT32_MAX - 0x20000)
        return false;
    if (menu_phase(gp->menus) >= 2)
        e->weather[e->track] = (uint16_t)wet;
    for (int i = 0; i < 40; ++i)
        e->team_power[i] = (uint16_t)circuit_word(b + 0x316 + 2 * i);
    e->max_power = (uint16_t)circuit_word(b + 0x366);
    gp->frame_index = previous->frame_index; /* $128c is outside the five disk blocks. */
    if (!e->max_power || !begin_session(gp) || !restore_frame(gp, e, data, base))
        return false;
    /* Earlier Windows saves left this entire region zero. In that
       case keep the tables generated by begin_session. */
    const uint8_t *tables = data + HISTORY + (PERFORMANCE - SNAPSHOT);
    if (circuit_word(tables)) {
        for (int i = 0; i < 360; ++i) {
            gp->circuit.performance.acceleration[i] = (uint16_t)circuit_word(tables + 2 * i);
            gp->circuit.performance.braking[i] = circuit_word(tables + 2 * (360 + i));
        }
    }
    /* A recording with a different input stride cannot be replayed.
       Keep the live session accessible if its optional history is unusable. */
    if (!restore_history(gp, e, data, base)) {
        size_t size;
        init_replay(&gp->replay, menu_program(gp->menus, &size));
    }
    restore_camera(gp);
    if (!restore_sound(gp, previous) || !freeze_session(gp->menus))
        return false;
    gp->in_session = false;
    draw_menu(gp->menus, gp->pixels);
    return true;
}

/* Restore into a separate session so a corrupt file cannot alter the
   current menus, track or controls. Short season files use the same picker. */
bool transfer_game(GrandPrix *gp, FILE *stream, bool save) {
    if (!save) {
        if (fseek(stream, 0, SEEK_END))
            return false;
        long length = ftell(stream);
        rewind(stream);
        if (length == 0xdf2)
            return menu_transfer(gp->menus, stream);
        if (length != LENGTH + 4)
            return false;
    }
    uint8_t *data = calloc(1, LENGTH);
    if (!data)
        return false;
    bool ok = false;
    if (save) {
        ok = store_game(gp, data) && transfer_data(stream, true, LIVE_GAME, NULL, data);
    } else if (transfer_data(stream, false, LIVE_GAME, NULL, data)) {
        GrandPrix *loaded = calloc(1, sizeof *loaded);
        if (loaded) {
            ok = restore_game(loaded, data, gp);
            if (ok) {
                requester_loaded(loaded->menus, gp->menus);
                unload_game(gp);
                *gp = *loaded;
            } else
                unload_game(loaded);
            free(loaded);
        }
    }
    free(data);
    return ok;
}
