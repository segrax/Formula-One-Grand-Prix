#include "service.h"
#include <stdlib.h>
#include <string.h>

/* $73a72 and $73ad6. One revolution takes 256 angle units. */
static int sign_offset(const uint8_t *p, int angle, int width) {
    int phase = (int16_t)(0x4000 - angle * 256);
    return circuit_word(p + 0x2231c + ((abs(phase) >> 2) & ~1)) * width >> 14;
}

/* $73bb4. The first sign swings into view and stays while the car is
   raised. The second crosses it after the wheel change begins. */
void advance_pit_signs(PitSigns *signs, const RaceCar *car, const uint8_t *p, int32_t motion) {
    signs->first = signs->second = false;
    signs->x = signs->y = signs->depth = signs->second_x = 0;
    if (!(car->engine & 64)) {
        signs->angle = signs->travel = INT16_MIN;
        return;
    }
    int step = circuit_word(p + 0x34394);
    if (car->engine & 8) {
        int angle = signs->angle == INT16_MIN ? circuit_word(p + 0x739ec) : signs->angle;
        signs->angle = (int16_t)(angle + (circuit_word(p + 0x3a978) * step >> 16));
        if (car->shift_phase == 7) {
            if (angle >= 192) {
                angle = 192;
                signs->angle = INT16_MIN;
            }
        } else if (angle >= 64) {
            angle = signs->angle = 64;
        }
        int x = 320 - sign_offset(p, angle, circuit_word(p + 0x739e6)) - circuit_word(p + 0x739e8);
        int adjust = (x - 160) * circuit_word(p + 0x739e4) >> 14;
        signs->x = (int16_t)x;
        signs->y = (int16_t)(50 - adjust + (car->height >> 2) + (motion >> 22));
        signs->depth = (int16_t)(signs->angle == 64 ? 80 : 80 - adjust);
        signs->first = true;
    }
    if ((car->engine & 16) && signs->travel != INT16_MIN) {
        int pos = signs->travel + (circuit_word(p + 0x3a976) * step >> 16);
        signs->travel = (int16_t)pos;
        int start = circuit_word(p + 0x739f0);
        if (pos >= start) {
            int angle = pos - start;
            int end = circuit_word(p + 0x739f4);
            if (angle < end)
                pos = start + sign_offset(p, angle, circuit_word(p + 0x739ee));
            else {
                if (angle - end >= circuit_word(p + 0x739f6))
                    signs->travel = INT16_MIN;
                pos = start - (angle - end);
            }
        }
        signs->second_x = (int16_t)(320 - pos);
        signs->second = true;
    }
}

/* $344ca. Each compound has an initial warm-up followed by two
   linear intervals. The wet table follows the six dry records. */
static int16_t tyre_grip(const uint8_t *table, int wear, int scale) {
    int16_t grip = (int16_t)((circuit_word(table) * scale) >> 14);
    wear -= circuit_word(table + 2);
    if (wear < 0)
        return (int16_t)(grip - ((-wear * circuit_word(table + 4)) >> 11));
    for (int offset = 6; offset <= 10; offset += 4) {
        int length = circuit_word(table + offset);
        int rate = circuit_word(table + offset + 2);
        grip += (int16_t)(((wear < length ? wear : length) * rate) >> 11);
        if (wear <= length)
            break;
        wear -= length;
    }
    return grip;
}

/* $2aa96. The pit stream has its own section lengths. The lap latch
   also covers reversing across the line before the halfway marker. */
static int distance_driven(const SessionCar *v, const Circuit *c, int lap) {
    int length = c->count - 1;
    int unit = v->unit;
    if (v->pit_lane && v->unit < c->pit_count)
        unit = circuit_word(c->pits[v->unit].number) & 2047;
    int halfway = circuit_word(c->road[length / 2].number) & 2047;
    /* $2aaae tests the route flag, even if the road pointer has
       already crossed the join. $27056 then uses the main section. */
    bool pit = (v->car.direction & 32) != 0;
    if (pit && c->pit_count > 1)
        unit = pit_section(v, c);
    if ((v->car.direction & 2) && (pit || unit >= halfway))
        unit = (int16_t)(unit - length);
    return (lap - 1) * length + unit;
}

/* $2ab04. Recompute one car per frame in slot order, independently
   of its position or whether the driver is currently on the circuit. */
void update_wear(Session *s, Opponent ai[STARTERS], const Timing *timing, const Circuit *c,
                 Event *e, const uint8_t *p, uint16_t *cursor, const uint16_t previous[STARTERS]) {
    /* $2b7d6. Opponents accumulate this in move_opponent. */
    if (s->player >= 0 && s->player < STARTERS) {
        int i = s->player;
        const RaceCar *car = &s->cars[i].car;
        if (!(car->transmission & COMPUTER_CONTROL)) {
            unsigned change =
                (unsigned)abs((int16_t)(car->heading - previous[i]) * car->speed) >> 8;
            ai[i].wear = change > INT32_MAX - ai[i].wear ? INT32_MAX : ai[i].wear + change;
        }
    }
    unsigned slot = *cursor / 192;
    if (slot >= STARTERS)
        slot = 0;
    *cursor = (uint16_t)(((slot + 1) % STARTERS) * 192);
    SessionCar *v = s->cars + slot;
    RaceCar *car = &v->car;
    bool race = s->phase == 3;
    /* $2a11c and $2aa9a. A timed session counts its out lap in +22.
       Native timing indexes completed crossings from zero. */
    unsigned out_lap = !race && !(car->status & 128);
    int distance = distance_driven(v, c, (uint8_t)(timing->cars[slot].lap + out_lap));
    int laps = race ? (int)e->laps : 5;
    int capacity = race ? c->tuning[8] : circuit_word(p + 0x341ec);
    int scale = race ? c->race_factor : 16384;
    int16_t remaining = (int16_t)((laps * (c->count - 1) - distance) >> 2);
    int fuel = (int16_t)((remaining * scale) >> 14);
    fuel = fuel < 0 ? 0 : fuel > 16384 ? 16384 : fuel;
    car->mass = (int16_t)(circuit_word(p + 0x341e8) + ((capacity * fuel) >> 14));
    car->draft_scale = (int16_t)(circuit_word(p + 0x341ea) * 16384 / car->mass);

    /* $2aba4 multiplies only the high word of the wear accumulator. */
    unsigned wear = (ai[slot].wear >> 16) * c->tuning[s->phase == 1 ? 6 : 7];
    if (wear > 0x0c000000)
        wear = 0x0c000000;
    bool wet = s->phase >= 2 && e->weather[e->track] == 96;
    unsigned compound = v->tyres <= 5 ? v->tyres : 2;
    int grip = tyre_grip(p + 0x34114 + 16 * compound + (wet ? 96 : 0), wear >> 13, c->tuning[0]);
    int minimum = circuit_word(p + (wet ? 0x341da : 0x341d8));
    car->grip = (int16_t)(grip < minimum ? minimum : grip);

    /* $25ed8. This also refreshes the driver's line variation. */
    int roll = race_random(e->random);
    car->flags_bc = (uint8_t)((car->flags_bc & ~2) | ((roll & 1) << 1));
    v->consistency = (uint16_t)(16384 - (((16384 - v->pace) * roll) >> 8));
}

/* 289aa. A triangular distribution with a longer tail for slow stops. */
static unsigned service_delay(SessionCar *v, Event *e) {
    if (v->flags & 1)
        return 86400000;
    int roll = race_random(e->random);
    roll += race_random(e->random) - 255;
    if (roll >= 141)
        roll = 141 + 10 * (roll - 141);
    return (unsigned)(6000 + roll * 10 + ((v->car.damage & 128) ? 14000 : 0));
}

/* 28bd8 and 28cb8. Wheel-gun sounds draw from the separate effects
   generator. Each axle has four impulses, followed by one silent step. */
static void wheel_guns(PitService *service, uint32_t now, uint32_t release) {
    if (!service->axle) {
        service->axle = 1;
        service->gun = 0;
    }
    if (service->axle > 2 ||
        (service->axle == 2 && (!service->axle_time || now < service->axle_time)))
        return;
    if (!service->gun) {
        service->gun_time = now + 2u * race_random(service->sound_random);
        service->gun = 1;
    } else if (service->gun <= 4) {
        if (!service->gun_time || now < service->gun_time)
            return;
        ++service->gun;
        service->gun_time = now + 300 + race_random(service->sound_random);
        if (service->gun == 4 && service->axle == 2)
            service->gun_time = release - 700;
        service->gun_sound = (service->gun & 1) ? 3 : 1;
    } else {
        if (service->axle == 1) {
            service->axle_time = now + 2000;
            service->gun = 0;
        }
        ++service->axle;
    }
}

/* $2891e. Solo practice releases computer cars after one second.
   A player still draws a random byte before waiting for fire. */
static unsigned practice_delay(SessionCar *v, Event *e, bool player) {
    if (e->mode == 3 && !(v->driver & 128))
        return 1000;
    if (v->car.flags_bc & 32) {
        v->car.flags_bc |= 64;
        return 10000;
    }
    unsigned delay = 15000 + 256u * race_random(e->random);
    return player ? 86400000 : delay;
}

/* $2ddfc, $2d488. The cockpit increments the one displayed timer,
   independently of the car's position or service phase. */
void advance_stopwatch(PitService *service, const uint8_t *program) {
    if (service->stop_time)
        service->stop_time += ((uint16_t)circuit_word(program + 0x34394) * 1000u) >> 16;
}

/* $28d3c. The same jack, tyre fitting and release sequence runs in
   races and timed sessions. Only qualifying retracts the monitor. */
static bool service_car(Session *s, int index, Opponent *ai, PitService *service, Practice *practice,
                        const Circuit *c, Event *e, const uint8_t *p, unsigned lap, int viewed) {
    SessionCar *v = &s->cars[index];
    RaceCar *car = &v->car;
    bool race = !practice;
    bool qualifying = s->phase == 1;
    if (race)
        service->gun_sound = 0;
    if (!v->pit_lane || car->shift_phase < 2 || car->shift_phase > 7)
        return false;

    /* 28a48, 28e58. Service time is counted in unscaled frame ticks. */
    bool active = index == viewed; /* BSS $234, independent of the driver receiving input. */
    int lift = circuit_word(p + 0x26f0e) * circuit_word(p + 0x34392) >> 16;
    int height = circuit_word(p + 0x26f9c);
    unsigned wet = s->phase >= 2 ? e->weather[e->track] : 0;
    bool due = v->release_time && v->release_time <= s->elapsed;
    if (car->shift_phase != 4 && car->shift_phase <= 5) {
        car->speed = car->vx = car->vz = car->yaw_rate = 0;
        car->vx_frac = car->vz_frac = car->yaw_frac = 0;
    }
    switch (car->shift_phase) {
    case 2:
        if (!due)
            break;
        car->height += (int16_t)lift;
        if (car->height < height)
            break;
        car->height = (int16_t)height;
        car->engine |= 4;
        /* 28a8a, 2c92e. The player may change the selected compound
           before the crew finishes working on the car. */
        if (race && (uint8_t)(lap + 15) >= c->scaled_value)
            car->engine &= (uint8_t)~1;
        car->flags_bc &= (uint8_t)~1;
        v->tyres = wet ? 5 : qualifying ? 4 : 2;
        if (race) {
            car->engine |= 16;
            if (active) {
                if (!memcmp(service->sound_random, "\0\0\0\0", 5))
                    memcpy(service->sound_random, p + 0x257f0, 5);
                service->axle = 0;
            }
        } else if (qualifying) {
            /* $2c986, $28aea. Once all four qualifying sets have
               been fitted, offer the softest ordinary compound. */
            if ((practice->runs[(v->driver & 63) - 1] & 127) >= 4)
                v->tyres = 3;
            car->engine |= 32;
            if (active)
                s->monitor_angle = (uint16_t)circuit_word(p + 0x73a00);
        }
        /* $28b22 compares $3a74c, not the displayed car at $234. */
        if (index == s->player)
            ai->starting |= 64;
        v->release_time = s->elapsed + (race ? service_delay(v, e)
                                             : practice_delay(v, e, index == s->player));
        car->shift_phase = 3;
        break;
    case 3:
        if (car->flags_bc & 32)
            break;
        if (!due) {
            if (race && active)
                wheel_guns(service, s->elapsed, v->release_time);
            break;
        }
        if (qualifying) {
            v->release_time = s->elapsed + 2000;
            car->shift_phase = 4;
            break;
        }
        /* Fall through to tyre fitting without the qualifying monitor. */
    case 4:
        if (!due)
            break;
        if (car->shift_phase == 4)
            car->engine &= (uint8_t)~32;
        /* 28b48, 2c956. Repair the wings and fit the selected tyres. */
        car->damage &= 31;
        if (v->tyres > 5)
            v->tyres = wet ? 5 : 2;
        car->grip =
            (int16_t)((circuit_word(p + 0x34114 + 16 * v->tyres + wet) * c->tuning[0]) >> 14);
        ai->wear = 0;
        if (!race && v->tyres == 4)
            ++practice->runs[(v->driver & 63) - 1];
        ai->starting &= (uint8_t)~64;
        car->shift_phase = 5;
        break;
    case 5:
        car->height -= (int16_t)lift;
        if (car->height >= 0)
            break;
        car->height = 0;
        v->release_time = s->elapsed + 300;
        /* $28ba8 triggers the starter only for the displayed cockpit. */
        if (!race && active)
            s->engine_stage = 1;
        car->shift_phase = 6;
        break;
    case 6:
        if (due) {
            v->release_time = s->elapsed + 400;
            car->shift_phase = 7;
        }
        break;
    case 7:
        if (!due)
            break;
        car->engine &= (uint8_t)~72;
        car->drive_flags |= 32;
        car->engine |= ENGINE_ON;
        ai->lane = 24;
        if (race)
            service->stop_time = 0;
        else if (index != s->player)
            v->line_weight = 16384;
        car->shift_phase = 8;
        return false;
    }
    return true;
}

bool race_service(Session *s, int index, Opponent *ai, PitService *service, const Circuit *c,
                  Event *e, const uint8_t *p, const Timing *timing, int viewed) {
    return service_car(s, index, ai, service, NULL, c, e, p, timing->cars[index].lap, viewed);
}

void practice_service(Session *s, int index, Opponent *ai, Practice *practice, const Circuit *c,
                      Event *event, const uint8_t *program, int cockpit) {
    service_car(s, index, ai, NULL, practice, c, event, program, 0, cockpit);
}
