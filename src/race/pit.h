#ifndef F1GP_PIT_H
#define F1GP_PIT_H
#include "opponents.h"

/* $28896. Reference the team's stand while retaining the car's road unit. */
static inline int pit_line_shift(const Circuit *c, const SessionCar *v) {
    int number = circuit_word(c->pits[v->unit].number) & 2047;
    int unit = number + 3 * (9 - v->box);
    if (unit < c->box_start + 10)
        unit = c->box_start + 10;
    if (unit > c->box_end - 10)
        unit = c->box_end - 10;
    return unit - number;
}

int alternate_road_unit(const Circuit *c, const SessionCar *v);
void enter_pit_lane(SessionCar *v, Opponent *ai, const Circuit *c);
/* Run before motion. True once the car has stopped at its own stand. */
bool pit_route(SessionCar *v, Opponent *ai, const Circuit *c, const DriveTables *tables,
               uint32_t elapsed);

#endif
