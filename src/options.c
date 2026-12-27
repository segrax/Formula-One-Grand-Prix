/* Game options, preferences, date and joystick calibration pages of the
   disk 2 menus. Addresses refer to the disk 2 executable. */
#include "options.h"
#include "results.h"
#include <stdio.h>
#include <string.h>
#include <time.h>

void store_word(Byte *p, unsigned value) {
    p[0] = (Byte)(value >> 8);
    p[1] = (Byte)value;
}

/* 77a2c..77a74 and 77a9a..77ae8. The dialog edits temporary bytes,
   which are widened back into the game's signed words on return. */
void transfer_options(Menus *m, bool save) {
    static const struct {
        int field, offset;
    } pairs[] = {{TURNS, 0x104},           {METRIC, 0x118},   {PRACTICE_MINUTES, 0x116},
                 {QUALIFY_MINUTES, 0x114}, {DISTANCE, 0x112}, {SEPARATE, 0x2f8},
                 {STANDARD, 0x10c},        {SPREAD, 0x110}};
    for (size_t i = 0; i < sizeof pairs / sizeof pairs[0]; i++) {
        Byte *value = m->program + pairs[i].field;
        Byte *field = m->program + GAME_DATA + pairs[i].offset;
        if (save)
            store_word(field, (uint16_t)(int8_t)*value);
        else if (pairs[i].field == METRIC || pairs[i].field == SEPARATE)
            *value = field[0] & 128 ? 255 : 0;
        else
            *value = field[1];
    }
}

GameOptions menu_options(const Menus *m) {
    const Byte *p = m->program;
    return (GameOptions){.practice_minutes = p[PRACTICE_MINUTES],
                         .qualifying_minutes = p[QUALIFY_MINUTES],
                         .distance_percent = p[DISTANCE],
                         .turns = p[TURNS],
                         .opposition = p[STANDARD],
                         .spread = p[SPREAD],
                         .separate_setups = p[SEPARATE] != 0,
                         .kilometres = p[METRIC] != 0,
                         .animations = p[ANIMATIONS] != 0,
                         .fast_windows = p[FAST_WINDOWS] != 0,
                         .year = (int)word(p + DATE_YEAR),
                         .month = 1 + p[DATE_MONTH],
                         .day = 1 + p[DATE_DAY]};
}

/* 76fd0..7708c. Amiga days start on Sunday 1 January 1978.
   Preserve the program's century rule, which omits 29 February 2000. */
int days_per_year(int year) {
    return 365 + (year % 4 == 0 && year % 100 != 0);
}
static int days_per_month(const Menus *m, int year, int month) {
    return month == 1 ? days_per_year(year) - 337 : m->program[0x8474e + month];
}
static int calendar_days(const Menus *m, int year, int month, int day) {
    for (int i = 0; i < month; i++)
        day += days_per_month(m, year, i);
    for (int i = 1978; i < year; i++)
        day += days_per_year(i);
    return day;
}
static void store_date(Menus *m, int days) {
    store_word(m->program + DATE_DAYS, (unsigned)days >> 16);
    store_word(m->program + DATE_DAYS + 2, (unsigned)days);
    m->program[DATE_WEEKDAY] = (Byte)(days % 7);
    int year = 1978, month = 0;
    while (days >= days_per_year(year)) {
        days -= days_per_year(year);
        year++;
    }
    while (month < 11 && days >= days_per_month(m, year, month)) {
        days -= days_per_month(m, year, month);
        month++;
    }
    store_word(m->program + DATE_YEAR, year);
    m->program[DATE_MONTH] = (Byte)month;
    m->program[DATE_DAY] = (Byte)days;
}
void internal_clock(Menus *m) {
    time_t now = time(NULL);
    struct tm *t = localtime(&now);
    int days = t ? calendar_days(m, t->tm_year + 1900, t->tm_mon, t->tm_mday - 1) : 0;
    store_date(m, days);
}

/* 76e16..76f3a. Increment honours the original unsigned 0x4000 ceiling.
   The internal clock itself can set a date above the editing ceiling. */
static void change_date(Menus *m, int action) {
    int days = (int)word(m->program + DATE_DAYS + 2);
    int day = m->program[DATE_DAY], month = m->program[DATE_MONTH];
    int year = (int)word(m->program + DATE_YEAR);
    switch (action) {
    case 0x76f32:
        internal_clock(m);
        return;
    case 0x76e16:
        if (days + 1 < 0x4000)
            store_date(m, days + 1);
        return;
    case 0x76e50:
        if (days)
            store_date(m, days - 1);
        return;
    case 0x76e84:
        if (++month == 12) {
            month = 0;
            year++;
        }
        break;
    case 0x76ea4:
        if (--month < 0) {
            month = 11;
            year--;
        }
        break;
    case 0x76ece:
        year++;
        break;
    case 0x76ee2:
        year--;
        break;
    default:
        return;
    }
    if (year < 1978)
        year = 1978;
    days = calendar_days(m, year, month, day);
    if (days < 0x4000)
        store_date(m, days);
}

/* 7b982..7ba2a has one equal-sized handler for each radio choice. */
int option_value(int action) {
    if (action < 0x7b982 || action > 0x7ba0a || (action - 0x7b982) % 34)
        return -1;
    return (action - 0x7b982) / 34;
}

bool change_option(Menus *m, const Button *b) {
    int value = option_value(b->action);
    if (value >= 0) {
        m->program[b->variable] = (Byte)value;
        return true;
    }
    if (b->action == 0x7ba2c || b->action == 0x7ba52) {
        /* 7ba2c and 7ba52 point to the adjacent display-only record. */
        if (b->variable > PROGRAM_SIZE - 32)
            return true;
        int target = relative(m->program, b->variable + 14);
        if (target < 0)
            return true;
        int n = m->program[target] + (b->action == 0x7ba2c ? 1 : -1);
        if (n >= m->program[b->variable + 30] && n <= m->program[b->variable + 31])
            m->program[target] = (Byte)n;
        return true;
    }
    if (m->page == SET_DATE && !(b->flags & 128)) {
        change_date(m, b->action);
        return true;
    }
    return false;
}

const Byte *string_entry(const Byte *p, unsigned index) {
    while (index--)
        p += strlen((const char *)p) + 1;
    return p;
}

/* 7b4b8, 7b5ba, 7b5f4, 7b6c0, 76f7c and 76fb2. */
void draw_option_field(Menus *m, const Button *b) {
    Rect r = b->box;
    int val = m->program[b->variable];
    char buffer[48];
    const Byte *label = (const Byte *)buffer;
    fill(m, r, 18);
    if (m->page == SET_DATE) {
        if (b->id == 1 || b->id == 7)
            label = string_entry(b->label, val & 15);
        else if (b->id == 10)
            snprintf(buffer, sizeof buffer, "%u", word(m->program + DATE_YEAR));
        else {
            unsigned day = (unsigned)val + 1;
            int suffix = (day / 10 == 1 || day % 10 > 3) ? 0 : day % 10;
            snprintf(buffer, sizeof buffer, "%u%s", day,
                     (const char *)string_entry(m->program + 0x847e9, suffix));
        }
    } else {
        if (m->page == RACE_OPTIONS) {
            int low = b->neighbour[0], high = b->neighbour[1];
            fill(m, r, 20);
            if (high > low) {
                int x = r.left + 1 + (val - low) * (r.right - r.left - 2) / (high - low);
                if (x > r.right - 1)
                    x = r.right - 1;
                fill(m, (Rect){r.left + 1, r.top + 1, r.right - 1, r.bottom - 1}, 18);
                fill(m, (Rect){r.left + 1, r.top + 1, x, r.bottom - 1}, 15);
            }
        }
        /* $800b8 and $800ce always write three or two digits. */
        snprintf(buffer, sizeof buffer, "%0*d%s", m->page == RACE_OPTIONS ? 3 : 2, val,
                 (const char *)b->label);
    }
    if (label == (const Byte *)buffer)
        result_digits((Byte *)buffer);
    /* $7b682 centres relative to the interior of the control. */
    int x = r.left + (r.right - r.left - string_pixels(m, label, false)) / 2 + 1;
    int y = r.top + (r.bottom - r.top - 8) / 2 + 1;
    text(m, label, x, y, 31, false);
}

MenuResult close_options(Menus *m) {
    transfer_options(m, true);
    return show(m, MAIN_MENU);
}

/* $01054 restores $74038..$74e25. When rebuilding a session in a fresh
   menu image keep the controls, preferences, date and the separate lap
   record bank. Race options and driver setups come from the save. */
void inherit_local_settings(Menus *to, const Menus *from) {
    if (!from || to == from)
        return;
    /* $76938..$76998 and $7ab16. The video rate, language and selections
       in the writable menu headers survive loading a running session. */
    memcpy(to->program + GAME_DATA + 0x1c, from->program + GAME_DATA + 0x1c, 3);
    static const int pages[] = {STARTUP, MAIN_MENU, LOAD_SAVE, GAME_OPTIONS, PREFERENCES,
                                RECALIBRATE, ABOUT_FIRST, ABOUT_OTHER, SELECT_CIRCUIT,
                                MAP_LEFT, MAP_RIGHT, CHOOSE_TEAM, CHOOSE_DRIVER,
                                EDIT_TEAM, CONFIRM_DRIVERS, SEASON_COMPLETE};
    for (size_t i = 0; i < sizeof pages / sizeof pages[0]; ++i)
        store_word(to->program + pages[i] + 4, word(from->program + pages[i] + 4));
    to->team = from->team;
    memcpy(to->program + GAME_DATA + 0x22, from->program + GAME_DATA + 0x22, 14);
    to->program[ANALOG] = from->program[ANALOG];
    to->program[CALIBRATED] = from->program[CALIBRATED];
    to->program[FAST_WINDOWS] = from->program[FAST_WINDOWS];
    to->program[ANIMATIONS] = from->program[ANIMATIONS];
    memcpy(to->program + DATE_DAYS, from->program + DATE_DAYS, DATE_YEAR + 2 - DATE_DAYS);
    memcpy(to->program + 0x75126, from->program + 0x75126, 16 * 94);
}

/* $77b6c. Selecting keyboard controls leaves calibration available
   for the next time the joystick is selected. */
MenuResult store_controls(Menus *m) {
    unsigned flags = (m->program[ANALOG] ? 0x8000 : 0) | (m->program[CALIBRATED] ? 0x4000 : 0);
    store_word(m->program + GAME_DATA + 0x22, flags);
    return show(m, GAME_OPTIONS);
}

bool calibrating(const Menus *m) {
    return m->page == CALIBRATION && m->calibration.step < 6 && !m->calibration.aborted;
}

/* $77d78 retains any previously calibrated flag and the words written so far. */
void abort_calibration(Menus *m) {
    m->calibration.aborted = true;
    if (!m->program[CALIBRATED])
        m->program[ANALOG] = 0;
}

MenuResult configure_joystick(Menus *m, bool available) {
    memset(&m->calibration, 0, sizeof m->calibration);
    if (!available) {
        m->program[CALIBRATED] = 0;
        abort_calibration(m);
    }
    return show(m, CALIBRATION);
}

/* $77de4 waits for release then fire. $77e10..77e6a spends one interrupt
   starting the conversion and sums the next five POT1DAT readings. */
bool calibration_sample(Menus *m, uint8_t x, uint8_t y, bool fire) {
    static const unsigned offset[] = {0x26, 0x28, 0x24, 0x2c, 0x2e, 0x2a};
    if (!calibrating(m))
        return false;
    int step = m->calibration.step;
    if (!m->calibration.samples) {
        if (!fire)
            m->calibration.released = true;
        else if (m->calibration.released) {
            m->calibration.samples = 1;
            m->calibration.sum = 0;
        }
        return false;
    }
    m->calibration.sum += step < 3 ? x : y;
    if (++m->calibration.samples < 6)
        return false;
    store_word(m->program + GAME_DATA + offset[step], (unsigned)m->calibration.sum);
    m->calibration.samples = 0;
    m->calibration.released = !fire;
    if (++m->calibration.step == 6)
        m->program[CALIBRATED] = 255;
    return true;
}

/* $77ba0..77dca. The OK requester overlays the accumulated prompts. */
void draw_calibration(Menus *m) {
    static const int prompt[] = {0x34f5, 0x351f, 0x354a, 0x3566, 0x3593, 0x35c1};
    static const int column[] = {64, 166, 268};
    static const int field[] = {0x26, 0x24, 0x28, 0x2e, 0x2a, 0x2c};
    const Byte *data = m->program + 0x81450;
    panel(m, (Rect){0, 4, 320, 196});
    text(m, data + 0x34a7, 0, 0, 19, true);
    text(m, data + 0x34c6, 0, 0, 19, false);
    for (int i = 0; i <= m->calibration.step && i < 6; ++i)
        text(m, data + prompt[i], 0, 0, 19, false);
    if (calibrating(m))
        return;
    if (m->calibration.aborted) {
        text(m, data + 0x364c, 0, 0, 19, false);
        if (!m->program[CALIBRATED])
            text(m, data + 0x3665, 0, 0, 19, false);
    } else {
        text(m, data + 0x35dd, 0, 0, 19, false);
        for (int i = 0; i < 6; ++i) {
            unsigned value = word(m->program + GAME_DATA + field[i]);
            Byte digits[6] = {0};
            for (int j = 4; j >= 0; --j, value /= 10)
                digits[j] = (Byte)(128 + value % 10);
            text(m, digits, column[i % 3], 132 + i / 3 * 12, 19, false);
        }
    }
    draw_button(m, &m->buttons[0]);
}

MenuResult leave_preferences(Menus *m) {
    /* $77b44. Once calibrated, continue with the current axes unless
       the driver explicitly requests another calibration. */
    if (m->program[ANALOG] && m->program[CALIBRATED])
        return show(m, RECALIBRATE);
    return m->program[ANALOG] ? CONFIGURE : store_controls(m);
}
