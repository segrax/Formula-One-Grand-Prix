#ifndef F1GP_REPLAY_H
#define F1GP_REPLAY_H

#include "../cockpit.h"
#include "service.h"
#include "turns.h"
#include "sound.h"
#include "../circuits/scenery.h"

/* Driver selection is independent of the controller and the replay tape. */
typedef enum {
    COCKPIT_VIEW,
    TRACKSIDE_VIEW = 0x80,
    CHASE_VIEW = 0xa0,
    FRONT_VIEW = 0xb0,
    CAR_AHEAD,
    CAR_BEHIND,
    PLAYER_VIEW
} ViewChoice;
typedef struct {
    SessionCar eye; /* BSS $256 */
    unsigned watch, mode;
    uint8_t queued_car, queued_mode; /* $3a6e8 and $3a6ec, slot plus one */
    uint16_t heading;
    int speed, range, distance;
    bool aligned, placed, fixed;
    PassingSound pass;
} Broadcast;

enum { REPLAY_SLOTS = 3, REPLAY_BYTES = 3600 };

typedef struct {
    Session session;
    Event event;
    Practice practice;
    Timing timing;
    Driving driving;
    Opponent opponents[STARTERS];
    PitService service[STARTERS];
    PitSigns signs;
    DriverTurns turns;
    RaceSound sound;
    ViewPosition eye;
    SceneryState scenery;
    uint32_t finish_deadline;
    unsigned finish_poll, controls, ticks_left;
    uint8_t lap, position, runners;
    unsigned lap_ms, best_ms;
    uint16_t wear_cursor; /* $3a77e, byte offset into the car records */
    uint8_t tyre_keys;
    unsigned frame, record, offset;
    uint8_t previous_assists;
    bool pit_view; /* $3a770, road layout at the checkpoint */
    uint8_t viewed; /* source of the single $3a7a0 timer when recorded */
} ReplayState;

typedef struct {
    ReplayState slot[REPLAY_SLOTS], live;
    Broadcast live_view;
    LapDisplay live_display;
    uint8_t live_number, live_speed_delay;
    int16_t live_speed;
    bool live_tachometer, live_watching_other, live_monitor_fast;
    uint8_t live_redraw;
    uint8_t input[REPLAY_BYTES];
    uint32_t interval, next_time;
    unsigned next, count, stride, frame, record, write;
    unsigned read, remaining;
    uint8_t previous_assists;
    bool playing, first_input;
} Replay;

struct GrandPrix;
int viewed_driver(const struct GrandPrix *gp);
void capture_replay_state(ReplayState *p, const struct GrandPrix *gp, const Event *event);
void restore_replay_state(struct GrandPrix *gp, Event *event, const ReplayState *p);
void init_replay(Replay *r, const uint8_t *program);
void record_frame(struct GrandPrix *gp, Event *event);
bool begin_replay(struct GrandPrix *gp, Event *event);
uint8_t replay_switches(const Replay *r, unsigned offset, bool first);
bool replay_frame(struct GrandPrix *gp, Event *event);
bool replay_retirement(struct GrandPrix *gp, Event *event);
void cancel_replay(struct GrandPrix *gp, Event *event);

#endif
