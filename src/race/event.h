#ifndef F1GP_EVENT_H
#define F1GP_EVENT_H
#include "powertrain.h"
#include <stdint.h>
#include <stdbool.h>

typedef struct {
    uint8_t random[5];
    uint16_t weather[16], team_power[40], max_power;
    uint8_t standings[40][16];
    CarSetup setup[40];
    unsigned laps, minutes, allowed_sessions;
    int track, mode;
    unsigned entries;
    uint8_t grid[40], team[40];
} Event;

int driver_power(Event *e, const uint8_t *program, unsigned driver, unsigned team_index,
                 unsigned player, bool race);
void include_players(Event *e);
void sort_laps(uint8_t order[40], unsigned count, const uint32_t best[40]);
void qualifying_grid(Event *e, const uint8_t *program, const uint32_t best[40],
                     const uint8_t order[40]);
void make_grid(Event *event, const uint8_t *program);
void start_season(Event *event);
void prepare_event(Event *event, const uint8_t *program, int mode, int track, unsigned full_laps);
void select_session(Event *event, const uint8_t *program, int session);
#endif
