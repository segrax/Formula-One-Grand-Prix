/* Session entry, formation and start sequence. Addresses are file offsets
   in the disk 2 executable. Keep the same order of draws from the race RNG. */
#include "session.h"
#include <string.h>

static int limit(int v, int lo, int hi) {
    return v < lo ? lo : v > hi ? hi : v;
}

static int interpolate(int a, int b, int fraction) {
    return a + (((b - a) * fraction) >> 14);
}

/* 2a368, 2a542, 34f84 and 260bc. Road position in 1/1024 section units.
   Store the pit record itself instead of temporarily patching the road. */
static void position_car(SessionCar *v, const Circuit *c, const DriveTables *tables) {
    const RoadUnit *r = (v->pit_lane ? c->pits : c->road) + v->unit;
    RaceCar *car = &v->car;
    DriveFrame f = {0};
    int lateral = v->lateral, distance = v->distance;
    int bend = circuit_word(r->curvature) * lateral;
    int span = limit(1024 - (bend >> 14), 16, 32767);
    int fraction = (distance + (bend >> 15) - 1024) * 16384 / span;
    if (fraction < -32768 || fraction > 32767)
        fraction = 0;
    v->fraction = (int16_t)(fraction + 16384);
    v->width = (int16_t)(((circuit_word(r->edge_x) & 63) << 5) - 256);
    v->pitch = circuit_word(r->pitch);
    v->elevation = (int16_t)interpolate(circuit_word(r->y), circuit_word(r[1].y), v->fraction);
    /* 28896 centers the common pit lane curve on this team's box. */
    const RoadUnit *path = r;
    if (v->pit_lane) {
        int index = v->unit + (9 - v->box) * 3;
        path = c->pits + limit(index, c->pit_boxes + 3, c->pit_boxes + 49);
    }
    int line = interpolate(circuit_word(path->line_offset), circuit_word(path[1].line_offset),
                           v->fraction);
    v->line_offset = (int16_t)line;
    int edge = (line < 0 ? -line : line) + 512;
    if (edge < v->width)
        edge = v->width;
    if (lateral < line) {
        car->direction |= 8;
        edge = -edge;
    }
    v->line_weight = (int16_t)limit((lateral - edge) * 16384 / (line - edge), -16384, 16384);
    car->heading = car->course = (uint16_t)circuit_word(r->heading);
    car_direction(car, &f, tables);
    int x = circuit_word(r->x) * 8 | (r->fractions & 7);
    int z = circuit_word(r->z) * 8 | (r->fractions >> 4);
    car->x = (x + ((distance * f.sine + lateral * f.cosine) >> 14)) * 256;
    car->z = (z + ((distance * f.cosine - lateral * f.sine) >> 14)) * 256;
}

/* 34800. Nine samples per wing curve. */
static int coefficient(const uint8_t *table, int wing, int scale) {
    const uint8_t *p = table + 2 * (wing / 8);
    int a = circuit_word(p);
    if (wing & 7)
        a += ((circuit_word(p + 2) - a) * (wing & 7)) >> 3;
    return (a * scale) >> 14;
}

/* 29a50..29b38 */
static void set_pace(SessionCar *v, Event *e, const uint8_t *p, int level, bool race) {
    int spread = circuit_word(p + 0x74050);
    int rank = p[(race ? 0x75790 : 0x75768) + (v->driver & 63) - 1] - 1;
    if (spread == 0)
        rank = 0;
    else if (spread > 1)
        rank = race_random(e->random) & 31;
    v->grip_scale = (uint16_t)((v->driver & 128) ? 16384 : 16384 - 16 * rank);
    const uint8_t *row = p + level * 2;
    v->error_threshold = (uint16_t)circuit_word(row + 0x29b48);
    v->pace = (uint16_t)(0x3d00 -
                         (((0x3d00 - circuit_word(row + 0x29b3a)) * race_random(e->random)) >> 8));
    int roll = race_random(e->random);
    v->car.flags_bc = (uint8_t)((roll & 1) << 1);
    v->consistency = (uint16_t)(16384 - (((16384 - v->pace) * roll) >> 8));
    int low = circuit_word(row + 0x29b52);
    v->variation =
        (uint16_t)(low + (((circuit_word(row + 0x29b5c) - low) * race_random(e->random)) >> 8));
}

/* 2a25a, 2c748, 2c834. */
void apply_wings(SessionCar *v, const CarSetup *setup, const Circuit *c, const uint8_t *p) {
    RaceCar *car = &v->car;
    v->front_wing = setup->front_wing;
    car->rear_wing = setup->rear_wing;
    int scale = c->tuning[5];
    car->rear_lift = (int16_t)coefficient(p + 0x34342, car->rear_wing, scale);
    int front = coefficient(p + 0x34342, v->front_wing, scale);
    car->total_lift = (int16_t)(car->rear_lift + ((front * 7680) >> 14));
    car->drag = (int16_t)((coefficient(p + 0x3431e, car->rear_wing, scale) * 8192 / 1254) >> 3);
}

static void prepare_car(SessionCar *v, Event *e, const Circuit *c, const uint8_t *p,
                        const DriveTables *tables, int phase, unsigned player) {
    bool race = phase == 3, human = (v->driver & 128) != 0;
    int wet = phase >= 2 && e->weather[e->track] == 96 ? 96 : 0;
    int level = circuit_word(p + 0x7404c);
    int percent = circuit_word(p + 0x74052);
    RaceCar *car = &v->car;
    position_car(v, c, tables);
    unsigned fuel = race ? c->tuning[8] * e->laps / (c->laps < 40 ? 40u : c->laps) : 45;
    car->mass = (int16_t)(1254 + fuel);
    car->draft_scale = (int16_t)(1254 * 16384 / car->mass);

    CarSetup setup;
    memcpy(&setup, c->car_setup, sizeof setup);
    if (human)
        setup = e->setup[(v->driver & 63) - 1];
    else {
        int adjustment = ((int8_t)race_random(e->random) * (16 - level * 2)) >> 7;
        int wing = (int8_t)(setup.rear_wing + adjustment + (race ? 6 : 0));
        setup.front_wing = setup.rear_wing = (uint8_t)limit(wing, 0, 64);
    }
    apply_wings(v, &setup, c, p);
    car->power = (int16_t)driver_power(e, p, v->driver, v->team - 1, player, race);
    if (race && percent >= 75 && race_random(e->random) * 64 <= c->final_word && !wet)
        car->engine |= 1;
    set_pace(v, e, p, level, race);
    /* $2c842. Computer drivers adjust the race compound for the track
       and the race distance. Below $1000 the distance check is skipped. */
    int tyres = race ? setup.tyres : phase == 1 ? 4 : 2;
    if (race && !human && ((car->engine & 1) || c->final_word >= 4096)) {
        if (car->engine & 1) {
            /* $2c8ec caps the result rather than the input. */
            if (c->final_word < 8192 && ++tyres > 3)
                tyres = 3;
        } else if (c->final_word >= 12288 || race_random(e->random) * 32 < c->final_word - 4096) {
            if (tyres > 0)
                --tyres;
        }
        if (percent < 50)
            tyres = percent < 25 ? 3 : 2;
    }
    v->tyres = (uint8_t)(wet ? 5 : tyres);
    car->grip = (int16_t)((circuit_word(p + 0x34114 + 16 * v->tyres + wet) * c->tuning[0]) >> 14);
    car->rpm = 10000;
    car->target_speed = 0x7802;
    car->transmission = COMPUTER_CONTROL;
    car->engine |= ENGINE_ON;
    car->drive_flags = (uint8_t)(race ? 0x48 | (v->lateral < 0 ? 16 : 0) : 0);
}

/* 29408, 294de, 2a4f0 */
static void assign_driver(SessionCar *v, uint8_t driver, const uint8_t *p) {
    memset(v, 0, sizeof *v);
    v->driver = driver;
    for (int i = circuit_word(p + 0x7572a); i >= 0; --i)
        if (p[0x74836 + i] == driver) {
            v->team = (uint8_t)(i / 2 + 1);
            break;
        }
    for (int i = 0; i < circuit_word(p + 0x75726); ++i)
        if (p[0x7572c + i] == v->team)
            v->box = (uint8_t)i;
}

/* $294de..29668. Eighteen stands each have room for two cars. The
   team's provisional box is its index in the order at $7572c. Give
   pairs first choice, then place single qualifiers at free stands.
   Only when all eighteen are occupied do two different teams share. */
static void assign_race_boxes(Session *s) {
    uint8_t entries[20] = {0}, assigned[20] = {0}, used[18] = {0};
    for (int i = 0; i < STARTERS; ++i)
        ++entries[s->cars[i].box];
    for (int cars = 2; cars > 0; --cars) {
        for (int team = 0; team < 20; ++team) {
            if (entries[team] != cars)
                continue;
            int box = team;
            if (box >= 18 || used[box]) {
                box = 17;
                while (box >= 0 && used[box])
                    --box;
                if (box < 0) {
                    box = 17;
                    while (box > 0 && used[box] == 2)
                        --box;
                }
            }
            assigned[team] = (uint8_t)box;
            used[box] += (uint8_t)cars;
        }
    }
    for (int i = 0; i < STARTERS; ++i)
        s->cars[i].box = assigned[s->cars[i].box];
}

/* 2a11c. Initialise one car on the raised pit stand. */
bool place_in_box(Session *s, SessionCar *v, uint8_t driver, Event *e, const Circuit *c,
                  const uint8_t *p, const DriveTables *tables, unsigned player, unsigned occupied) {
    assign_driver(v, driver, p);
    /* $2a542 sets +aa from this slot's current physical order. */
    for (int i = 0; i < STARTERS; ++i)
        if (s->cars + s->car_order[i] == v) {
            v->place = (uint8_t)(i * 2);
            break;
        }
    /* 29770. A second driver from the same team takes the last
       vacant stand, searching backwards from box 17. */
    if (v->box >= 18 || (occupied & (1u << v->box))) {
        int box = 17;
        while (box >= 0 && (occupied & (1u << box)))
            --box;
        if (box < 0)
            return false;
        v->box = (uint8_t)box;
    }
    v->unit = (uint16_t)(c->pit_boxes + v->box * 3 + 1);
    if (v->unit >= c->pit_count - 1 || v->unit >= 219)
        return false;
    v->pit_lane = 1;
    v->lateral = (c->options & 2) ? -1940 : 1940;
    v->distance = 512;
    prepare_car(v, e, c, p, tables, s->phase, player);
    v->car.shift_phase = 2;
    v->car.direction |= 0xa2;
    v->car.drive_flags = 4;
    v->car.engine = 64;
    v->release_time = s->elapsed + 1;
    /* $2a25a. The newly occupied slot participates in the very first
       traffic sort, before the pit-to-road progress calculation. */
    int section = c->pit_entry + v->unit - s->origin;
    if (section < 0)
        section += c->count - 1;
    if (section >= c->count - 1)
        section -= c->count - 1;
    v->section = (int16_t)section;
    v->progress = (int16_t)(section * 64 + (v->fraction >> 8));
    return true;
}

/* $3b9e0..$3ba70. The accelerator can be held while the qualifying
   monitor swings into place. Only entering fast time latches the key.
   This test precedes both tyre selection and release from the stand. */
bool monitor_request(const SessionCar *v, uint8_t *keys, bool visible, uint8_t redraw) {
    if (!(v->car.controls & ACCELERATE))
        *keys &= 127;
    /* $3ba00. After returning to the car the monitor can already be
       open, but both cockpit buffers must be painted before fast time. */
    else if (!redraw && visible && !(*keys & 128)) {
        *keys |= 128;
        return true;
    }
    return false;
}

/* 3bae0, 2c9a2. One change per press, with priority to left.
   Qualifying compound (4) is limited to four sets per driver. */
void select_tyres(SessionCar *v, uint8_t *keys, bool qualifying, unsigned used) {
    unsigned turn = v->car.controls & (TURN_LEFT | TURN_RIGHT);
    if (turn & TURN_LEFT)
        turn = TURN_LEFT;
    if (turn && !(*keys & turn)) {
        int step = turn == TURN_LEFT ? -1 : 1;
        int tyre = v->tyres + step;
        if (tyre == 4 && (!qualifying || used >= 4))
            tyre += step;
        v->tyres = (uint8_t)limit(tyre, 0, 5);
    }
    *keys = (uint8_t)((*keys & ~(TURN_LEFT | TURN_RIGHT)) | turn);
}

/* $29b8e copies the entry list once. Each improvement at $26e64
   sorts that same list, so the earlier of two equal laps stays ahead. */
void order_practice(Practice *practice, const Session *s) {
    if (!practice->order[0])
        memcpy(practice->order, s->entrants, s->count);
    sort_laps(practice->order, s->count, practice->best);
}

/* 26ce6. The Amiga lap counter includes the out lap, starting at one. */
void practice_return(Session *s, SessionCar *v, Event *event, unsigned lap) {
    bool player = (v->driver & 128) != 0;
    if (s->phase == 3)
        return;
    if (event->mode == 3) {
        if (player || lap + 1 < 10)
            return;
    } else {
        if (s->phase != 1 && (player ? s->human_count < 2 : (race_random(event->random) & 7) != 0))
            return;
        if (lap + 1 < 3)
            return;
    }
    v->car.direction |= 128;
    v->car.engine &= (uint8_t)~4;
    v->car.drive_flags |= 4;
}

/* 2a096, 2a0ae. The short recurrence advances only while the session
   has an unused slot. A busy driver is skipped until the next draw. */
int practice_entry(Session *s, Event *e, Practice *practice, const Circuit *c, const uint8_t *p,
                   const DriveTables *tables) {
    unsigned active = 0, occupied = 0;
    int free_slot = -1;
    for (int i = 0; i < STARTERS; ++i) {
        SessionCar *v = &s->cars[i];
        /* 29fbc, 2a214 and 29710. The returned car keeps its slot
           until the stand timer expires, including during fast time. */
        if (!(v->car.status & 128) && (v->car.flags_bc & 96) == 96 && v->release_time &&
            v->release_time <= s->elapsed) {
            v->car.status |= 0xa0;
            v->car.transmission |= 1;
            v->flags |= 48;
            v->car.drive_flags &= (uint8_t)~4;
            practice->runs[(v->driver & 63) - 1] &= 127;
        }
        if (!(v->car.status & 128)) {
            ++active;
            /* $1003bc keeps the box reserved throughout a run. */
            occupied |= 1u << v->box;
        } else if (free_slot < 0)
            free_slot = i;
    }
    if (active >= s->active_limit || free_slot < 0)
        return -1;
    practice->sequence = (uint16_t)(practice->sequence * 5);
    unsigned index = (practice->sequence >> 2) & 63;
    if (index >= s->count)
        return -1;
    uint8_t driver = s->entrants[index];
    if (!driver || driver > 40 || practice->runs[driver - 1] >= 4)
        return -1;
    unsigned player = s->player < 0 ? 0 : s->cars[s->player].driver;
    if (!place_in_box(s, &s->cars[free_slot], driver, e, c, p, tables, player, occupied))
        return -1;
    practice->runs[driver - 1] |= 128;
    return free_slot;
}

/* 3ab16. Time between player changes, shortened to leave a warning interval. */
static void set_turns(Session *s, const Circuit *c, const Event *e, const uint8_t *p) {
    unsigned total = e->laps * (uint16_t)(c->setting >> 8) >> 2;
    if (total > 32767)
        total = 32767;
    unsigned turns = (uint16_t)circuit_word(p + 0x74044);
    unsigned interval, divisor;
    for (;;) {
        divisor = s->human_count * (turns ? turns : 1);
        if (!divisor)
            divisor = 1;
        interval = total / divisor * 1024;
        if (interval >= 0x798d || turns <= 1)
            break;
        --turns;
    }
    s->turns = (uint16_t)turns;
    s->change_time = divisor == 1 || s->human_count <= 1
                         ? 0x5265c00
                         : (interval < 0x798d ? 0x798d : interval) - 0x6605 + 0x4268;
}

/* 3c6c6..3c8fc */
bool init_session(Session *s, Event *e, Circuit *c, const uint8_t *p, unsigned phase,
                  uint8_t effects[5]) {
    DriveTables tables;
    if (phase > 3 || c->count < 44 || c->count > ROAD_LIMIT || (unsigned)e->track >= 16 ||
        (uint16_t)circuit_word(p + 0x75726) > 20 || circuit_word(p + 0x7572a) >= 40 ||
        (uint16_t)circuit_word(p + 0x7404c) >= 5 ||
        (phase != 3 && (c->pit_count > 220 || c->pit_boxes + 54 >= c->pit_count - 1)) ||
        !load_drive_tables(&tables, p, 582992))
        return false;
    memset(s, 0, sizeof *s);
    bool race = phase == 3;
    s->phase = (uint8_t)phase;
    s->player = -1;
    if (race) {
        if (e->entries < STARTERS || e->entries > 40)
            return false;
        memcpy(s->entrants, e->grid, STARTERS);
        if (e->mode == 0) {
            memmove(s->entrants + 4, s->entrants + 3, STARTERS - 4);
            s->entrants[3] = e->grid[e->entries - 1];
        }
        s->count = STARTERS;
    } else {
        for (int i = 0; i <= circuit_word(p + 0x7572a); ++i)
            if (p[0x74836 + i])
                s->entrants[s->count++] = p[0x74836 + i];
        int work = (uint16_t)((c->setting >> 8) * circuit_word(p + 0x75726));
        s->active_limit =
            (uint8_t)limit(work * 32 / (limit(e->minutes, 5, 32767) * 234) + 1, 1, 16);
    }
    if (s->count < STARTERS)
        return false;
    uint8_t player = 0;
    for (int i = 0; i < s->count; ++i) {
        uint8_t driver = s->entrants[i];
        if (!(driver & 63) || (driver & 63) > 40)
            return false;
        if (driver & 128) {
            ++s->human_count;
            if (!player) {
                player = driver;
                s->player = race ? i : 0;
            }
        }
    }
    setup_performance(c->car_setup, c->tuning, phase == 1, e->random, &c->performance, effects);
    s->elapsed_step = (c->tuning[3] >> 1) * 1000u;
    s->duration = e->minutes * 60000;
    s->assists = p[0x7404a] & p[0x3a960 + circuit_word(p + 0x7404c)];
    if (race)
        set_turns(s, c, e, p);

    /* 2a636. Successive grid positions are one and a half sections apart. */
    int unit = race ? c->count - 4 : c->pit_boxes + 54;
    int distance = race ? 512 : 0;
    for (int i = 0; i < STARTERS; ++i) {
        SessionCar *v = &s->cars[i];
        assign_driver(v, s->entrants[i], p);
        v->place = (uint8_t)(i * 2);
        s->car_order[i] = (uint8_t)i;
        v->pit_lane = (uint8_t)!race;
        if (!race && (unit < 0 || unit >= c->pit_count - 1 || unit >= 219))
            return false;
        v->unit = (uint16_t)unit;
        v->lateral = (int16_t)(race ? (i & 1 ? -c->grid : c->grid) : 0);
        v->distance = (int16_t)(race ? distance : 0);
        prepare_car(v, e, c, p, &tables, phase, player);
        if (!race) {
            v->car.status = 0xa0;
            v->car.transmission = 5;
            v->flags = 0x30;
        }
        distance -= 1536;
        while (distance < 0) {
            distance += 1024;
            --unit;
        }
    }
    s->origin = (int16_t)(s->cars[25].unit + (race ? 0 : c->pit_entry) - 20);
    if (race) {
        assign_race_boxes(s);
        s->remaining = STARTERS;
        s->start_state = 128;
        s->start_frames = 6;
        s->hold_time = 4000 + 12 * race_random(e->random);
        s->start_deadline = 1500;
    } else {
        /* 2a04c..2a212. Start with the selected driver's car in its pit. */
        SessionCar *v = &s->cars[0];
        uint8_t driver = player;
        if (!driver) {
            unsigned index;
            do {
                index = race_random(e->random) & 63;
            } while (index >= s->count);
            driver = s->entrants[index];
        }
        if (!place_in_box(s, v, driver, e, c, p, &tables, player, 0))
            return false;
        race_random(e->random);
    }
    for (int i = 0; i < STARTERS; ++i) {
        SessionCar *v = &s->cars[i];
        int section = v->unit + (race ? 0 : c->pit_entry) - s->origin;
        if (section < 0)
            section += c->count - 1;
        v->section = (int16_t)section;
        v->progress = (int16_t)(section * 64 + (v->fraction >> 8));
    }
    if (s->player >= 0) {
        SessionCar *v = &s->cars[s->player];
        v->car.transmission = 1;
        v->car.engine &= (uint8_t)~ENGINE_ON;
        v->car.rpm = 11500;
        v->car.gear = 0;
        v->flags |= 32;
    }
    return true;
}

/* 258ce. Two clocks, one in simulated milliseconds, one at eight Hz. */
void advance_clock(Session *s) {
    uint32_t value = s->fraction + s->elapsed_step;
    s->fraction = (uint16_t)value;
    s->elapsed += value >> 16;
    s->frame_time += 125;
    unsigned minutes = s->elapsed >= s->duration ? 0 : (s->duration - s->elapsed) / 60000;
    s->minutes_bcd = (uint16_t)((minutes / 100) * 256 + (minutes / 10 % 10) * 16 + minutes % 10);
}

/* 34cb0..34d4e. Store the reciprocal of each half of the calibrated
   travel. Small deflections have a minimum span of four counts. */
static int stick_gain(int16_t span) {
    if (span < 0)
        return -65536 / (span > -4 ? 4 : -span);
    return 65536 / (span < 4 ? 4 : span);
}

/* 34d78..34e2c. The positive endpoint selects the axis polarity.
   Retain the signed word after ASR.L, before clipping either end. */
static int8_t stick_axis(int value, int centre, int negative, int positive) {
    int delta = (int16_t)(value - centre);
    int gain = stick_gain((int16_t)(positive - centre));
    if ((delta ^ gain) < 0) {
        gain = stick_gain((int16_t)(negative - centre));
        int offset = (int16_t)-(int16_t)((delta * gain) >> 9);
        return (int8_t)(offset < -128 ? -128 : offset);
    }
    int offset = (int16_t)((delta * gain) >> 9);
    return (int8_t)(offset > 127 ? 127 : offset);
}

/* $2cdce. Start conversion on the first vertical blank. Once the five
   POT1DAT readings are complete, hold them until the next vehicle pass. */
void sample_stick(StickReadings *pot, uint8_t x, uint8_t y) {
    if (pot->count >= 6)
        return;
    if (++pot->count == 1) {
        pot->x = pot->y = 0;
        return;
    }
    pot->x += x;
    pot->y += y;
}

/* $34d50..34e76. Calibration uses the same sums as driving. */
unsigned joystick_input(Session *s, int total_x, int total_y, bool fire, const uint8_t *p) {
    if (s->player < 0)
        return 0;
    RaceCar *car = &s->cars[s->player].car;
    car->stick_x = stick_axis(total_x, circuit_word(p + 0x73f64), circuit_word(p + 0x73f66),
                              circuit_word(p + 0x73f68));
    car->stick_y = stick_axis(total_y, circuit_word(p + 0x73f6a), circuit_word(p + 0x73f6e),
                              circuit_word(p + 0x73f6c));
    unsigned controls = fire ? SHIFT : 0;
    if (car->stick_x >= 64)
        controls |= TURN_RIGHT;
    if (car->stick_x < -64)
        controls |= TURN_LEFT;
    if (car->stick_y >= 64)
        controls |= ACCELERATE;
    if (car->stick_y < -64)
        controls |= BRAKE;
    car->controls = (uint8_t)controls;
    return controls;
}

/* 34e78..34ea6. Windows supplies pressed bits, whereas the hardware
   returns cleared bits. Preserve all five simultaneous digital inputs. */
void player_input(Session *s, unsigned controls) {
    if (s->player >= 0)
        s->cars[s->player].car.controls = (uint8_t)(controls & 31);
}

/* $3beb4, $2d6e2. Return is a down edge. $2d72c synchronises the
   cockpit's request lamp with bit 2 of the player's drive flags. */
void request_pit_stop(Session *s) {
    if (s->player < 0)
        return;
    RaceCar *car = &s->cars[s->player].car;
    if (car->direction & 32)
        return;
    car->drive_flags ^= 4;
    if (car->drive_flags & 4) {
        car->direction |= 128;
        car->engine &= (uint8_t)~4;
    } else
        car->direction &= 127;
}

/* 365ea..366ac. The starter runs for 800 ms with a further 300 ms delay
   before the player's engine becomes eligible for the grid release. */
void start_engine(Session *s) {
    if (!s->engine_stage)
        return;
    if (s->engine_stage == 1) {
        s->engine_deadline = s->elapsed + 800;
        s->engine_stage = 2;
    } else if (s->engine_deadline && s->elapsed >= s->engine_deadline) {
        if (s->engine_stage == 2) {
            s->engine_deadline = s->elapsed + 300;
            s->engine_stage = 3;
        } else {
            if (s->player >= 0)
                s->cars[s->player].car.engine |= ENGINE_ON;
            s->engine_stage = 0;
        }
    }
}

/* $3b2aa and $3b276. Even on the last green frame the timed releases
   draw their random speeds before the remaining cars are waved off. */
static void release_grid(Session *s, Event *e, bool all) {
    for (int i = 0; i < STARTERS; ++i) {
        SessionCar *v = &s->cars[i];
        if (!(v->car.engine & ENGINE_ON) || (v->car.drive_flags & 32))
            continue;
        if (!all && (!v->release_time || (int32_t)v->release_time > (int32_t)s->elapsed))
            continue;
        v->car.drive_flags |= 32;
        v->car.speed = (int16_t)(race_random(e->random) * 2);
    }
}

/* 3b3dc. Countdown, red lights, green lights and staggered reaction. */
void update_start(Session *s, Event *e) {
    if (s->phase != 3 || !s->start_state)
        return;
    bool due = s->start_deadline && s->elapsed >= s->start_deadline;
    switch (s->start_state) {
    case 0x80:
        if (!due)
            return;
        s->start_deadline = s->elapsed + 2000;
        s->start_state = 0xc0;
        break;
    case 0xc0:
        if (!due)
            return;
        s->start_deadline = s->elapsed + 8000;
        s->engine_stage = 1;
        s->start_state = 0xe0;
        break;
    case 0xe0:
        if (!due)
            return;
        s->start_deadline = s->elapsed + s->hold_time;
        s->start_state = 0x81;
        break;
    case 0x81:
        if (!due)
            return;
        s->race_start = s->elapsed;
        for (int i = 0; i < STARTERS; ++i)
            s->cars[i].release_time = s->elapsed + race_random(e->random) * 2;
        s->start_deadline = s->elapsed + 1500;
        s->start_state = 0x82;
        break;
    case 0x82:
        release_grid(s, e, false);
        if (due) {
            release_grid(s, e, true);
            s->start_state = 0xc2;
        }
        break;
    default:
        if (s->start_frames)
            --s->start_frames;
        else
            s->start_state = 0;
    }
}
