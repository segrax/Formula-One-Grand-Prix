#include "contact.h"
#include "pit.h"
#include "sound.h"
#include <string.h>
#include <stdlib.h>

typedef struct {
    int32_t x, z;
    uint16_t heading;
} Position;

typedef struct {
    int32_t x, z;
    int16_t turn;
} Step;

static int cosine(const DriveTables *tables, int angle) {
    return tables->cosine[abs((int16_t)angle) >> 3];
}

static int limit(int x, int bound) {
    return x < -bound ? -bound : x > bound ? bound : x;
}

static Position position(const RaceCar *car) {
    return (Position){car->x, car->z, car->heading};
}

static int16_t displacement(int32_t a, int32_t b) {
    return (int16_t)((int32_t)((uint32_t)b - (uint32_t)a) >> 8);
}

/* $32b7c. Test the other car's four corners in this car's axes. The
   half-width is 256, the half-length 512. Keep the shift after negation
   for the opposite corners, including when a dimension is odd. */
static bool contains_corner(Position a, Position b, const DriveTables *tables) {
    int dx = displacement(a.x, b.x), dz = displacement(a.z, b.z);
    int co = cosine(tables, a.heading), si = cosine(tables, 16384 - a.heading);
    int x = (dx * co - dz * si) >> 14;
    int z = (dx * si + dz * co) >> 14;
    int turn = b.heading - a.heading;
    co = cosine(tables, turn) >> 5;
    si = cosine(tables, 16384 - turn) >> 5;
    for (int side = 1; side >= -1; side -= 2)
        for (int end = 1; end >= -1; end -= 2) {
            int16_t u = (int16_t)(x + ((side * co) >> 1) - end * si);
            int16_t v = (int16_t)(z + ((side * si) >> 1) + end * co);
            if ((int16_t)abs(u) <= 256 && (int16_t)abs(v) <= 512)
                return true;
        }
    return false;
}

/* $32cda. A crossing with no corner inside either car is not a hit. */
static bool overlap(Position a, Position b, const DriveTables *tables) {
    return contains_corner(a, b, tables) || contains_corner(b, a, tables);
}

bool cars_overlap(const RaceCar *a, const RaceCar *b, const DriveTables *tables) {
    return overlap(position(a), position(b), tables);
}

/* $32d0a. If the cars were already touching at the beginning of the
   frame, move both apart by 8..16 units along the dominant axis. */
static Step separation(Position a, Position b) {
    int x = (int32_t)((uint32_t)b.x - (uint32_t)a.x);
    int z = (int32_t)((uint32_t)b.z - (uint32_t)a.z);
    int *axis = llabs(x) > llabs(z) ? &x : &z;
    if (llabs(*axis) < 2048)
        *axis = *axis < 0 ? -2048 : 2048;
    for (uint32_t size = (uint32_t)llabs(*axis); size >= 4096; size >>= 1) {
        x >>= 1;
        z >>= 1;
    }
    return (Step){x, z, 0};
}

static void halve(Step *step) {
    step->x >>= 1;
    step->z >>= 1;
    step->turn >>= 1;
}

static void move(Position *p, Step step, int direction) {
    p->x = (int32_t)((uint32_t)p->x + direction * step.x);
    p->z = (int32_t)((uint32_t)p->z + direction * step.z);
    p->heading = (uint16_t)(p->heading + direction * step.turn);
}

static void separate(Position *a, Position *b, const DriveTables *tables) {
    Step gap = separation(*a, *b);
    do {
        move(a, gap, -1);
        move(b, gap, 1);
    } while (overlap(*a, *b, tables));
}

static Step motion(const RaceCar *car, uint16_t previous, int time) {
    return (Step){car->vx * time >> 8, car->vz * time >> 8, (int16_t)(car->heading - previous)};
}

/* $32dbc..$3305c. Walk backwards from the new positions with a maximum
   relative step of 128 units. Refine the first clear interval four times. */
static bool rewind_contact(RaceCar *a, RaceCar *b, uint16_t previous_a, uint16_t previous_b,
                           int time, const DriveTables *tables, Contact *hit) {
    Position pa = position(a), pb = position(b);
    Step sa = motion(a, previous_a, time), sb = motion(b, previous_b, time);
    int dx = abs(sb.x - sa.x), dz = abs(sb.z - sa.z);
    int steps = 1, fraction = 16384;
    for (int span = dx > dz ? dx : dz; span >= 32768; span >>= 1) {
        halve(&sa);
        halve(&sb);
        fraction >>= 1;
        steps *= 2;
    }
    bool found = false;
    int back = 0;
    for (int i = 0;; ++i) {
        bool touching = overlap(pa, pb, tables);
        if (!touching && found) {
            for (int j = 0; j < 4 || touching; ++j) {
                if (j < 4) {
                    halve(&sa);
                    halve(&sb);
                    fraction >>= 1;
                } else if (sa.x == sb.x && sa.z == sb.z && !sa.turn && !sb.turn) {
                    /* A sub-unit relative movement may round to zero during
                       refinement. Use the same separation as at frame start. */
                    separate(&pa, &pb, tables);
                    break;
                }
                int direction = touching ? -1 : 1;
                move(&pa, sa, direction);
                move(&pb, sb, direction);
                back -= direction * fraction;
                touching = overlap(pa, pb, tables);
            }
            break;
        }
        if (i == steps) {
            if (!touching)
                return false;
            separate(&pa, &pb, tables);
            break;
        }
        found = touching;
        move(&pa, sa, -1);
        move(&pb, sb, -1);
        back += fraction;
    }
    a->x = pa.x;
    a->z = pa.z;
    a->heading = pa.heading;
    b->x = pb.x;
    b->z = pb.z;
    b->heading = pb.heading;
    hit->remaining = (int16_t)back;
    return true;
}

/* $330e0 and $3311a. Change reference frame with full 16.16 velocities. */
static int32_t velocity(int16_t whole, uint16_t fraction) {
    return whole * 65536 + fraction;
}

static void translate(RaceCar *car, uint32_t x, uint32_t z) {
    uint32_t vx = (uint32_t)velocity(car->vx, car->vx_frac) + x;
    uint32_t vz = (uint32_t)velocity(car->vz, car->vz_frac) + z;
    car->vx = (int16_t)(vx >> 16);
    car->vz = (int16_t)(vz >> 16);
    car->vx_frac = (uint16_t)vx;
    car->vz_frac = (uint16_t)vz;
}

/* $3305e. The second comparison at $330a4 deliberately tests the
   second car's change again before storing the first car's change. */
static void exchange(int16_t *a, int16_t *b, int restitution, Contact *hit) {
    int u = *a >> 1, v = *b >> 1;
    int sum = (u >> 1) + (v >> 1);
    int impulse = (((u >> 1) - (v >> 1)) * restitution) >> 14;
    int first = sum - impulse, second = sum + impulse;
    if (abs(second - v) >= hit->magnitude)
        hit->magnitude = (int16_t)abs(first - u);
    *a = (int16_t)(first * 2);
    *b = (int16_t)(second * 2);
}

/* $3333a and $334de. Measure the impact end along the body heading,
   and the yaw impulse along the velocity course. */
static void spin(RaceCar *a, const RaceCar *b, const DriveTables *tables, int factor, Contact *hit,
                 int index) {
    int dx = displacement(a->x, b->x), dz = displacement(a->z, b->z);
    int end = (dx * cosine(tables, 16384 - a->heading) + dz * cosine(tables, a->heading)) >> 14;
    hit->end[index] = abs(end) < 256 ? 0 : (int16_t)end;
    int co = cosine(tables, a->course), si = cosine(tables, 16384 - a->course);
    int x = (int16_t)((dx * co - dz * si) >> 14);
    int z = (int16_t)((dx * si + dz * co) >> 14);
    int angle = (int16_t)(b->course - a->course);
    int offset = abs(angle);
    if ((x < 0) == (angle < 0))
        offset = -offset;
    z = limit((int16_t)(z + (limit((int16_t)offset, 2048) >> 2)), 512);
    x = limit(x, 512);
    int along = (b->speed * cosine(tables, angle)) >> 14;
    int across = (b->speed * cosine(tables, 16384 - angle)) >> 14;
    int torque = (((int16_t)(a->speed - along) * x >> 2) + across * z) >> 8;
    hit->spin[index] = (int16_t)((limit(torque, 16383) * factor) >> 14);
    a->yaw_rate += hit->spin[index];
}

/* $3314e, $331ce..$3328c. Advance the separated cars through the
   remainder of the frame, then restore their common velocity. */
bool resolve_contact(RaceCar *a, RaceCar *b, uint16_t previous_a, uint16_t previous_b,
                     const DriveTables *tables, const uint8_t *program, Contact *hit) {
    *hit = (Contact){0};
    if ((int16_t)abs((int16_t)(a->height - b->height)) >= 234)
        return false;
    int time = circuit_word(program + 0x34392);
    int x = (velocity(a->vx, a->vx_frac) >> 1) + (velocity(b->vx, b->vx_frac) >> 1);
    int z = (velocity(a->vz, a->vz_frac) >> 1) + (velocity(b->vz, b->vz_frac) >> 1);
    translate(a, 0u - (uint32_t)x, 0u - (uint32_t)z);
    translate(b, 0u - (uint32_t)x, 0u - (uint32_t)z);
    bool collided = rewind_contact(a, b, previous_a, previous_b, time, tables, hit);
    if (collided) {
        int restitution = circuit_word(program + 0x32b30);
        exchange(&a->vx, &b->vx, restitution, hit);
        exchange(&a->vz, &b->vz, restitution, hit);
        int factor = circuit_word(program + 0x32b32);
        spin(a, b, tables, factor, hit, 0);
        spin(b, a, tables, factor, hit, 1);
        int remaining = (time * hit->remaining) >> 14;

        a->x = (int32_t)((uint32_t)a->x + (a->vx * remaining >> 8));
        a->z = (int32_t)((uint32_t)a->z + (a->vz * remaining >> 8));
        b->x = (int32_t)((uint32_t)b->x + (b->vx * remaining >> 8));
        b->z = (int32_t)((uint32_t)b->z + (b->vz * remaining >> 8));
        a->heading += (uint16_t)((a->yaw_rate * remaining) >> 13);
    }
    translate(a, x, z);
    translate(b, x, z);
    return collided;
}

/* $25fa8. Line-following cars carry a scalar speed and the direction
   of travel. Their world positions have already been built at $260a0. */
static void vector_speed(RaceCar *car, const DriveTables *tables) {
    int vx = car->speed * cosine(tables, 16384 - car->course) * 4;
    int vz = car->speed * cosine(tables, car->course) * 4;
    car->vx = (int16_t)(vx >> 16);
    car->vz = (int16_t)(vz >> 16);
    car->vx_frac = (uint16_t)vx;
    car->vz_frac = (uint16_t)vz;
}

/* $260a0. Before contact, materialize a line-following car at its
   corrected distance along the road. */
static void position_car(SessionCar *v, const RoadUnit *r, const DriveTables *tables, int advance) {
    RaceCar axis = {0};
    DriveFrame frame = {0};
    axis.heading = (uint16_t)circuit_word(r->heading);
    car_direction(&axis, &frame, tables);
    int si = frame.sine, co = frame.cosine;
    int along = (int16_t)(advance - ((v->lateral * circuit_word(r->curvature)) >> 15));
    int x = circuit_word(r->x) * 8 + (r->fractions & 7);
    int z = circuit_word(r->z) * 8 + (r->fractions >> 4);
    v->distance = (int16_t)along;
    v->car.x = (x + ((along * si + v->lateral * co) >> 14)) * 256;
    v->car.z = (z + ((along * co - v->lateral * si) >> 14)) * 256;
}

/* $330ba and $33164. */
static void prepare_car(SessionCar *v, Opponent *ai, const Circuit *c, const DriveTables *tables) {
    RaceCar *car = &v->car;
    if (car->status & 64) {
        car->engine &= (uint8_t)~128;
        car->status &= (uint8_t)~0x51;
        car->direction &= (uint8_t)~16;
        v->flags &= (uint8_t)~128;
    }
    if (!(car->transmission & 1)) {
        position_car(v, (v->pit_lane ? c->pits : c->road) + v->unit, tables, ai->advance);
        vector_speed(car, tables);
    }
}

/* $2bb10 and $27056. Scale pit sections to the corresponding main-road
   length before adding the signed upper byte of the car's fraction. */
void contact_progress(SessionCar *v, const Session *s, const Circuit *c) {
    const RoadUnit *r = (v->pit_lane ? c->pits : c->road) + v->unit;
    int section = circuit_word(r->number) & 2047;
    int fraction = v->fraction >> 8;
    int length = c->count - 1;
    if ((v->car.direction & 32) && c->pit_count > 1) {
        int ratio = ((length - c->pit_entry + c->pit_exit) << 14) / (c->pit_count - 1);
        unsigned scaled = (uint16_t)(section - c->pit_entry) * (unsigned)ratio;
        section = c->pit_entry + (int16_t)(scaled >> 14);
        fraction += (scaled & 16383) >> 8;
        while (fraction >= 64) {
            ++section;
            fraction -= 64;
        }
        if (section >= length)
            section -= length;
    }
    section -= s->origin;
    if (section < 0)
        section += length;
    if (section >= length)
        section -= length;
    v->section = (int16_t)section;
    v->progress = (int16_t)(section * 64 + fraction);
}

/* $3368a. A damaged wing cancels the pit departure latch. */
static void call_for_repairs(RaceCar *car) {
    car->drive_flags |= 4;
    car->engine &= (uint8_t)~4;
    car->direction |= 128;
}

/* $33982/$3398c enter the same damage handlers as car-to-car contact.
   A protected driver still hears the collision, even with old damage.
   $3366e only checks the leader's lap during an actual race. */
void request_repairs(SessionCar *v, const Session *s, unsigned leader_lap, unsigned laps) {
    if (!(v->car.damage & 128) || ((v->driver & 128) && (s->assists & 8)))
        return;
    if (s->phase != 3 || leader_lap + 1 < laps)
        call_for_repairs(&v->car);
}

/* $336a4 and $33bfc. Only the watched car can replace a burst in progress. */
void damage_effects(ContactEffects *fx, const Session *s, const SessionCar *v, int magnitude,
                    const uint8_t *program) {
    if (!fx || ((v->driver & 128) && (s->assists & 8)))
        return;
    Debris *d = fx->debris;
    if (d->until && v != s->cars + fx->viewed)
        return;
    int step = circuit_word(program + 0x34392);
    for (int i = 0; i < 15; ++i) {
        int velocity = (race_random(fx->random) * magnitude) >> 8;
        d->speed[i] = (int16_t)((velocity * step) >> 16);
        d->distance[i] = 1;
    }
    for (int i = 0; i < 8; ++i) {
        const uint8_t *origin = program + 0x33bdc + i * 4;
        d->x[i] = (int16_t)(circuit_word(origin) + 2 * (race_random(fx->random) & 15));
        d->z[i] = (int16_t)(circuit_word(origin + 2) + 2 * (race_random(fx->random) & 15));
        d->height[i] = 100;
        d->rise[i] = (int16_t)(((256 + race_random(fx->random)) * 2 * step) >> 16);
        int roll;
        do {
            roll = race_random(fx->random);
        } while ((roll & 3) == 3);
        d->sprite[i] = (uint8_t)(142 + (roll & 3) * 4 + ((roll >> 2) & 3));
    }
    d->until = s->elapsed + 4000;
}

/* $33cd0. All cars share the same expanding model and expiry time. */
void advance_debris(Debris *d, Session *s, const uint8_t *program) {
    if (!d->until)
        return;
    if (s->elapsed >= d->until) {
        for (int i = 0; i < STARTERS; ++i)
            s->cars[i].car.damage &= (uint8_t)~16;
        d->until = 0;
        return;
    }
    int step = circuit_word(program + 0x34392);
    int gravity = ((2048 * step >> 16) * step) >> 16;
    for (int i = 0; i < 15; ++i)
        d->distance[i] += d->speed[i];
    for (int i = 0; i < 8; ++i) {
        d->rise[i] -= (int16_t)gravity;
        d->height[i] += d->rise[i];
        if (d->height[i] < 0)
            d->rise[i] = d->height[i] = 0;
        int sprite = d->sprite[i] - 142;
        d->sprite[i] = (uint8_t)(142 + (sprite & ~3) + ((sprite + 1) & 3));
    }
}

/* $3328c..$33316. Recompute the road coordinates and hand a struck
   line-following car to the normal physics integrator. */
static void after_contact(Session *s, SessionCar *v, Opponent *ai, const Circuit *c,
                          const DriveTables *tables, const uint8_t *program, const Contact *hit,
                          int index) {
    RaceCar *car = &v->car;
    update_car_speed(car);
    car->course = velocity_angle(tables, car->vx, car->vz);
    /* $2ba6e reads the route byte at +18, not hazard flags at +5e. */
    uint8_t hazards = v->flags;
    v->flags = ai->flags;
    bool pit = v->pit_lane != 0;
    uint8_t phase = car->shift_phase;
    locate_car(v, c, tables);
    /* $2644c, $267d8, $26836. After a contact the last pit plane
       leads to the main road. A car still short of the exit is on
       the preceding main-road section. The route bit persists until
       $2acb8 in the next movement pass. */
    if (pit && v->pit_lane && v->unit + 2 == c->pit_count && c->pit_exit &&
        plane_distance(car, c->pits + v->unit) >= 0) {
        v->pit_lane = 0;
        v->unit = c->pit_exit - 1;
    }
    if (pit && !v->pit_lane) {
        car->direction |= 32;
        car->shift_phase = phase;
        v->flags = ai->flags;
        road_position(v, c->road + v->unit, tables);
    }
    ai->flags = v->flags;
    v->flags = hazards;
    const RoadUnit *r = (v->pit_lane ? c->pits : c->road) + v->unit;
    int curve = circuit_word(r->curvature) * v->lateral;
    ai->advance = v->distance;
    ai->span = (int16_t)(1024 - (curve >> 14));
    if (ai->span < 16)
        ai->span = 16;
    v->distance -= (int16_t)(curve >> 15);
    /* $2bac2. Interpolate from the final pair of road records, including
       when the collision has carried the car across the pit exit. */
    update_car_elevation_and_pitch(v, r, tables);
    contact_progress(v, s, c);

    /* $365c2, $33554 and $3356c. Damage protection applies to the
       selected drivers only. A side hit can stall the engine independently. */
    bool protected = (v->driver & 128) && (s->assists & 8);
    if (!protected && (abs(hit->spin[index]) >= circuit_word(program + 0x32b36) ||
                       hit->magnitude >= circuit_word(program + 0x32b38))) {
        v->flags |= 0x30;
        car->engine &= (uint8_t)~ENGINE_ON;
        car->drive_flags &= (uint8_t)~32;
    }
    if (!(car->transmission & 1)) {
        switch_to_full_physics(v, ai, tables);
        position_car(v, r, tables, ai->advance);
    }
    car->transmission |= 0xe0;
}

/* $335fa, $33634. The sign of the hit selects the damaged wing. */
static void damage_wing(Session *s, SessionCar *v, const Contact *hit, int index,
                        const uint8_t *program, bool allow_stop, ContactEffects *fx) {
    if (!hit->end[index] || ((v->driver & 128) && (s->assists & 8)))
        return;
    v->car.damage |= hit->end[index] < 0 ? 0xb4 : 0xd8;
    damage_effects(fx, s, v, hit->magnitude, program);
    /* 3366e. Ask for repairs unless the leader is on the final lap. */
    if (allow_stop)
        call_for_repairs(&v->car);
}

/* $284ac..$28564. Walk the physically ordered field from the rear.
   Progress is in 64ths of a section. Both progress and lateral distance
   use wrapping word subtractions before the much costlier corner tests. */
unsigned car_contacts(Session *s, Opponent ai[STARTERS], const Circuit *c,
                      const DriveTables *tables, const uint8_t *program,
                      const uint16_t previous_heading[STARTERS], bool allow_stop,
                      ContactEffects *fx) {
    unsigned count = 0;
    if (c->count < 2)
        return 0;
    /* $2b7cc precedes $284ac. The next traffic pass uses this square
       even when a collision subsequently changes the actual speed. */
    for (int i = 0; i < STARTERS; ++i) {
        int speed = s->cars[i].car.speed;
        ai[i].speed_squared = (uint32_t)(speed * speed);
        ai[i].speed_saved = 1;
    }
    for (int i = STARTERS - 1; i > 0; --i) {
        unsigned first = s->car_order[i];
        if (first >= STARTERS)
            continue;
        SessionCar *a = s->cars + first;
        if (!a->driver || (a->car.status & 128))
            continue;
        for (int j = i - 1; j >= 0; --j) {
            unsigned second = s->car_order[j];
            if (second >= STARTERS || first == second)
                continue;
            SessionCar *b = s->cars + second;
            if (!b->driver || (b->car.status & 128))
                continue;
            if ((int16_t)(b->section - a->section) > circuit_word(program + 0x26f52))
                break;
            if ((int16_t)(b->progress - a->progress) > circuit_word(program + 0x26f64))
                continue;
            if ((a->car.direction ^ b->car.direction) & 32) {
                unsigned pit = (a->car.direction & 32) ? first : second;
                if (!(ai[pit].flags & 16))
                    continue;
            } else if (abs((int16_t)(a->lateral - b->lateral)) > circuit_word(program + 0x26f44))
                continue;
            if (abs((int16_t)(a->car.height - b->car.height)) >= 234)
                continue;
            prepare_car(a, ai + first, c, tables);
            prepare_car(b, ai + second, c, tables);
            Contact hit;
            if (!resolve_contact(&a->car, &b->car, previous_heading[first],
                                 previous_heading[second], tables, program, &hit))
                continue;
            after_contact(s, a, ai + first, c, tables, program, &hit, 0);
            after_contact(s, b, ai + second, c, tables, program, &hit, 1);
            if (hit.magnitude >= circuit_word(program + 0x32b3a)) {
                /* $3313c, $335a4. Damage $32b4a before $32b4e. Only the
                   viewed car may replace the other car's flying debris. */
                if (fx && (a == s->cars + fx->viewed || b == s->cars + fx->viewed))
                    fx->crash = true;
                damage_wing(s, b, &hit, 1, program, allow_stop, fx);
                damage_wing(s, a, &hit, 0, program, allow_stop, fx);
            }
            ++count;
        }
    }
    return count;
}

/* $2a7c8..2a926. F3 pulls a slow car into line after a spin. On the
   first frame only, bias the angle by how far the car left the road. */
static void correct_spin(SessionCar *v, const RoadUnit *road, const uint8_t *p) {
    RaceCar *car = &v->car;
    int16_t angle =
        (int16_t)(car->heading - circuit_word(road->heading) - circuit_word(road->line_angle));
    if (car->drive_flags & 1) {
        if ((int16_t)abs(angle) < circuit_word(p + 0x3436a))
            car->drive_flags &= (uint8_t)~1;
    } else {
        if ((car->transmission & 128) || car->speed >= circuit_word(p + 0x36) ||
            (int16_t)abs(angle) < 2048)
            return;
        int side = (int16_t)(abs(v->lateral) - v->width);
        side = side < 0 ? 0 : side > 512 ? 512 : side;
        angle = (int16_t)(angle + (v->lateral < 0 ? -8 : 8) * side);
        if ((int16_t)abs(angle) < circuit_word(p + 0x34364) ||
            car->yaw_rate >= circuit_word(p + 0x34366))
            return;
        car->drive_flags |= 1;
    }
    int turn = angle == INT16_MIN ? angle : limit(angle, circuit_word(p + 0x34368));
    car->heading -= (uint16_t)((turn * circuit_word(p + 0x3438e)) >> 16);
}

/* $2a7aa. A stalled engine starts the warning immediately. A player
   who stops with the engine running gets time to restart first. */
void player_recovery(Session *s, const Circuit *c, const uint8_t *program) {
    if (s->player < 0 || s->player >= STARTERS || (s->start_state & 128))
        return;
    SessionCar *v = &s->cars[s->player];
    RaceCar *car = &v->car;
    if (car->engine & 64)
        return;
    if ((s->assists & 4) && !(car->transmission & COMPUTER_CONTROL) &&
        (car->engine & ENGINE_ON) && !(car->engine & 128) &&
        v->unit < (v->pit_lane ? c->pit_count : c->count))
        correct_spin(v, (v->pit_lane ? c->pits : c->road) + v->unit, program);

    active_driver_recovery(v, s->phase == 3, s->elapsed, program);
}

/* $35d92. Roll towards the nearest verge, reversing when the nose points
   away from it. Once
 * alongside the barrier, straighten up and brake. */
static void steer_off_track(SessionCar *v, const RoadUnit *road) {
    RaceCar *car = &v->car;
    int16_t side = v->lateral;
    int16_t angle = (int16_t)(car->heading - circuit_word(road->heading));
    car->controls = ACCELERATE;
    if (!(car->engine & 128)) {
        if (car->speed >= 128) {
            car->controls |= BRAKE;
            return;
        }
        if ((angle ^ side) < 0)
            car->direction |= 16;
    }
    bool reverse = (car->direction & 16) != 0;
    if (reverse)
        angle = (int16_t)(angle + 32768);
    bool facing_back = abs(angle) >= 16384;
    if (facing_back)
        side = (int16_t)(side ^ 0x8000);
    int16_t turn = side < 0 ? (int16_t)-angle : angle;
    if (facing_back)
        turn = (int16_t)(turn + 32768);
    bool left;
    if (car->status & 16) {
        if (turn < 512) {
            car->controls = BRAKE;
            return;
        }
        left = (angle < 0) == facing_back;
    } else {
        if (turn >= 0x1555 && turn < 0x1955)
            return;
        if (turn >= 0x1955)
            side = (int16_t)-side;
        left = side < 0;
    }
    car->controls |= left != reverse ? TURN_LEFT : TURN_RIGHT;
}

/* $35e7c, $260a0. The marshals move a lifted car laterally while keeping
   its distance along the current road section. */
static void move_off_track(SessionCar *v, const RoadUnit *r, const DriveTables *tables, int step) {
    v->lateral += (int16_t)(v->lateral < 0 ? -step : step);
    position_car(v, r, tables, v->distance);
}

static void stop_motion(RaceCar *car) {
    car->vx = car->vz = car->yaw_rate = 0;
    car->vx_frac = car->vz_frac = car->yaw_frac = 0;
}

/* $35eaa..$3604a. A car with room beyond the racing surface can be
   parked in place. Other cars must be lifted over the barrier. */
void retirement_controls(SessionCar *v, const RoadUnit *road, const DriveTables *tables,
                         const uint8_t *program, uint32_t elapsed, int timestep, bool race) {
    RaceCar *car = &v->car;
    bool due = v->release_time && v->release_time <= elapsed;
    car->controls |= BRAKE;
    if (car->status & 64)
        return;
    if (car->status & 1) {
        if (!due) {
            steer_off_track(v, road);
            return;
        }
        /* $2a1e2. A parked car remains visible. */
        car->status |= 0x60;
        car->engine &= (uint8_t)~128;
        car->drive_flags &= (uint8_t)~4;
        v->flags |= 0x30;
        return;
    }
    if (!(car->status & 16)) {
        if (!(v->flags & 128)) {
            steer_off_track(v, road);
            car->engine |= 128;
            return;
        }
        car->engine |= 128;
        car->status |= 16;
        car->drive_flags &= (uint8_t)~4;
        if (!(car->direction & 32) && race) {
            car->direction &= (uint8_t)~128;
            int curve = circuit_word(road->curvature);
            if (abs(v->lateral) - v->width >= 1536 && !(road->flags & 3) &&
                (!curve || (curve ^ v->lateral) >= 0)) {
                car->status |= 1;
                v->release_time = elapsed + 6000;
                return;
            }
        }
        v->release_time = elapsed + 3000;
        return;
    }
    if (!(car->status & 8)) {
        steer_off_track(v, road);
        if (due) {
            car->status |= 8;
            car->engine &= (uint8_t)~128;
            stop_motion(car);
        }
        return;
    }
    stop_motion(car);
    if (!(car->status & 4)) {
        car->height += (int16_t)(circuit_word(program + 0x3a96c) * timestep >> 16);
        if (car->height >= 384) {
            car->status |= 4;
            v->release_time = elapsed + 500;
        }
    } else if (!(car->status & 2)) {
        if (due)
            car->status |= 2;
    } else
        move_off_track(v, road, tables, circuit_word(program + 0x3a96e) * timestep >> 16);
}

/* $36ae8. The retirement driver supplies the controls to the ordinary
   tyre and powertrain routines. Player cars retain their two half steps. */
bool retire_car(Session *s, int index, Timing *timing, const Circuit *c, const DriveTables *tables,
                const uint8_t *program, Event *event, Driving *player, Opponent *ai,
                RaceSound *sound) {
    SessionCar *v = s->cars + index;
    RaceCar *car = &v->car;
    bool parked = (car->status & 0xc0) != 0;
    if (!parked && !(car->status & 32)) {
        if ((s->start_state & 128) || (car->engine & 64))
            return false;
        if (!(v->flags & 64) || !v->release_time || v->release_time > s->elapsed)
            return false;
        car->status |= 32;
        car->engine &= (uint8_t)~ENGINE_ON;
        car->drive_flags &= (uint8_t)~32;
        /* $29dcc counts finishers even when the marshals remove them. */
        if ((!timing || !timing->cars[index].finished) && s->remaining)
            --s->remaining;
    }

    /* $2ac90..2acae. Either pit merge restores the through lane
       after the traffic pass, even while marshals remove the car. */
    unsigned side = v->pit_lane && v->unit < c->pit_count ? c->pits[v->unit].flags & 3 : 0;
    if (side == 1 || side == 2)
        ai->lane = 24;
    if (parked) {
        /* $2af48 keeps parked cars relative to the moving origin. */
        if (v->unit < (v->pit_lane ? c->pit_count : c->count))
            contact_progress(v, s, c);
        return true;
    }
    /* $2ac76..2aca2. Discard the previous frame's halfway marker. */
    ai->flags = v->pit_lane && !side ? 16 : 0;
    /* $2acf4 precedes the retirement controls at $35eaa. Even a
       retiring car can reach the paved overlap before switching roads. */
    if (car->transmission & 1)
        pit_route(v, ai, c, tables, s->elapsed);

    /* $36b10 calls $29db2 for every expired retirement timer.
       Cars earlier in the traffic order have already moved this frame. */
    if (timing && (v->flags & 64) && v->release_time && v->release_time <= s->elapsed)
        race_positions(timing, s, c, event->laps);

    Driving automatic = {0};
    bool computer = (car->transmission & COMPUTER_CONTROL) != 0;
    int speed = car->speed;
    uint16_t heading = car->heading;
    Driving *drive = computer ? &automatic : player;
    DriveFrame *f = &drive->frame;
    if (computer) {
        f->power_scale = (int16_t)c->tuning[4];
        f->drag_scale = (int16_t)c->tuning[5];
        f->conditions = s->phase >= 2 ? (int16_t)event->weather[event->track] : 0;
        f->alternate_curve = s->phase == 1;
        init_axles(f, &drive->rear, &drive->front);
    }
    CarSetup setup;
    memcpy(&setup, c->car_setup, sizeof setup);
    if (v->driver & 128)
        setup = event->setup[(v->driver & 63) - 1];
    memcpy(f->random, event->random, 5);
    bool parked_early = false;
    for (int i = 0; i < (computer ? 1 : 2); ++i) {
        const RoadUnit *road = (v->pit_lane ? c->pits : c->road) + v->unit;
        reset_drive_frame(car, f, &drive->rear, &drive->front, tables);
        /* $35e9e calls $260a0 with +1c before recalculating +0c
           at the marshal's new lateral position. */
        if (car->status & 2)
            v->distance = ai->advance;
        retirement_controls(v, road, tables, program, s->elapsed, f->timestep, s->phase == 3);
        tyre_surface_on_track(v, road, tables, f, program, c->options);
        car_direction(car, f, tables);
        read_controls(car, f);
        uint8_t flags = v->flags;
        v->flags = v->pit_lane && !(road->flags & 3) ? 16 : 0;
        steer_on_road(v, f, &drive->steering, c, tables, program);
        steer_direction(car, f, tables);
        update_powertrain(car, &setup, f, &drive->rear, &drive->front);
        solve_tyre_forces(car, f, &drive->rear, &drive->front);
        play_skid(sound, car, drive);
        integrate_motion(car, f, &drive->rear, &drive->front);
        locate_car(v, c, tables);
        v->flags = flags;
        /* $2b9f6..2ba10. Retiring cars still hit the wall at the raw
           distance (+0c) in the section reached by this step. */
        road = (v->pit_lane ? c->pits : c->road) + v->unit;
        int curve = circuit_word(road->curvature) * v->lateral;
        ai->advance = v->distance;
        ai->span = (int16_t)(1024 - (curve >> 14));
        if (ai->span < 16)
            ai->span = 16;
        v->distance -= (int16_t)(curve >> 15);
        track_wall_contact(v, c, tables, program);
        /* $2ada4..2adae check for removal or parking after the player's first
           half step. A computer driver completes the whole step. */
        parked_early = !computer && !i && (car->status & 0xc0);
        if (parked_early)
            break;
    }
    memcpy(event->random, f->random, 5);
    if (car->status & 128) {
        /* $2a214. Clear the lane when the marshals remove the car. */
        ai->lane = 40;
        car->transmission |= 1;
        car->drive_flags &= (uint8_t)~4;
        v->flags |= 48;
    }
    if (!parked_early) {
        /* $2adfa..2ae16. Retiring cars still complete the movement pass. */
        update_car_elevation_and_pitch(v, (v->pit_lane ? c->pits : c->road) + v->unit, tables);
        int line = v->line_offset;
        if (car->drive_flags & 64)
            line = (line + (car->drive_flags & 16 ? -v->width : v->width)) >> 1;
        int edge = abs(line) + 512;
        weight_line(v, line, edge > v->width ? edge : v->width);
        update_car_speed(car);
        update_player_motion(v, ai, c, event, speed, 0);
        if (computer) {
            unsigned wear = (unsigned)abs((int16_t)(car->heading - heading) * car->speed) >> 8;
            ai->wear = wear > INT32_MAX - ai->wear ? INT32_MAX : ai->wear + wear;
        }
    }
    contact_progress(v, s, c);
    return true;
}
