#ifndef F1GP_MENU_INTERNAL_H
#define F1GP_MENU_INTERNAL_H

/* The page state of the disk 2 menus, shared by menu.c and the pages in
   options.c, setup.c, requester.c, results.c and season_file.c.
   All offsets are file offsets before relocation. */
#include "menu.h"
#include "race/standings.h"

typedef unsigned char Byte;
enum {
    RACE_FROZEN = 0x8901a,
    QUALIFYING_FROZEN = 0x890f8,
    PRACTICE_FROZEN = 0x891e2,
    ABANDON_RACE = 0x89282,
    ABANDON_QUALIFYING = 0x89388,
    RESULT_SHEET = 256 + 26,
    DRIVER_SHEET = 512 + 25,
    TEAM_SHEET = 768 + 25,
    CHAMPIONSHIP = 0x89524,
    DRIVER_TABLE = 0x89814,
    TEAM_TABLE = 0x898f8,
    SEASON_TABLE = 0x899cc,
    RESULTS = 0x89462,
    FINISH_TIMES = 0x896f2,
    FASTEST_LAPS = 0x897d6,
    GRID = 0x88ba6,
    GRID_SCENE = 24,
    GRAND_PRIX = 0x88c8a,
    RACE_AGAIN = 0x88d90,
    RACE_COMPLETED = 0x88e14,
    ABANDON_SEASON = 0x88ec6,
    TRACK_ERROR = 0x88f4a,
    SEASON_COMPLETE = 0x89ab0,
    LANGUAGE = 0x8a8ce,
    LANGUAGE_SCENE = 35,
    STARTUP = 0x87162,
    MAIN_MENU = 0x87216,
    LOAD_SAVE = 0x873ce,
    HELP_OPTIONS = 0x87574,
    GAME_OPTIONS = 0x877cc,
    SELECT_CIRCUIT = 0x88216,
    RACE_OPTIONS = 0x878c2,
    PREFERENCES = 0x87c7a,
    RECALIBRATE = 0x8812c,
    CALIBRATION = 0x881dc,
    WET_RACE = 0x89b6e,
    NOTICE = 0x8a806,
    SET_DATE = 0x87f1c,
    ABOUT_FIRST = 0x8a9b0,
    ABOUT_OTHER = 0x8ab46,
    MAP_LEFT = 0x8843e,
    MAP_RIGHT = 0x8850c,
    EXIT_GAME = 0x88b26,
    CHOOSE_TEAM = 0x885c0,
    CHOOSE_DRIVER = 0x8887a,
    EDIT_TEAM = 0x889fa,
    CONFIRM_DRIVERS = 0x88ab0,
    HELMET_SCENE = 20,
    CHAMPION_SCENE = 34,
    HELMET_BYTES = 57928,
    TRACK_TABLE = 0x74e26,
    SCENE_TABLE = 0x8acd2,
    SMALL_FONT = 0x854fa,
    SMALL_WIDTH = 0x859ba,
    LARGE_FONT = 0x85a56,
    LARGE_WIDTH = 0x86986,
    PANEL = 0x869a2,
    PROGRAM_SIZE = 582992,
    WIDTH = 320,
    HEIGHT = 200
};
typedef struct {
    int left, top, right, bottom;
} Rect;
typedef struct {
    Rect box;
    const Byte *label;
    int neighbour[4];
    int flags, action, variable, id;
} Button;
struct Menus {
    char directory[512];
    Byte program[PROGRAM_SIZE];
    Byte picture[WIDTH * HEIGHT], screen[WIDTH * HEIGHT];
    uint32_t colour[32], picture_colour[32];
    Rect panel_box;
    struct {
        int page, scene;
        bool records, view, records_underlay, edited;
        Rect box;
        Byte picture[WIDTH * HEIGHT];
        uint32_t colour[32];
    } shown;
    Button buttons[20];
    int page, count, focus, scene, track, mode, grid_top, request_page;
    unsigned aids, phase, celebration, crash;
    bool records, view, pressed, grid_exit;
    bool stick_moved, stick_fire, stick_repeat;
    Event event;
    Standings standings;
    int result_choice;
    bool season_review, resume_after_review, repeat_quick, reload_track;
    bool dry_only, wet_setup, track_error;
    struct {
        int step, samples, sum;
        bool released, aborted;
    } calibration;
    struct {
        int number, team;
        unsigned laps;
        uint32_t elapsed;
        bool finished;
    } result[STARTERS];
    Drivers drivers;
    int team;
    Byte helmets[HELMET_BYTES];
    Byte flags[3056];
    Byte *editing, edit_text[24];
    size_t edit_limit, cursor;
    bool cursor_phase;
    unsigned cursor_polls;
};
static inline unsigned word(const Byte *p) {
    return p[0] * 256u + p[1];
}

/* $7c5d4 and $811e0. The insertion cursor glyph and its two inks. */
enum { EDIT_CURSOR = 0x81450 + 0x2abe, CURSOR_INKS = 0x81450 + 0x2aa6 };

/* menu.c */
int relative(const Byte *image, int field);
Rect bounds(const Byte *p);
void plot(Menus *m, int x, int y, unsigned ink);
void panel(Menus *m, Rect r);
int string_pixels(const Menus *m, const Byte *s, bool large);
const Byte *text(Menus *m, const Byte *s, int x, int y, int ink, bool large);
const Byte *track_record(const Menus *m, int i);
void fill(Menus *m, Rect r, int ink);
void centred(Menus *m, const Byte *label, int x, int y, int ink);
void draw_button(Menus *m, const Button *b);
void draw_control(Menus *m, const Button *b, bool focus, int down);
void format_record_date(Byte *buf, unsigned date);
void format_lap_time(Byte *buf, unsigned ms);
bool select_page(Menus *m, int page);
MenuResult show(Menus *m, int page);
MenuResult show_grid(Menus *m);
MenuResult show_map(Menus *m);

#endif
