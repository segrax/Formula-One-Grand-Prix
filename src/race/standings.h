#ifndef F1GP_STANDINGS_H
#define F1GP_STANDINGS_H

#include "timing.h"
#include "../frontend/drivers.h"

typedef struct {
    /* $73f40 + $30..$e3. Index points by driver or team, orders by
       place. Bit 15 marks a shared position with the preceding entry. */
    uint16_t driver_points[40], team_points[20];
    uint8_t driver_order[40], team_order[20];
    /* The current round uses one-based car numbers from the finish list.
       Driver points are in finishing order, team points in team order. */
    uint8_t round_driver[STARTERS], round_points[STARTERS];
    uint8_t round_team_order[20], round_team_points[20];
} Standings;

void record_round(Event *e, const Session *s, const Timing *t);
void calculate_standings(Standings *out, const Event *e, const Drivers *drivers,
                         const uint8_t *program);

#endif
