/* Disk 2 f1gp, English program. All offsets are file offsets before relocation.
   The original uses signed offsets from the field containing each reference. */
#include "menu_internal.h"
#include "data_file.h"
#include "options.h"
#include "requester.h"
#include "results.h"
#include "season_file.h"
#include "setup.h"
#include "frontend/celebration.h"
#include "race/powertrain.h"
#include "race/standings.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int relative(const Byte *image, int field) {
    int32_t displacement = (int32_t)((word(image + field) << 16) | word(image + field + 2));
    return displacement >= -field && displacement < PROGRAM_SIZE - field ? field + displacement
                                                                         : -1;
}
Rect bounds(const Byte *p) {
    return (Rect){(int)word(p), (int)word(p + 2), (int)word(p + 4), (int)word(p + 6)};
}
static bool valid(Rect r) {
    return r.left < r.right && r.top < r.bottom && r.right <= WIDTH && r.bottom <= HEIGHT;
}

void plot(Menus *m, int x, int y, unsigned ink) {
    if ((unsigned)x < WIDTH && (unsigned)y < HEIGHT)
        m->screen[y * WIDTH + x] = (Byte)(ink & 31);
}
static void tile(Menus *m, int x, int y, const Byte *row, unsigned mask) {
    for (int i = 0; i < 16; i++) {
        unsigned bit = 0x8000u >> i;
        if (mask & bit)
            continue;
        unsigned ink = 0;
        for (int b = 0; b < 5; b++)
            if (word(row + b * 2) & bit)
                ink |= 1u << b;
        plot(m, x + i, y, ink);
    }
}

/* 7d2ee, 7d398. Static scene groups consist of one BKG and a link to
   the common display script. Only the static menu groups are used here. */
static bool background(Menus *m, int scene) {
    if (scene == m->scene)
        return true;
    const Byte *table = m->program + SCENE_TABLE;
    const Byte *record = table + word(table + (scene & 255) * 2);
    const Byte *entry = record + 4;
    /* Scene 26 has Honda artwork for the menu and a second backdrop for the tables. */
    for (int i = 0; i < (scene >> 8); ++i)
        entry += word(entry);
    const char *name = (const char *)entry + 3;
    if (entry[2] || !memchr(name, 0, 32) || strpbrk(name, "/\\:"))
        return false;
    char path[640];
    snprintf(path, sizeof path, "%s/%s", m->directory, name);
    if (scene == LANGUAGE_SCENE) {
        /* $76912. Scene 35 loads three masked flags and its own palette. */
        size_t bytes = 0;
        if (!read_data_file_into(path, m->flags, sizeof m->flags, &bytes, NULL) ||
            bytes != sizeof m->flags || word(m->flags) != 2 || word(m->flags + 2) != 3)
            return false;
        for (int i = 0; i < 3; ++i) {
            const Byte *flag = m->flags + 4 + 8 * i;
            if (word(flag) != 48 || word(flag + 2) != 28 || word(flag + 4) ||
                word(flag + 6) > sizeof m->flags - 28 * 36)
                return false;
        }
        memset(m->picture, 0, sizeof m->picture);
        for (int i = 0; i < 32; ++i) {
            unsigned rgb = word(m->program + 0x8b522 + 2 * i);
            m->colour[i] = 17 * ((rgb & 0xf00) << 8 | (rgb & 0xf0) << 4 | (rgb & 15));
        }
        m->scene = scene;
        return true;
    }
    Byte packed[65536], planes[40000];
    size_t size = 0;
    if (!read_data_file_into(path, packed, sizeof packed, &size, NULL) || size < 76 || word(packed) != 1 || word(packed + 2) != 1)
        return false;
    size_t src = 76, dst = 0;
    while (dst < sizeof planes) {
        if (src + 2 > size)
            return false;
        unsigned run = word(packed + src);
        src += 2;
        unsigned count = ((run & 0x7fff) + 1) * 2;
        unsigned used = run & 0x8000 ? 2 : count;
        if (dst + count > sizeof planes || src + used > size)
            return false;
        if (run & 0x8000) {
            for (unsigned n = 0; n < count; n += 2)
                memcpy(planes + dst + n, packed + src, 2);
        } else
            memcpy(planes + dst, packed + src, count);
        dst += count;
        src += used;
    }
    /* Keep the current picture and palette together if a second
       resource is missing or still being copied. */
    if (scene == HELMET_SCENE) {
        entry += word(entry);
        const char *sprites = (const char *)entry + 3;
        if (!memchr(sprites, 0, 32) || strpbrk(sprites, "/\\:"))
            return false;
        snprintf(path, sizeof path, "%s/%s", m->directory, sprites);
        if (!read_data_file_into(path, m->helmets, sizeof m->helmets, &size, NULL) ||
            size != HELMET_BYTES || word(m->helmets) != 3 || word(m->helmets + 2) != 40)
            return false;
    }
    const Byte *palette = scene == GRID_SCENE ? m->program + 0x8aff4 : packed + 12;
    if (scene == CHAMPION_SCENE)
        palette = m->program + 0x8b4b2;
    if (scene == RESULT_SHEET)
        palette = m->program + 0x8b0c6;
    if (scene == DRIVER_SHEET || scene == TEAM_SHEET)
        palette = m->program + (scene == DRIVER_SHEET ? 0x8b12e : 0x8b196);
    for (int i = 0; i < 32; i++) {
        unsigned rgb = word(palette + 2 * i);
        m->colour[i] = 17 * ((rgb & 0xf00) << 8 | (rgb & 0xf0) << 4 | (rgb & 15));
        rgb = word(packed + 12 + 2 * i);
        m->picture_colour[i] = 17 * ((rgb & 0xf00) << 8 | (rgb & 0xf0) << 4 | (rgb & 15));
    }
    for (int i = 0; i < WIDTH * HEIGHT; i++) {
        unsigned ink = 0;
        for (int b = 0; b < 5; b++)
            if (planes[b * 8000 + i / 8] & (128 >> (i & 7)))
                ink |= 1u << b;
        m->picture[i] = (Byte)ink;
    }
    m->scene = scene;
    return true;
}

/* 808a2. Four fixed scan lines at each edge surround an eight-line repeat. */
static void panel_ink(Menus *m, Rect r, int ink) {
    if (!valid(m->panel_box))
        m->panel_box = r;
    int cols = (r.right - r.left) / 16, rows = (r.bottom - r.top + 7) & ~7;
    for (int y = 0; y < rows; y++) {
        int scan = y < 4 ? y : y >= rows - 4 ? 16 + y - rows : 4 + (y - 4) % 8;
        for (int col = 0; col < cols; col++) {
            int piece = col == 0 ? 0 : col == cols - 1 ? 2 : 1;
            tile(m, r.left + col * 16, r.top + y, m->program + PANEL + 30 * scan + 10 * piece, 0);
        }
    }
    /* $809ca changes the centre of the eight repeating rows, leaving
       four pixels of the original border on each side. */
    for (int y = r.top + 4; y < r.top + rows - 4; ++y)
        for (int x = r.left + 4; x < r.left + cols * 16 - 4; ++x)
            plot(m, x, y, ink);
}

void panel(Menus *m, Rect r) {
    panel_ink(m, r, 21); /* $7709c, $770e4 */
}

/* 7ff4e, 8042c, 8069e. The heading uses masked 16x12 glyphs. Body
   text uses eight one-byte rows and a separate advance table. */
static int glyph(int c) {
    if (c == '-')
        return 26;
    if (c >= 'a' && c <= 'z')
        c -= 32;
    return c >= 'A' && c <= 'Z' ? c - 'A' : -1;
}
int string_pixels(const Menus *m, const Byte *s, bool large) {
    int width = 0;
    for (; *s; s++) {
        int index = glyph(*s);
        if (!large)
            width += m->program[SMALL_WIDTH + *s];
        else if (*s == ' ')
            width += 4;
        else if (index >= 0)
            width += m->program[LARGE_WIDTH + index];
    }
    return width;
}
const Byte *text(Menus *m, const Byte *s, int x, int y, int ink, bool large) {
    while (*s) {
        int c = *s++;
        if (c == 31) {
            x = (int)word(s);
            y = (int)word(s + 2);
            s += 4;
            continue;
        }
        if (c < 32) {
            ink = *s++;
            continue;
        }
        if (large) {
            int index = glyph(c);
            if (c == ' ')
                x += 4;
            if (index >= 0) {
                const Byte *p = m->program + LARGE_FONT + 144 * index;
                /* $8076e and $80824 both read the word $ff00 at the
                   end of the AO pair and extend its low byte, zero. */
                for (int row = 0; row < 12; row++, p += 12)
                    tile(m, x, y + row, p + 2, word(p));
                x += m->program[LARGE_WIDTH + index];
            }
        } else {
            const Byte *p = m->program + SMALL_FONT + 8 * c;
            for (int row = 0; row < 8; row++)
                for (int bit = 0; bit < 8; bit++)
                    if (p[row] & (128 >> bit))
                        plot(m, x + bit, y + row, ink);
            x += m->program[SMALL_WIDTH + c];
        }
    }
    return s + 1;
}

const Byte *track_record(const Menus *m, int i) {
    const Byte *table = m->program + TRACK_TABLE;
    return table + word(table + 2 * i);
}

void fill(Menus *m, Rect r, int ink) {
    for (int y = r.top; y <= r.bottom; y++)
        for (int x = r.left; x <= r.right; x++)
            plot(m, x, y, ink);
}

void centred(Menus *m, const Byte *label, int x, int y, int ink) {
    text(m, label, x - string_pixels(m, label, false) / 2, y, ink, false);
}

/* 77430..775a2. Each team gets one box for both race numbers. */
static void race_numbers(Menus *m, int t, bool focus) {
    int x = 244 + 36 * (t & 1), y = 35 + 16 * (t / 2);
    fill(m, (Rect){x + 1, y + 1, x + 34, y + 14}, focus ? 16 : 21);
    for (int s = 0; s < 2; s++) {
        int number = driver_number(&m->drivers, t, s);
        if (!number)
            continue;
        Byte digits[] = {(Byte)(0x80 + number / 10), (Byte)(0x80 + number % 10), 0};
        centred(m, digits + (number < 10), x + 9 + s * 18, y + 4,
                driver_selected(&m->drivers, t, s) ? 14 : 31);
    }
}

/* $77224 and $773a8. The number panel stays on the helmet background
   while the team and driver panels change. */
static const Rect number_panel = {240, 16, 320, 200};

static void driver_numbers(Menus *m, bool populated) {
    panel(m, number_panel);
    text(m, m->program + 0x848a5, 0, 0, 19, false);
    if (populated)
        for (int i = 0; i < m->drivers.team_count; i++)
            race_numbers(m, i, (m->page == CHOOSE_TEAM ? m->focus : m->team) == i);
}

/* 7b76c..7b918. Use the original 48x48 helmet USP by car number. */
static void team_panel(Menus *m) {
    Drivers *d = &m->drivers;
    int team = m->team;
    char title[26];
    snprintf(title, sizeof title, "%s-%s", (char *)d->team[team], (char *)d->engine[team]);
    int width = string_pixels(m, (Byte *)title, true);
    if (width >= 212) {
        title[strlen((char *)d->team[team])] = 0;
        width = string_pixels(m, (Byte *)title, true);
    }
    if (width < 212)
        text(m, (Byte *)title, 112 - width / 2, 8, 19, true);
    for (int s = 0; s < 2; s++) {
        int number = driver_number(d, team, s);
        if (!number)
            continue;
        const Byte *entry = m->helmets + 4 + 8 * (number - 1);
        unsigned offset = word(entry + 4) * 65536u + word(entry + 6);
        if (word(entry) != 48 || word(entry + 2) != 48 || offset > HELMET_BYTES - 1440)
            continue;
        int y = 24 + 62 * s;
        for (int row = 0; row < 48; row++)
            for (int col = 0; col < 3; col++)
                tile(m, 7 + 16 * col, y + row, m->helmets + offset + row * 30 + col * 10, 0);
        fill(m, (Rect){20, y + 50, 38 + 2 * s, y + 59}, 0);
        /* $80050 uses the fixed-width numeral set below each helmet. */
        Byte digits[] = {(Byte)(0x80 + number / 10), (Byte)(0x80 + number % 10), 0};
        centred(m, digits + (number < 10), 30, y + 51, 31);
        text(m, m->program + 0x852ef, 120, y + 22, 19, false);
    }
}

/* $7c5d4 and $811e0. The insertion cursor occupies one glyph position
   and alternates between the two ink registers at $2aa6(a6). */
static void name_field(Menus *m, const Button *b) {
    bool active = m->editing == b->label;
    Rect r = b->box;
    fill(m, r, m->focus == b->id ? 16 : 18);
    int x = r.left + 2, y = r.top + (r.bottom - r.top - 8) / 2;
    const Byte *name = active ? m->edit_text : b->label;
    int ink = active ? 14 : 31;
    for (size_t i = 0; x < r.right; i++) {
        if (active && m->cursor == i) {
            Byte cursor[] = {m->program[EDIT_CURSOR + 1], 0};
            int colour = (int)word(m->program + CURSOR_INKS + 2 * m->cursor_phase);
            text(m, cursor, x, y, colour, false);
            x += string_pixels(m, cursor, false);
        }
        if (!name[i] || x >= r.right - 6)
            break;
        Byte letter[] = {name[i], 0};
        text(m, letter, x, y, ink, false);
        x += string_pixels(m, letter, false);
    }
}

/* 7b33c, 7b682, 7b91a, 7bc04. Palette indices are from SetRGB4 data. */
void draw_button(Menus *m, const Button *b) {
    if (b->flags & 64)
        return;
    if (setup_active(m) && (b->flags & 8)) {
        draw_setup_field(m, b);
        return;
    }
    if (b->action == 0x7bb12 &&
        (m->page == RACE_OPTIONS || m->page == PREFERENCES || m->page == SET_DATE)) {
        draw_option_field(m, b);
        return;
    }
    if (b->action == 0x7c6ca) {
        name_field(m, b);
        return;
    }
    bool focus = m->focus == b->id;
    int down = focus && m->pressed;
    if (!(b->flags & 128)) {
        int value = m->program[b->variable];
        if (b->action == 0x7b95c)
            down = value == b->id;
        if (b->action == 0x7bb14)
            down = value == 255;
        if (b->action == 0x7bb36)
            down = value == 0;
        if (option_value(b->action) >= 0)
            down = value == option_value(b->action);
        if (b->action == 0x7bb58 || b->action == 0x7bb78)
            down = driver_selected(&m->drivers, m->team, b->id / 3) == (b->action == 0x7bb58);
    }
    draw_control(m, b, focus, down);
}

void draw_control(Menus *m, const Button *b, bool focus, int down) {
    Rect r = b->box;
    for (int y = r.top; y <= r.bottom; y++)
        for (int x = r.left; x <= r.right; x++) {
            int ink = focus ? 16 : 21;
            if (x == r.left || y == r.top)
                ink = down ? 18 : 23;
            if (x == r.right || y == r.bottom)
                ink = down ? 23 : 18;
            if ((x == r.left && y == r.bottom) || (x == r.right && y == r.top))
                ink = 21;
            plot(m, x, y, ink);
        }
    int x = r.left + (r.right - r.left - string_pixels(m, b->label, false)) / 2 + 1 + down;
    int y = r.top + (r.bottom - r.top - 8) / 2 + 1 + down;
    text(m, b->label, x - 1, y - 1, focus ? 15 : 18, false);
    text(m, b->label, x + 1, y + 1, focus ? 17 : 23, false);
    text(m, b->label, x, y, down ? 14 : b->flags & 4 ? 20 : 31, false);
}

/* 77fac..7808e */
static void map_label(Menus *m) {
    const Byte *track = track_record(m, m->track);
    const Byte *country = track + 10, *venue = country + strlen((const char *)country) + 1;
    int x = (int)word(track + 4), y = (int)word(track + 6);
    int a = string_pixels(m, country, false), b = string_pixels(m, venue, true);
    int width = ((a > b ? a : b) + 31) & ~15;
    panel_ink(m, (Rect){x, y, x + width, y + 40}, 24);
    text(m, venue, x + (width - b) / 2, y + 8, 19, true);
    text(m, country, x + (width - a) / 2 + 1, y + 25, 0, false);
    text(m, country, x + (width - a) / 2, y + 24, 19, false);
}

/* 76fd0..77078, 7832c..784b6. Original day zero is 1 January 1978. */
void format_record_date(Byte *buf, unsigned date) {
    static const unsigned days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    int year = 1978, month = 0;
    while (date >= (unsigned)days_per_year(year)) {
        date -= days_per_year(year);
        year++;
    }
    for (; month < 11; month++) {
        unsigned n = month == 1 ? (unsigned)days_per_year(year) - 337 : days[month];
        if (date < n)
            break;
        date -= n;
    }
    sprintf((char *)buf, "%u.%d.%04d", date + 1, month + 1, year);
}

void format_lap_time(Byte *buf, unsigned ms) {
    unsigned hours = ms / 3600000, minutes = (ms / 60000) % 60, seconds = (ms / 1000) % 60;
    char *s = (char *)buf;
    /* $29be8 fills untimed entries with $20000000. At $78440 the
       overflowing DIVU leaves a zero low word, so $7842e prints dashes. */
    if (!ms || ms == 0x20000000) {
        strcpy(s, "--------");
        return;
    }
    if (hours)
        s += sprintf(s, "%uh %02um ", hours, minutes);
    else if (minutes)
        s += sprintf(s, "%um ", minutes);
    sprintf(s, hours || minutes ? "%02u.%03us" : "%u.%03us", seconds, ms % 1000);
}

/* $80588. */
static void record_text(Menus *m, const Byte *label, int x, int y) {
    text(m, label, x + 1, y + 1, 0, false);
    text(m, label, x, y, 31, false);
}

/* 7819a. Each circuit owns two adjacent records, qualifying then race. */
static void show_circuit_records(Menus *m) {
    Byte buf[128];
    const Byte *track = track_record(m, m->track);
    const char *country = (const char *)track + 10;
    const char *venue = country + strlen(country) + 1;
    bool metric = menu_options(m).kilometres;
    unsigned length = word(track + 2) * 1000 / (metric ? 3282 : 5280);
    panel_ink(m, (Rect){16, 40, 304, 160}, 24);
    text(m, m->program + 0x84ad7, 0, 0, 19, true);
    text(m, m->program + 0x84aec, 0, 0, 19, false);
    snprintf((char *)buf, sizeof buf, "%.48s (%u.%03u%.8s)", venue, length / 1000, length % 1000,
             (const char *)m->program + (metric ? 0x84b38 : 0x84b31));
    result_digits(buf + strnlen(venue, 48));
    record_text(m, buf, 160 - string_pixels(m, buf, false) / 2, 64);
    for (int i = 0; i < 2; i++) {
        const Byte *record = m->program + 0x75126 + m->track * 94 + 2 + i * 46;
        int y = 92 + i * 40;
        record_text(m, record, 24, y);
        sprintf((char *)buf, "(%.13s)", (const char *)record + 24);
        record_text(m, buf, 24, y + 12);
        format_lap_time(buf, (word(record + 38) << 16) | word(record + 40));
        result_digits(buf);
        record_text(m, buf, 220, y);
        format_record_date(buf, word(record + 44));
        result_digits(buf);
        record_text(m, buf, 220, y + 12);
    }
}

/* 788ca..78c70. The sixth button is the scrolling display area.
   The two cars on each row are staggered by 28 scan lines. */
static void draw_grid(Menus *m) {
    const Byte *game = m->program + GAME_DATA;
    const char *country = (const char *)track_record(m, m->track) + 10;
    const char *venue = country + strlen(country) + 1;
    const char *short_name = venue + strlen(venue) + 1;
    const char *nationality = short_name + strlen(short_name) + 1;
    bool pole_left = (game[0x132] & 128) != 0;
    Byte buf[128];
    int y = m->grid_top;
    for (unsigned i = 0; i < 26 && i < m->event.entries && y < 180; i++) {
        if (!(i & 1)) {
            if (y > 25) {
                const Byte *row = m->program + 0x84b7c;
                if (i) {
                    snprintf((char *)buf, sizeof buf, "%.8s%u", (const char *)m->program + 0x84b77,
                             i / 2 + 1);
                    result_digits(buf);
                    row = buf;
                }
                text(m, row, pole_left ? 0 : 320 - string_pixels(m, row, false), y, 19, false);
            }
            y += 8;
        }
        unsigned number = m->event.grid[i] & 63;
        int x = ((i & 1) ^ pole_left) ? 0 : 160;
        if (y > 25 && y < 180) {
            sprintf((char *)buf, "%u", number);
            result_digits(buf);
            text(m, buf, x + 80 + string_pixels(m, buf, false) / 2, y, 14, false);
        }
        y += 9;
        if (y > 25 && y < 180) {
            fill(m, (Rect){x + 1, y + 1, x + 159, y + 1}, 19);
            fill(m, (Rect){x + 1, y + 2, x + 1, y + 5}, 19);
            fill(m, (Rect){x + 159, y + 2, x + 159, y + 5}, 19);
        }
        y += 3;
        if (y > 25 && y < 180 && number && number <= 40)
            text(m, m->drivers.name[number - 1], x + 4, y, 31, false);
        y += 8;
        if (y > 25 && y < 180 && number && number <= 40 && word(game + 0xfc)) {
            const Byte *time = game + 0x782 + 4 * (number - 1);
            unsigned best = (word(time) << 16) | word(time + 2);
            /* $78c24..$78c44 tests only whether qualifying ran. */
            format_lap_time(buf, best);
            result_digits(buf);
            text(m, buf, x + 80, y, 31, false);
        }
        y += 8;
    }
    /* $7bd00 publishes only the sixth control's rectangle, rows
       32..179. Discard glyphs crossing its ends before adding the
       fixed heading, separators and the five controls below. */
    memcpy(m->screen, m->picture, 32 * WIDTH);
    memcpy(m->screen + 180 * WIDTH, m->picture + 180 * WIDTH, 20 * WIDTH);
    text(m, m->program + 0x84b5a, 0, 0, 19, true);
    snprintf((char *)buf, sizeof buf, "%.40s%.20s%.40s", nationality,
             (const char *)m->program + 0x84b68, venue);
    centred(m, buf, 161, 21, 0); /* $78956 calls the shadowed text routine $80588. */
    centred(m, buf, 160, 20, 19);
    fill(m, (Rect){0, 31, 319, 31}, 15);
    fill(m, (Rect){0, 181, 319, 181}, 15);
    for (int i = 0; i < 5; i++)
        draw_button(m, &m->buttons[i]);
}

static void draw_page(Menus *m) {
    memcpy(m->screen, m->picture, sizeof m->screen);
    if (m->page == CALIBRATION) {
        draw_calibration(m);
        return;
    }
    if (menu_champion(m)) {
        draw_champion(m);
        return;
    }
    if (m->page == SEASON_TABLE) {
        draw_season(m);
        return;
    }
    if (m->page == DRIVER_TABLE || m->page == TEAM_TABLE ||
        (m->page == FASTEST_LAPS && m->result_choice >= 2)) {
        draw_points(m);
        return;
    }
    if (m->page == FINISH_TIMES || m->page == FASTEST_LAPS) {
        draw_results(m);
        return;
    }
    if (m->page == GRID) {
        draw_grid(m);
        return;
    }
    if (m->page == MAP_LEFT || m->page == MAP_RIGHT)
        map_label(m);
    const Byte *page = m->program + m->page;
    Rect box = bounds(page + 6);
    /* $770c2, $7ca36 and $7cab2. The generic OK requester fits its text. */
    if (m->page == NOTICE) {
        const Byte *title = m->program + (m->track_error ? 0x852f6 : 0x84b3c);
        const Byte *notice = m->program + (m->track_error ? 0x846a9 : 0x84b48);
        int heading = string_pixels(m, title, true);
        int body_width = string_pixels(m, notice, false);
        int half_width = (((heading > body_width ? heading : body_width) / 2) + 23) & ~15;
        panel(m, (Rect){160 - half_width, 60, 160 + half_width, 124});
        text(m, title, 160 - heading / 2, 68, 19, true);
        centred(m, notice, 160, 88, 31);
        draw_button(m, &m->buttons[0]);
        return;
    }
    box.left &= ~15;
    box.right &= ~15;
    panel(m, box);
    const Byte *body = text(m, page + 18, 0, 0, 19, true);
    text(m, body, 0, 0, 19, false);
    if (m->scene == HELMET_SCENE)
        driver_numbers(m, true);
    if (m->page == PRACTICE_FROZEN) {
        const Byte *heading = m->program + 0x84701;
        for (int i = 0; i < (m->program[0x74066] & 3); i++)
            heading += strlen((const char *)heading) + 1;
        centred(m, heading, 160, 56, 19);
    }
    /* $78832..$788c8. The Grand Prix, results and setup pages share
       the venue callback. Each entry point loads its own baseline. */
    int callback = relative(m->program, m->page + 14);
    if (callback >= 0x78832 && callback <= 0x78852) {
        unsigned track = word(m->program + GAME_DATA + 0xfe);
        const Byte *label = m->program + 0x84b23;
        Byte name[96];
        if (track < 16) {
            const Byte *country = track_record(m, track) + 10;
            const Byte *venue = country + strlen((const char *)country) + 1;
            snprintf((char *)name, sizeof name, "%.40s%.3s%.40s", (const char *)venue,
                     (const char *)m->program + 0x84b1f, (const char *)country);
            label = name;
        }
        centred(m, label, 160, (int)word(m->program + callback + 2), 19);
    }
    /* $79168. Nationality and venue come from different strings. */
    if (m->page == RACE_AGAIN) {
        const Byte *country = track_record(m, m->track) + 10;
        const Byte *venue = string_entry(country, 1);
        const Byte *nationality = string_entry(country, 3);
        Byte heading[64];
        snprintf((char *)heading, sizeof heading, "%.40s%.3s", (const char *)nationality,
                 (const char *)m->program + 0x791ee);
        text(m, heading, 160 - string_pixels(m, heading, true) / 2, 60, 19, true);
        centred(m, venue, 160, 80, 19);
    }
    /* $769a6, $769d8. Each group is a transparency mask and five planes. */
    if (callback == 0x769a6)
        for (int i = 0; i < 3; ++i) {
            const Byte *p = m->flags + word(m->flags + 10 + 8 * i);
            for (int y = 80; y < 108; ++y)
                for (int col = 0; col < 3; ++col, p += 12)
                    tile(m, 61 + i * 80 + col * 16, y, p + 2, word(p));
        }
    if (m->page == CHOOSE_DRIVER)
        team_panel(m);
    if (m->page == CONFIRM_DRIVERS) {
        Byte first[64], second[64];
        driver_summary(&m->drivers, first, second);
        result_digits(first); /* $775d8 */
        centred(m, first, 112, 88, 31);
        centred(m, second, 112, 100, 31);
    }
    for (int i = 0; i < m->count; i++)
        draw_button(m, &m->buttons[i]);
    if (m->records)
        show_circuit_records(m);
}

void draw_menu(Menus *m, uint32_t *pixels) {
    m->request_page = 0;
    m->pressed = false;
    m->panel_box = (Rect){0};
    if (m->view)
        memcpy(m->screen, m->picture, sizeof m->screen);
    else
        draw_page(m);
    for (int i = 0; i < WIDTH * HEIGHT; i++)
        pixels[i] = m->colour[m->screen[i]];
    /* $7811c restores the bare map, not the copy with controls saved
       at $7819a. A cancelled Records opening can return to exactly the
       previous page before shown.records ever changes. */
    if (m->shown.page != m->page || m->shown.scene != m->scene || m->shown.records_underlay) {
        memcpy(m->shown.picture, m->picture, sizeof m->picture);
        memcpy(m->shown.colour, m->colour, sizeof m->colour);
        m->shown.records_underlay = false;
        m->shown.edited = m->editing != NULL;
        m->shown.page = m->page;
        m->shown.scene = m->scene;
    }
    m->shown.records = m->records;
    m->shown.view = m->view;
    m->shown.box = m->panel_box;
    /* $7937e et al. The sheet is still visible when $76dd0 fades it
       out. Unlike a panel, there is no saved rectangle to restore. */
    if (!valid(m->panel_box) && !m->view)
        memcpy(m->shown.picture, m->screen, sizeof m->screen);
}

static Rect map_controls(const Menus *m, int page) {
    Rect box = bounds(m->program + page + 6);
    box.left &= ~15;
    box.right &= ~15;
    return box;
}

static unsigned opening_frames(Rect box) {
    return (unsigned)(box.right - box.left) / 32;
}

/* $7d39e. These disk groups all link to the script at $8ad1c.
   The results sheets, grid and helmets have their own scripts. */
static bool common_backdrop(int scene) {
    return (scene >= 0 && scene <= 19) || scene == 21 || scene == 22 ||
           scene == 25 || scene == 26 || scene == 36;
}

static bool result_sheet(int scene) {
    return scene == RESULT_SHEET || scene == DRIVER_SHEET || scene == TEAM_SHEET;
}

/* $9d8 and $a2a enter through $7709c and $770e4. Even a cached
   OPTIONS.BKG is faded out, cleared, then shown again by $7d54a.
   Submenus return directly to $77104, bypassing this sequence. */
static bool startup_backdrop(const Menus *m) {
    return (m->shown.page == LANGUAGE && m->page == STARTUP) ||
           (m->shown.page == STARTUP && m->page == MAIN_MENU);
}

/* $7a38c reuses the single control from the fastest lap page. */
bool menu_champion(const Menus *m) {
    return m->scene == CHAMPION_SCENE;
}

/* $8af60 (helmet), $8afd6 (grid), $8b080 (back to results) and
   $8b0a4/$8b10c/$8b174 (sheets). The grid clears instantly. Each
   sheet and the grid then change from the picture to a text palette. */
static unsigned backdrop_frames(const Menus *m) {
    int old = m->shown.scene, scene = m->scene;
    if (startup_backdrop(m))
        return 32;
    if (old == scene)
        return 0;
    if (scene == CHAMPION_SCENE)
        return 48;
    if (old == CHAMPION_SCENE && m->page == SEASON_COMPLETE)
        return 32;
    /* $76912, $8b50e. The first 16 steps fade to black. Opcode 15
       installs the flag palette directly before the panel expands. */
    if (scene == LANGUAGE_SCENE && old == -2)
        return 16;
    if (common_backdrop(scene) && (old == -2 || old == LANGUAGE_SCENE || common_backdrop(old) ||
                                   old == HELMET_SCENE || result_sheet(old)))
        return 32;
    if (scene == HELMET_SCENE && old == 16)
        return 32;
    if (scene == GRID_SCENE && (old == 19 || old == -2))
        return 33;
    if (result_sheet(scene) && (old == 25 || old == 26))
        return 48;
    return 0;
}

/* $7db06 seeds each four-bit component with a half-step. */
static void fade_picture(const Byte *image, const uint32_t *from, const uint32_t *to,
                         unsigned step, uint32_t *pixels) {
    uint32_t palette[32] = {0};
    for (int i = 0; i < 32; ++i)
        for (int shift = 0; shift < 24; shift += 8) {
            unsigned a = from ? (from[i] >> shift) & 15 : 0;
            unsigned b = to ? (to[i] >> shift) & 15 : 0;
            palette[i] |= (17 * ((a * (16 - step) + b * step + 8) >> 4)) << shift;
        }
    for (int i = 0; i < WIDTH * HEIGHT; ++i)
        pixels[i] = palette[image[i]];
}

/* $7d9d8, $7da48. The Intuition display runs $7dac4 synchronously,
   first towards black, then towards the palette of the new picture. */
static void fade_backdrop(const Menus *m, uint32_t *pixels, unsigned frame) {
    if (m->scene == GRID_SCENE)
        frame += 15;
    const Byte *image = frame < 16 ? m->shown.picture : m->picture;
    const uint32_t *from = frame < 16 && m->shown.scene != -2 ? m->shown.colour
                           : frame >= 32 ? m->picture_colour : NULL;
    const uint32_t *to = frame < 16 ? NULL : frame < 32 ? m->picture_colour : m->colour;
    fade_picture(image, from, to, (frame & 15) + 1, pixels);
}

/* $78992..$7899e. The grid is still on screen after $7aa1c. Fade
   the last scroll position and the pressed control before clearing it. */
bool menu_grid_exit(Menus *m, uint32_t *pixels, unsigned frame) {
    if (!m->grid_exit || frame > 16)
        return false;
    if (!frame) {
        m->pressed = true;
        draw_page(m);
        m->pressed = false;
    }
    fade_picture(m->screen, m->colour, NULL, frame, pixels);
    return true;
}

static unsigned closing_frames(const Menus *m) {
    if (!valid(m->shown.box))
        return 0;
    bool map = m->shown.page == MAP_LEFT || m->shown.page == MAP_RIGHT;
    /* $7ab7a waits either side of $80aa4 even if $80b9c skips
       all masks. The map and calibration use the restore directly. */
    if (m->program[FAST_WINDOWS])
        return map || m->shown.page == CALIBRATION ? 0 : 2;
    if (m->shown.page == m->page && m->shown.scene == m->scene &&
        m->shown.records != m->records)
        return m->records ? 0 : 9;
    bool helmets = m->shown.scene == HELMET_SCENE && m->scene != HELMET_SCENE;
    return map || helmets ? 18 : 9;
}

unsigned menu_rate(const Menus *m) {
    return word(m->program + 0x73f5c) == 60 ? 60 : 50;
}

/* $7ac8c polls controls every five vertical blanks. When expanding
   panels under Intuition, $7fca4 bypasses $7fc14. Only the single
   vertical blank at $7fcba is spent on each expansion. */
unsigned menu_panel_fields(const Menus *m, unsigned frame) {
    int page = m->shown.page;
    bool map = page == MAP_LEFT || page == MAP_RIGHT;
    unsigned hz = menu_rate(m);
    if (m->grid_exit)
        return frame == 1 ? 5 : 1;
    unsigned fields = 5;
    unsigned closed = closing_frames(m);
    if (m->program[FAST_WINDOWS] && frame <= closed &&
        (page != m->page || m->shown.scene != m->scene))
        return 10 * hz / 50 + 1;
    if (frame > closed && (page != m->page || m->shown.scene != m->scene ||
                           m->shown.records != m->records || m->shown.view != m->view)) {
        /* $7dadc WaitTOF, then the $14 pause in the scene script. */
        unsigned step = frame - closed;
        fields = 1;
        if (step <= backdrop_frames(m)) {
            /* $8b48c. Fade to black, show UNO.BKG in its own palette
               for five seconds, then fade to the text colours.
               $79230 also blacks out the championship menu when
               there was no trophy presentation. */
            if (menu_champion(m)) {
                if (step == 32)
                    fields = 250 * hz / 50 + 1;
                else if (page == CHAMPIONSHIP && step == 16)
                    fields += 32;
                else if (page != CHAMPIONSHIP && step < 16)
                    fields = 2;
            } else if (startup_backdrop(m) && step == 16)
                fields += 16; /* $7c9e6 clears before $8ad1c fades black to black. */
            else if (m->shown.scene == CHAMPION_SCENE && step == 16)
                fields += 16; /* $7a39a followed by $7a98a */
            else if (m->scene == LANGUAGE_SCENE)
                fields = 2;
            else if (step == 32 && common_backdrop(m->scene))
                fields = 20 * hz / 50 + 1;
            else if (step < 16 && (m->scene == HELMET_SCENE ||
                                   (result_sheet(m->scene) && page == RESULTS)))
                fields = 2;
            else if ((step >= 32 && result_sheet(m->scene)) ||
                     (step >= 17 && m->scene == GRID_SCENE))
                fields = 2;
            /* $79230 and each sheet exit call $76dd0 before the
               script's 16 two-field steps from black to black. */
            else if (step == 16 && (result_sheet(m->shown.scene) ||
                                    (result_sheet(m->scene) && page == CHAMPIONSHIP)))
                fields += 32;
        }
        return fields;
    }
    if (valid(m->shown.box)) {
        /* $80d2e changes the interval to two blanks when editing a
           name. It survives $7ab7a until $7aa5c opens the next page. */
        if (m->shown.edited && frame <= 9)
            fields = 2;
        /* $7ab7a waits before the first mask and after the restore.
           $7fd30 branches while the count is <= the requested delay. */
        if ((frame == 1 || frame == 9) && !map && page != CALIBRATION &&
            (page != m->page || m->shown.scene != m->scene))
            fields += 10 * hz / 50 + 1;
        /* $77dc6, $7811c, $78322 and $773ac. The last mask and the restore
           at $80aa4 show identical pixels on consecutive flips. */
        if (page == CALIBRATION && frame == 9)
            fields += 5;
        if (map && !m->records && (frame == 9 || (frame == 18 && !m->shown.records)))
            fields += 5;
        if (frame == 18 && m->shown.scene == HELMET_SCENE && m->scene != HELMET_SCENE)
            fields += 5;
    }
    return fields;
}

unsigned menu_panel_delay(const Menus *m, unsigned frame) {
    unsigned hz = menu_rate(m);
    return (menu_panel_fields(m, frame) * 1000 + hz / 2) / hz;
}

static bool expand_panel(Rect *out, unsigned frame) {
    Rect box = *out;
    /* $80836. Expand from two words by eight lines. The vertical
       increment is truncated once, then the final step uses the
       exact dimensions supplied by the page. */
    int steps = (int)opening_frames(box) - 1;
    int step = (int)frame;
    if (step > steps)
        return false;
    if (step < steps) {
        int half = (box.bottom - box.top - 8) / 2;
        box.left += (steps - step) * 16;
        box.right = box.left + (step + 1) * 32;
        box.top += half - step * (half / steps);
        box.bottom = box.top + 8 + 2 * step * (half / steps);
    }
    *out = box;
    return true;
}

static void restore_panel(const Menus *m, Rect old, unsigned frame, uint32_t *pixels,
                          const uint32_t *underlay) {
    const Byte *mask = m->program + 0x86f42 + 64 * frame;
    for (int y = old.top; y < old.bottom; ++y) {
        unsigned row = word(mask + 2 * ((y - old.top) & 15));
        for (int x = old.left; x < old.right; ++x)
            if (row & (0x8000u >> ((x - old.left) & 15))) {
                int i = y * WIDTH + x;
                pixels[i] = underlay ? underlay[i] : m->shown.colour[m->shown.picture[i]];
            }
    }
}

/* $77656, $7851c, $7a85e. The caller returns through $7ab7a before
   entering $7bfc0. The requester saves the bare backdrop even when
   a second input interrupted the caller's panel expansion. */
void requester_background(Menus *m, uint32_t *pixels) {
    draw_menu(m, pixels);
    m->request_page = m->page;
    memcpy(m->screen, m->picture, sizeof m->screen);
    for (int i = 0; i < WIDTH * HEIGHT; ++i)
        pixels[i] = m->colour[m->picture[i]];
}

/* $e98..$eaa. The loaded session may replace all menu data, but
   the display still contains the restored Load/Save background. */
void requester_loaded(Menus *m, const Menus *caller) {
    if (caller && caller->request_page == LOAD_SAVE) {
        m->request_page = LOAD_SAVE;
        m->shown = caller->shown;
    }
}

unsigned requester_caller_fields(const Menus *m, bool closing, unsigned frame) {
    if (!closing && m->request_page == LOAD_SAVE && m->page != LOAD_SAVE)
        return menu_panel_fields(m, frame + 1);
    if (!closing)
        return 1;
    unsigned wait = 10 * menu_rate(m) / 50 + 1;
    if (m->program[FAST_WINDOWS])
        return wait;
    return frame == 0 || frame == 8 ? wait + 5 : 5;
}

bool requester_caller(Menus *m, uint32_t *pixels, bool closing, unsigned frame) {
    if (!closing && m->request_page == LOAD_SAVE && m->page != LOAD_SAVE) {
        /* $75f8c enters $791f2, which runs the background script
           before displaying the review menu. The caller is closed. */
        if (!frame)
            m->shown.box = (Rect){0};
        return menu_transition(m, pixels, frame);
    }
    if (m->request_page != m->page || !valid(m->shown.box))
        return false;
    Rect box = m->shown.box;
    bool fast = m->program[FAST_WINDOWS] != 0;
    if (closing) {
        if (frame >= (fast ? 2u : 9u))
            return false;
        if (!frame) {
            m->pressed = true;
            draw_page(m);
            m->pressed = false;
            for (int i = 0; i < WIDTH * HEIGHT; ++i)
                pixels[i] = m->colour[m->screen[i]];
            memcpy(m->screen, m->picture, sizeof m->screen);
        } else
            restore_panel(m, box, fast ? 8 : frame, pixels, NULL);
    } else {
        if (fast ? frame != 0 : !expand_panel(&box, frame))
            return false;
        memcpy(m->screen, m->picture, sizeof m->screen);
        panel(m, box);
        for (int i = 0; i < WIDTH * HEIGHT; ++i)
            pixels[i] = m->colour[m->screen[i]];
    }
    return true;
}

/* $7c1f8 calls $7ab7a. Frame zero holds the pressed control until the
   first (empty) mask. The wait has already satisfied $7fc14 by then.
   The last mask is followed by $80aa4 and another $7fd02 wait. */
unsigned requester_fields(const Menus *m, bool closing, bool edited, unsigned frame) {
    unsigned hz = menu_rate(m);
    unsigned fields = !closing ? 1 : edited ? 2 : 5;
    if (closing) {
        unsigned wait = 10 * hz / 50 + 1;
        /* $7ab7a waits on both sides of the restore. Fast Windows
           only skips the nine $80b9c masks, even after a name edit. */
        if (m->program[FAST_WINDOWS] || !frame)
            return wait;
        if (frame == 9)
            fields += wait;
    }
    return fields;
}

unsigned requester_delay(const Menus *m, bool closing, bool edited, unsigned frame) {
    unsigned hz = menu_rate(m);
    return (requester_fields(m, closing, edited, frame) * 1000 + hz / 2) / hz;
}

/* $7c12a and $7c1f8 use the caller's restored picture as the backdrop.
   Its palette may change when loading a game, so keep the resolved RGB. */
bool requester_transition(Menus *m, uint32_t *pixels, const uint32_t *underlay,
                          bool closing, unsigned frame) {
    Rect box = bounds(m->program + REQUESTER + 6);
    bool fast = m->program[FAST_WINDOWS] != 0;
    if (fast && frame)
        return false;
    if (closing && fast) {
        /* $80aa4 restores the original page in one pass. */
        memcpy(pixels, underlay, WIDTH * HEIGHT * sizeof *pixels);
    } else if (closing) {
        if (frame >= 9)
            return false;
        restore_panel(m, box, frame, pixels, underlay);
    } else {
        /* $80890 still draws the full empty panel for one field. */
        if (!fast && !expand_panel(&box, frame))
            return false;
        panel(m, box);
        memcpy(pixels, underlay, WIDTH * HEIGHT * sizeof *pixels);
        int bottom = box.top + ((box.bottom - box.top + 7) & ~7);
        for (int y = box.top; y < bottom; ++y)
            for (int x = box.left; x < box.right; ++x) {
                int i = y * WIDTH + x;
                pixels[i] = m->colour[m->screen[i]];
            }
    }
    return true;
}

/* $80b9c, $80bf4. Restore the saved screen through nine cumulative
   masks. Each mask repeats every 16 columns and 16 rows. */
bool menu_transition(Menus *m, uint32_t *pixels, unsigned frame) {
    Rect old = m->shown.box;
    bool same = m->shown.page == m->page && m->shown.scene == m->scene;
    bool records = same && m->shown.records != m->records;
    /* $7ac34..$7ac78. Draw a momentary control with the new value or
       scroll position, then release it on the following display pass. */
    if (!frame && same && m->pressed && (m->buttons[m->focus].flags & 2)) {
        draw_page(m);
        for (int i = 0; i < WIDTH * HEIGHT; ++i)
            pixels[i] = m->colour[m->screen[i]];
        m->pressed = false;
        return true;
    }
    if (!m->shown.page || (same && !records && m->shown.view == m->view))
        return false;
    if (!frame) {
        if (m->pressed) {
            /* $7ac06 updates the display before the first mask, even if
               the button was selected and activated in one input pass. */
            for (int i = 0; i < WIDTH * HEIGHT; ++i)
                pixels[i] = m->shown.colour[m->screen[i]];
            m->pressed = false;
        }
        m->panel_box = (Rect){0};
        if (records) {
            /* $7819a saves the map with Records still pressed. $7831e
               restores that image before $78106 repaints the controls. */
            bool opening = m->records;
            m->records = false;
            m->pressed = true;
            draw_page(m);
            m->pressed = false;
            m->records = opening;
            memcpy(m->shown.picture, m->screen, sizeof m->screen);
            m->shown.records_underlay = true;
        } else
            draw_page(m);
    }
    Rect box = m->panel_box;
    /* $7811c closes the controls first, then the circuit name. A new
       circuit may use the same left/right page with different artwork. */
    bool map = m->shown.page == MAP_LEFT || m->shown.page == MAP_RIGHT;
    bool leaving_drivers = m->shown.scene == HELMET_SCENE && m->scene != HELMET_SCENE;
    /* $79114 and $7922c use $7a9fc even when the selected sheet
       uses $7aa1c. Close and open the two sides independently. */
    unsigned closing = closing_frames(m);
    bool fast = m->program[FAST_WINDOWS] != 0;
    if (records) {
        box = old = (Rect){16, 40, 304, 160};
    }
    if (frame < closing) {
        if (fast) {
            if (frame)
                restore_panel(m, old, 8, pixels, NULL);
            return true;
        }
        if (map && !records && frame < 9)
            old = map_controls(m, m->shown.page);
        if (leaving_drivers && frame >= 9)
            old = number_panel;
        frame %= 9;
        restore_panel(m, old, frame, pixels, NULL);
        return true;
    }
    frame -= closing;
    unsigned fades = backdrop_frames(m);
    if (frame < fades) {
        fade_backdrop(m, pixels, frame);
        return true;
    }
    frame -= fades;
    if (!valid(box) || m->view || (records && !m->records))
        return false;
    memcpy(m->screen, records ? m->shown.picture : m->picture, sizeof m->screen);
    if (m->scene == HELMET_SCENE) {
        if (m->shown.scene == HELMET_SCENE)
            driver_numbers(m, true);
        else if (frame < (fast ? 1 : opening_frames(number_panel)))
            box = number_panel;
        else {
            frame -= fast ? 1 : opening_frames(number_panel);
            driver_numbers(m, false);
        }
    }
    /* $78028 opens the title before $780ba opens the controls. */
    bool label = m->page == MAP_LEFT || m->page == MAP_RIGHT;
    if (!records && label && frame >= (fast ? 1 : opening_frames(box))) {
        frame -= fast ? 1 : opening_frames(box);
        map_label(m);
        box = map_controls(m, m->page);
        label = false;
    }
    /* $80890 draws the exact final rectangle after one $7fcba wait. */
    if (fast ? frame != 0 : !expand_panel(&box, frame))
        return false;
    panel_ink(m, box, label ? 24 : 21);
    for (int i = 0; i < WIDTH * HEIGHT; ++i)
        pixels[i] = m->colour[m->screen[i]];
    return true;
}

/* $7851c, $787fa, $79114, $7922c, $7a83c..$7a906. The race or
   presentation has faded to black before $7d54a runs the backdrop
   script. There is no previous panel to close. */
bool menu_open_session(Menus *m, uint32_t *pixels) {
    if (!menu_champion(m) && m->page != RESULTS && m->page != CHAMPIONSHIP &&
        m->page != GRAND_PRIX && m->page != GRID &&
        m->page != MAIN_MENU && m->page != SEASON_COMPLETE && m->page != SETUP_MENU &&
        m->page != LANGUAGE && m->page != STARTUP &&
        m->page != PRACTICE_FROZEN && m->page != QUALIFYING_FROZEN &&
        m->page != RACE_FROZEN)
        return false;
    m->shown.page = -1;
    m->shown.scene = -2;
    m->shown.box = (Rect){0};
    m->pressed = false;
    return menu_transition(m, pixels, 0);
}

/* 7aa38 and 7acac. Preserve the writable initial selection at +4. */
bool select_page(Menus *m, int page) {
    const Byte *data = m->program, *header = data + page;
    int count = (int)word(header + 2), first = page + (int)word(header);
    if (count < 1 || count > 20 || !valid(bounds(header + 6)))
        return false;
    int scene = page == SELECT_CIRCUIT ? 36 : page == MAP_LEFT || page == MAP_RIGHT ? m->track : 16;
    if (page == LANGUAGE)
        scene = LANGUAGE_SCENE;
    if (page == SETUP_MENU)
        scene = 21;
    if (page == ALTER_SETUP || page == GEAR_RATIOS)
        scene = 22;
    if (page == GRID)
        scene = GRID_SCENE;
    if (page == RESULTS)
        scene = 26;
    if (page == CHAMPIONSHIP)
        scene = 25;
    if (page == FINISH_TIMES || page == FASTEST_LAPS || page == SEASON_TABLE)
        scene = RESULT_SHEET;
    if (page == FASTEST_LAPS && m->result_choice == 7)
        scene = CHAMPION_SCENE;
    if (page == DRIVER_TABLE || (page == FASTEST_LAPS && m->result_choice == 2))
        scene = DRIVER_SHEET;
    if (page == TEAM_TABLE || (page == FASTEST_LAPS && m->result_choice == 3))
        scene = TEAM_SHEET;
    if (page >= RACE_FROZEN && page <= ABANDON_QUALIFYING)
        scene = 17;
    if (page == SEASON_COMPLETE)
        scene = 17;
    if (page == GRAND_PRIX || page == ABANDON_SEASON || page == RACE_COMPLETED ||
        page == WET_RACE || page == NOTICE)
        scene = 19;
    /* $7d1fc and $7d21c run after the map panels have been restored. */
    if (page == TRACK_ERROR || (m->track_error && (page == NOTICE || page == ABANDON_RACE)))
        scene = m->scene;
    /* $79154 and $78812 draw over the preceding menu background. */
    if (page == RACE_AGAIN || (page == ABANDON_RACE && m->page == GRAND_PRIX))
        scene = m->scene;
    if (page >= CHOOSE_TEAM && page <= CONFIRM_DRIVERS)
        scene = HELMET_SCENE;
    if (page == CHOOSE_TEAM)
        count = m->drivers.team_count;
    if (!background(m, scene))
        return false;
    for (int i = 0; i < count; i++) {
        int at = first + 32 * i;
        Button *b = &m->buttons[i];
        b->id = data[at];
        b->box = bounds(data + at + 2);
        b->variable = relative(data, at + 14);
        b->action = relative(data, at + 22);
        b->flags = data[at + 27];
        if ((page == MAP_LEFT || page == MAP_RIGHT) && (m->mode == 0 || m->mode == 5) &&
            (i == 1 || i == 3))
            b->flags |= 4;
        if (page == CHAMPIONSHIP && m->season_review && i < 4)
            b->flags |= 4;
        if (page == GRAND_PRIX && !(m->event.allowed_sessions & (1u << i)))
            b->flags |= 4;
        if (b->action == 0x7c6ca) {
            /* $772e6, $77368, $773e6, $7740e reset the saved position
               when a different pair of name fields is bound. */
            b->variable = at + 14;
            if (page == EDIT_TEAM || m->page == CHOOSE_TEAM)
                store_word(m->program + at + 16, 0xffff);
        }
        if (!valid(b->box) || b->variable < 0 || b->id != i)
            return false;
        int label = relative(data, at + 10);
        if (label < 0 || label > PROGRAM_SIZE - 128)
            return false;
        b->label = page == SELECT_CIRCUIT ? track_record(m, i) + 10 : data + label;
        if (!memchr(b->label, 0, 128))
            return false;
        if (page == CHOOSE_TEAM)
            b->label = m->drivers.team[i];
        if (page == CHOOSE_DRIVER && i < 6) {
            Byte *name = driver_name(&m->drivers, m->team, i / 3);
            if (!name)
                b->flags |= 64;
            else if (i % 3 == 2)
                b->label = name;
        }
        if (page == EDIT_TEAM && i < 2)
            b->label = i ? m->drivers.engine[m->team] : m->drivers.team[m->team];
        for (int j = 0; j < 4; j++)
            b->neighbour[j] = (int8_t)data[at + 28 + j];
    }
    m->page = page;
    m->grid_exit = false;
    m->count = count;
    /* $7aa3c, $7aa54. Startup's Quick Race and Main Menu buttons
       share the return byte with the previous page's exit controls. */
    m->program[0x8408d] = m->program[0x8408c];
    m->program[0x8408c] = 0;
    m->focus = (int)word(header + 4);
    if (page == ABANDON_RACE || page == ABANDON_QUALIFYING)
        m->focus = 1;
    if (page == CHOOSE_TEAM)
        m->focus = m->team;
    if (page == GRAND_PRIX)
        m->focus = 0;
    if (m->focus >= count)
        m->focus = count - 1;
    for (int i = 0; i < count && (m->buttons[m->focus].flags & 69) != 1; i++)
        m->focus = (m->focus + 1) % count;
    return true;
}
MenuResult show(Menus *m, int page) {
    return select_page(m, page) ? MENU_ACTIVE : MENU_ERROR;
}
MenuResult show_map(Menus *m) {
    return show(m, word(track_record(m, m->track) + 8) ? MAP_RIGHT : MAP_LEFT);
}
static void select_initial_player(Menus *m) {
    /* $0018c..$00202. Set both defaults before the Startup menu. */
    int language = m->program[0x73f5e];
    bool ntsc = word(m->program + 0x73f5c) == 60;
    int player = ntsc ? 1 : language == 0 ? 5 : language == 1 ? 27 : 1;
    unsigned track = ntsc ? 0 : language == 0 ? 7 : language == 1 ? 6 : language == 2 ? 8 : 0;
    store_word(m->program + GAME_DATA + 0xfe, track);
    for (int team = 0; team < m->drivers.team_count; team++)
        for (int seat = 0; seat < 2; seat++)
            if (driver_number(&m->drivers, team, seat) == player)
                driver_select(&m->drivers, team, seat, true);
    memcpy(m->program + GAME_DATA + 0x8f6, m->drivers.car, sizeof m->drivers.car);
}

/* $76938. Language affects the defaults, not the English menu strings. */
static MenuResult confirm_language(Menus *m) {
    unsigned language = m->program[0x8408c];
    if (language >= 3)
        return MENU_ERROR;
    m->program[0x73f5e] = (Byte)language;
    m->program[METRIC] = m->program[0x8556e + language];
    store_word(m->program + GAME_DATA + 0x118, (uint16_t)(int8_t)m->program[METRIC]);
    store_word(m->program + SELECT_CIRCUIT + 4, m->program[0x85572 + language]);
    m->team = m->program[0x85576 + language];
    store_word(m->program + CHOOSE_TEAM + 4, m->team);
    store_word(m->program + CHOOSE_DRIVER + 4, m->program[0x8557a + language]);
    select_initial_player(m);
    m->track = (int)word(m->program + GAME_DATA + 0xfe);
    return show(m, STARTUP);
}

static Menus *open_page(const char *directory, int page) {
    Menus *m = calloc(1, sizeof *m);
    if (!m)
        return NULL;
    char path[640];
    if (strlen(directory) >= sizeof m->directory) {
        free(m);
        return NULL;
    }
    strcpy(m->directory, directory);
    snprintf(path, sizeof path, "%s/f1gp", directory);
    size_t copied = 0, total = 0;
    bool ok = read_data_file_into(path, m->program, sizeof m->program, &copied, &total) &&
              copied == sizeof m->program && total == sizeof m->program;
    if (!ok || memcmp(m->program + STARTUP + 23, "STARTUP MENU", 13)) {
        free(m);
        return NULL;
    }
    m->scene = -1;
    m->cursor_polls = word(m->program + CURSOR_INKS + 4);
    memcpy(m->event.random, m->program + 0x3a7dc, 5);
    m->aids = m->program[0x73f40 + 0x10a];
    transfer_options(m, false);
    internal_clock(m);
    if (!drivers_init(&m->drivers, m->program, sizeof m->program) || !select_page(m, page)) {
        free(m);
        return NULL;
    }
    if (page == STARTUP)
        select_initial_player(m);
    return m;
}
Menus *open_menus(const char *directory) {
    return open_page(directory, STARTUP);
}
Menus *open_language_menu(const char *directory) {
    return open_page(directory, LANGUAGE);
}
void close_menus(Menus *m) {
    free(m);
}
int selected_circuit(const Menus *m) {
    return m->track + 1;
}
unsigned driving_aids(const Menus *m) {
    return m->aids;
}

unsigned toggle_aid(Menus *m, unsigned n) {
    if (n < 6)
        m->aids ^= 1u << n;
    m->program[0x7404a] = (Byte)m->aids;
    return m->aids;
}

unsigned take_celebration(Menus *m) {
    if (m->crash) {
        unsigned scene = m->crash;
        m->crash = 0;
        return scene;
    }
    unsigned scene = m->celebration;
    m->celebration = scene == 31 && m->mode >= 4 ? 32 : 0;
    return scene < 32 || menu_options(m).animations ? scene : 0;
}

bool show_results(Menus *m, const Session *s, const Timing *timing) {
    /* $29494 retains the original player even after a driver change. */
    m->crash = 0;
    for (int i = 0; i < STARTERS; ++i) {
        if (s->cars[i].driver & 128) {
            const RaceCar *car = &s->cars[i].car;
            m->crash = crash_scene(m->program[0x74066], car->status, car->damage);
            break;
        }
    }
    for (int i = 0; i < STARTERS; ++i) {
        unsigned index = timing->order[i];
        const SessionCar *v = &s->cars[index];
        const Lap *lap = &timing->cars[index];
        m->result[i].number = v->driver & 63;
        m->result[i].team = result_team(&m->drivers, m->result[i].number - 1) + 1;
        m->result[i].laps = lap->lap ? lap->lap - 1 : 0;
        m->result[i].elapsed = lap->elapsed;
        m->result[i].finished = lap->finished;
    }
    m->program[GAME_DATA + 0x11a] = (Byte)timing->leader_lap;
    record_fastest_race_lap(m, s, timing);
    /* $006d4 and $00848. Quick Race stops after the podium. */
    m->celebration = 0;
    for (int rank = 0; rank < 3; ++rank) {
        if (s->cars[timing->order[rank]].driver & 128) {
            m->celebration = rank ? 30 : 31;
            break;
        }
    }
    m->season_review = false;
    /* $71c frees the circuit data for the winner's animation. */
    m->reload_track = m->mode == 4 && m->celebration == 31;
    m->result_choice = 0;
    if (m->mode == 5) {
        record_round(&m->event, s, timing);
        store_round(m, s, timing);
        calculate_standings(&m->standings, &m->event, &m->drivers, m->program);
        return select_page(m, CHAMPIONSHIP);
    }
    return select_page(m, RESULTS);
}

const Drivers *menu_drivers(const Menus *m) {
    return &m->drivers;
}
bool menu_editing(const Menus *m) {
    return m->editing != NULL;
}
/* $8122a..$81240. Names, filenames and paths share both inks
   and the remaining edit polls at $2aaa(a6). */
bool menu_cursor_poll(Menus *m) {
    if (--m->cursor_polls)
        return false;
    m->cursor_phase = !m->cursor_phase;
    m->cursor_polls = 8;
    return true;
}

/* $80f6e..8116c. The Amiga keymap returns 1..4 for the cursor keys. */
static void edit_character(const Menus *m, Byte *name, size_t *cursor, size_t limit,
                           Rect r, bool letters_only, unsigned ch) {
    size_t length = strlen((const char *)name);
    switch (ch) {
    case 1:
        *cursor = 0;
        return;
    case 2:
        *cursor = length;
        return;
    case 3:
        if (*cursor < length)
            ++(*cursor);
        return;
    case 4:
        if (*cursor)
            --(*cursor);
        return;
    case 8:
        if (!*cursor)
            return;
        --(*cursor);
        /* fall through */
    case 127:
        if (*cursor < length)
            memmove(name + *cursor, name + *cursor + 1, length - *cursor);
        return;
    }
    if (ch < 32 || ch > 126 || length >= limit)
        return;
    /* $77414. Team and engine names admit only letters and spaces. */
    if (letters_only && ch != ' ' && !(ch >= 'A' && ch <= 'Z') &&
        !(ch >= 'a' && ch <= 'z'))
        return;
    const Byte *width = m->program + SMALL_WIDTH;
    int pixels = string_pixels(m, name, false) + width[ch] + width[m->program[EDIT_CURSOR + 1]];
    if (r.left + 2 + pixels >= r.right)
        return;
    memmove(name + *cursor + 1, name + *cursor, length - *cursor + 1);
    name[(*cursor)++] = (Byte)ch;
}

void menu_character(Menus *m, unsigned ch) {
    if (m->editing)
        edit_character(m, m->edit_text, &m->cursor, m->edit_limit,
                       m->buttons[m->focus].box, m->page == EDIT_TEAM, ch);
}

/* $7c6ca reads the button's maximum length and $810ac checks
   the width including the cursor before moving the text. */
void requester_character(const Menus *m, FileRequester *r, unsigned ch) {
    if (!r->editing || (r->focus != 14 && r->focus != 18))
        return;
    const Byte *button = file_button(m, r->focus);
    bool file = r->focus == 14;
    size_t capacity = file ? sizeof r->name : sizeof r->path;
    size_t limit = word(button + 14);
    edit_character(m, (Byte *)(file ? r->name : r->path), &r->cursor,
                   limit < capacity ? limit : capacity - 1, bounds(button + 2), false, ch);
}

static int button_at(const Menus *m, int x, int y) {
    for (int i = 0; i < m->count; i++) {
        Rect r = m->buttons[i].box;
        if ((m->buttons[i].flags & 69) == 1 && x >= r.left && x <= r.right && y >= r.top &&
            y <= r.bottom)
            return i;
    }
    return -1;
}

/* $7ae80 and $7ac68. Only a momentary button under the pointer
   can be pressed again without a new down event. */
bool menu_mouse_repeat(const Menus *m, int x, int y) {
    return !m->view && !m->records && !m->editing && button_at(m, x, y) == m->focus &&
           (m->buttons[m->focus].flags & 0x82) == 2;
}

/* $80eec. The glyph ending at the clicked pixel is selected. */
static size_t text_position(const Menus *m, const Byte *name, size_t start, int edge, int x) {
    while (name[start]) {
        edge += m->program[SMALL_WIDTH + name[start]];
        if (edge >= x)
            break;
        ++start;
    }
    return start;
}

void requester_edit_point(const Menus *m, FileRequester *r, int x) {
    if (!r->editing || (r->focus != 14 && r->focus != 18))
        return;
    const char *name = r->focus == 14 ? r->name : r->path;
    Rect box = bounds(file_button(m, r->focus) + 2);
    size_t first = file_text_start(m, name, r->cursor, box);
    r->cursor = text_position(m, (const Byte *)name, first, box.left + 2, x);
}

/* $80edc..80f52. A click on another button commits the text before
   dispatching that button. A click within the field moves the cursor. */
bool menu_edit_point(Menus *m, int x, int y) {
    if (!m->editing)
        return false;
    int next = button_at(m, x, y);
    if (next < 0)
        return false;
    if (next != m->focus) {
        menu_input(m, FIRE);
        m->focus = next;
        return true;
    }
    m->cursor = text_position(m, m->edit_text, 0, m->buttons[m->focus].box.left + 2, x);
    return false;
}

bool menu_point(Menus *m, int x, int y) {
    if (calibrating(m))
        return false;
    if (m->records || m->view)
        return true;
    if (m->editing)
        return false;
    int next = button_at(m, x, y);
    if (next < 0)
        return false;
    m->focus = next;
    return true;
}

/* 29bf4 and 005a4. Keep the qualifying times across warm-up. */
void finish_qualifying(Menus *m, const Practice *practice) {
    Byte *game = m->program + GAME_DATA;
    game[0xfc] = 128;
    for (unsigned i = 0; i < 40; ++i) {
        Byte *time = game + 0x782 + i * 4;
        store_word(time, practice->best[i] >> 16);
        store_word(time + 2, practice->best[i]);
    }
    qualifying_grid(&m->event, m->program, practice->best, practice->order);
    memcpy(game + 0x83c, m->event.grid, m->event.entries);
}

bool leave_session(Menus *m) {
    /* $598..$5c8. Only a completed qualifying session displays the
       provisional grid before the warm-up and race choices. */
    if (m->phase == 1 && m->program[GAME_DATA + 0xfc])
        return show_grid(m) == MENU_ACTIVE;
    return select_page(m, m->mode == 3 ? MAIN_MENU : GRAND_PRIX);
}

bool close_qualifying_grid(Menus *m) {
    return m->page == GRID && m->phase == 1 && m->grid_exit && select_page(m, GRAND_PRIX);
}

/* $338..$34c. Quick Race and unrestricted practice return directly to
   their respective menus. Only Grand Prix sessions can be saved. */
bool freeze_session(Menus *m) {
    /* $e74..$eac. A saved championship in progress first shows the
       standings from the completed rounds, without the race sheets. */
    if (m->resume_after_review) {
        m->season_review = true;
        return select_page(m, CHAMPIONSHIP);
    }
    int page = m->mode == 0    ? STARTUP
               : m->mode == 3 ? MAIN_MENU
               : m->phase == 3 ? RACE_FROZEN
               : m->phase == 1 ? QUALIFYING_FROZEN
                               : PRACTICE_FROZEN;
    return select_page(m, page);
}

/* $9ea, $bbc. Only a single Grand Prix offers a repeat event. */
static MenuResult leave_results(Menus *m) {
    update_circuit_records(m);
    return show(m, m->mode == 0 ? STARTUP : m->mode == 4 ? RACE_AGAIN : MAIN_MENU);
}

/* $79142 and $7925e branch past the initial focus reset. Reopening
   the menu after a sheet retains the button selected at $7ab16. */
static MenuResult return_to_results(Menus *m) {
    if (!select_page(m, m->mode == 5 ? CHAMPIONSHIP : RESULTS))
        return MENU_ERROR;
    m->focus = m->result_choice;
    return MENU_ACTIVE;
}

static MenuResult cancel_abandon(Menus *m) {
    if (m->track_error)
        return show(m, TRACK_ERROR);
    if (m->scene == 19)
        return show(m, GRAND_PRIX);
    return freeze_session(m) ? MENU_ACTIVE : MENU_ERROR;
}

/* $16c tests bit 6 of the high byte of the track options word. */
void menu_track_options(Menus *m, unsigned options) {
    m->dry_only = (options & 0x4000) != 0;
}

/* $67e..$69e. Reuse the qualifying order after warm-up. Only an
   event without qualifying needs a new grid from $29e6a. */
MenuResult show_grid(Menus *m) {
    Byte *game = m->program + GAME_DATA;
    memcpy(game + 0x8f6, m->drivers.car, sizeof m->drivers.car);
    if (!game[0xfc]) {
        make_grid(&m->event, m->program);
        memcpy(game + 0x83c, m->event.grid, m->event.entries);
    }
    unsigned pole = m->event.grid[0] & 63;
    if (pole && pole <= 40) {
        store_word(game + 0x154, pole - 1);
        memcpy(game + 0x158, game + 0x782 + 4 * (pole - 1), 4);
    }
    m->grid_top = 64;
    return show(m, GRID);
}

/* $00522..$006ce, $0013c. A single event rolls once, on the first
   entry into warm-up or race. A season already has all sixteen rolls. */
static MenuResult start_stage(Menus *m, int choice) {
    static const Byte session_flags[] = {1, 0x40, 2};
    Event *e = &m->event;
    bool forecast = choice >= 2 && e->allowed_sessions != 24;
    m->phase = choice;
    select_session(e, m->program, choice);
    if (choice < 3) {
        m->program[0x74062] = (Byte)e->allowed_sessions;
        store_word(m->program + 0x7405e, e->minutes);
        m->program[0x74066] = session_flags[choice];
    }
    if (forecast) {
        if (m->mode == 4)
            e->weather[m->track] = race_random(e->random) < 248 ? 0 : 96;
        if (m->dry_only)
            e->weather[m->track] = 0;
        m->program[0x74064] = 0x80;
        if (e->weather[m->track])
            return show(m, choice == 2 ? NOTICE : WET_RACE);
    }
    return choice == 3 ? show_grid(m) : BEGIN_SESSION;
}

/* $7b104. Follow the same link through hidden and disabled buttons. */
static int neighbour(const Menus *m, MenuInput key) {
    int next = m->focus;
    for (int n = 0; n < m->count; n++) {
        next = m->buttons[next].neighbour[key];
        if (next < 0 || next >= m->count)
            break;
        if ((m->buttons[next].flags & 69) == 1)
            return next;
    }
    return -1;
}

/* $7bda0 and $7ad50. Analogue controls disconnect the menu stick.
   The direction latch at $2c50 is set only after a successful move.
   Fire takes priority over movement, then vertical over horizontal. */
static bool poll_menu_stick(Menus *m, const FileRequester *request, unsigned controls,
                            MenuInput *key) {
    if (m->program[ANALOG] || calibrating(m))
        controls = 0;
    if (!(controls & (ACCELERATE | BRAKE | TURN_LEFT | TURN_RIGHT)))
        m->stick_moved = false;
    if (controls & SHIFT) {
        /* Let momentary +/- and scroll buttons repeat. Across Windows
           page changes require release before selecting another action. */
        bool repeat = request ? !request->editing && (file_button(m, request->focus)[27] & 2)
                              : !m->editing && !m->view && !m->records &&
                                    (m->buttons[m->focus].flags & 2);
        bool fire = !m->stick_fire || (m->stick_repeat && repeat);
        m->stick_fire = true;
        m->stick_repeat = fire && repeat;
        if (fire)
            *key = FIRE;
        return fire;
    }
    m->stick_fire = false;
    /* $80d1e, $8116e. Wait for the opening fire to be released.
       While editing, repeat horizontal movement every two blanks. */
    if (request ? request->editing : m->editing != NULL) {
        size_t cursor = request ? request->cursor : m->cursor;
        const Byte *value = request ? (const Byte *)(request->focus == 14 ? request->name : request->path)
                                    : m->edit_text;
        if ((controls & TURN_LEFT) && cursor)
            *key = LEFT;
        else if (!(controls & TURN_LEFT) && (controls & TURN_RIGHT) && value[cursor])
            *key = RIGHT;
        else
            return false;
        return true;
    }
    if (m->stick_moved || m->view || m->records)
        return false;
    MenuInput direction;
    if (controls & ACCELERATE)
        direction = UP;
    else if (controls & BRAKE)
        direction = DOWN;
    else if (controls & TURN_LEFT)
        direction = LEFT;
    else if (controls & TURN_RIGHT)
        direction = RIGHT;
    else
        return false;
    if (request) {
        int next = file_button(m, request->focus)[28 + direction];
        if (next >= FILE_BUTTONS || !(file_button(m, next)[27] & 1))
            return false;
    } else if (neighbour(m, direction) < 0)
        return false;
    m->stick_moved = true;
    *key = direction;
    return true;
}

bool menu_joystick(Menus *m, unsigned controls, MenuInput *key) {
    return poll_menu_stick(m, NULL, controls, key);
}

bool requester_joystick(Menus *m, const FileRequester *r, unsigned controls, MenuInput *key) {
    return poll_menu_stick(m, r, controls, key);
}

/* $7b152. */
MenuResult menu_input(Menus *m, MenuInput key) {
    m->pressed = false;
    /* $7b1f4..$7b230. Keep the selected button depressed on the old
       page while the new page and its palette are being loaded. */
    bool sheet = result_sheet(m->scene) || menu_champion(m);
    if (key == FIRE && !m->editing && !m->view && !m->records &&
        m->shown.page == m->page && m->shown.scene == m->scene &&
        (m->buttons[m->focus].flags & 128) &&
        (sheet || valid(m->shown.box))) {
        m->pressed = true;
        draw_page(m);
        /* $7937a, $7a396. Unlike an ordinary panel, $7aa1c returns
           without restoring the background. The palette fades over
           the button last published by $7ac06, even in Fast Windows. */
        if (sheet)
            memcpy(m->shown.picture, m->screen, sizeof m->screen);
    }
    if (m->page == CALIBRATION) {
        if (calibrating(m)) {
            if (key == BACK)
                abort_calibration(m);
        } else if (key == BACK || key == FIRE)
            return store_controls(m);
        return MENU_ACTIVE;
    }
    if (m->records || m->view) {
        if (key == FIRE || key == BACK)
            m->records = m->view = false;
        return MENU_ACTIVE;
    }
    Button *b = &m->buttons[m->focus];
    if (key == FIRE && (b->flags & 2) && !m->editing)
        m->pressed = true;
    if (m->page == NOTICE && (key == FIRE || key == BACK)) {
        if (!m->track_error)
            return BEGIN_SESSION;
        /* $7ee, $ab8, $b36, $b78 and $c10. Only the championship
           keeps the event alive after a failed track read. */
        if (m->mode == 5)
            return show(m, TRACK_ERROR);
        m->track_error = false;
        return show(m, m->mode == 0 ? STARTUP : MAIN_MENU);
    }
    if (m->page == TRACK_ERROR && (key == FIRE || key == BACK)) {
        if (key == BACK || m->focus == 2)
            return show(m, ABANDON_RACE);
        if (m->focus == 1)
            return FILE_ACTION;
        m->track_error = false;
        return show_map(m); /* $c2a returns to $bec on the same round. */
    }
    if (m->page == WET_RACE && (key == FIRE || key == BACK)) {
        if (key == FIRE && b->id == 0 && open_setup(m, word(m->program + SETUP_DRIVER))) {
            m->wet_setup = true;
            return MENU_ACTIVE;
        }
        return show_grid(m);
    }
    if ((m->page == RACE_COMPLETED || m->page == SEASON_COMPLETE || m->page == ABANDON_SEASON) &&
        (key == FIRE || key == BACK))
        return season_input(m, key);
    if (setup_active(m) && (key == FIRE || key == BACK))
        return setup_input(m, key);
    if (m->editing) {
        if (key == FIRE)
            memcpy(m->editing, m->edit_text, strlen((const char *)m->edit_text) + 1);
        if (key == BACK || key == FIRE) {
            store_word(m->program + b->variable + 2, (unsigned)m->cursor);
            m->editing = NULL;
        } else
            menu_character(m, key == LEFT ? 4 : key == RIGHT ? 3 : key == UP ? 1 : 2);
        return MENU_ACTIVE;
    }
    if (m->page == FASTEST_LAPS && (key == BACK || key == FIRE))
        return m->result_choice == 7 ? show(m, SEASON_COMPLETE) : return_to_results(m);
    if (m->page == FINISH_TIMES || m->page == DRIVER_TABLE || m->page == TEAM_TABLE ||
        m->page == SEASON_TABLE) {
        if (key == BACK || (key == FIRE && b->id == 2))
            return return_to_results(m);
        if (key == UP || key == DOWN || key == FIRE) {
            int id = key == UP ? 1 : key == DOWN ? 3 : b->id;
            int top = -1, bottom = 49, deltas = 0x793ba;
            if (m->page == SEASON_TABLE) {
                bottom = season_driver_count(m) - 12;
                deltas = 0x7a08a;
            } else if (m->page != FINISH_TIMES) {
                top = -10;
                bottom = scoring_count(m) - 2;
                deltas = 0x79cc0;
            }
            if (id < 5)
                m->grid_top += (int8_t)m->program[deltas + id];
            if (m->grid_top > bottom)
                m->grid_top = bottom;
            if (m->grid_top < top)
                m->grid_top = top;
            return MENU_ACTIVE;
        }
    }
    if (m->page == GRID) {
        if (key == BACK || (key == FIRE && b->id == 2)) {
            m->focus = 2;
            m->grid_exit = true;
            if (m->phase == 1)
                return LEAVE_GRID;
            /* $6a4..$6be. The race flag is still clear while the
               player views the grid, even without qualifying. */
            m->program[0x74062] = (Byte)m->event.allowed_sessions;
            store_word(m->program + 0x7405e, m->event.minutes);
            m->program[0x74066] = 0x80;
            return BEGIN_SESSION;
        }
        if (key == UP || key == DOWN || key == FIRE) {
            int id = key == UP ? 0 : key == DOWN ? 4 : b->id;
            m->grid_top += (int8_t)m->program[0x789dc + id];
            if (m->grid_top < -704)
                m->grid_top = -704;
            if (m->grid_top > 64)
                m->grid_top = 64;
            return MENU_ACTIVE;
        }
    }
    if (key == BACK) {
        if (m->page == RESULTS)
            return leave_results(m);
        if (m->page == CHAMPIONSHIP)
            return leave_championship_results(m);
        if (m->page == RACE_FROZEN || m->page == QUALIFYING_FROZEN || m->page == PRACTICE_FROZEN)
            return RESUME_SESSION;
        if (m->page == ABANDON_RACE || m->page == ABANDON_QUALIFYING)
            return cancel_abandon(m);
        if (m->page == GRAND_PRIX)
            return show(m, m->mode == 5 ? ABANDON_RACE : RACE_AGAIN);
        if (m->page == GAME_OPTIONS)
            return close_options(m);
        if (m->page == SET_DATE)
            return show(m, PREFERENCES);
        if (m->page == RECALIBRATE)
            return store_controls(m);
        if (m->page == PREFERENCES)
            return leave_preferences(m);
        if (m->page == RACE_OPTIONS || m->page == ABOUT_FIRST || m->page == ABOUT_OTHER)
            return show(m, GAME_OPTIONS);
        if (m->page == CHOOSE_DRIVER || m->page == CONFIRM_DRIVERS)
            return show(m, CHOOSE_TEAM);
        if (m->page == EDIT_TEAM)
            return show(m, CHOOSE_DRIVER);
        if (m->page == LANGUAGE)
            return confirm_language(m);
        if (m->page == STARTUP)
            return QUIT_GAME;
        if (m->page == MAIN_MENU)
            return show(m, EXIT_GAME);
        if (m->page == MAP_LEFT || m->page == MAP_RIGHT)
            return show(m, m->mode == 0 ? STARTUP : m->mode == 5 ? MAIN_MENU : SELECT_CIRCUIT);
        if (m->page != HELP_OPTIONS)
            return show(m, MAIN_MENU);
        b = &m->buttons[12];
    } else if (key >= LEFT && key <= DOWN) {
        int next = neighbour(m, key);
        if (next >= 0)
            m->focus = next;
        return MENU_ACTIVE;
    }
    if (!(b->flags & 1))
        return MENU_ACTIVE;
    if (change_option(m, b))
        return MENU_ACTIVE;
    if (b->action == 0x7c6ca) {
        if (m->page == CHOOSE_DRIVER)
            m->editing = driver_name(&m->drivers, m->team, b->id / 3);
        else
            m->editing = b->id ? m->drivers.engine[m->team] : m->drivers.team[m->team];
        if (!m->editing)
            return MENU_ERROR;
        m->shown.edited = true;
        m->edit_limit = word(m->program + b->variable);
        size_t capacity = m->page == CHOOSE_DRIVER ? 24 : 13;
        if (m->edit_limit >= capacity)
            m->edit_limit = capacity - 1;
        size_t length = strlen((const char *)m->editing);
        m->cursor = word(m->program + b->variable + 2);
        if (m->cursor > length)
            m->cursor = length;
        /* $8122a swaps the two ink registers in place. Opening a
           different field leaves their order unchanged. */
        memcpy(m->edit_text, m->editing, length + 1);
        return MENU_ACTIVE;
    }
    if (b->action == 0x7bb58 || b->action == 0x7bb78) {
        driver_select(&m->drivers, m->team, b->id / 3, b->action == 0x7bb58);
        return MENU_ACTIVE;
    }
    if (b->action == 0x7b95c)
        m->program[b->variable] = (Byte)b->id;
    if (b->action == 0x7bb14)
        m->program[b->variable] = 255;
    if (b->action == 0x7bb36)
        m->program[b->variable] = 0;
    if (!(b->flags & 128))
        return MENU_ACTIVE;

    /* 7709c, 770e4 and the branch table at 7715a. */
    int choice = b->id;
    switch (m->page) {
    case CHAMPIONSHIP:
        m->result_choice = choice;
        m->grid_top = -1;
        if (choice < 7) {
            static const int sheets[] = {FINISH_TIMES, FASTEST_LAPS, FASTEST_LAPS, FASTEST_LAPS,
                                         DRIVER_TABLE, TEAM_TABLE,   SEASON_TABLE};
            return show(m, sheets[choice]);
        }
        return leave_championship_results(m);
    case RESULTS:
        m->result_choice = choice;
        m->grid_top = -1;
        if (choice >= 2)
            return leave_results(m);
        return show(m, choice == 0 ? FINISH_TIMES : FASTEST_LAPS);
    case RACE_AGAIN:
        if (choice)
            return show(m, MAIN_MENU);
        return m->reload_track ? show_map(m) : SINGLE_RACE;
    case RACE_FROZEN:
    case QUALIFYING_FROZEN:
    case PRACTICE_FROZEN:
        if (choice == 0)
            return RESUME_SESSION;
        if (choice == m->count - 2)
            return FILE_ACTION;
        if (choice == 1)
            return ACCELERATED_TIME;
        if (m->page == QUALIFYING_FROZEN)
            return show(m, ABANDON_QUALIFYING);
        if (m->page == RACE_FROZEN)
            return show(m, m->mode == 5 ? ABANDON_RACE : RACE_AGAIN);
        return show(m, GRAND_PRIX);
    case ABANDON_RACE:
    case ABANDON_QUALIFYING:
        /* $7bb14 sets Yes to -1, $7bb36 sets No to zero. */
        if (choice)
            return cancel_abandon(m);
        m->track_error = false;
        return show(m, m->page == ABANDON_RACE ? MAIN_MENU : GRAND_PRIX);
    case LANGUAGE:
        return confirm_language(m);
    case STARTUP:
        /* $770bc and $77126 reuse the control saved at $7ab16. */
        store_word(m->program + STARTUP + 4, choice);
        if (m->program[0x8408c])
            return show(m, MAIN_MENU);
        m->mode = 0;
        if (m->repeat_quick)
            return QUICK_RACE;
        m->track = (int)word(m->program + GAME_DATA + 0xfe);
        return show_map(m);
    case GRAND_PRIX:
        if (choice == 4)
            return show(m, m->mode == 5 ? ABANDON_RACE : RACE_AGAIN);
        return start_stage(m, choice);
    case MAIN_MENU:
        store_word(m->program + MAIN_MENU + 4, choice);
        switch (choice) {
        case 0:
            return show(m, CHOOSE_TEAM);
        case 1:
            return show(m, LOAD_SAVE);
        case 2:
            for (int i = 0; i < 6; i++)
                m->program[0x83e0c + i] = (m->aids >> i) & 1 ? 255 : 0;
            return show(m, HELP_OPTIONS);
        case 3:
        case 4:
            m->mode = choice;
            return show(m, SELECT_CIRCUIT);
        case 5:
            m->mode = 5;
            start_season(&m->event);
            m->track = m->event.track;
            return show_map(m);
        case 6:
            transfer_options(m, false);
            return show(m, GAME_OPTIONS);
        case 7:
            return show(m, EXIT_GAME);
        }
        break;
    /* 771e4..773ba. The selected driver flags are shared across teams. */
    case CHOOSE_TEAM:
        m->team = choice;
        store_word(m->program + CHOOSE_TEAM + 4, choice);
        return show(m, CHOOSE_DRIVER);
    case CHOOSE_DRIVER:
        /* $7ab16, $7acf4. The driver panels reopen on the last exit
           control, including the return from editing a team at $77388. */
        store_word(m->program + CHOOSE_DRIVER + 4, choice);
        return show(m, choice == 6 ? EDIT_TEAM : choice == 7 ? CHOOSE_TEAM : CONFIRM_DRIVERS);
    case EDIT_TEAM:
        store_word(m->program + EDIT_TEAM + 4, choice);
        return show(m, CHOOSE_DRIVER);
    case CONFIRM_DRIVERS:
        store_word(m->program + CONFIRM_DRIVERS + 4, choice);
        /* $773a2 tests the returned byte, -1 for OK and 0 for Re-Select. */
        if (choice != 0)
            return show(m, CHOOSE_TEAM);
        m->program[0x73f40 + 0xfa] = 0x80;
        m->program[0x73f40 + 0xfb] = 0;
        return show(m, MAIN_MENU);
    case EXIT_GAME:
        return choice ? show(m, MAIN_MENU) : QUIT_GAME;
    case HELP_OPTIONS:
        m->aids = 0;
        for (int i = 0; i < 6; i++)
            if (m->program[0x83e0c + i])
                m->aids |= 1u << i;
        return show(m, MAIN_MENU);
    case LOAD_SAVE:
        /* $77652 reuses the selection saved at $7ab16. */
        store_word(m->program + LOAD_SAVE + 4, choice);
        return choice == 7 ? show(m, MAIN_MENU) : FILE_ACTION;
    case GAME_OPTIONS:
        /* $77a96, $77b16 and $77b40 return through $7acf4 with
           the previous exit button still at page offset four. */
        store_word(m->program + GAME_OPTIONS + 4, choice);
        if (choice == 0)
            return show(m, ABOUT_FIRST);
        if (choice == 1)
            return show(m, RACE_OPTIONS);
        if (choice == 2)
            return show(m, PREFERENCES);
        return close_options(m);
    case ABOUT_FIRST:
        store_word(m->program + ABOUT_FIRST + 4, choice);
        return show(m, choice ? GAME_OPTIONS : ABOUT_OTHER);
    case ABOUT_OTHER:
        store_word(m->program + ABOUT_OTHER + 4, choice);
        return show(m, choice ? GAME_OPTIONS : ABOUT_FIRST);
    case RACE_OPTIONS:
        return show(m, GAME_OPTIONS);
    case PREFERENCES:
        store_word(m->program + PREFERENCES + 4, choice);
        return choice == 11 ? show(m, SET_DATE) : leave_preferences(m);
    case RECALIBRATE:
        store_word(m->program + RECALIBRATE + 4, choice);
        return choice ? store_controls(m) : CONFIGURE;
    case SET_DATE:
        return show(m, PREFERENCES);
    case SELECT_CIRCUIT:
        /* $77f1e remembers the list selection independently of the
           Previous and Next buttons on the circuit map. */
        store_word(m->program + SELECT_CIRCUIT + 4, choice);
        m->track = choice;
        return show_map(m);
    case MAP_LEFT:
    case MAP_RIGHT:
        if (choice == 0) {
            m->records = true;
            return MENU_ACTIVE;
        }
        m->program[MAP_LEFT + 5] = m->program[MAP_RIGHT + 5] = (Byte)choice;
        if (choice == 4) {
            m->view = true;
            return MENU_ACTIVE;
        }
        if (choice == 2) {
            if (m->mode == 0)
                return QUICK_RACE;
            if (m->mode == 5)
                return SEASON;
            return m->mode == 3 ? PRACTICE : SINGLE_RACE;
        }
        m->track = (m->track + (choice == 1 ? 15 : 1)) & 15;
        return show_map(m);
    }
    return MENU_ERROR;
}

FileGroup file_group(const Menus *m) {
    if (m->mode >= 4 &&
        (m->page == RACE_FROZEN || m->page == QUALIFYING_FROZEN || m->page == PRACTICE_FROZEN) &&
        m->focus == m->count - 2)
        return LIVE_GAME;
    if ((m->page == LOAD_SAVE && m->focus == 0) ||
        ((m->page == RACE_COMPLETED || m->page == SEASON_COMPLETE || m->page == TRACK_ERROR) &&
         m->focus == 1))
        return SEASON_GAME;
    if (m->page == SETUP_MENU && (m->focus == 1 || m->focus == 2))
        return SINGLE_SETUP;
    if (m->page != LOAD_SAVE || m->focus < 1 || m->focus > 6)
        return NO_GROUP;
    return (FileGroup)((m->focus + 1) / 2);
}
bool saving_file(const Menus *m) {
    if (file_group(m) == SEASON_GAME || file_group(m) == LIVE_GAME)
        return m->page != LOAD_SAVE;
    return !(m->focus & 1);
}

/* $78518, $7a85a, $7a8b4, $7a902 and $7a95a. These callers clear
   the saved selection when the requester returns, even on cancel.
   $77652 and $7a99e keep it in Load/Save and Season Complete. */
void menu_file_closed(Menus *m) {
    if (m->page == SETUP_MENU || m->page == RACE_FROZEN || m->page == QUALIFYING_FROZEN ||
        m->page == PRACTICE_FROZEN || m->page == RACE_COMPLETED || m->page == TRACK_ERROR)
        m->focus = 0;
}

bool menu_transfer(Menus *m, FILE *stream) {
    if (file_group(m) == SEASON_GAME)
        return transfer_season(m, stream, saving_file(m));
    if (file_group(m) == SINGLE_SETUP)
        return transfer_setup(m, stream, saving_file(m));
    bool ok =
        transfer_data(stream, saving_file(m), file_group(m), &m->drivers, m->program + 0x73f40);
    if (ok && file_group(m) == CAR_SETUPS && !saving_file(m))
        transfer_options(m, false);
    return ok;
}

/* $7d1fc..$7d21a reports error 15 through the shared OK requester.
   $c3a uses type 3 with the failed circuit number unchanged. Like the
   original $f44/$ce4, reloading advances past that round. A type 3
   save on the final circuit has no valid next round and is rejected. */
MenuResult circuit_error(Menus *m) {
    m->track_error = true;
    return show(m, NOTICE);
}

const char *track_save_warning(const Menus *m) {
    if (m->page != TRACK_ERROR)
        return NULL;
    if (m->track == 15)
        return "This Amiga save cannot be resumed after the final round. "
               "Choose Retry to keep racing. Save a copy anyway?";
    return "Loading this Amiga save will skip the unavailable round. "
           "Choose Retry to stay on this circuit. Save anyway?";
}

MenuResult circuit_ready(Menus *m, unsigned laps) {
    m->reload_track = false;
    memcpy(m->program + 0x74836, m->drivers.car, sizeof m->drivers.car);
    m->program[0x7404a] = (Byte)m->aids;
    store_word(m->program + 0x7403e, m->track);
    m->program[0x74066] = 0;
    m->program[0x74064] = 0;
    if (m->mode != 5)
        m->event.weather[m->track] = 0;
    store_word(m->program + 0x74070, (unsigned)driver_count(&m->drivers));
    m->program[GAME_DATA + 0xfc] = 0;
    prepare_event(&m->event, m->program, m->mode, m->track, laps);
    store_word(m->program + 0x74046, m->event.laps);
    store_word(m->program + 0x3a7f2, 12);
    if (m->mode == 0) {
        m->repeat_quick = true;
        /* 0081a..00848. Quick race generates its grid without the grid page. */
        m->phase = 3;
        m->program[0x74066] = 0x80;
        store_word(m->program + 0x7405e, m->event.minutes);
        make_grid(&m->event, m->program);
        return BEGIN_SESSION;
    }
    if (m->mode == 3) {
        m->phase = 0;
        /* 00adc. Unrestricted practice uses a separate time limit. */
        m->event.minutes = 0x4000;
        store_word(m->program + 0x7405e, m->event.minutes);
        return BEGIN_SESSION;
    }
    m->program[0x74062] = (Byte)m->event.allowed_sessions;
    return show(m, GRAND_PRIX);
}
Event *menu_event(Menus *m) {
    return &m->event;
}
unsigned menu_phase(const Menus *m) {
    return m->phase;
}
const uint8_t *menu_program(const Menus *m, size_t *length) {
    *length = sizeof m->program;
    return m->program;
}
