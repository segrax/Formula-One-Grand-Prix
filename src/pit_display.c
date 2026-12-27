/* Amiga disk 2, f1gp. Addresses in comments are file offsets. */
#include "cockpit_internal.h"

/* $688e8. The LCD selection brackets are transparent, while the stopwatch
   writes seven background pixels for each character. */
static void pit_character(const Cockpit *c, uint32_t *pixels, int x, int y, const uint8_t *glyph,
                          bool transparent) {
    for (int row = 0; row < 8; ++row)
        for (int b = 0; b < 8; ++b) {
            uint32_t *pixel = pixels + (y + row) * WIDTH + x + b;
            if (glyph && (glyph[row] & (128 >> b)))
                *pixel = c->colour[transparent ? 0 : 3];
            else if (!transparent && b < 7)
                *pixel = c->colour[0];
        }
}

/* $2d4d8. LCD rows 6 and 7 replace the normal display while the car is up
   on the jacks. Three character cells separate each of A, B, C, D, Q, W. */
static void tyre_choice(const Cockpit *c, uint32_t *pixels, unsigned tyres) {
    light_panel(c, pixels, 183 * 160 + 40, 183 * 40 + 10, 17, 10);
    light_panel(c, pixels, (int)lcd_source(6), 0x1cca, 6, 10);
    light_panel(c, pixels, (int)lcd_source(7), 0x1cca + 360, 6, 10);
    if (tyres > 5)
        tyres = 5;
    int x = 3 + 7 * (13 + 3 * (int)tyres);
    pit_character(c, pixels, x, 182, c->brackets[0], true);
    pit_character(c, pixels, x + 14, 182, c->brackets[1], true);
}

/* $2d41c and $676cc. Panel four repeats its middle word twice. $25ce4
   converts the low word of the updated timer to packed decimal. */
static void stop_watch(const Cockpit *c, uint32_t *pixels, uint32_t time) {
    const int src = 0x3ffb6 - SHEET;
    light_panel(c, pixels, src, 0xb0, 20, 2);
    light_panel(c, pixels, src + 8, 0xb4, 20, 2);
    unsigned tenths = (uint16_t)time / 100;
    pit_character(c, pixels, 141, 10, tenths >= 100 ? c->digits[tenths / 100] : NULL, false);
    pit_character(c, pixels, 148, 10, c->digits[tenths / 10 % 10], false);
    pit_character(c, pixels, 155, 10, c->decimal, false);
    pit_character(c, pixels, 162, 10, c->digits[tenths % 10], false);
}

/* $2d628..$2d6e0. The second request lamp belongs to the other occupant
   of the stand at $1003bc. Single qualifiers can share a stand across
   teams. $29710 removes parked and withdrawn cars from the stand. */
void draw_pit_display(const Cockpit *c, const Session *s, const PitService *service,
                      uint32_t *pixels) {
    const SessionCar *v = &s->cars[s->player < 0 ? 0 : s->player];
    unsigned index = 3;
    if (v->car.drive_flags & 4)
        index = 15;
    else
        for (int i = 0; i < STARTERS; ++i) {
            const SessionCar *other = s->cars + i;
            if (other != v && other->box == v->box && !(other->car.status & 0xc0) &&
                (other->car.drive_flags & 4)) {
                index = 14;
                break;
            }
        }
    const uint8_t *entry = c->instruments + 8 * index;
    light_panel(c, pixels, word(entry), word(entry + 2), word(entry + 4), word(entry + 6));
    if (!c->watching_other && s->player >= 0 && v->pit_lane &&
        (v->car.shift_phase == 3 || v->car.shift_phase == 4))
        tyre_choice(c, pixels, v->tyres);
    if (s->phase == 3 && service->stop_time && !(v->car.engine & 32))
        stop_watch(c, pixels, service->stop_time);
}
