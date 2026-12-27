/* The disk 2 file requester. Addresses refer to the disk 2 executable. */
#include "requester.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* $7c78a. Directory entries start with a type byte. Directories come
   first, then other files, then files of the requested length. */
void list_file(FileRequester *r, FileGroup group, const char *name, bool directory, uint32_t size) {
    static const uint32_t lengths[] = {0, 0x5e4, 0x5cc, 0x146, 14, 0xdf2, 0x8054};
    if (r->count >= 64 || !*name || strlen(name) >= sizeof r->entries[0].name)
        return;
    bool match = size == lengths[group] || (group == SEASON_GAME && size == lengths[LIVE_GAME]);
    FileEntry *e = &r->entries[r->count++];
    e->kind = directory ? 0 : match ? 129 : 128;
    strcpy(e->name, name);
}

/* $7c8da filters the 64 entries already read at $7c78a, without
   reading the directory again. Keep hidden files after the visible
   entries so All Files can restore them from the same scan. */
static unsigned file_order(const FileRequester *r, unsigned kind) {
    return r->filter && kind == 128 ? 130 : kind;
}

static void sort_directory(FileRequester *r) {
    r->count = r->scanned;
    for (unsigned i = 0; i < r->scanned; ++i) {
        FileEntry e = r->entries[i];
        if (r->filter && e.kind == 128)
            --r->count;
        unsigned j = i;
        while (j) {
            FileEntry *prev = &r->entries[j - 1];
            if (file_order(r, prev->kind) < file_order(r, e.kind) ||
                (prev->kind == e.kind && strcmp(prev->name, e.name) <= 0))
                break;
            r->entries[j--] = *prev;
        }
        r->entries[j] = e;
    }
    r->page = 0;
}

void sort_files(FileRequester *r) {
    r->scanned = r->count;
    sort_directory(r);
}

/* $7c72a, $7c75a. A second click on the active filter leaves the
   current page alone. A changed filter branches to $7c152. */
void requester_filter(FileRequester *r, bool filter) {
    if (r->filter != filter) {
        r->filter = filter;
        sort_directory(r);
    }
}

const Byte *file_button(const Menus *m, int i) {
    const Byte *page = m->program + REQUESTER;
    return page + word(page) + 32 * i;
}

int requester_button(const Menus *m, int x, int y) {
    for (int i = 0; i < FILE_BUTTONS; ++i) {
        Rect box = bounds(file_button(m, i) + 2);
        if (i != 19 && x >= box.left && x <= box.right && y >= box.top && y <= box.bottom)
            return i;
    }
    return -1;
}

/* $7af80 uses the difference between the endpoints, not the
   number of pixels. The last scanline selects the empty page. */
void requester_scroll(const Menus *m, FileRequester *r, int y) {
    Rect box = bounds(file_button(m, 17) + 2);
    if (y >= box.top && y <= box.bottom && box.bottom > box.top)
        r->page = (unsigned)(y - box.top) * ((r->count + 11) / 12) / (box.bottom - box.top);
}

/* $7c3d8, $7c3fc. Depress the control only if the page changes. */
void requester_page(FileRequester *r) {
    unsigned previous = r->page;
    if (r->focus == 12 && previous)
        --r->page;
    if (r->focus == 13 && (previous + 1) * 12 < r->count)
        ++r->page;
    r->pressed = r->page != previous;
}

void requester_move(const Menus *m, FileRequester *r, MenuInput key) {
    if (key > DOWN)
        return;
    int next = file_button(m, r->focus)[28 + key];
    if (next < FILE_BUTTONS && (file_button(m, next)[27] & 1))
        r->focus = next;
}

/* Keep a selected Windows filename or path intact when it exceeds
   the Amiga edit width. Mouse and paint use the same visible suffix. */
size_t file_text_start(const Menus *m, const char *s, size_t cursor, Rect box) {
    int width = m->program[SMALL_WIDTH + m->program[EDIT_CURSOR + 1]];
    while (cursor) {
        width += m->program[SMALL_WIDTH + (Byte)s[cursor - 1]];
        if (width + box.left + 2 >= box.right)
            break;
        --cursor;
    }
    return cursor;
}

/* $7c2d6, $7c5d4. Use the proportional font and clip at the field edge. */
static void file_text(Menus *m, const FileRequester *r, int id, Rect box, const char *s, int ink) {
    bool edit = r->editing && r->focus == id;
    fill(m, box, r->focus == id ? 16 : 18);
    int x = box.left + (id < 12 ? 6 : 2), y = box.top + (id < 12 ? 1 : (box.bottom - box.top - 8) / 2);
    size_t start = edit ? file_text_start(m, s, r->cursor, box) : 0;
    for (size_t j = start; x < box.right - 5; ++j) {
        if (edit && j == r->cursor) {
            Byte caret[] = {m->program[EDIT_CURSOR + 1], 0};
            text(m, caret, x, y, word(m->program + CURSOR_INKS + 2 * m->cursor_phase), false);
            x += string_pixels(m, caret, false);
        }
        if (!s[j] || x >= box.right - 5)
            break;
        Byte letter[] = {(Byte)s[j], 0};
        text(m, letter, x, y, edit ? 14 : ink, false);
        x += string_pixels(m, letter, false);
        if (id < 12 && x + 11 >= box.right)
            break;
    }
}

/* $7c578..$7c5ba compares the upper-case drive prefix only. Windows
   also supplies mixed-case labels such as Saves, so fold both sides. */
static int drive_letter(int c) {
    return c >= 'a' && c <= 'z' ? c - 'a' + 'A' : c;
}

static bool drive_selected(const char *path, const Byte *label) {
    if (!*label)
        return false;
    for (; *label; ++path, ++label)
        if (drive_letter(*path) != drive_letter(*label))
            return false;
    return true;
}

/* $7c288. The requester is laid over the restored scene. Its controls
   have a separate focus so the transfer still sees the original action. */
void draw_requester(Menus *m, const FileRequester *r, uint32_t *pixels) {
    static const int titles[2][7] = {
        {0, 0x851da, 0x85202, 0x8521a, 0x8523c, 0x851c4, 0x851c4},
        {0, 0x85271, 0x85298, 0x852af, 0x852d0, 0x8525c, 0x8525c}};
    const Byte *title = m->program + titles[saving_file(m)][file_group(m)];
    const Byte *page = m->program + REQUESTER;
    memcpy(m->screen, m->picture, sizeof m->screen);
    panel(m, bounds(page + 6));
    text(m, page + 19, 0, 0, 19, false);
    fill(m, (Rect){19, 63, 165, 184}, 0);
    fill(m, (Rect){8, 63, 16, 184}, 0);
    text(m, title, 160 - string_pixels(m, title, true) / 2, 16, 19, true);
    for (int i = 0; i < FILE_BUTTONS; ++i) {
        const Byte *data = file_button(m, i);
        Rect box = bounds(data + 2);
        if (i < 12) {
            unsigned n = r->page * 12 + i;
            const FileEntry *e = n < r->count ? &r->entries[n] : NULL;
            file_text(m, r, i, box, e ? e->name : "", e && !e->kind ? 23 : 31);
        } else if (i == 14 || i == 18)
            file_text(m, r, i, box, i == 14 ? r->name : r->path, 31);
        else if (i == 17) {
            unsigned pages = (r->count + 11) / 12;
            fill(m, box, 18);
            if (pages) {
                int step = 0x7801 / pages;
                box.top += (r->page * step) >> 8;
                box.bottom = box.top + (step >> 8);
            }
            fill(m, box, 15);
        } else if (i == 19) {
            fill(m, box, 18);
            centred(m, m->program + 0x845bc, 87, 53, 31);
        } else {
            Button b = {.box = box, .id = i, .flags = data[27]};
            int label = relative(m->program, (int)(data - m->program) + 10);
            if (label < 0 || label > PROGRAM_SIZE - 128 || !memchr(m->program + label, 0, 128))
                continue;
            b.label = m->program + label;
            if (i >= 22 && i <= 25 && r->drives[i - 22][0])
                b.label = (const Byte *)r->drives[i - 22];
            bool down = i == 26 ? r->filter : i == 27 && !r->filter;
            /* $7ac34..$7ac78. Page, Parent and Root are momentary
               controls. OK and Cancel keep their state until close. */
            if ((b.flags & (2 | 128)) && r->pressed && r->focus == i)
                down = true;
            if (i >= 22 && i <= 25)
                down = drive_selected(r->path, b.label);
            draw_control(m, &b, r->focus == i, down);
        }
    }
    for (int i = 0; i < WIDTH * HEIGHT; ++i)
        pixels[i] = m->colour[m->screen[i]];
}
