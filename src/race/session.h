#ifndef F1GP_SESSION_H
#define F1GP_SESSION_H

#include "event.h"
#include "../circuits/circuit.h"
#include <stdbool.h>

enum { STARTERS = 26, PIT_REQUEST = 32, CHANGE_DRIVER = 64 };
typedef struct {
    RaceCar car;
    uint8_t driver, team, box,
        tyres;     /* Car number has bit 7 set for players. Teams are one-based. */
    uint16_t unit; /* Road or pit record index. */
    int16_t lateral, distance, width, line_offset, line_weight;
    int16_t fraction, elevation, pitch, section, progress;
    uint16_t grip_scale, pace, consistency, variation;
    uint32_t release_time;
    uint8_t place, flags, pit_lane, front_wing;
    uint16_t error_threshold;
    bool pit_surface; /* $3a72a, valid for both physics steps after the merge test */
    bool pit_view;    /* $6af04 exchanges the road streams for the pit camera. */
} SessionCar;

typedef struct {
    SessionCar cars[STARTERS];
    int player; /* Index in cars, or -1 for a spectator. */
    uint8_t phase, assists, human_count, active_limit;
    uint8_t start_state;
    uint16_t start_frames;
    uint32_t start_deadline, hold_time, race_start;
    uint32_t elapsed, duration, elapsed_step, frame_time;
    uint16_t fraction, frame_fraction;
    uint16_t minutes_bcd;
    int16_t origin;
    uint16_t remaining;
    uint16_t engine_stage;
    uint8_t car_order[STARTERS];
    uint8_t entrants[40], count;
    uint16_t turns;
    uint16_t monitor_angle; /* $3a776, qualifying stand monitor */
    uint32_t change_time;
    uint32_t engine_deadline;
} Session;

typedef struct {
    uint16_t sequence;
    uint8_t runs[40];
    uint32_t best[40];
    uint8_t order[40]; /* $745fa. Includes the player bit. */
} Practice;
void order_practice(Practice *practice, const Session *s);
bool monitor_request(const SessionCar *v, uint8_t *keys, bool visible, uint8_t redraw);
void apply_wings(SessionCar *v, const CarSetup *setup, const Circuit *c, const uint8_t *p);
void select_tyres(SessionCar *v, uint8_t *keys, bool qualifying, unsigned used);
void practice_return(Session *s, SessionCar *v, Event *event, unsigned lap);
int practice_entry(Session *s, Event *e, Practice *practice, const Circuit *c, const uint8_t *p,
                   const DriveTables *tables);

/* 0 practice, 1 qualifying, 2 warm-up, 3 race. A race needs a prepared grid. */
bool init_session(Session *s, Event *event, Circuit *circuit, const uint8_t *program,
                  unsigned phase, uint8_t effects[5]);
void update_start(Session *s, Event *event);
void advance_clock(Session *s);
/* One ready analogue sample. The host supplies each axis in 0..255. */
typedef struct {
    uint16_t count, x, y;
} StickReadings;
void sample_stick(StickReadings *pot, uint8_t x, uint8_t y);
unsigned joystick_input(Session *s, int total_x, int total_y, bool fire, const uint8_t *program);
void player_input(Session *s, unsigned controls);
void request_pit_stop(Session *s);
void start_engine(Session *s);
#endif
