#ifndef F1GP_SERVICE_H
#define F1GP_SERVICE_H

#include "opponents.h"

typedef struct {
    uint32_t stop_time;           /* 3a7a0 */
    uint32_t axle_time, gun_time; /* 3a6fe, 3a702 */
    uint16_t axle, gun;           /* 3a712, 3a714 */
    uint8_t sound_random[5];      /* 257f0 */
    uint8_t gun_sound;
} PitService;

/* $3a772, $3a774 and the last two sprite calls in the cockpit. */
typedef struct {
    int16_t travel, angle;
    int16_t x, y, depth, second_x;
    bool first, second;
} PitSigns;

void advance_pit_signs(PitSigns *signs, const RaceCar *car, const uint8_t *program, int32_t motion);
void advance_stopwatch(PitService *service, const uint8_t *program);

/* Call after pit_route, before moving the car. True while parked. */
bool race_service(Session *s, int index, Opponent *ai, PitService *service, const Circuit *c,
                  Event *event, const uint8_t *p, const Timing *timing, int viewed);
void practice_service(Session *s, int index, Opponent *ai, Practice *practice, const Circuit *c,
                      Event *event, const uint8_t *program, int cockpit);
/* $2b956. Cursor is the byte offset of a car in the Amiga's field. */
void update_wear(Session *s, Opponent ai[STARTERS], const Timing *timing, const Circuit *c,
                 Event *e, const uint8_t *program, uint16_t *cursor,
                 const uint16_t previous[STARTERS]);
#endif
