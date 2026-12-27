#ifndef GRAND_PRIX_MENU_H
#define GRAND_PRIX_MENU_H
#include <stdint.h>
#include <stdio.h>
#include <stdbool.h>
#include "frontend/drivers.h"
#include "race/event.h"
#include "race/timing.h"

typedef struct Menus Menus;
typedef struct {
    int practice_minutes, qualifying_minutes, distance_percent;
    int turns, opposition, spread;
    bool separate_setups, kilometres, animations, fast_windows;
    int year, month, day;
} GameOptions;
GameOptions menu_options(const Menus *menus);
typedef enum { LEFT, RIGHT, UP, DOWN, FIRE, BACK } MenuInput;
typedef enum {
    MENU_ACTIVE,
    QUIT_GAME,
    QUICK_RACE,
    PRACTICE,
    SINGLE_RACE,
    SEASON,
    BEGIN_SESSION,
    RESUME_SESSION,
    ACCELERATED_TIME,
    FILE_ACTION,
    CONFIGURE,
    LEAVE_GRID,
    MENU_ERROR
} MenuResult;
MenuResult configure_joystick(Menus *m, bool available);
bool calibrating(const Menus *m);
bool calibration_sample(Menus *m, uint8_t x, uint8_t y, bool fire);
void inherit_local_settings(Menus *to, const Menus *from);

typedef enum {
    NO_GROUP,
    LAP_RECORDS,
    NAMES,
    CAR_SETUPS,
    SINGLE_SETUP,
    SEASON_GAME,
    LIVE_GAME
} FileGroup;
/* Disk 2 requester at $7bfc0. The host supplies the directory entries. */
typedef struct {
    unsigned char kind;
    char name[109];
} FileEntry;
typedef struct {
    FileEntry entries[64];
    unsigned count, page, scanned;
    int focus;
    char path[256], name[109], drives[4][12];
    bool filter, editing, pressed;
    size_t cursor;
} FileRequester;
void list_file(FileRequester *r, FileGroup group, const char *name, bool directory, uint32_t size);
void sort_files(FileRequester *r);
void requester_filter(FileRequester *r, bool filter);
unsigned menu_rate(const Menus *m);
unsigned menu_panel_fields(const Menus *m, unsigned frame);
void requester_background(Menus *m, uint32_t *pixels);
void requester_loaded(Menus *m, const Menus *caller);
bool requester_caller(Menus *m, uint32_t *pixels, bool closing, unsigned frame);
unsigned requester_caller_fields(const Menus *m, bool closing, unsigned frame);
unsigned requester_fields(const Menus *m, bool closing, bool edited, unsigned frame);
unsigned requester_delay(const Menus *m, bool closing, bool edited, unsigned frame);
bool requester_transition(Menus *m, uint32_t *pixels, const uint32_t *underlay,
                          bool closing, unsigned frame);
void draw_requester(Menus *m, const FileRequester *r, uint32_t *pixels);
int requester_button(const Menus *m, int x, int y);
bool requester_joystick(Menus *m, const FileRequester *r, unsigned controls, MenuInput *key);
void requester_character(const Menus *m, FileRequester *r, unsigned ch);
void requester_edit_point(const Menus *m, FileRequester *r, int x);
void requester_scroll(const Menus *m, FileRequester *r, int y);
void requester_page(FileRequester *r);
void requester_move(const Menus *m, FileRequester *r, MenuInput key);
FileGroup file_group(const Menus *m);
bool saving_file(const Menus *m);
bool menu_transfer(Menus *m, FILE *stream);
void menu_file_closed(Menus *m);
bool transfer_data(FILE *stream, bool save, FileGroup group, Drivers *drivers, unsigned char *game);
void draw_positions(Menus *m, const Session *s, const Timing *t, const Practice *practice,
                    uint32_t *pixels);
void finish_qualifying(Menus *m, const Practice *practice);
bool open_setup(Menus *m, unsigned driver);
bool setup_slider(Menus *m, int x, int y);
bool setup_active(const Menus *m);
bool leave_session(Menus *m);
bool freeze_session(Menus *m);
unsigned take_celebration(Menus *m);
bool show_results(Menus *m, const Session *s, const Timing *timing);
unsigned toggle_aid(Menus *m, unsigned n);
MenuResult circuit_ready(Menus *m, unsigned laps);
MenuResult circuit_error(Menus *m);
const char *track_save_warning(const Menus *m);
void menu_track_options(Menus *m, unsigned options);
Event *menu_event(Menus *m);
unsigned menu_phase(const Menus *m);
const uint8_t *menu_program(const Menus *m, size_t *length);
Menus *open_language_menu(const char *directory);
Menus *open_menus(const char *directory);
void close_menus(Menus *menus);
void draw_menu(Menus *menus, uint32_t *pixels);
bool menu_transition(Menus *menus, uint32_t *pixels, unsigned frame);
bool menu_open_session(Menus *menus, uint32_t *pixels);
bool menu_grid_exit(Menus *menus, uint32_t *pixels, unsigned frame);
bool close_qualifying_grid(Menus *menus);
bool menu_champion(const Menus *menus);
unsigned menu_panel_delay(const Menus *menus, unsigned frame);
MenuResult menu_input(Menus *menus, MenuInput key);
/* Poll the digital racing controls every five vertical blanks. */
bool menu_joystick(Menus *m, unsigned controls, MenuInput *key);
bool menu_point(Menus *menus, int x, int y);
bool menu_mouse_repeat(const Menus *menus, int x, int y);
bool menu_editing(const Menus *menus);
bool menu_edit_point(Menus *menus, int x, int y);
bool menu_cursor_poll(Menus *menus);
void menu_character(Menus *menus, unsigned ch);
const Drivers *menu_drivers(const Menus *menus);
int selected_circuit(const Menus *menus);
unsigned driving_aids(const Menus *menus);
#endif
