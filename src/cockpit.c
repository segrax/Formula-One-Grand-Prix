/* Amiga disk 2, f1gp. Addresses in comments are file offsets.
   The source sheet packs four words per group of sixteen pixels.
   The display routines split them across four 8000-byte planes. */
#include "cockpit_internal.h"
#include "data_file.h"
#include <stdio.h>
#include <string.h>

/* 67410. The copper receives 0,3,5,...,15 for the eight component levels. */
static unsigned component(unsigned n) {
    n &= 7;
    return n ? (2 * n + 1) * 17 : 0;
}

/* 3a4ae */
static void unpack(uint8_t *out, const uint8_t *group) {
    for (int i = 0; i < 16; ++i) {
        unsigned mask = 0x8000u >> i;
        unsigned ink = 0;
        for (int plane = 0; plane < 4; ++plane)
            if (word(group + plane * 2) & mask)
                ink |= 1u << plane;
        out[i] = (uint8_t)ink;
    }
}

bool load_cockpit(Cockpit *c, const uint8_t *program, size_t length) {
    if (!c || !program || length < 0x75126 || word(program + REV_TABLES) != 78)
        return false;
    memset(c, 0, sizeof *c);
    c->available_assists = 63;
    c->opposition = program[0x74051];
    c->lap = 1;
    c->rpm_scale = (uint16_t)word(program + 0x3a96a);
    c->timer_step = (uint16_t)(word(program + 0x34394) * 1000u >> 16);
    for (int i = 0; i < 16; ++i) {
        unsigned rgb = word(program + PALETTE + i * 2);
        c->colour[i] = component(rgb >> 8) << 16 | component(rgb >> 4) << 8 | component(rgb);
    }
    for (int y = 0; y < 200; ++y)
        for (int x = 0; x < WIDTH; x += 16)
            unpack(c->sheet[y] + x, program + SHEET + y * 160 + x / 2);
    memcpy(c->digits, program + FONT + ('0' - 32) * 8, 80);
    memcpy(c->digits[10], program + FONT + ('-' - 32) * 8, 8);
    memcpy(c->decimal, program + FONT + ('.' - 32) * 8, 8);
    memcpy(c->brackets[0], program + FONT + ('[' - 32) * 8, 8);
    memcpy(c->brackets[1], program + FONT + (']' - 32) * 8, 8);
    memcpy(c->tachometer, program + REV_TABLES, sizeof c->tachometer);
    memcpy(c->instruments, program + INSTRUMENTS, sizeof c->instruments);
    memcpy(c->names, program + 0x7485e, sizeof c->names);
    memcpy(c->font, program + FONT, sizeof c->font);
    memcpy(c->messages, program + 0x2dbeb, sizeof c->messages);
    memcpy(c->monitor_labels, program + 0x2db94, sizeof c->monitor_labels);
    /* $2d89c. The first two circuit strings are country and venue. */
    unsigned track = word(program + 0x7403e) & 15;
    unsigned at = 0x74e26 + word(program + 0x74e26 + track * 2) + 10;
    if (at >= 0x75126)
        return false;
    const uint8_t *end = program + 0x75126;
    const uint8_t *place = memchr(program + at, 0, 0x75126 - at);
    if (!place || !memchr(place + 1, 0, (size_t)(end - place - 1)))
        return false;
    snprintf((char *)c->monitor_title, sizeof c->monitor_title, "%s - %s",
             (const char *)program + at, (const char *)place + 1);
    memcpy(c->panels, program + 0x67868, sizeof c->panels);
    return true;
}

/* 68c2c. Each TRK starts with two 256 by 8 strips, stored one above
   the other with the source sheet's 160-byte stride. The blitter reads
   two consecutive copies so the skyline wraps at 512 pixels. */
bool load_horizon(Cockpit *c, const char *track_file) {
    if (!c || !track_file)
        return false;
    uint8_t data[0xa00];
    size_t length = 0;
    if (!read_data_file_into(track_file, data, sizeof data, &length, NULL) ||
        length != sizeof data)
        return false;
    for (int y = 0; y < 8; ++y)
        for (int x = 0; x < 256; x += 16) {
            const uint8_t *group = data + 160 * y + x / 2;
            unpack(c->skyline[y] + x, group);
            unpack(c->skyline[y] + 256 + x, group + 0x500);
        }
    return true;
}

/* 716b4, 68cc6 and 68d54. The first and last words of the 22-word
   blit are masked. The first visible pixel therefore starts at +16. */
void draw_backdrop(const Cockpit *c, int horizon, uint16_t heading, bool hide_horizon,
                   bool grey_ground, uint32_t *pixels) {
    unsigned phase = (heading >> 5) + 16;
    if (horizon > TOP)
        horizon = TOP;
    for (int y = 0; y < BOTTOM; ++y) {
        uint32_t *line = pixels + WIDTH * y;
        if (!hide_horizon && y < horizon && y >= horizon - 8) {
            const uint8_t *sky = c->skyline[y + 8 - horizon];
            for (int x = 0; x < WIDTH; ++x)
                line[x] = c->colour[sky[(phase + x) & 511]];
        } else {
            uint32_t colour = c->colour[y < horizon ? 6 : grey_ground ? 7 : 4];
            for (int x = 0; x < WIDTH; ++x)
                line[x] = colour;
        }
    }
}

/* 682da. Both dimensions in the original are DBRA counters. */
void light_panel(const Cockpit *c, uint32_t *pixels, int src, int dst, int rows,
                 int groups) {
    if (src / 160 + rows > 200 || dst / 40 + rows > 200 || src % 160 * 2 + groups * 16 > WIDTH ||
        dst % 40 * 8 + groups * 16 > WIDTH)
        return;
    for (int y = 0; y < rows; ++y) {
        const uint8_t *line = c->sheet[src / 160 + y] + src % 160 * 2;
        uint32_t *out = pixels + dst * 8 + WIDTH * y;
        for (int x = 0; x < groups * 16; ++x)
            out[x] = c->colour[line[x]];
    }
}

/* 69088..6915a. The panel slides off the right edge after the start. */
void draw_start_lights(const Cockpit *c, unsigned stage, unsigned lamps, uint32_t *pixels) {
    if (stage < 1 || stage > 6)
        return;
    int offset = (6 - (int)stage) * 2;
    int width = stage == 6 ? 5 : (int)stage;
    light_panel(c, pixels, 0xa70, 0x15c + offset, 47, width);
    if (stage == 6)
        light_panel(c, pixels, 0x1718, 0x486, 6, 1);
    if (lamps & 1)
        light_panel(c, pixels, 0xe08, 0x24c + offset, 14, width);
    else if (lamps & 2)
        light_panel(c, pixels, 0x1bc8, 0x5bc + offset, 14, width);
}

/* 675ec, 691e2 and 69346. Source and screen addresses are byte
   displacements in the interleaved sheet and a single plane respectively. */
static void copy_rect(const Cockpit *c, Line *screen, unsigned src, unsigned dst, unsigned rows,
                      unsigned groups) {
    unsigned x = (src % 160) * 2, y = src / 160;
    unsigned dx = (dst % 40) * 8, dy = dst / 40;
    if (y + rows > 200 || dy + rows > 200 || x + groups * 16 > WIDTH || dx + groups * 16 > WIDTH)
        return;
    for (unsigned i = 0; i < rows; ++i)
        memcpy(screen[dy + i] + dx, c->sheet[y + i] + x, groups * 16);
}

unsigned lcd_source(unsigned row) {
    return row == 10   ? 0x44086 - SHEET
           : row == 11 ? 0x44626 - SHEET
                       : 0x3f4be - SHEET + (row % 6) * 960 + (row / 6) * 80;
}

static void lcd_row(const Cockpit *c, Line *screen, unsigned row) {
    copy_rect(c, screen, lcd_source(row), 0x1cca + (row & 1) * 360, 6, 10);
}

/* 68300 and 6845c. Warning lamps carry a separate one-bit mask. */
static void instrument(const Cockpit *c, Line *screen, unsigned index) {
    const uint8_t *entry = c->instruments + index * 8;
    copy_rect(c, screen, word(entry), word(entry + 2), word(entry + 4), word(entry + 6));
}

void lamp(const Cockpit *c, Line *screen, uint32_t *pixels, unsigned index) {
    const uint8_t *entry = c->instruments + (0x6854c - INSTRUMENTS) + index * 12;
    unsigned src = word(entry), dst = word(entry + 2), mask = word(entry + 8);
    unsigned x = dst % 40 * 8 + word(entry + 10), y = dst / 40;
    unsigned width = word(entry + 6) * 16, height = word(entry + 4);
    if (x + width > WIDTH || y + height > 200 || src % 160 * 2 + width > WIDTH ||
        mask % 160 * 2 + width > WIDTH || src / 160 + height > 200 || mask / 160 + height > 200)
        return;
    for (unsigned j = 0; j < height; ++j)
        for (unsigned i = 0; i < width; ++i) {
            bool keep = (c->sheet[mask / 160 + j][mask % 160 * 2 + i] & 1) != 0;
            uint8_t ink = c->sheet[src / 160 + j][src % 160 * 2 + i];
            if (screen)
                screen[y + j][x + i] = (uint8_t)((keep ? screen[y + j][x + i] : 0) | ink);
            else if (!keep)
                pixels[(y + j) * WIDTH + x + i] = c->colour[ink];
        }
}

/* 69272. Each record is a chain of bottom-to-top, 16-pixel strips. */
static void rev_strip(const Cockpit *c, Line *screen, int table, int index) {
    const uint8_t *data = c->tachometer;
    unsigned p = REV_STRIPS - REV_TABLES + word(data + (table - REV_TABLES) + index);
    while (p + 4 <= sizeof c->tachometer) {
        unsigned count = word(data + p) + 1, dst = word(data + p + 2);
        unsigned x = (dst % 160) * 2, y = dst / 160;
        p += 4;
        if (p + count * 8 > sizeof c->tachometer || x + 16 > WIDTH || y >= 200 || count > y + 1)
            return;
        for (unsigned i = 0; i < count; ++i, p += 8)
            unpack(screen[y - i] + x, data + p);
        if (p + 2 > sizeof c->tachometer || !word(data + p))
            return;
    }
}

static int rev_step(const Cockpit *c, int rpm) {
    int step = rpm <= 7400 ? 0 : ((rpm - 7400) * c->rpm_scale >> 14) * 2;
    return step > 76 ? 76 : step;
}

/* $2d252. The signed byte counts from $7c to $80. */
static void update_speed(Cockpit *c, const RaceCar *car) {
    if (!c->speed_delay || --c->speed_delay == 0) {
        c->indicated_speed = car->speed;
        c->speed_delay = 4;
    }
}

void update_instruments(Cockpit *c, const RaceCar *car, bool selecting_tyres) {
    /* $2d23e skips the counter while the tyre selector owns the LCD.
       The rev counter still runs at $3956e. */
    if (!selecting_tyres)
        update_speed(c, car);
    if (rev_step(c, car->rpm))
        c->tachometer_active = true;
}

/* $3a2f4. Tyre fitting and a fresh cockpit start the rev counter
   from its empty strip and poll the LCD before the usual $3956e. */
void reset_instruments(Cockpit *c, const RaceCar *car, bool selecting_tyres) {
    c->tachometer_active = false;
    if (!selecting_tyres)
        c->speed_delay = 0;
    update_instruments(c, car, selecting_tyres);
}

/* $3c588. Both screen buffers are painted on consecutive frames.
   External views also release the lap hold but have no instruments. */
void refresh_view(Cockpit *c, const RaceCar *cockpit_car, bool selecting_tyres) {
    if (!c->redraw)
        return;
    c->lap_display.until = 0;
    if (cockpit_car)
        reset_instruments(c, cockpit_car, selecting_tyres);
    c->redraw <<= 1;
}

/* $39408 and $39436. Returning to step zero draws the first needle
   strip, whereas a newly cleared counter has no needle yet. */
static void rev_counter(const Cockpit *c, Line *screen, int rpm) {
    for (int i = 12; i <= 24; i += 2)
        rev_strip(c, screen, 0x377ba, i);
    int step = rev_step(c, rpm);
    if (!step && !c->tachometer_active)
        return;
    rev_strip(c, screen, 0x376ba, step);
    for (int i = c->tachometer[2 + step] - 2; i >= 12 && i <= 24; i -= 2)
        rev_strip(c, screen, 0x377e2, i);
}

/* 257f6, 2ce7a and 68986. Seven pixels per character, including spacing. */
static void digits(const Cockpit *c, Line *screen, int x, int y, unsigned value, int count,
                   bool leading_space) {
    bool missing = value == UINT32_MAX;
    for (int i = count - 1; i >= 0; --i) {
        const uint8_t *dots = c->digits[missing ? 10 : value % 10];
        if (leading_space && i == 0 && !value)
            dots = NULL;
        for (int row = 0; row < 8; ++row)
            for (int b = 0; b < 7; ++b)
                screen[y + row][x + 7 * i + b] = dots && (dots[row] & (128 >> b)) ? 0 : 12;
        value /= 10;
    }
}

/* 2ce90, 2cf7c. Punctuation is already on the display backing. */
static void lap_time(const Cockpit *c, Line *screen, int y, unsigned ms, bool full) {
    bool valid = ms < 600000;
    digits(c, screen, 179, y, valid ? ms / 60000 : UINT32_MAX, 1, false);
    digits(c, screen, 190, y, valid ? ms / 1000 % 60 : UINT32_MAX, 2, false);
    digits(c, screen, 208, y, valid && full ? ms % 1000 : UINT32_MAX, 3, false);
}

/* $26c70, $26da8 and $26ea2. At the line the race LCD temporarily
   borrows the practice backing. $27050 holds the best before this lap,
   while the practice display immediately reflects any improvement. */
void update_lap_display(Cockpit *c, const Session *s, const Timing *before, const Timing *after,
                        int viewed, bool external) {
    LapDisplay *lcd = &c->lap_display;
    lcd->winner = after->winner && after->winner <= STARTERS
                      ? s->cars[after->winner - 1].driver & 63
                      : 0;
    /* $26ed6 calls $3a290 when the race display returns. It presets
       the speed counter to $7f, forcing a reading before $3956e. */
    if (!external && (unsigned)viewed < STARTERS && s->phase == 3 && lcd->until &&
        s->elapsed >= lcd->until && (s->cars[viewed].driver & 63) == lcd->driver) {
        c->speed_delay = 1;
        update_speed(c, &s->cars[viewed].car);
    }
    if (external || (unsigned)viewed >= STARTERS || s->elapsed >= lcd->until ||
        (s->cars[viewed].driver & 63) != lcd->driver)
        lcd->until = 0;
    unsigned first = after->fastest[0];
    if (s->phase == 3 && first < STARTERS && after->cars[first].best < before->cars[first].best) {
        lcd->fastest_driver = s->cars[first].driver & 63;
        lcd->fastest = after->cars[first].best;
        lcd->fastest_until = s->elapsed + 5000;
    }
    if (external || (unsigned)viewed >= STARTERS)
        return;
    const Lap *old = &before->cars[viewed], *lap = &after->cars[viewed];
    if (!old->lap || lap->lap <= old->lap || old->start == 0xc0000000u ||
        lap->start == 0xc0000000u || lap->last >= 0x10000000)
        return;
    lcd->driver = s->cars[viewed].driver & 63;
    lcd->last = lap->last;
    lcd->best = s->phase == 3 ? old->best : lap->best;
    lcd->until = s->elapsed + 10000;
    if (s->phase == 3) {
        /* $26ca6 draws the time sheet, whose speed cells read 000.
           $26cb2 advances the counter once before the ordinary update. */
        c->indicated_speed = 0;
        update_speed(c, &s->cars[viewed].car);
    }
}

/* 2db3c, 2d190..2d41a and 2d23e */
static void dashboard(const Cockpit *c, const RaceCar *car, Line *screen) {
    const LapDisplay *lcd = &c->lap_display;
    bool hold = lcd->until && lcd->driver == c->number;
    bool race = c->race && !hold;
    lcd_row(c, screen, race ? (c->kilometres ? 2 : 0) : (c->kilometres ? 4 : 10));
    lcd_row(c, screen, race ? 1 : 11);
    int speed = c->speed_delay ? c->indicated_speed : car->speed;
    /* $2d27a uses the high word of MULS.W as an unsigned BCD input. */
    unsigned reading = (uint16_t)((speed * (c->kilometres ? 1124 : 698)) >> 16);
    digits(c, screen, c->kilometres ? 114 : 108, 183,
           reading, 3, false);
    digits(c, screen, 105, 192, c->number, 2, true);
    digits(c, screen, 138, 192, c->position, 2, true);
    if (hold) {
        lap_time(c, screen, 183, lcd->last, true);
        lap_time(c, screen, 192, lcd->best, true);
    } else if (race) {
        digits(c, screen, 182, 183, c->lap, 2, true);
        digits(c, screen, 215, 183, c->laps, 2, true);
        digits(c, screen, 215, 192, c->runners, 2, true);
    } else {
        lap_time(c, screen, 183, c->lap_ms, false);
        lap_time(c, screen, 192, c->best_ms, true);
    }
}

/* $2e1ea and $2d04e. The time separators are two special
   glyphs, written first and then partially overdrawn by the digits. */
static void fastest_lap(const Cockpit *c, uint32_t *pixels) {
    message_panel(c, pixels, 8);
    const uint8_t *label = c->messages + (0x2dc25 - 0x2dbeb);
    for (unsigned i = 0; i < 13; ++i)
        message_char(c, pixels, 21 + 7 * i, 10, label[i], 3);
    message_char(c, pixels, 118, 10, '|', 3);
    message_char(c, pixels, 136, 10, '@', 3);
    unsigned ms = c->lap_display.fastest;
    message_char(c, pixels, 112, 10, '0' + ms / 60000 % 10, 3);
    message_char(c, pixels, 123, 10, '0' + ms / 10000 % 6, 3);
    message_char(c, pixels, 130, 10, '0' + ms / 1000 % 10, 3);
    message_char(c, pixels, 141, 10, '0' + ms / 100 % 10, 3);
    message_char(c, pixels, 148, 10, '0' + ms / 10 % 10, 3);
    message_char(c, pixels, 155, 10, '0' + ms % 10, 3);
    message_char(c, pixels, 162, 10, ' ', 3);
}

/* $2de76..$2df96. A new fastest lap pre-empts retirement messages.
   $2e298 announces the winner when the top panel is otherwise free. */
void draw_lap_messages(const Cockpit *c, const Session *s, const DriverTurns *turns,
                       uint32_t *pixels, bool external) {
    const LapDisplay *lcd = &c->lap_display;
    unsigned viewed = (unsigned)s->player < STARTERS ? (unsigned)s->player : 0;
    if (s->phase != 3 || (!external && turns->pit_clock) || (s->cars[viewed].car.engine & 32) ||
        lcd->final_notice == DRIVER_NOTICE ||
        s->elapsed <= (turns->last_driver ? turns->view_until : 3500))
        return;
    bool fastest = lcd->fastest_until || lcd->final_notice == FASTEST_NOTICE;
    unsigned driver = fastest ? lcd->fastest_driver : lcd->winner;
    if (!driver || driver > 40 ||
        (!fastest && (turns->retirement_until || lcd->final_notice == RETIRED_NOTICE)))
        return;
    unsigned x = 169;
    if (fastest)
        fastest_lap(c, pixels);
    else {
        message_panel(c, pixels, 7);
        const uint8_t *label = c->messages + (0x2dbf9 - 0x2dbeb);
        x = 56;
        for (unsigned i = 0; i < 13; ++i, x += 7)
            message_char(c, pixels, x, 10, label[i], 8);
    }
    const uint8_t *name = c->names[driver - 1];
    for (unsigned i = 0; i < 18; ++i)
        message_char(c, pixels, x + 7 * i, 10, *name ? *name++ : ' ', 8);
}

/* $3cd26, $678c0. The replay R is fixed to the physical screen, even
   when the external view is offset. The low word of the long at +8
   is plane one of the next group and masks all four colour planes. */
void draw_replay_symbol(const Cockpit *c, uint32_t *pixels) {
    const int src = 0x3ffce - SHEET;
    for (int y = 0; y < 15; ++y) {
        const uint8_t *row = c->sheet[src / 160 + y] + (src % 160) * 2;
        for (int x = 0; x < 16; ++x)
            if (!(row[x + 16] & 2))
                pixels[(y + 1) * WIDTH + x] = c->colour[row[x]];
    }
}

/* $3c2b2 advances the view buffer by $280 bytes, or sixteen rows per
   plane. $3a39e and $67586 clear the borders when leaving the cockpit. */
void draw_external_display(const Cockpit *c, const Session *s, uint32_t *pixels) {
    (void)s;
    memmove(pixels + WIDTH * 16, pixels, sizeof(*pixels) * WIDTH * BOTTOM);
    for (int i = 0; i < WIDTH * 16; ++i)
        pixels[i] = c->colour[0];
    for (int i = WIDTH * (BOTTOM + 16); i < WIDTH * 200; ++i)
        pixels[i] = c->colour[0];
}

/* $25dc8. Choose the ratio closest to the target rpm at the next bend.
   Equal errors favour the higher gear. Instrument 13 clears the suggestion. */
void draw_gear_indicator(const Cockpit *c, const SessionCar *v, const Circuit *track,
                         const Event *event, int speed, uint32_t *pixels) {
    int index = 13;
    if (speed < 0x6000) {
        speed = (int16_t)((speed * (int16_t)track->tuning[c->race ? 2 : 1]) >> 14);
        if (speed < 0x7700) {
            CarSetup setup;
            int number = v->driver & 63;
            if ((v->driver & 128) && number >= 1 && number <= 40)
                setup = event->setup[number - 1];
            else
                memcpy(&setup, track->car_setup, sizeof setup);
            int best = 0x7fff;
            for (int gear = 1; gear <= 6; ++gear) {
                int rpm = (gear_ratio(&setup, gear) * speed) >> 13;
                int error = (int16_t)(rpm - 11500);
                if (error < 0)
                    error = (int16_t)-error;
                if (error <= best) {
                    best = error;
                    index = 6 + gear;
                }
            }
        }
    }
    const uint8_t *entry = c->instruments + 8 * index;
    light_panel(c, pixels, word(entry), word(entry + 2), word(entry + 4), word(entry + 6));
}

/* $67914. Two three-row lamps on the right-hand side of the dash. */
void draw_scenery_setting(const Cockpit *c, unsigned less, uint32_t *pixels) {
    for (unsigned i = 0; i < 2; ++i) {
        const uint8_t *entry = c->instruments + 8 * (16 + 2 * i + (less > i));
        light_panel(c, pixels, word(entry), word(entry + 2), word(entry + 4), word(entry + 6));
    }
}

/* 3a274 and 3a2f4 */
void draw_cockpit(const Cockpit *c, const RaceCar *car, uint32_t *pixels) {
    Line screen[200];
    memcpy(screen + TOP, c->sheet + TOP, (200 - TOP) * WIDTH);
    rev_counter(c, screen, car->rpm);
    int gear = car->gear;
    if (gear == 1 && (car->transmission & NEUTRAL_LATCH))
        gear = 7;
    if (gear >= -1 && gear <= 7)
        copy_rect(c, screen, 0x3e51e - SHEET + (unsigned)(gear + 1) * 8, 0x16c8, 10, 1);
    dashboard(c, car, screen);
    /* $3a310..$3a34a. Draw the unlit row before the skill marker.
       The F6 frame overlaps the top wing indicator, so the damage
       strips must be drawn after the frame on every F6 change. */
    for (int i = 4; i >= 0; --i)
        lamp(c, screen, NULL, (unsigned)i);
    if (c->level < 5)
        lamp(c, screen, NULL, c->level + 5);
    /* $2d5a8, $2d55a and $2d5fa. */
    if (c->opposition <= 2)
        instrument(c, screen, c->opposition);
    lamp(c, screen, NULL, c->watching_other ? 10 : 11);
    instrument(c, screen, c->assists & 32 ? 5 : 6);
    instrument(c, screen, car->damage & 64 ? 20 : 21);
    instrument(c, screen, car->damage & 32 ? 22 : 23);
    for (int i = 5; i >= 0; --i) {
        unsigned row = !(c->available_assists & (1 << i)) ? 2 : c->assists & (1 << i) ? 0 : 1;
        copy_rect(c, screen, 0x1e10 + row * 800 + (unsigned)i * 8, 0x1a50 + 2 * (unsigned)i, 5, 1);
    }

    /* 3a506. The first run of colour 3 on the left and its reflection
       delimit the road opening. The sheet stores extra sprites behind it. */
    for (int y = TOP; y < 200; ++y) {
        int left = 0, right = 0;
        if (y < BOTTOM) {
            while (left < 160 && c->sheet[y][left] != 3)
                ++left;
            right = left;
            while (right < 160 && c->sheet[y][right] == 3)
                ++right;
        }
        for (int x = 0; x < WIDTH; ++x) {
            int side = x < 160 ? x : 319 - x;
            if (side < left || side >= right)
                pixels[y * WIDTH + x] = c->colour[screen[y][x]];
        }
    }
}
