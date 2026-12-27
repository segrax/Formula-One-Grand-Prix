/* Amiga disk 2, f1gp. Addresses in comments are file offsets. */
#include "cockpit_internal.h"
#include <string.h>

/* $28afa opens the monitor. $73b32 moves it once per display update,
   independently of the circuit's millisecond clock. */
static int monitor_phase(const Session *s, int viewed) {
    if (s->phase != 1 || (unsigned)viewed >= STARTERS)
        return -1;
    const SessionCar *v = &s->cars[viewed];
    if ((v->car.engine & 96) != 96)
        return -1;
    return v->car.shift_phase;
}

/* $71962 loads the camera subject at $238. A replay or manual
   camera change can show another driver's qualifying stand. */
void advance_pit_monitor(Session *s, int viewed, const uint8_t *program) {
    int phase = monitor_phase(s, viewed);
    if (phase != 3 && phase != 4)
        return;
    int angle = s->monitor_angle;
    if (angle == 0x800) {
        s->monitor_angle = 0x8000;
        return;
    }
    if (angle == 0x8000) {
        if (phase == 4)
            return;
        angle = word(program + 0x73a02);
    }
    /* $3493a computes $3a986 from the third rate and physics step. */
    angle += word(program + 0x3a97a) * word(program + 0x34394) >> 16;
    if (phase == 3 && angle > 0x400)
        angle = 0x400;
    /* $73b56 draws the end point once, then stores the hidden marker. */
    s->monitor_angle = (uint16_t)(angle >= 0x800 ? 0x800 : angle);
}

/* $73c6c..$73cd8. Sprite $ae moves across the driver's view. */
bool pit_monitor_position(const Session *s, const uint8_t *program, int *x, int *depth) {
    int phase = monitor_phase(s, s->player);
    int angle = s->monitor_angle;
    if ((phase != 3 && phase != 4) || angle > 0x800)
        return false;
    int distance = angle < 0x400 ? 0x400 - angle : angle - 0x400;
    int cosine = (int16_t)word(program + 0x2231c + distance * 4);
    int width = (int16_t)word(program + 0x739fc);
    *x = 320 - (cosine * width >> 14) - (int16_t)word(program + 0x739fe);
    /* $73cb2 adds the low word of MULS directly to D7. */
    *depth = angle == 0x400 ? 512 : 512 + (*x - 160) * (int16_t)word(program + 0x739fa);
    return true;
}

bool view_monitor_visible(const Session *s, int viewed) {
    return monitor_phase(s, viewed) == 3 && s->monitor_angle == 0x400;
}

bool pit_monitor_visible(const Session *s) {
    return view_monitor_visible(s, s->player);
}

/* $2ce66, $2d15e. Cells are seven pixels wide. */
static void monitor_text(const Cockpit *c, uint32_t *pixels, int x, int y, unsigned ink,
                         const uint8_t *text, unsigned length) {
    for (unsigned i = 0; i < length && text[i]; ++i)
        message_char(c, pixels, x + i * 7, y, text[i], ink);
}

static void monitor_number(const Cockpit *c, uint32_t *pixels, int x, int y, unsigned ink,
                           unsigned value) {
    message_char(c, pixels, x, y, value < 10 ? ' ' : '0' + value / 10, ink);
    message_char(c, pixels, x + 7, y, '0' + value % 10, ink);
}

/* $2d76a..$2d89a. A leading row for the fastest driver and five rows
   around the viewed driver. The screen artwork supplies the punctuation. */
static void monitor_row(const Cockpit *c, const Practice *practice, uint32_t *pixels, int y,
                        unsigned position, unsigned number, unsigned ink) {
    monitor_number(c, pixels, 37, y, ink, position);
    monitor_number(c, pixels, 58, y, ink, number);
    const uint8_t *name = c->names[number - 1];
    for (int i = 0; i < 18; i++)
        message_char(c, pixels, 79 + 7 * i, y, *name ? *name++ : ' ', ink);

    /* $2cf7c and $2d0ae leave four pixels between time fields. */
    uint32_t time = practice->best[number - 1];
    const int x[] = {212, 223, 230, 241, 248, 255};
    const unsigned divisor[] = {60000, 10000, 1000, 100, 10, 1};
    bool timed = time < 600000;
    for (int i = 0; i < 6; ++i) {
        message_char(c, pixels, x[i], y, timed ? '0' + time / divisor[i] : '-', ink);
        time %= divisor[i];
    }
    monitor_number(c, pixels, 269, y, ink, practice->runs[number - 1] & 127);
}

/* $39530 and $2d928. The display is drawn over object $ae on the
   qualifying stand. Keep the entrant flag while ordering by best lap. */
void draw_pit_monitor(const Cockpit *c, const Session *s, const Practice *practice, uint32_t *pixels) {
    /* $3cb2c draws the table even as the next driver takes the
       same slot, before the incoming car's jack reaches phase 3. */
    if ((!c->monitor_fast && !pit_monitor_visible(s)) || (unsigned)s->player >= STARTERS ||
        !s->count || s->count > 40)
        return;
    const uint8_t *order = practice->order;
    int player = 0;
    for (int i = 0; i < s->count; ++i) {
        unsigned number = order[i] & 63;
        if (!number || number > 40)
            return;
        if (order[i] == s->cars[s->player].driver)
            player = i;
    }
    int col = 22 - (int)strlen((const char *)c->monitor_title) / 2;
    if (col < 4)
        col = 4;
    if (col > 17)
        col = 17;
    if (c->monitor_fast) {
        /* $3ba28, $2dd64. Replace the circuit heading in fast time. */
        /* $2dce3 erases 36 cells, including either end of a long title. */
        for (int i = 0; i < 36; ++i)
            message_char(c, pixels, 35 + 7 * i, 8, ' ', 0);
        const uint8_t *banner = c->messages + (0x2dccd - 0x2dbeb);
        monitor_text(c, pixels, banner[0] * 7 + banner[2], 8, banner[4], banner + 5, 16);
    } else
        monitor_text(c, pixels, col * 7 + 6, 8, 13, c->monitor_title, sizeof c->monitor_title);
    monitor_text(c, pixels, 37, 17, 6, c->monitor_labels + (0x2dbc6 - 0x2db94), 36);
    monitor_row(c, practice, pixels, 30, 1, order[0] & 63, player == 0 ? 8 : 3);
    int first = player - 2;
    if (first > s->count - 5)
        first = s->count - 5;
    if (first < 1)
        first = 1;
    static const int rows[5] = {43, 52, 61, 70, 80};
    for (int i = first; i < s->count && i < first + 5; i++)
        monitor_row(c, practice, pixels, rows[i - first], i + 1, order[i] & 63,
                    i == player ? 8 : 3);

    /* $29fc2 counts cars on the track, excluding pit returns. */
    unsigned out = 0;
    for (int i = 0; i < STARTERS; ++i) {
        const RaceCar *car = &s->cars[i].car;
        if (!(car->status & 128) && (car->flags_bc & 96) != 96 && !(car->direction & 32))
            ++out;
    }
    monitor_text(c, pixels, 37, 92, 6, c->monitor_labels + (0x2dbab - 0x2db94), 5);
    unsigned bcd = s->minutes_bcd;
    monitor_number(c, pixels, 79, 92, 4, 10 * ((bcd >> 8) & 15) + ((bcd >> 4) & 15));
    message_char(c, pixels, 93, 92, '0' + (bcd & 15), 4);
    monitor_text(c, pixels, 107, 92, 6, c->monitor_labels, 22);
    monitor_number(c, pixels, 269, 92, 4, out);
}
