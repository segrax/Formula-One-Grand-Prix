#ifndef F1GP_MIRRORS_H
#define F1GP_MIRRORS_H

#include "../race/session.h"

struct GrandPrix;
/* $3a5d6. Reflect the cars behind into both rear-view mirrors. */
void draw_mirrors(struct GrandPrix *gp, const Session *s, const uint8_t *program);

#endif
