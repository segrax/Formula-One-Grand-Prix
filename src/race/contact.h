#ifndef F1GP_CONTACT_H
#define F1GP_CONTACT_H

#include "driving.h"
#include "debris.h"
#include "opponents.h"

typedef struct {
    int16_t magnitude, remaining;
    int16_t end[2], spin[2];
} Contact;

typedef struct {
    Debris *debris;
    uint8_t *random;
    int viewed;
    bool crash;
} ContactEffects;

void damage_effects(ContactEffects *fx, const Session *s, const SessionCar *v, int magnitude,
                    const uint8_t *program);
void advance_debris(Debris *d, Session *s, const uint8_t *program);
bool cars_overlap(const RaceCar *a, const RaceCar *b, const DriveTables *tables);
bool resolve_contact(RaceCar *a, RaceCar *b, uint16_t previous_a, uint16_t previous_b,
                     const DriveTables *tables, const uint8_t *program, Contact *hit);
void contact_progress(SessionCar *v, const Session *s, const Circuit *c);
/* After a wall impact, before testing the camera or sound state. */
void request_repairs(SessionCar *v, const Session *s, unsigned leader_lap, unsigned laps);
/* $2aedc. After both player physics steps and the target speed update. */
void player_recovery(Session *s, const Circuit *c, const uint8_t *program);
unsigned car_contacts(Session *s, Opponent ai[STARTERS], const Circuit *c,
                      const DriveTables *tables, const uint8_t *program,
                      const uint16_t previous_heading[STARTERS], bool allow_stop,
                      ContactEffects *fx);
void retirement_controls(SessionCar *v, const RoadUnit *road, const DriveTables *tables,
                         const uint8_t *program, uint32_t elapsed, int timestep, bool race);
/* True when the retirement pass handled the car instead of normal driving. */
bool retire_car(Session *s, int index, Timing *timing, const Circuit *c, const DriveTables *tables,
                const uint8_t *program, Event *event, Driving *player, Opponent *ai,
                struct RaceSound *sound);

#endif
