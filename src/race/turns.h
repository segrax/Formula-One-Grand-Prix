#ifndef F1GP_TURNS_H
#define F1GP_TURNS_H

#include "opponents.h"

typedef struct {
    int view, next;          /* current and incoming car slots */
    unsigned phase;          /* 3a7bc */
    uint32_t countdown;      /* 3a78c */
    uint16_t flash;          /* 3a81e */
    uint8_t count[STARTERS]; /* car +bd */
    uint8_t driver, message, seconds;
    bool spectator, pressed, alternate;
    uint32_t retired_mask, retirement_until; /* +5e bit 1, 3a798 */
    uint32_t view_until;                     /* 3a6f6 */
    uint8_t warning_slot, last_driver;
    bool pit_clock;
    uint32_t retirement_time;  /* 3a7a4 */
    uint8_t retired_car;       /* 3a744, slot plus one */
    uint8_t outgoing;          /* 3a7ba while 3a74c is null */
    uint16_t qualifying_turns; /* $3a7b8. In races, turns used by surviving drivers. */
} DriverTurns;

bool place_in_box(Session *s, SessionCar *v, uint8_t driver, Event *e, const Circuit *c,
                  const uint8_t *p, const DriveTables *tables, unsigned player, unsigned occupied);

void update_turns(DriverTurns *turns, Session *s, Opponent ai[STARTERS], Timing *timing,
                  const Circuit *c, Event *e, const DriveTables *tables, const uint8_t *program,
                  unsigned controls, Practice *practice);
#endif
