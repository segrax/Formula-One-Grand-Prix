#ifndef F1GP_REQUESTER_H
#define F1GP_REQUESTER_H

#include "menu_internal.h"

enum { REQUESTER = 0x8a3c0, FILE_BUTTONS = 28 };

const Byte *file_button(const Menus *m, int i);
size_t file_text_start(const Menus *m, const char *s, size_t cursor, Rect box);

#endif
