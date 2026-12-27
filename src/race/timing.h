#ifndef F1GP_TIMING_H
#define F1GP_TIMING_H
#include "session.h"

typedef struct {
    unsigned lap;
    uint32_t start, last, best, elapsed;
    bool finished;
} Lap;

typedef struct {
    Lap cars[STARTERS];
    uint8_t order[STARTERS], fastest[STARTERS];
    unsigned winner, leader_lap;
    uint8_t position_tick;
} Timing;

/* $29c6a..$29cc6. The result table uses the leader's actual distance,
   even if every car retired. A negative value counts laps behind. */
static inline uint32_t finish_value(const Lap *lap, unsigned leader) {
    if (lap->lap <= (leader * 0x3999u >> 14))
        return 0x80000000u;
    if (lap->lap <= leader)
        return lap->lap - (leader + 1);
    return lap->elapsed;
}

void pit_call(Session *s, SessionCar *v, const Circuit *c, unsigned lap, unsigned laps);
int pit_section(const SessionCar *v, const Circuit *c);
void race_positions(Timing *t, Session *s, const Circuit *c, unsigned laps);
void classify_race(Timing *t, Session *s);
void init_timing(Timing *timing);
struct Opponent;
void update_car_time(Timing *timing, Session *s, const Circuit *c, unsigned laps,
                     struct Opponent *ai, unsigned i);
void update_times(Timing *timing, Session *s, const Circuit *c, unsigned laps, struct Opponent *ai);
#endif
