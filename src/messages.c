/* Amiga disk 2, f1gp. Addresses in comments are file offsets. */
#include "cockpit_internal.h"

/* $2dda0 draws only one top panel, then expires its timer. Keep that last
   frame visible through repaints without advancing a second timer. */
static bool message_timer(uint32_t *until, uint32_t now, LapDisplay *lcd, uint8_t notice) {
    if (!*until)
        return false;
    if (now >= *until) {
        *until = 0;
        lcd->final_notice = notice;
    }
    return true;
}

/* $3c438, $3c7a8 and $2decc. The game checks one car per frame while
   the top message area is free. A retiring car is announced only once. */
void update_messages(const Session *s, DriverTurns *turns, const PitService *service, int viewed,
                     LapDisplay *lcd) {
    lcd->final_notice = NO_NOTICE;
    if ((unsigned)viewed >= STARTERS)
        viewed = 0;
    const SessionCar *v = &s->cars[viewed];
    if (v->driver != turns->last_driver) {
        if (!turns->view_until || turns->view_until <= s->elapsed)
            turns->view_until = (turns->last_driver ? s->elapsed : 0) + 3500;
        turns->last_driver = v->driver;
    }
    turns->pit_clock = s->phase == 3 && service->stop_time != 0;
    if (turns->pit_clock || (v->car.engine & 32) ||
        message_timer(&turns->view_until, s->elapsed, lcd, DRIVER_NOTICE) || s->phase != 3)
        return;
    /* $2de76 jumps over the retirement scan while a fastest lap is
       displayed. A pending retirement keeps its own deadline. */
    if (message_timer(&lcd->fastest_until, s->elapsed, lcd, FASTEST_NOTICE) ||
        message_timer(&turns->retirement_until, s->elapsed, lcd, RETIRED_NOTICE))
        return;
    turns->warning_slot = (uint8_t)((turns->warning_slot + 1) % STARTERS);
    uint32_t bit = 1u << turns->warning_slot;
    if ((s->cars[turns->warning_slot].car.status & 32) &&
        !(s->cars[turns->warning_slot].flags & 1) && !(turns->retired_mask & bit)) {
        turns->retired_mask |= bit;
        turns->retired_car = turns->warning_slot + 1;
        turns->retirement_time = s->elapsed;
        turns->retirement_until = s->elapsed + 5000;
    }
}

/* $676cc, $67868. Each frame uses a left edge, a repeated middle word
   and a right edge from the instrument sheet. */
void message_panel(const Cockpit *c, uint32_t *pixels, int index) {
    int dst = (int)word(c->panels[index]);
    int width = (int)word(c->panels[index] + 2);
    if (width < 3 || width > 20 || dst % 40 + width * 2 > 40 || dst / 40 > 180)
        return;
    for (int i = 0; i < width; ++i) {
        int tile = i == 0 ? 0 : i == width - 1 ? 2 : 1;
        light_panel(c, pixels, 0x3ffb6 - SHEET + tile * 8, dst + 2 * i, 20, 1);
    }
}

/* $688e8. The bitplane font has an eight-bit mask and a seven-pixel advance. */
void message_char(const Cockpit *c, uint32_t *pixels, unsigned x, unsigned y, unsigned ch,
                  unsigned ink) {
    if (x > WIDTH - 8 || y > 192 || ink >= 16 || ch < 32 || ch > 126)
        return;
    for (int row = 0; row < 8; ++row)
        for (int col = 0; col < 8; ++col) {
            bool set = (c->font[ch - 32][row] & (128 >> col)) != 0;
            if (set || col < 7)
                pixels[(y + row) * WIDTH + x + col] = c->colour[set ? ink : 0];
        }
}

/* $293a4, $2d86c. Driver names occupy exactly 18 cells. */
static void driver_message(const Cockpit *c, uint32_t *pixels, unsigned number, bool retired,
                           bool external) {
    if (!number || number > 40)
        return;
    message_panel(c, pixels, retired ? 3 : 0);
    unsigned x = retired ? 35 : 56;
    if (!retired) {
        const uint8_t *prefix = c->messages + (external ? 0x2dc07 - 0x2dbeb : 0);
        for (int i = 0; i < 13 && prefix[i]; ++i, x += 7)
            message_char(c, pixels, x, 10, prefix[i], 4);
    }
    const uint8_t *name = c->names[number - 1];
    for (int i = 0; i < 18; ++i, x += 7)
        message_char(c, pixels, x, 10, *name ? *name++ : ' ', 3);
    if (retired)
        for (int i = 0; i < 19; ++i, x += 7)
            message_char(c, pixels, x, 10, c->messages[0x2dc11 - 0x2dbeb + i], 8);
}

/* $2dd10, $3ad36, $3ae4e and $3b114. The two strings have a mutable
   seconds character. Leave the copy of the disk data intact. */
static void countdown_message(const Cockpit *c, uint32_t *pixels, bool incoming, unsigned seconds) {
    unsigned offset = (incoming ? 0x2dcb3 : 0x2dc97) - 0x2dbeb;
    const uint8_t *p = c->messages + offset;
    unsigned x = p[0] * 7 + p[2], y = p[1] * 8 + p[3];
    unsigned digit = incoming ? 0x2dcc3 - 0x2dcb3 : 0x2dca9 - 0x2dc97;
    message_panel(c, pixels, 2);
    for (unsigned i = 5; offset + i < sizeof c->messages && p[i]; ++i, x += 7)
        message_char(c, pixels, x, y, i == digit ? '0' + seconds : p[i], p[4]);
}

/* $2dda0, $2e00a. External views use "Viewing" and have no pit clock. */
static void view_messages(const Cockpit *c, const Session *s, const DriverTurns *turns,
                          uint32_t *pixels, bool external) {
    unsigned phase = turns->phase;
    unsigned viewed = (unsigned)s->player < STARTERS ? (unsigned)s->player : 0;
    const SessionCar *v = &s->cars[viewed];
    if ((external || !turns->pit_clock) && !(v->car.engine & 32)) {
        if (c->lap_display.final_notice == DRIVER_NOTICE ||
            s->elapsed <= (turns->last_driver ? turns->view_until : 3500))
            driver_message(c, pixels, v->driver & 63, false, external);
        else if (s->phase == 3 && !c->lap_display.fastest_until &&
                 c->lap_display.final_notice != FASTEST_NOTICE &&
                 (turns->retirement_until || c->lap_display.final_notice == RETIRED_NOTICE) &&
                 turns->retired_car && turns->retired_car <= STARTERS)
            driver_message(c, pixels, s->cars[turns->retired_car - 1].driver & 63, true, external);
    }
    if (s->phase == 3 && (phase == 2 || phase == 3 || phase == 7) && turns->countdown != 5999 &&
        turns->seconds <= 5)
        countdown_message(c, pixels, phase == 7, turns->seconds);
}

/* $3b0c8..$3b112. The warning, computer and player lamps share a mask. */
void draw_messages(const Cockpit *c, const Session *s, const DriverTurns *turns, uint32_t *pixels) {
    unsigned phase = turns->phase;
    unsigned lamp_id = turns->message;
    if (lamp_id < 10 || lamp_id > 12) {
        if (s->phase == 3 && (phase == 2 || phase == 3))
            lamp_id = 12;
        else
            lamp_id = phase >= 4 || turns->spectator || s->player < 0 || c->watching_other ? 10 : 11;
    }
    lamp(c, NULL, pixels, lamp_id);
    view_messages(c, s, turns, pixels, false);
}

void draw_external_messages(const Cockpit *c, const Session *s, const DriverTurns *turns,
                            uint32_t *pixels) {
    view_messages(c, s, turns, pixels, true);
}

/* $2e0ca. The four labels include character coordinates, fine offsets
   and the foreground pen. Qualifying on the stand suppresses panels. */
/* $3b6c2, $3b898. Pause uses the same panel during replay. */
void draw_pause(const Cockpit *c, uint32_t *pixels, bool monitor) {
    const uint8_t *p = c->messages + (0x2dc33 - 0x2dbeb);
    unsigned x = p[0] * 7 + p[2], y = p[1] * 8 + p[3];
    if (monitor) {
        /* $2dce3, $2dd64. Blank 36 cells and replace the monitor title. */
        y = 8;
        for (unsigned col = 0; col < 36; ++col)
            message_char(c, pixels, 35 + col * 7, y, ' ', 0);
    } else
        message_panel(c, pixels, 1);
    for (unsigned i = 5; i < 12 && p[i]; ++i, x += 7)
        message_char(c, pixels, x, y, p[i], p[4]);
}

void draw_session_end(const Cockpit *c, const Session *s, uint32_t *pixels) {
    static const unsigned labels[] = {0x2dc63, 0x2dc4e, 0x2dc7b, 0x2dc3f};
    if (s->phase > 3 || pit_monitor_visible(s))
        return;
    const uint8_t *p = c->messages + (labels[s->phase] - 0x2dbeb);
    unsigned x = p[0] * 7 + p[2], y = p[1] * 8 + p[3];
    message_panel(c, pixels, s->phase == 3 ? 5 : 6);
    for (unsigned i = 5; i < 27 && p[i]; ++i, x += 7)
        message_char(c, pixels, x, y, p[i], p[4]);
}
