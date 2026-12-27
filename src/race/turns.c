#include "turns.h"

/* $3aa18. Search forwards in grid order, including the present player
   only if they are the last human driver still racing. */
static int next_slot(const Session *s) {
    if (s->player < 0)
        return -1;
    for (int i = 1; i <= STARTERS; ++i) {
        int slot = (s->player + i) % STARTERS;
        const SessionCar *v = &s->cars[slot];
        if ((v->driver & 128) && !(v->car.status & 32))
            return slot;
    }
    return -1;
}

/* $29d56, $3ab22. Subtract turns already taken by drivers still racing. */
static void schedule_turn(DriverTurns *turns, Session *s, const Circuit *c, const Event *e,
                          unsigned leader_lap) {
    unsigned players = 0, used = 0;
    for (int i = 0; i < STARTERS; ++i) {
        const SessionCar *v = &s->cars[i];
        if ((v->driver & 128) && !(v->car.status & 32)) {
            ++players;
            used += turns->count[i];
        }
    }
    /* $29da0 and $29da6 persist these totals in the session clock.
       Retired drivers no longer contribute their completed turns. */
    s->human_count = (uint8_t)players;
    turns->qualifying_turns = (uint16_t)used;
    unsigned total = (uint8_t)(e->laps - leader_lap) * (uint16_t)(c->setting >> 8) >> 2;
    if (total > 32767)
        total = 32767;
    unsigned remaining = players * (s->turns ? s->turns : 1);
    remaining = remaining > used ? remaining - used : 1;
    unsigned interval = total / remaining * 1024;
    if (interval < 0x798d)
        interval = 0x798d;
    s->change_time = s->elapsed + (players <= 1 || remaining <= 1 ? 86400000 : interval - 0x6605);
    turns->phase = 0;
}

/* $3b0e0 and $3b114. The countdown is shown before subtracting
   the integer part of the circuit's clock increment. */
static void warning(DriverTurns *turns, const uint8_t *p) {
    turns->flash += (uint16_t)((circuit_word(p + 0x3a97e) * circuit_word(p + 0x34394)) >> 16);
    turns->message = (turns->flash & 128) ? 12 : 10;
}

static void count_down(DriverTurns *turns, const Session *s) {
    turns->seconds = (uint8_t)(turns->countdown / 1000);
    turns->countdown -= s->elapsed_step >> 16;
}

/* $3b15c. The departing driver continues under computer control. */
static void release_driver(DriverTurns *turns, Session *s, Event *e, const uint8_t *p) {
    if (s->player < 0)
        return;
    SessionCar *v = &s->cars[s->player];
    v->car.transmission |= COMPUTER_CONTROL;
    ++turns->count[s->player];
    turns->outgoing = v->driver;
    s->player = -1;
    v->car.power = (int16_t)driver_power(e, p, v->driver, v->team - 1, 0, true);
    turns->message = 10;
}

/* $3aa94. Timed sessions rotate through the entry list, not grid slots. */
static uint8_t next_entry(const Session *s) {
    if (s->player < 0)
        return 0;
    uint8_t current = s->cars[s->player].driver;
    for (int i = 0; i < s->count; ++i) {
        if (s->entrants[i] != current)
            continue;
        for (int j = 1; j <= s->count; ++j) {
            uint8_t driver = s->entrants[(i + j) % s->count];
            if (driver & 128)
                return driver;
        }
    }
    return 0;
}

/* $3b02a. The new driver takes over the outgoing driver's car record
   and starts at the appropriate team stand. */
static void change_practice_driver(DriverTurns *turns, Session *s, Opponent *ai, Timing *timing,
                                   const Circuit *c, Event *e, const DriveTables *tables,
                                   const uint8_t *p, Practice *practice) {
    int index = s->player;
    if (index < 0 || !turns->driver)
        return;
    /* $29710, $29770. Drivers keep their assigned stand while on track. */
    unsigned occupied = 0;
    for (int i = 0; i < STARTERS; ++i)
        if (i != index && !(s->cars[i].car.status & 128))
            occupied |= 1u << s->cars[i].box;
    SessionCar *v = &s->cars[index];
    unsigned old = (v->driver & 63) - 1;
    /* $2a542 looks up the slot itself in the physical order. */
    SessionCar outgoing = *v;
    if (!place_in_box(s, v, turns->driver, e, c, p, tables, turns->driver, occupied)) {
        *v = outgoing;
        return;
    }
    ai[index] = (Opponent){.lane = 32};
    take_control(v, &ai[index], c, tables);
    practice->runs[old] &= 127;
    unsigned driver = (turns->driver & 63) - 1;
    practice->runs[driver] |= 128;
    /* $2a316 loads the returning driver's previous best into +ae. */
    uint32_t best = practice->best[driver];
    timing->cars[index] = (Lap){.best = best && best < 0x20000000 ? best : INT32_MAX};
    s->engine_stage = 0;
    turns->view = index;
}

/* $3aea4..$3b028. Q is edge triggered. A scheduled driver change
   flashes the warning first and then waits half a second. */
static void practice_turn(DriverTurns *turns, Session *s, Opponent *ai, Timing *timing,
                          const Circuit *c, Event *e, const DriveTables *tables, const uint8_t *p,
                          unsigned controls, Practice *practice) {
    bool due = s->change_time && s->change_time <= s->elapsed;
    if (!turns->phase) {
        /* $3aeb6..3af66. Only a scheduled change requires two humans.
           Q and retirement can send a lone player back to their own stand.
           An expired timer bypasses the Q latch altogether. */
        bool pressed = false;
        if (due) {
            if (s->human_count < 2) {
                s->change_time = s->elapsed + 86400000;
                return;
            }
        } else {
            bool key = (controls & CHANGE_DRIVER) != 0;
            pressed = key && !turns->pressed;
            turns->pressed = key;
            if (pressed)
                turns->alternate = !turns->alternate;
            if (!pressed && (s->player < 0 || !(s->cars[s->player].car.status & 0xc0)))
                return;
        }
        turns->driver = next_entry(s);
        if (!turns->driver)
            return;
        if (due || !pressed) {
            s->change_time = s->elapsed + (due ? 15000 : 2000);
            turns->phase = 1;
            return;
        }
    } else {
        warning(turns, p);
        if (!due)
            return;
        if (turns->phase == 1) {
            turns->phase = 2;
            s->change_time = s->elapsed + 500;
            return;
        }
    }
    change_practice_driver(turns, s, ai, timing, c, e, tables, p, practice);
    ++turns->qualifying_turns; /* $3af14 and the timer both reach $3b014. */
    s->change_time = 0;
    turns->phase = 0;
}

/* $3ac14..$3ae90. Five seconds of computer driving on either side of
   the camera change separate the two player countdowns. */
void update_turns(DriverTurns *turns, Session *s, Opponent ai[STARTERS], Timing *timing,
                  const Circuit *c, Event *e, const DriveTables *tables, const uint8_t *p,
                  unsigned controls, Practice *practice) {
    turns->message = 0;
    if (s->phase != 3) {
        practice_turn(turns, s, ai, timing, c, e, tables, p, controls, practice);
        return;
    }
    bool due = s->change_time && s->change_time <= s->elapsed;
    switch (turns->phase) {
    case 0: {
        if (s->player >= 0 && !turns->spectator)
            turns->view = s->player;
        /* $3ac6c. A missing active driver also starts the search. */
        if (!due && (turns->spectator ||
                     (s->player >= 0 && !(s->cars[s->player].car.status & 0xc0))))
            return;
        int next = next_slot(s);
        /* $3aa68 stores the driver byte and pointer even on a wrap to
           the last human. A failed search leaves both fields intact. */
        if (next >= 0) {
            turns->next = next;
            turns->driver = s->cars[next].driver;
        }
        if (next < 0 || next == s->player) {
            if (next < 0 || !due) {
                turns->spectator = true;
                for (int i = 0; i < STARTERS; ++i)
                    if (!s->cars[i].place)
                        turns->view = i;
            }
            s->change_time = s->elapsed + 86400000;
            return;
        }
        turns->phase = due ? 1 : 4;
        s->change_time = s->elapsed + (due ? 15000 : 2000);
        break;
    }
    case 1:
        warning(turns, p);
        if (due) {
            turns->message = 12;
            turns->countdown = 5999;
            s->change_time = s->elapsed + 5000;
            turns->phase = 3;
        }
        break;
    case 2:
    case 3:
        count_down(turns, s);
        if (due) {
            release_driver(turns, s, e, p);
            s->change_time = s->elapsed + 5000;
            turns->phase = 4;
        }
        break;
    case 4:
        if (due) {
            s->change_time = s->elapsed + 500;
            turns->phase = 5;
        }
        break;
    case 5:
        if (due) {
            turns->view = turns->next;
            s->change_time = s->elapsed + 5000;
            turns->phase = 6;
        }
        break;
    case 6:
        if (due) {
            turns->countdown = 5999;
            s->change_time = s->elapsed + 5000;
            turns->phase = 7;
        }
        break;
    case 7:
        count_down(turns, s);
        if (due) {
            int index = turns->next;
            SessionCar *v = &s->cars[index];
            s->player = index;
            turns->outgoing = 0;
            turns->phase = 0;
            if (v->car.status & 32) {
                update_turns(turns, s, ai, timing, c, e, tables, p, controls, practice);
                return;
            }
            v->car.power = (int16_t)driver_power(e, p, v->driver, v->team - 1, v->driver, true);
            take_control(v, ai + index, c, tables);
            turns->message = 11;
            schedule_turn(turns, s, c, e, timing->leader_lap);
        }
        break;
    }
}
