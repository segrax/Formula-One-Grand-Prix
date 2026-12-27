#ifndef F1GP_COCKPIT_INTERNAL_H
#define F1GP_COCKPIT_INTERNAL_H

/* Shared by cockpit.c and the panels drawn over it in pit_display.c,
   messages.c and pit_monitor.c. */
#include "cockpit.h"

enum {
    PALETTE = 0x3cd3e,
    SHEET = 0x3cd5e,
    FONT = 0x685e8,
    REV_TABLES = 0x375b8,
    REV_STRIPS = 0x3780a,
    INSTRUMENTS = 0x6839c,
    TOP = 103,
    BOTTOM = 164,
    WIDTH = 320
};
typedef uint8_t Line[WIDTH];

static inline unsigned word(const uint8_t *p) {
    return (unsigned)p[0] * 256 + p[1];
}

/* cockpit.c */
void light_panel(const Cockpit *c, uint32_t *pixels, int src, int dst, int rows, int groups);
unsigned lcd_source(unsigned row);
void lamp(const Cockpit *c, Line *screen, uint32_t *pixels, unsigned index);

/* messages.c. The final top-panel notice kept in LapDisplay. */
enum { NO_NOTICE, DRIVER_NOTICE, FASTEST_NOTICE, RETIRED_NOTICE };
void message_panel(const Cockpit *c, uint32_t *pixels, int index);
void message_char(const Cockpit *c, uint32_t *pixels, unsigned x, unsigned y, unsigned ch,
                  unsigned ink);

#endif
