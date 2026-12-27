#ifndef F1GP_SETUP_H
#define F1GP_SETUP_H

#include "options.h"

enum {
    SETUP_MENU = 0x89c08,
    ALTER_SETUP = 0x89cfc,
    GEAR_RATIOS = 0x89fec,
    SETUP_DRIVER = GAME_DATA + 0x166,
    SETUP_BANK = GAME_DATA + 0x2fa,
    WORK_SETUP = 0x83e12
};

void draw_setup_field(Menus *m, const Button *b);
MenuResult setup_input(Menus *m, MenuInput key);
bool transfer_setup(Menus *m, FILE *stream, bool save);

#endif
