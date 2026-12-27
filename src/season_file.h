#ifndef F1GP_SEASON_FILE_H
#define F1GP_SEASON_FILE_H

#include "menu.h"

/* The caller provides the first $dee bytes of the saved game. */
bool pack_session_menu(Menus *m, const Session *s, const Timing *t, const Practice *practice,
                       uint8_t *data);
bool unpack_session_menu(Menus *m, const uint8_t *data);

/* Championship rounds and the season file, used by menu.c. */
void store_round(Menus *m, const Session *s, const Timing *t);
bool transfer_season(Menus *m, FILE *stream, bool save);
MenuResult leave_championship_results(Menus *m);
MenuResult season_input(Menus *m, MenuInput key);

#endif
