#ifndef F1GP_OPPONENTS_H
#define F1GP_OPPONENTS_H

#include "timing.h"

typedef struct Opponent {
    int16_t advance, span;            /* +1c, +16 */
    int16_t turn, correction;         /* +4a, +52 */
    int16_t turn_limit, check_speed;  /* +5a, +5c */
    int16_t acceleration, travel;     /* +72, +76 */
    uint8_t bend, flags;              /* +50, +18 */
    uint8_t outer;                    /* car referenced by +86 */
    uint8_t index;                    /* slot in the field */
    uint32_t wear;                    /* +a0 */
    uint8_t manoeuvre;                /* +65, supplied by the traffic pass */
    int16_t target, gap, ahead_accel; /* +74, +6c, +7a->72 */
    int16_t lane, origin;
    uint8_t paired, starting, in_traffic, ahead;
    int16_t steering_blend; /* +8e */
    uint8_t mode, close_behind, start_state, practice;
    uint8_t speed_saved, qualifying;
    uint32_t elapsed;
    uint32_t speed_squared; /* +68, before contact impulses */
} Opponent;

/* $2a592 and $2a680 form pairs at grid setup, before the first replay
   checkpoint. A slot entering traffic later needs the same defaults. */
static inline void init_traffic_slot(const Session *s, Opponent *a, int id) {
    const SessionCar *v = &s->cars[id];
    a->index = (uint8_t)id;
    a->starting = s->phase == 3 ? 128 : 0;
    a->paired = s->phase == 3 ? (uint8_t)(id ^ 1) : STARTERS;
    a->outer = STARTERS;
    if (s->phase != 3 && v->pit_lane) {
        a->lane = (v->car.status & 128) ? 40 : 32;
        a->flags = 128;
    }
}

/* BSS $456. Each completed 32-section sector has one marshal post. */
typedef struct {
    uint8_t position, colour;
    int16_t offset;
} Marshal;

typedef struct {
    Marshal post[ROAD_LIMIT / 32];
    uint16_t sector, driver;
} MarshalFlags;

void check_marshal_flags(MarshalFlags *flags, const Session *s, int count);
void celebration_flag(MarshalFlags *flags, const Session *s, const Timing *timing, const Circuit *c,
                      uint8_t *random, const uint8_t *program);
void signal_incident(MarshalFlags *flags, const SessionCar *v, const Circuit *c, bool finish);
bool update_flagged_traffic(Session *s, Opponent opponents[STARTERS], const Circuit *c,
                            const Timing *timing, MarshalFlags *flags);

void check_recovery(SessionCar *v, const Opponent *a, const RoadUnit *r);
void active_driver_recovery(SessionCar *v, bool race, uint32_t elapsed, const uint8_t *program);
void project_field(Session *display, const Session *s, const Opponent ai[STARTERS],
                   const Circuit *c, const DriveTables *tables);
int bend_speed(const SessionCar *v, const Circuit *c, int bend, int *slide_factor);
void update_player_motion(SessionCar *v, Opponent *ai, const Circuit *c, Event *e, int speed,
                          int shift);

/* Main-road racing line and full-physics recovery. Return the wall
   impact magnitude used by the sound and debris routines. */
struct RaceSound;
typedef struct {
    struct RaceSound *sound;
    void *context;
    void (*wall_impact)(void *context, SessionCar *v, const uint8_t *program, int magnitude,
                        Event *event);
    bool active_driver; /* $3a74c remains set during the run down. */
} OpponentEffects;

int update_opponent_with_effects(SessionCar *v, Opponent *ai, const Circuit *c,
                                 const DriveTables *tables, Event *event, const uint8_t *program,
                                 const OpponentEffects *effects);
int update_opponent_with_sound(SessionCar *v, Opponent *ai, const Circuit *c,
                               const DriveTables *tables, Event *event, const uint8_t *program,
                               struct RaceSound *sound);
int update_opponent(SessionCar *v, Opponent *ai, const Circuit *c, const DriveTables *tables,
                    Event *event, const uint8_t *program);
int update_pit_opponent(SessionCar *v, Opponent *ai, const Circuit *c, const DriveTables *tables,
                        Event *event, const uint8_t *program);
void update_traffic(Session *s, Opponent opponents[STARTERS], const Circuit *c,
                    const Timing *timing);
bool sort_traffic(Session *s);
void switch_to_full_physics(SessionCar *v, Opponent *ai, const DriveTables *tables);
void take_control(SessionCar *v, Opponent *ai, const Circuit *c, const DriveTables *tables);
/* $2acee. Check the cars that have already moved, before changing roads. */
void check_slipstream(Session *s, int index, const Circuit *c);
#endif
