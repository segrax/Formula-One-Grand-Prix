#include "car_file.h"

/* $2a25a, $2ac60. The saved game contains the original big-endian
   192-byte records. An address in that image only identifies an array
   element. It must never become a pointer in the running program. */
enum { CARS = 0x5d6, PITS = 0x2bfa, ROAD = 0x53de, CAR_SIZE = 192 };

static uint32_t long_word(const uint8_t *p) {
    return (uint32_t)(uint16_t)circuit_word(p) << 16 | (uint16_t)circuit_word(p + 2);
}

static void put_word(uint8_t *p, uint16_t x) {
    p[0] = (uint8_t)(x >> 8);
    p[1] = (uint8_t)x;
}

static void put_long(uint8_t *p, uint32_t x) {
    put_word(p, (uint16_t)(x >> 16));
    put_word(p + 2, (uint16_t)x);
}

/* $6af04 swaps the road around the finish line with the entire pit
   stream. The two lengths differ. $6b120 reverses the swap without
   consulting the car direction, which may lag the crossing by a frame. */
bool normalize_road(uint8_t record[192], const Circuit *c, uint32_t base) {
    if (!record || !c || c->count < 2 || c->count > ROAD_LIMIT || c->pit_count < 2 ||
        c->pit_count > 220 || c->pit_entry >= c->count - 1 || c->pit_exit >= c->pit_count - 1 ||
        c->pit_exit > c->pit_entry || base > UINT32_MAX - ROAD - ROAD_LIMIT * ROAD_BYTES)
        return false;
    uint32_t address = long_word(record + 0x12);
    if (address < base + PITS)
        return false;
    uint32_t offset = address - base;
    unsigned road_tail = c->count - 1 - c->pit_entry;   /* $69438 relative to PITS */
    unsigned pit_tail = c->pit_count - 1 - c->pit_exit; /* $69434 relative to PITS */
    if (offset >= ROAD) {
        unsigned unit = (offset - ROAD) / ROAD_BYTES;
        if ((offset - ROAD) % ROAD_BYTES || unit >= c->pit_entry + pit_tail)
            return false;
        if (unit < c->pit_exit)
            offset = PITS + (pit_tail + unit) * ROAD_BYTES;
        else if (unit >= c->pit_entry)
            offset = PITS + (unit - c->pit_entry) * ROAD_BYTES;
    } else {
        unsigned unit = (offset - PITS) / ROAD_BYTES;
        if ((offset - PITS) % ROAD_BYTES || unit >= road_tail + c->pit_exit)
            return false;
        if (unit < road_tail)
            offset = ROAD + (c->pit_entry + unit) * ROAD_BYTES;
        else
            offset = ROAD + (unit - road_tail) * ROAD_BYTES;
    }
    put_long(record + 0x12, base + offset);
    return true;
}

/* $27ac8, $27c86, $2b188. The adjacent and outer lanes each retain
   their own car address. Zero means no pairing. */
static bool car_link(bool saving, uint8_t *p, uint32_t bss, uint8_t *slot) {
    if (saving) {
        put_long(p, *slot < STARTERS ? bss + CARS + CAR_SIZE * *slot : 0);
        return true;
    }
    uint32_t address = long_word(p);
    if (!address) {
        *slot = STARTERS;
        return true;
    }
    uint32_t offset = address - (bss + CARS);
    if (offset >= CAR_SIZE * STARTERS || offset % CAR_SIZE)
        return false;
    *slot = (uint8_t)(offset / CAR_SIZE);
    return true;
}

static bool road_link(bool saving, uint8_t *p, uint32_t bss, SessionCar *v, const Circuit *c) {
    if (saving) {
        if (v->unit + 1 >= (v->pit_lane ? c->pit_count : c->count))
            return false;
        put_long(p, bss + (v->pit_lane ? PITS : ROAD) + v->unit * ROAD_BYTES);
        return true;
    }
    uint32_t address = long_word(p);
    if (address < bss + PITS)
        return false;
    v->pit_lane = (uint8_t)(address < bss + ROAD);
    uint32_t offset = address - bss - (v->pit_lane ? PITS : ROAD);
    unsigned count = v->pit_lane ? c->pit_count : c->count;
    if (offset % ROAD_BYTES || offset / ROAD_BYTES + 1 >= count)
        return false;
    v->unit = (uint16_t)(offset / ROAD_BYTES);
    return true;
}

static bool valid_car(const SessionCar *v, const Opponent *ai) {
    const RaceCar *car = &v->car;
    unsigned driver = v->driver & 63;
    if (!driver || driver > 40 || !v->team || v->team > 20 || v->box >= 18 ||
        v->place >= STARTERS * 2 || (v->place & 1))
        return false;
    if (car->gear < -1 || car->gear > 6 || v->tyres > 5 || v->front_wing > 64 ||
        car->rear_wing > 64 || car->mass <= 0 || ai->bend >= 64)
        return false;
    if (ai->lane % 8 || ai->lane < -16 || ai->lane > (v->pit_lane ? 40 : 16))
        return false;
    return true;
}

/* Keep signed and unsigned fields the same width as their Amiga
   counterparts, including the low words of all three velocities. */
#define BYTE(off, field)                                                                           \
    do {                                                                                           \
        if (saving)                                                                                \
            r[off] = (uint8_t)(field);                                                             \
        else                                                                                       \
            (field) = r[off];                                                                      \
    } while (0)
#define WORD(off, field)                                                                           \
    do {                                                                                           \
        if (saving)                                                                                \
            put_word(r + off, (uint16_t)(field));                                                  \
        else                                                                                       \
            (field) = circuit_word(r + off);                                                       \
    } while (0)
#define LONG(off, field)                                                                           \
    do {                                                                                           \
        if (saving)                                                                                \
            put_long(r + off, (uint32_t)(field));                                                  \
        else                                                                                       \
            (field) = long_word(r + off);                                                          \
    } while (0)

bool transfer_car_record(bool saving, uint8_t r[192], SessionCar *vehicle, Opponent *opponent,
                         Lap *lap, const Circuit *c, uint32_t bss, uint32_t elapsed,
                         uint8_t *turn_count) {
    if (!r || !vehicle || !opponent || !lap || !c || !turn_count || c->count < 2 ||
        c->count > ROAD_LIMIT || c->pit_count < 2 || c->pit_count > 220 ||
        bss > UINT32_MAX - ROAD - ROAD_LIMIT * ROAD_BYTES)
        return false;
    /* Decode into temporaries. A broken record leaves the session intact. */
    SessionCar temp = *vehicle;
    Opponent state = *opponent;
    SessionCar *v = &temp;
    Opponent *a = &state;
    RaceCar *car = &v->car;
    /* $2b7cc first writes the cache after movement. A grid record can
       hold a launch speed and still have a zero cached square. */
    if (!saving) {
        a->speed_squared = long_word(r + 0x68);
        if (a->speed_squared > 0x40000000u)
            return false;
        a->speed_saved = 1;
    } else if (a->speed_saved)
        put_long(r + 0x68, a->speed_squared);
    else if (circuit_word(r + 0x10) != car->speed)
        put_long(r + 0x68, a->in_traffic ? (uint32_t)(car->speed * car->speed) : 0);
    if (!road_link(saving, r + 0x12, bss, v, c) || !car_link(saving, r + 0x7a, bss, &a->ahead) ||
        !car_link(saving, r + 0x82, bss, &a->paired) || !car_link(saving, r + 0x86, bss, &a->outer))
        return false;

    if (saving && !a->span) {
        /* $2b9fa. Before the first movement pass only one coordinate is
           available. Once the span is set, preserve both +0c and +1c. */
        const RoadUnit *road = (v->pit_lane ? c->pits : c->road) + v->unit;
        int curve = v->lateral * circuit_word(road->curvature);
        int16_t span = (int16_t)(1024 - (curve >> 14));
        a->span = span < 16 ? 16 : span;
        if (car->transmission & 1) {
            a->advance = v->distance;
            v->distance = (int16_t)(v->distance - (curve >> 15));
        } else
            a->advance = (int16_t)(v->distance + (curve >> 15));
    }
    BYTE(0x19, car->damage);
    BYTE(0x23, car->direction);
    BYTE(0x24, car->gear);
    BYTE(0x25, v->team);
    BYTE(0x3c, a->starting);
    BYTE(0x50, a->bend);
    BYTE(0x5e, v->flags);
    BYTE(0x64, a->mode);
    BYTE(0x65, a->manoeuvre);
    BYTE(0x67, car->shift_phase);
    BYTE(0x7e, car->transmission);
    BYTE(0x7f, car->controls);
    BYTE(0x96, car->status);
    BYTE(0x97, car->engine);
    BYTE(0x9a, car->stick_x);
    BYTE(0x9b, car->stick_y);
    BYTE(0x9e, v->front_wing);
    BYTE(0x9f, car->rear_wing);
    BYTE(0xaa, v->place);
    BYTE(0xac, v->driver);
    BYTE(0xad, v->box);
    BYTE(0xb2, v->tyres);
    BYTE(0xb3, car->drive_flags);
    BYTE(0xbc, car->flags_bc);

    WORD(0x00, car->course);
    WORD(0x04, v->pitch);
    WORD(0x08, v->elevation);
    WORD(0x0a, v->lateral);
    WORD(0x0c, v->distance);
    WORD(0x0e, v->line_offset);
    WORD(0x10, car->speed);
    WORD(0x16, a->span);
    BYTE(0x18, a->flags);
    WORD(0x1a, car->heading);
    WORD(0x1c, a->advance);
    WORD(0x1e, v->fraction);
    WORD(0x20, v->line_weight);
    WORD(0x26, v->section);
    LONG(0x28, car->x);
    LONG(0x2c, car->z);
    WORD(0x30, car->vx);
    WORD(0x32, car->vx_frac);
    WORD(0x34, car->vz);
    WORD(0x36, car->vz_frac);
    WORD(0x38, car->yaw_rate);
    WORD(0x3a, car->yaw_frac);
    WORD(0x3e, v->width);
    WORD(0x44, car->mass);
    WORD(0x46, car->grip);
    WORD(0x48, car->steering_angle);
    WORD(0x4a, a->turn);
    WORD(0x4c, car->rear_lift);
    WORD(0x4e, car->total_lift);
    WORD(0x52, a->correction);
    WORD(0x58, car->drag);
    WORD(0x5a, a->turn_limit);
    WORD(0x5c, a->check_speed);
    WORD(0x60, v->pace);
    WORD(0x62, car->rpm);
    WORD(0x6c, a->gap);
    WORD(0x6e, car->draft_scale);
    WORD(0x70, car->target_speed);
    WORD(0x72, a->acceleration);
    WORD(0x74, a->target);
    WORD(0x76, a->travel);
    WORD(0x78, car->draft);
    WORD(0x80, v->progress);
    WORD(0x8a, a->lane);
    WORD(0x8c, car->height);
    WORD(0x8e, a->steering_blend);
    LONG(0x92, v->release_time);
    WORD(0x98, car->throttle);
    LONG(0xa0, a->wear);
    WORD(0xa8, car->power);
    WORD(0xb6, car->pitch);
    WORD(0xb8, v->variation);
    WORD(0xba, v->consistency);
    WORD(0xbe, v->grip_scale);

    if (!saving && !valid_car(v, a))
        return false;

    /* $26d5c and $26da8. Timed sessions start the counter at one.
       The Amiga initializes the best and previous times to large values. */
    unsigned out_lap = a->practice && !(car->status & 128);
    if (saving) {
        r[0x22] = (uint8_t)(lap->lap + out_lap);
        put_long(r + 0x40, lap->last ? lap->last : 0x10000000);
        put_long(r + 0x54, lap->start ? lap->start : 0xc0000000u);
        put_long(r + 0xae, lap->best == INT32_MAX ? 0x20000000 : lap->best);
        r[0xbd] = *turn_count;
    } else {
        lap->lap = r[0x22] >= out_lap ? r[0x22] - out_lap : 0;
        lap->last = long_word(r + 0x40);
        if (lap->last == 0x10000000)
            lap->last = 0;
        lap->start = long_word(r + 0x54);
        lap->best = long_word(r + 0xae);
        if (lap->best == 0x20000000)
            lap->best = INT32_MAX;
        *turn_count = r[0xbd];
        a->elapsed = elapsed;
        a->in_traffic = 1;
        *vehicle = temp;
        *opponent = state;
    }
    return true;
}

/* $349ba builds the two $30-byte records once at session start.
   The original load path skips that call and reuses both axles. */
static void transfer_axle(bool saving, uint8_t *r, Axle *a) {
    WORD(0, a->lateral);
    WORD(2, a->longitudinal);
    WORD(4, a->yaw_speed);
    WORD(6, a->limit);
    WORD(8, a->demand_x);
    WORD(0x0a, a->demand_z);
    WORD(0x0e, a->brake);
    WORD(0x10, a->downforce);
    WORD(0x12, a->demand);
    WORD(0x14, a->lift_factor);
    if (saving) {
        put_word(r + 0x16, a->self_factor);
        put_word(r + 0x1a, a->arm);
        put_word(r + 0x1c, a->yaw_factor);
        r[0x1e] = a->slip_bit;
        put_word(r + 0x20, a->weight);
        put_word(r + 0x22, a->cross_factor);
        put_word(r + 0x26, a->reduced);
    }
    WORD(0x28, a->slip);
    WORD(0x2a, a->brake_force);
    WORD(0x2c, a->force_x);
    WORD(0x2e, a->force_z);
}

void transfer_driving(bool saving, uint8_t r[0x152], Driving *drive) {
    DriveFrame *f = &drive->frame;
    if (saving) {
        put_word(r + 0x1a, GEAR_SCALE);
        put_word(r + 0xda, f->coupling);
        put_word(r + 0xe6, f->wheelbase);
        put_word(r + 0x110, f->inertia);
    }
    WORD(0x72, f->ax);
    WORD(0x74, f->az);
    WORD(0x76, f->yaw_accel);
    WORD(0x78, f->max_speed);
    transfer_axle(saving, r + 0x7a, &drive->rear);
    transfer_axle(saving, r + 0xaa, &drive->front);
    WORD(0xdc, f->lateral);
    WORD(0xde, f->longitudinal);
    WORD(0xe0, f->side_drag);
    WORD(0xe2, f->air_drag);
    WORD(0xe4, f->base_drag);
    WORD(0xe8, f->timestep);
    LONG(0xee, f->force_shift);
    WORD(0xf2, f->field_da);
    WORD(0xf4, f->steering);
    WORD(0xf6, f->drive);
    WORD(0xf8, f->brake);
    WORD(0xfa, f->ratio);
    WORD(0xfe, f->feedback);
    BYTE(0x100, f->surface[0]);
    BYTE(0x101, f->surface[1]);
    WORD(0x102, f->road_height);
    WORD(0x106, f->cosine);
    WORD(0x108, f->sine);
    WORD(0x10a, f->steer_cos);
    WORD(0x10c, f->steer_sin);
    WORD(0x10e, f->inverse_step);
    WORD(0x112, f->drag);
    WORD(0x114, f->throttle_limit);
    BYTE(0x116, f->opposite_drive);
    BYTE(0x118, f->shift_direction);
    WORD(0x11a, f->coupled_rpm);
    WORD(0x120, drive->steering.bend);
    WORD(0x124, f->slip_angle);
    WORD(0x126, f->field_90e);
    WORD(0x12a, drive->steering.guide_weight);
    WORD(0x12c, drive->steering.lookahead);
    WORD(0x12e, drive->steering.projection_sign);
    WORD(0x132, drive->steering.guide_angle);
    BYTE(0x134, drive->steering.adjusted);
    BYTE(0x136, drive->steering.crossing);
    BYTE(0x138, drive->steering.pit_side);
}

#undef BYTE
#undef WORD
#undef LONG
