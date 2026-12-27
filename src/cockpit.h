#ifndef F1GP_COCKPIT_H
#define F1GP_COCKPIT_H

#include "race/powertrain.h"
#include "race/service.h"
#include "race/turns.h"
#include <stdbool.h>
#include <stddef.h>

typedef struct {
    uint32_t until, fastest_until; /* $3a6fa and $3a6f2 */
    uint32_t last, best, fastest;
    uint8_t driver, fastest_driver, winner;
    uint8_t final_notice; /* The Amiga draws a panel before clearing its timer. */
} LapDisplay;

typedef struct Cockpit {
    uint32_t colour[16];
    bool kilometres, race, monitor_fast;
    uint8_t assists, available_assists, lap, position, number, laps, runners, level;
    unsigned lap_ms, best_ms;
    uint8_t sheet[200][320], digits[11][8];
    uint8_t decimal[8], brackets[2][8];
    uint8_t skyline[8][512];
    uint8_t tachometer[0x39408 - 0x375b8];
    uint8_t instruments[0x685e8 - 0x6839c];
    uint8_t names[40][24], font[95][8], messages[0x2dce3 - 0x2dbeb];
    uint8_t monitor_labels[0x2dbeb - 0x2db94], monitor_title[48];
    uint8_t panels[9][4];
    uint16_t rpm_scale, timer_step;
    LapDisplay lap_display;
    uint8_t opposition, speed_delay;
    int16_t indicated_speed;
    bool tachometer_active, watching_other;
    uint8_t redraw; /* $3a73e, one bit for each screen still to paint */
} Cockpit;

/* Copies all required data from the data/f1gp file. */
bool load_cockpit(Cockpit *cockpit, const uint8_t *program, size_t length);
bool load_horizon(Cockpit *cockpit, const char *track_file);
void draw_backdrop(const Cockpit *c, int horizon, uint16_t heading, bool hide_horizon,
                   bool grey_ground, uint32_t *pixels);
void draw_start_lights(const Cockpit *c, unsigned stage, unsigned lamps, uint32_t *pixels);
/* Overlay the instruments on a 320 x 200 array of 0x00RRGGBB pixels. */
void draw_cockpit(const Cockpit *cockpit, const RaceCar *car, uint32_t *pixels);
void update_instruments(Cockpit *c, const RaceCar *car, bool selecting_tyres);
void reset_instruments(Cockpit *c, const RaceCar *car, bool selecting_tyres);
void refresh_view(Cockpit *c, const RaceCar *cockpit_car, bool selecting_tyres);
void update_lap_display(Cockpit *c, const Session *s, const Timing *before, const Timing *after,
                        int viewed, bool external);
void draw_lap_messages(const Cockpit *c, const Session *s, const DriverTurns *turns,
                      uint32_t *pixels, bool external);
void draw_gear_indicator(const Cockpit *c, const SessionCar *v, const Circuit *track,
                         const Event *event, int speed, uint32_t *pixels);
static inline void draw_suggested_gear(const Cockpit *c, const SessionCar *v, const Circuit *track,
                                       const Event *event, unsigned bend, uint32_t *pixels) {
    if ((c->assists & 32) && bend < 64)
        draw_gear_indicator(c, v, track, event, bend_speed(v, track, (int)bend, NULL), pixels);
}
void draw_external_display(const Cockpit *c, const Session *s, uint32_t *pixels);
void draw_replay_symbol(const Cockpit *c, uint32_t *pixels);
void draw_external_messages(const Cockpit *c, const Session *s, const DriverTurns *turns,
                            uint32_t *pixels);
void draw_scenery_setting(const Cockpit *c, unsigned less, uint32_t *pixels);
void draw_pause(const Cockpit *c, uint32_t *pixels, bool monitor);
void draw_session_end(const Cockpit *c, const Session *s, uint32_t *pixels);
void advance_pit_monitor(Session *s, int viewed, const uint8_t *program);
bool view_monitor_visible(const Session *s, int viewed);
bool pit_monitor_visible(const Session *s);
bool pit_monitor_position(const Session *s, const uint8_t *program, int *x, int *depth);
void draw_pit_monitor(const Cockpit *c, const Session *s, const Practice *practice,
                      uint32_t *pixels);
void draw_pit_display(const Cockpit *cockpit, const Session *s, const PitService *service,
                      uint32_t *pixels);
void update_messages(const Session *s, DriverTurns *turns, const PitService *service, int viewed,
                     LapDisplay *lcd);
void draw_messages(const Cockpit *c, const Session *s, const DriverTurns *turns, uint32_t *pixels);

#endif
