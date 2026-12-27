#include "timing.h"
#include "opponents.h"
#include <string.h>

void init_timing(Timing *t) {
    memset(t, 0, sizeof *t);
    for (unsigned i = 0; i < STARTERS; ++i) {
        t->cars[i].best = INT32_MAX;
        t->order[i] = t->fastest[i] = (uint8_t)i;
    }
}

/* 2907c. Preserve the previous order for equal times. */
static void sort_best_laps(Timing *t) {
    for (unsigned i = 1; i < STARTERS; i++) {
        uint8_t car = t->fastest[i];
        unsigned j = i;
        while (j && t->cars[t->fastest[j - 1]].best > t->cars[car].best) {
            t->fastest[j] = t->fastest[j - 1];
            --j;
        }
        t->fastest[j] = car;
    }
}

/* 26a62, 296d2. A scheduled stop waits until the team stand is clear
   and fewer than seven cars have a pit request outstanding. */
void pit_call(Session *s, SessionCar *v, const Circuit *c, unsigned lap, unsigned laps) {
    RaceCar *car = &v->car;
    if ((car->drive_flags & 4) && !(car->damage & 128)) {
        car->drive_flags &= (uint8_t)~4;
        car->direction &= (uint8_t)~128;
        car->engine &= (uint8_t)~4;
        return;
    }
    if (lap >= laps || lap < c->scaled_value || (car->drive_flags & 4) || !(car->engine & 1))
        return;
    int requests = 0;
    for (int i = 0; i < STARTERS; ++i) {
        const SessionCar *other = &s->cars[i];
        if (other->car.direction & 128) {
            /* $26ad0 counts all requests. $29710 has removed parked
               and withdrawn cars from the separate stand lookup. */
            if (++requests >= 7 ||
                (other != v && other->box == v->box && !(other->car.status & 0xc0)))
                return;
        }
    }
    car->direction |= 128;
    car->drive_flags |= 4;
    car->engine &= (uint8_t)~4;
}

/* 26da8, 26d7a. Subtract the fraction of a frame driven beyond the line.
   3497a scales the 8192-unit physics step to 1000 milliseconds. */
static void cross_line(Timing *t, Session *s, const Circuit *c, unsigned i, unsigned laps,
                       int projected) {
    SessionCar *v = &s->cars[i];
    Lap *lap = &t->cars[i];
    const RoadUnit *road = v->pit_lane ? c->pits : c->road;
    unsigned number = circuit_word(road[v->unit].number) & 2047;
    unsigned distance = (uint16_t)(number * 1024 + projected);
    /* DIVU.W overflows above 65535. Otherwise EXT.L sign-extends
       the low word before the comparison with one physics step. */
    unsigned quotient = v->car.speed > 0 ? distance * 1000 / v->car.speed : 125;
    int dt = quotient > UINT16_MAX ? 125 : (int16_t)quotient;
    if (dt > 125)
        dt = 125;
    uint32_t crossing = s->elapsed - dt;
    lap->elapsed = crossing - s->race_start;
    /* $26dae subtracts the initial $c0000000 even on the out lap.
       This invalid time remains in the car record until the next crossing. */
    lap->last = crossing - (lap->lap ? lap->start : 0xc0000000u);
    if (lap->lap && lap->start != 0xc0000000u && lap->last < lap->best) {
        lap->best = lap->last;
        sort_best_laps(t);
    }
    lap->start = crossing;
    if (s->phase != 3) {
        ++lap->lap;
        return;
    }
    if (!v->place)
        t->leader_lap = lap->lap;
    ++lap->lap;
    /* $26bd4 calls the crew at this crossing, before the next car
       checks the team stand and before $26b16 awards the finish. */
    pit_call(s, v, c, t->leader_lap + 1, laps);
    if (!t->winner && lap->lap > laps)
        t->winner = i + 1;
    if (t->winner) {
        lap->finished = true;
        v->car.power = 0x888;
        v->car.damage |= 1;
        v->flags |= 17;
        if (!(v->car.status & 32) && s->remaining)
            --s->remaining;
    }
}

/* 6b8c8, 27056. The pit road can be longer or shorter than the
   start straight. Map its section and the upper fraction byte together. */
int pit_section(const SessionCar *v, const Circuit *c) {
    int main = c->count - 1 - c->pit_entry + c->pit_exit;
    int pit = c->pit_count - 1;
    int ratio = (main << 14) / pit;
    /* $27056 uses MULU.W. The pointer may have crossed onto the
       main road before the route bit at +23 has been cleared. */
    int unit = v->pit_lane ? v->unit : v->unit - c->pit_entry;
    unsigned position = (uint16_t)unit * (unsigned)ratio;
    int fraction = ((position & 16383) >> 8) + (int8_t)(v->fraction >> 8);
    return (int16_t)(c->pit_entry + (position >> 14) + (fraction >= 64));
}

/* 2aa96 and 29188. The start line precedes the first scored lap. */
void race_positions(Timing *t, Session *s, const Circuit *c, unsigned laps) {
    int distance[STARTERS];
    int length = c->count - 1, finish = (int)laps * length;
    int halfway = circuit_word(c->road[length / 2].number) & 2047;
    for (unsigned i = 0; i < STARTERS; ++i) {
        const SessionCar *v = &s->cars[i];
        bool pit = (v->car.direction & 32) != 0;
        int unit = pit ? pit_section(v, c) : circuit_word(c->road[v->unit].number) & 2047;
        int lap = (int)t->cars[i].lap - 1;
        if ((v->car.direction & 2) && (pit || unit >= halfway))
            --lap;
        int progress = lap * length + unit;
        distance[i] = progress >= finish ? finish + 1000 - v->place : progress;
        t->order[i] = (uint8_t)i;
    }
    for (int end = STARTERS - 1; end > 0; --end) {
        bool changed = false;
        for (int j = 0; j < end; ++j) {
            uint8_t a = t->order[j], b = t->order[j + 1];
            if (distance[a] > distance[b] ||
                (distance[a] == distance[b] && s->cars[a].fraction >= s->cars[b].fraction))
                continue;
            t->order[j] = b;
            t->order[j + 1] = a;
            changed = true;
        }
        if (!changed)
            break;
    }
    for (unsigned i = 0; i < STARTERS; i++)
        s->cars[t->order[i]].place = (uint8_t)(i * 2);
}

/* 2b800..2b94a. The half-lap marker rearms the line detector. */
void update_car_time(Timing *t, Session *s, const Circuit *c, unsigned laps, Opponent *ai,
                     unsigned i) {
    bool race = s->phase == 3;
    if (race && !s->race_start)
        return;
    SessionCar *v = &s->cars[i];
    /* $2acda..2acea. A retiring car can still pass halfway as
       the marshals move it off the track. */
    if (v->car.status & 0xc0)
        return;
    unsigned flags = (v->pit_lane ? c->pits : c->road)[v->unit].flags_z;
    if (!(flags & 1))
        return;
    if (!(flags & 2)) {
        v->car.direction &= (uint8_t)~2;
        if ((v->flags & 1) || t->cars[i].finished)
            return;
        /* $2b8f8 marks this pass through halfway in the route byte
           (+18), leaving the persistent flags at +5e intact. */
        if (ai)
            ai[i].flags |= 32;
        /* $2b8e8..2b944. At halfway on the leader's final lap,
           cancel outstanding computer pit calls. A driver already
           on the pit road or under player control keeps the call. */
        if (race && t->leader_lap + 1 >= laps && (v->car.drive_flags & 4) &&
            !(v->car.direction & 32) && (int)i != s->player) {
            v->car.drive_flags &= (uint8_t)~4;
            v->car.direction &= (uint8_t)~128;
        }
    } else if (!(v->car.direction & 2) && !(v->flags & 1) && !t->cars[i].finished) {
        v->car.direction |= 2;
        /* $2b874 uses the route bit. At a join the pointer in A6
           can already reference the other road. */
        if (!(v->car.direction & 32)) {
            /* $26dc6 reads the curve-adjusted distance at +1c. */
            int projected = ai && ai[i].span ? ai[i].advance : v->distance;
            cross_line(t, s, c, i, laps, projected);
            return;
        }
        /* 2b89a, 26b58. A pit crossing advances the lap counter
           but cannot produce a personal best. */
        Lap *lap = &t->cars[i];
        if (!v->place)
            t->leader_lap = lap->lap;
        ++lap->lap;
        lap->start = 0xc0000000u;
        if (race && (t->winner || lap->lap > laps)) {
            lap->finished = true;
            /* $26b58 sets the finish bits without calling $26d7a.
               The results table retains the last main-road crossing. */
            v->car.power = 0x888;
            v->flags |= 17;
            if (!(v->car.status & 32) && s->remaining)
                --s->remaining;
        }
    }
}

void update_times(Timing *t, Session *s, const Circuit *c, unsigned laps, Opponent *ai) {
    for (int k = 0; k < STARTERS; k++)
        update_car_time(t, s, c, laps, ai, s->car_order[k]);
}

/* 29c48..29d54. The road order can change after taking the flag. Use
   the saved crossing times and retain the running order for equal deficits. */
void classify_race(Timing *t, Session *s) {
    uint32_t keys[STARTERS];
    for (int i = 0; i < STARTERS; ++i) {
        /* $29ce8 also handles negative entries retained in the table.
           Clamp after adding the deficit so unclassified cars sort last. */
        uint32_t time = finish_value(t->cars + i, t->leader_lap);
        uint32_t key = time > INT32_MAX ? 0x40000000u - time : time;
        keys[i] = key > INT32_MAX ? INT32_MAX : key;
    }
    for (int i = 1; i < STARTERS; ++i) {
        unsigned car = t->order[i];
        int j = i;
        while (j && keys[t->order[j - 1]] > keys[car]) {
            t->order[j] = t->order[j - 1];
            --j;
        }
        t->order[j] = (uint8_t)car;
    }
    for (int i = 0; i < STARTERS; ++i)
        s->cars[t->order[i]].place = (uint8_t)(2 * i);
    t->winner = t->order[0] + 1;
}
