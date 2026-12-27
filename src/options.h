#ifndef F1GP_OPTIONS_H
#define F1GP_OPTIONS_H

#include "menu_internal.h"

enum {
    GAME_DATA = 0x73f40,
    TURNS = 0x83dfa,
    STANDARD,
    SPREAD,
    PRACTICE_MINUTES,
    QUALIFY_MINUTES,
    DISTANCE,
    SEPARATE,
    FAST_WINDOWS,
    ANIMATIONS,
    METRIC,
    ANALOG,
    CALIBRATED,
    DATE_DAYS = 0x83e96,
    DATE_DAY = 0x83e9a,
    DATE_MONTH = 0x83e9b,
    DATE_WEEKDAY = 0x83e9c,
    DATE_YEAR = 0x83e9e
};

void store_word(Byte *p, unsigned value);
void transfer_options(Menus *m, bool save);
int days_per_year(int year);
void internal_clock(Menus *m);
int option_value(int action);
bool change_option(Menus *m, const Button *b);
const Byte *string_entry(const Byte *p, unsigned index);
void draw_option_field(Menus *m, const Button *b);
MenuResult close_options(Menus *m);
MenuResult store_controls(Menus *m);
void abort_calibration(Menus *m);
void draw_calibration(Menus *m);
MenuResult leave_preferences(Menus *m);

#endif
