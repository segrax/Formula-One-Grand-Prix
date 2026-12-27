#ifndef F1GP_LAUNCHER_H
#define F1GP_LAUNCHER_H
#include <stdbool.h>
#include <stdint.h>
#include "frontend/frontend.h"
#include "menu.h"
#include "circuits/view.h"
#include "circuits/mirrors.h"
#include "cockpit.h"
#include "race/driving.h"
#include "race/opponents.h"
#include "race/timing.h"
#include "race/sound.h"

#include "race/replay.h"

typedef struct GrandPrix {
    Frontend *intro;
    Menus *menus;
    Circuit circuit;
    Session session;
    Practice practice;
    Timing timing;
    RaceSound sound;
    Replay replay;
    uint32_t finish_deadline;
    unsigned finish_poll;
    bool accelerating, monitor_fast, racing_line, pit_view;
    bool digital_joystick; /* $3a7d8 bit 5 clear */
    Cockpit cockpit;
    DriveTables tables;
    Driving driving;
    Opponent opponents[STARTERS];
    PitService service[STARTERS];
    PitSigns signs;
    DriverTurns turns;
    unsigned controls;
    uint16_t wear_cursor; /* $3a77e, byte offset into the car records */
    uint8_t tyre_keys;
    bool stand_advance; /* $3bfaa, after movement and before the keyboard */
    uint8_t camera_keys; /* BSS $23e, one command byte per display pass */
    Camera camera;
    Broadcast broadcast;
    RoadView road;
    ViewPosition eye;
    SceneryState scenery;
    bool in_session;
    unsigned refresh_rate, frame_index, ticks_left;
    uint32_t pixels[320 * 200];
    /* Live display held during playback, outside the Amiga save data. */
    uint32_t live_picture[320 * 200];
    const char *error;
} GrandPrix;

bool transfer_game(GrandPrix *gp, FILE *stream, bool save);
void draw_session(GrandPrix *gp);
void restore_camera(GrandPrix *gp);
void resume_camera(GrandPrix *gp);
void resume_paused_view(GrandPrix *gp);
void mute_session(GrandPrix *gp, bool muted);
void pause_session_sound(GrandPrix *gp, bool paused);
bool select_view(GrandPrix *gp, ViewChoice choice);
void update_camera_target(GrandPrix *gp, uint32_t elapsed);
void dispatch_views(GrandPrix *gp, uint32_t elapsed, bool handover, bool retirement);
bool camera_input(GrandPrix *gp, uint32_t elapsed);
bool external_camera(GrandPrix *gp, const SessionCar *v, const uint8_t *p);
void sync_racing_line(GrandPrix *gp);
bool begin_session(GrandPrix *gp);
void init_field(GrandPrix *gp, const Event *e, const uint8_t *program);
bool practice_step(GrandPrix *gp, const uint8_t *program, Event *event);
void race_step(GrandPrix *gp, const uint8_t *program, Event *event);
bool session_field(GrandPrix *gp, bool *completed);
bool finish_session(GrandPrix *gp);
bool session_tick(GrandPrix *gp);
bool launch(GrandPrix *gp);
bool run_frontend(GrandPrix *gp, bool click);
void unload_game(GrandPrix *gp);
bool load_selected_track(GrandPrix *gp);
#endif
