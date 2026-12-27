// Visual frontend, reconstructed from disk 1 "frontend". Comments use file
// offsets so a routine can be checked directly against the unrelocated file.
#include "frontend_internal.h"
#include "data_file.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Command tables at 0x1ba4 in frontend and 0x7d5b6 in f1gp.
enum SceneCommand {
    END_SCENE = 0,
    RESET_SCENE = 1,
    TAKE_DISPLAY = 2,
    GIVE_DISPLAY = 3,
    DRAW_FRAMES = 4,
    MASKED_SPRITE = 5,
    OPAQUE_SPRITE = 6,
    ALIGNED_SPRITE = 8,
    REMOVE_OBJECT = 9,
    SET_BACKGROUND = 10,
    CLEAR_BACKGROUND = 11,
    SET_PAPER = 12,
    MOVE_OBJECT = 13,
    SET_SEQUENCE = 14,
    SET_PALETTE = 15,
    SOLID_PALETTE = 16,
    IMAGE_PALETTE = 17,
    SCROLL_DRAWING = 19,
    FILL_RECTANGLE = 20,
    MOVE_CORNER = 21,
    REPAINT_MODE = 22,
    DRAW_LINE = 23,
    TEXT_COLOURS = 27,
    PAINT_DRAWING = 28,
    MOVE_ORIGIN = 29,
    TYPE_TEXT = 30,
    OBJECT_FLAGS = 31,
    FRAME_PERIOD = 33,
    WAIT_TICKS = 34,
    PLAY_SAMPLE = 35,
    RELEASE_SAMPLE = 36
};
enum ResourceType { BACKDROP = 1, MASKED_IMAGE = 2, IMAGE = 3, COMPRESSED_STRIP = 9 };

static void release(File *f) {
    free(f->bytes);
    *f = (File){0};
}

static bool load(File *f, const char *dir, const char *name) {
    char path[1024];
    int n = snprintf(path, sizeof(path), "%s/%s", dir, name);
    if (n < 0 || n >= (int)sizeof(path))
        return false;
    f->bytes = read_data_file(path, &f->size);
    bool ok = f->bytes && f->size > 0 && f->size <= 901120;
    if (!ok)
        release(f);
    return ok;
}

static bool fail(Frontend *f, const char *message) {
    f->error = message;
    return false;
}
static Word read_word(Frontend *f) {
    if (f->script.end - f->script.p < 2) {
        fail(f, "Truncated intro script");
        return 0;
    }
    f->script.p += 2;
    return be16(f->script.p - 2);
}
static int read_signed(Frontend *f) {
    return (int16_t)read_word(f);
}

// f1gp $7d4cc, $7d03e and $7d01e check both sums over the payload.
static bool valid_asset(const File *file) {
    if (file->size <= 4)
        return false;
    const Byte *end = file->bytes + file->size - 4;
    Word sum = 0, rotated = 0;
    for (const Byte *p = file->bytes; p < end; p++) {
        sum += *p;
        rotated = (Word)(((rotated << 3) | (rotated >> 13)) + *p);
    }
    return sum == be16(end) && rotated == be16(end + 2);
}

// 0191c: each group starts with two words, then linked filename entries.
static bool load_group(Frontend *f, const Byte *base, const Byte *p, const Byte *end) {
    if (end - p < 4)
        return false;
    // The second word is the disk number. All files share one directory.
    p += 4;
    f->script.end = end;
    for (int i = 0;; i++) {
        if (f->script.end - p < 4)
            return fail(f, "Truncated file list");
        int length = (int16_t)be16(p);
        if (p[2] == 255) {
            // $7d39e: the last link can point back to a common script.
            if (length < base - p || length >= end - p)
                return fail(f, "Missing scene script");
            f->script.p = p + length;
            return true;
        }
        if (length < 4 || length > f->script.end - p)
            return fail(f, "Bad file entry");
        if (i == FILES || !memchr(p + 3, 0, (size_t)length - 3) ||
            strspn((const char *)p + 3, "abcdefghijklmnopqrstuvwxyz0123456789.") !=
                strlen((const char *)p + 3))
            return fail(f, "Invalid frontend asset name");
        if (!load(&f->assets[i], f->directory, (const char *)p + 3))
            return fail(f, "Cannot read an intro asset");
        if (f->sample && !valid_asset(&f->assets[i]))
            return fail(f, "Invalid scene asset checksum");
        p += length;
    }
}

// 00098, 000ee..0010a, 00894: the original order skips the unused group 0.
static bool select_group(Frontend *f) {
    static const int order[] = {4, 1, 2, 5};
    if (f->scene >= 4)
        return false;
    unsigned group = order[f->scene++];
    for (int i = 0; i < FILES; i++)
        release(&f->assets[i]);
    const Byte *table = f->program.bytes + 0x99ec;
    unsigned offset = be16(table + 2 * group);
    if (offset > 0xa796 - 0x99ec - 4)
        return fail(f, "Invalid frontend group");
    return load_group(f, table, table + offset, f->program.bytes + 0xa796);
}

// 01e7a, 02798: directory entries contain a width, height and file offset.
static bool item(Frontend *f, unsigned file, unsigned image, unsigned type, Stream *stream,
                 int *width, int *height) {
    if (file >= FILES)
        return fail(f, "Invalid intro file index");
    File source = f->assets[file];
    if (source.size < 12 || be16(source.bytes) != type || image >= be16(source.bytes + 2) ||
        image * 8 + 12 > source.size)
        return fail(f, "Incorrect intro resource type or frame");
    const Byte *entry = source.bytes + 4 + 8 * image;
    unsigned offset = be32(entry + 4);
    if (offset >= source.size)
        return fail(f, "Bad image offset");
    *width = be16(entry);
    *height = be16(entry + 2);
    *stream = (Stream){source.bytes + offset, source.bytes + source.size};
    return true;
}

// 02ac2 and 0343e: both word-oriented DBRA loops count from n down to zero.
static bool expand(Stream *src, Byte *out, size_t bytes) {
    while (bytes) {
        if (src->end - src->p < 2)
            return false;
        Word cmd = be16(src->p);
        src->p += 2;
        size_t count = ((cmd & 0x7fff) + 1u) * 2;
        size_t input = (cmd & 0x8000) ? 2 : count;
        if (count > bytes || input > (size_t)(src->end - src->p))
            return false;
        if (cmd & 0x8000) {
            for (size_t i = 0; i < count; i += 2) {
                out[i] = src->p[0];
                out[i + 1] = src->p[1];
            }
        } else
            memcpy(out, src->p, count);
        out += count;
        src->p += input;
        bytes -= count;
    }
    return true;
}

// Fold planar pixels into a 5-bit index. The hardware would fetch the planes
// separately. Retain indices until display time to allow palette animation.
static void unpack(Byte *out, const Byte *bits, int width, int stride) {
    for (int x = 0; x < width; x++) {
        int index = 0;
        for (int plane = 0; plane < PLANES; plane++)
            index |= ((bits[stride * plane + x / 8] >> (7 - x % 8)) & 1) << plane;
        out[x] = (Byte)index;
    }
}

static void palette_rgb(const Frontend *f, uint32_t table[64]) {
    for (int i = 0; i < 32; i++) {
        unsigned c = f->palette[i];
        table[i] = (((c & 0xf00) << 8) | ((c & 0xf0) << 4) | (c & 15)) * 17;
        table[i + 32] = ((table[i] >> 5) & 0x070707) * 17;
    }
}

// 0054e and 007d6. The title screen uses Extra Half-Brite for the
// sixth bitplane. It remains visible while group four loads on floppy.
static bool load_title(Frontend *f) {
    enum { SIZE = TITLE_WIDTH * TITLE_HEIGHT / 8 };
    File title = {0};
    if (!load(&title, f->directory, "title.big"))
        return false;
    bool ok = title.size >= 76 && be16(title.bytes) == 1 && be32(title.bytes + 8) == 12;
    Byte planes[6 * SIZE];
    if (ok) {
        Stream src = {title.bytes + 76, title.bytes + title.size};
        for (int i = 0; ok && i < 6; i++)
            ok = expand(&src, planes + i * SIZE, SIZE);
    }
    if (ok) {
        for (int i = 0; i < 32; i++)
            f->palette[i] = be16(title.bytes + 12 + i * 2);
        uint32_t table[64];
        palette_rgb(f, table);
        f->title = malloc(TITLE_WIDTH * TITLE_HEIGHT * sizeof *f->title);
        if (!f->title) {
            release(&title);
            return false;
        }
        for (int bit = 0; bit < TITLE_WIDTH * TITLE_HEIGHT; ++bit) {
            unsigned index = 0;
            for (int plane = 0; plane < 6; ++plane)
                index |= ((planes[plane * SIZE + bit / 8] >> (7 - bit % 8)) & 1) << plane;
            f->title[bit] = table[index];
        }
        f->title_wait = 100;
    }
    release(&title);
    return ok;
}
static bool background(Frontend *f, unsigned image, unsigned file) {
    Stream src;
    int w, h;
    if (!item(f, file, image, BACKDROP, &src, &w, &h))
        return false;
    if (src.end - src.p < 64)
        return fail(f, "Missing background palette");
    for (int i = 0; i < 32; i++)
        f->saved[i] = be16(src.p + 2 * i);
    src.p += 64;
    Byte planes[PLANES * ROW * HEIGHT];
    for (int i = 0; i < PLANES; i++)
        if (!expand(&src, planes + i * ROW * HEIGHT, ROW * HEIGHT))
            return fail(f, "Invalid background compression");
    unpack(f->backdrop, planes, WIDTH * HEIGHT, ROW * HEIGHT);
    f->background = true;
    return true;
}

// 01f7c..02164, 0346e, 04154. Each component starts at 16*c + 8 and
// advances by target - source on each of the sixteen palette updates.
static void palette_change(Frontend *f, int period, const Word *colours) {
    f->fade_period = period;
    f->fade_step = 0;
    f->fade_wait = 1;
    memcpy(f->from, f->palette, sizeof f->from);
    memcpy(f->to, colours, sizeof f->to);
    if (!period)
        memcpy(f->palette, colours, sizeof f->palette);
}
static void vblank(Frontend *f) {
    if (!f->fade_period || f->fade_step >= 16 || --f->fade_wait)
        return;
    f->fade_wait = f->fade_period;
    int step = ++f->fade_step;
    for (int i = 0; i < 32; i++) {
        unsigned rgb = 0;
        for (int shift = 0; shift <= 8; shift += 4) {
            int a = (f->from[i] >> shift) & 15, b = (f->to[i] >> shift) & 15;
            rgb |= ((16 * a + 8 + step * (b - a)) >> 4) << shift;
        }
        f->palette[i] = (Word)rgb;
    }
}
static void show(const Frontend *f, uint32_t *out) {
    uint32_t table[64];
    palette_rgb(f, table);
    for (int i = 0; i < WIDTH * HEIGHT; i++)
        out[i] = table[f->screen[i]];
}

// 01ee0, 01f28, 02282
static void move_to(Motion *p, int x, int y, int frames) {
    p->frames = frames;
    if (frames) {
        p->dx = (int16_t)(x * 64 - p->x) / frames;
        p->dy = (int16_t)(y * 64 - p->y) / frames;
    } else {
        p->x = (int16_t)(x * 64);
        p->y = (int16_t)(y * 64);
    }
}
static bool advance(Motion *p) {
    if (p->frames <= 0)
        return false;
    p->x = (int16_t)(p->x + p->dx);
    p->y = (int16_t)(p->y + p->dy);
    p->frames--;
    return true;
}

// 02798..02830. A negative word selects a frame; a positive word delays.
static void animate(Object *o) {
    if (!o->sequence.p || (o->countdown && --o->countdown))
        return;
    if (o->sequence.end - o->sequence.p < 2)
        return;
    Word action = be16(o->sequence.p);
    o->sequence.p += 2;
    if (!action)
        o->sequence.p = NULL;
    else if (action & 0x8000) {
        o->image = action & 0x7fff;
        o->changed = true;
    } else
        o->countdown = action;
}

// 02f16, 030e6, 0335a. MSPs interleave a preservation mask with five
// colour words for each group of 16 pixels; USPs omit the mask.
static bool sprite(Frontend *f, Object *o, int x, int y) {
    animate(o);
    if (!o->changed)
        return true;
    o->changed = !f->copy_screen;
    bool masked = o->kind != OPAQUE_SPRITE;
    Stream s;
    int w, h;
    if (!item(f, o->file, o->image, masked ? MASKED_IMAGE : IMAGE, &s, &w, &h))
        return false;
    int block = masked ? 12 : 10;
    size_t stride = (size_t)(w / 16) * block;
    if (w % 16 || stride * h > (size_t)(s.end - s.p))
        return fail(f, "Bad sprite size");
    if (o->kind == ALIGNED_SPRITE)
        x &= ~15;
    for (int row = 0; row < h; row++) {
        if (y + row < 0 || y + row >= HEIGHT)
            continue;
        const Byte *p = s.p + stride * row;
        for (int col = 0; col < w; col += 16, p += block) {
            if (x + col >= WIDTH || x + col + 15 < 0)
                continue;
            Word mask = masked ? be16(p) : 0;
            Byte pixels[16];
            unpack(pixels, p + (masked ? 2 : 0), 16, 2);
            for (int j = 0; j < 16; j++) {
                int dx = x + col + j;
                if (dx < 0 || dx >= WIDTH)
                    continue;
                Byte *dst = f->screen + (y + row) * WIDTH + dx;
                *dst = (Byte)((mask & (0x8000 >> j) ? *dst : 0) | pixels[j]);
            }
        }
    }
    return true;
}

// 0298c and 02a56. Each compressed strip consists of five 26-byte planes.
// The blueprint scrolls up two lines per frame. The painted car overwrites
// a growing band of that same strip as it scrolls into view.
static bool strip(Frontend *f, Object *o) {
    enum { left = 112, width = 208 };
    int first, count;
    if (o->kind == SCROLL_DRAWING) {
        for (int y = 0; y < HEIGHT - 2; y++)
            memcpy(f->screen + y * WIDTH + left, f->screen + (y + 2) * WIDTH + left, width);
        first = HEIGHT - 2;
        count = 2;
    } else {
        if (!o->rows)
            return true;
        first = o->position.x >> 6;
        o->position.x += o->position.dx;
        if (o->position.x > HEIGHT * 64)
            o->position.x = HEIGHT * 64;
        count = (o->position.x >> 6) - first + 2;
    }
    if (count < 0 || first < 0)
        return fail(f, "Invalid strip position");
    for (int i = 0; i < count; i++) {
        Byte planes[PLANES * 26], row[width];
        if (o->rows > 0) {
            for (int plane = 0; plane < PLANES; plane++)
                if (!expand(&o->content, planes + 26 * plane, 26))
                    return fail(f, "Bad compressed car strip");
            unpack(row, planes, width, 26);
            o->rows--;
        } else if (o->kind == SCROLL_DRAWING)
            memset(row, 1, width);
        else
            break;
        if (first + i < HEIGHT)
            memcpy(f->screen + (first + i) * WIDTH + left, row, width);
    }
    return true;
}

static void dot(Frontend *f, int x, int y, unsigned colour) {
    if ((unsigned)x < WIDTH && (unsigned)y < HEIGHT)
        f->screen[y * WIDTH + x] = (Byte)(colour & 31);
}

/* $3a9c..3cc2. Traverse from left to right. The half-length accumulator
   advances the short axis only on borrow, including on descending lines. */
static void draw_line(Frontend *f, int x, int y, int x2, int y2, unsigned ink) {
    if (x2 < x) {
        int old_x = x, old_y = y;
        x = x2;
        y = y2;
        x2 = old_x;
        y2 = old_y;
    }
    int dx = x2 - x, dy = abs(y2 - y), step = y2 < y ? -1 : 1;
    int length = dx >= dy ? dx : dy, short_axis = dx >= dy ? dy : dx;
    int error = length >> 1;
    for (int i = 0; i <= length; ++i) {
        dot(f, x, y, ink);
        error -= short_axis;
        if (dx >= dy || error < 0)
            ++x;
        if (dy > dx || error < 0)
            y += step;
        if (error < 0)
            error += length;
    }
}

// 03540 fills a clipped rectangle. 03a9c draws the camera support lines.
static void primitive(Frontend *f, Object *o, int x, int y) {
    int right = (o->corner.x + f->origin.x) >> 6;
    int bottom = (o->corner.y + f->origin.y) >> 6;
    if (o->kind == FILL_RECTANGLE) {
        if (x < 0)
            x = 0;
        if (y < 0)
            y = 0;
        if (right >= WIDTH)
            right = WIDTH - 1;
        if (bottom >= HEIGHT)
            bottom = HEIGHT - 1;
        if (right >= x)
            for (; y <= bottom; y++)
                memset(f->screen + y * WIDTH + x, (int)o->colour & 31, (size_t)(right - x + 1));
    } else
        draw_line(f, x, y, right, bottom, o->colour);
}

// 02afa, 04492, 045ec. Text cursor control bytes and the 4x8 frontend font.
static bool type_character(Frontend *f, Object *o) {
    if (--o->countdown)
        return true;
    o->countdown = o->interval;
    if (o->content.p >= o->content.end)
        return fail(f, "Unterminated frontend text");
    int ch = *o->content.p++;
    if (!ch) {
        o->priority = 0;
        return true;
    }
    int ox = (o->flags & 0x8000) ? 0 : f->origin.x;
    int oy = (o->flags & 0x8000) ? 0 : f->origin.y;
    int x = (o->position.x >> 6) + ox, y = (o->position.y >> 6) + oy;
    if (ch & 128)
        x += (ch & 127) - (ch & 64 ? 128 : 0);
    else if (ch >= 32) {
        const Byte *font = f->program.bytes + 0x6cb2 + 4 * ch;
        for (int row = 0; row < 8; row++) {
            int glyph = font[row / 2] >> (row % 2 ? 0 : 4);
            for (int col = 0; col < 4; col++)
                dot(f, x + col, y + row, glyph & (8 >> col) ? o->ink : o->colour);
        }
        x += 4;
    } else if (ch == 8)
        x -= 4;
    else if (ch == 9)
        x += 4;
    else if (ch == 10)
        y += 8;
    else if (ch == 11)
        y -= 8;
    o->position.x = (int16_t)(64 * x - ox);
    o->position.y = (int16_t)(64 * y - oy);
    return true;
}

// 025d4, 026fc, 02e80. Keep the previous ordering when priorities tie.
static bool frame(Frontend *f) {
    advance(&f->origin);
    if (!f->copy_screen) {
        if (f->background)
            memcpy(f->screen, f->backdrop, sizeof f->screen);
        else
            memset(f->screen, (int)f->paper & 31, sizeof f->screen);
    }
    for (int i = 1; i < OBJECTS; i++) {
        int index = f->order[i], j = i;
        while (j > 0 && f->object[f->order[j - 1]].priority < f->object[index].priority) {
            f->order[j] = f->order[j - 1];
            j--;
        }
        f->order[j] = index;
    }
    for (int i = 0; i < OBJECTS; i++) {
        Object *o = &f->object[f->order[i]];
        if (!o->priority)
            break;
        if (o->kind == SCROLL_DRAWING || o->kind == PAINT_DRAWING) {
            if (!strip(f, o))
                return false;
        } else if (o->kind == TYPE_TEXT) {
            if (!type_character(f, o))
                return false;
        } else {
            if (advance(&o->position))
                o->changed = true;
            advance(&o->corner);
            int x = (o->position.x + f->origin.x) >> 6;
            int y = (o->position.y + f->origin.y) >> 6;
            if (o->kind == FILL_RECTANGLE || o->kind == DRAW_LINE)
                primitive(f, o, x, y);
            else if (!sprite(f, o, x, y))
                return false;
        }
    }
    return true;
}

// 00894, 008ec, 0092c: scroll just plane four. Row count, rendered width
// and NUL-terminated text for each entry are embedded in the program.
static bool scroll_credits(Frontend *f) {
    if (!f->credit_height) {
        if (f->credits.p >= f->credits.end)
            return fail(f, "Truncated credits");
        f->credit_height = *f->credits.p++;
        if (!f->credit_height) { // 008e0 loops until the user clicks.
            f->credits.p = f->program.bytes + 0x6969;
            f->credit_height = *f->credits.p++;
        }
        f->credit_row = 0;
    }
    if (f->credits.p >= f->credits.end)
        return fail(f, "Missing credit width");
    Byte row[WIDTH] = {0};
    const Byte *text = f->credits.p;
    int x = 160 - *text++ / 2;
    while (text < f->credits.end && *text) {
        int ch = *text++;
        if (f->credit_row < 8) {
            int glyph = f->program.bytes[0x6db2 + ch * 8 + f->credit_row];
            for (int col = 0; col < 8; col++)
                if ((unsigned)(x + col) < WIDTH && (glyph & (128 >> col)))
                    row[x + col] = 16;
            x += f->program.bytes[0x7272 + ch];
        }
    }
    if (text == f->credits.end)
        return fail(f, "Unterminated credit");
    if (++f->credit_row == f->credit_height) {
        f->credit_height = 0;
        f->credits.p = text + 1;
    }
    for (int i = 0; i < WIDTH * (HEIGHT - 1); i++)
        f->screen[i] = (Byte)((f->screen[i] & 15) | (f->screen[i + WIDTH] & 16));
    for (int j = 0; j < WIDTH; j++) {
        Byte *dest = f->screen + (HEIGHT - 1) * WIDTH + j;
        *dest = (Byte)((*dest & 15) | row[j]);
    }
    return true;
}

static bool configure(Frontend *f, unsigned command) {
    int index = read_word(f);
    if (index >= OBJECTS)
        return fail(f, "Invalid intro object");
    Object *o = &f->object[index];
    int x, y, frames;
    switch (command) {
    case MASKED_SPRITE:
    case OPAQUE_SPRITE:
    case ALIGNED_SPRITE:
        *o = (Object){.kind = command, .priority = read_word(f)};
        o->image = read_word(f);
        x = read_signed(f);
        y = read_signed(f);
        move_to(&o->position, x, y, 0);
        o->file = read_word(f);
        o->changed = true;
        break;
    case REMOVE_OBJECT:
        o->priority = 0;
        break;
    case MOVE_OBJECT:
    case MOVE_CORNER:
        x = read_signed(f);
        y = read_signed(f);
        frames = read_word(f);
        if (command == MOVE_OBJECT)
            move_to(&o->position, x, y, frames);
        else if (frames)
            move_to(&o->corner, x, y, frames);
        break;
    case SET_SEQUENCE:
        o->sequence = f->script;
        while (read_word(f)) {
        }
        o->sequence.end = f->script.p;
        break;
    case SCROLL_DRAWING:
    case PAINT_DRAWING: {
        *o = (Object){.kind = command, .priority = read_word(f)};
        if (command == PAINT_DRAWING) {
            o->position.x = read_signed(f) * 64;
            o->position.dx = read_signed(f);
        }
        unsigned image = read_word(f);
        unsigned file = read_word(f);
        int width;
        if (!item(f, file, image, COMPRESSED_STRIP, &o->content, &width, &o->rows))
            return false;
        if (width != 208)
            return fail(f, "Unexpected car strip width");
        break;
    }
    case FILL_RECTANGLE:
    case DRAW_LINE:
        *o = (Object){.kind = command, .priority = read_word(f)};
        x = read_signed(f);
        y = read_signed(f);
        move_to(&o->position, x, y, 0);
        x = read_signed(f);
        y = read_signed(f);
        move_to(&o->corner, x, y, 0);
        o->colour = read_word(f);
        break;
    case TEXT_COLOURS:
        o->colour = read_word(f);
        o->ink = read_word(f);
        break;
    case TYPE_TEXT: {
        if (!f->program.bytes)
            return fail(f, "Missing scene font");
        *o = (Object){.kind = command, .priority = read_word(f)};
        x = read_signed(f);
        y = read_signed(f);
        move_to(&o->position, x, y, 0);
        o->interval = read_word(f);
        o->countdown = 1;
        o->ink = 31;
        o->content = f->script;
        const Byte *end = memchr(f->script.p, 0, (size_t)(f->script.end - f->script.p));
        if (!end)
            return fail(f, "Unterminated text");
        size_t bytes = (size_t)(end - f->script.p) + 1;
        bytes += bytes & 1; // operands begin on a word boundary
        if (bytes > (size_t)(f->script.end - f->script.p))
            return fail(f, "Missing text padding");
        f->script.p += bytes;
        break;
    }
    case OBJECT_FLAGS:
        o->flags |= read_word(f);
        break;
    default:
        return fail(f, "Unsupported intro command");
    }
    return !f->error;
}

// 01b38 dispatch table. Run script commands up to a display or delay.
static bool execute(Frontend *f) {
    for (;;) {
        unsigned command = read_word(f);
        if (f->error)
            return false;
        switch (command) {
        case END_SCENE:
            if (f->sample)
                return false;
            if (f->scene == 4) {
                f->credits_running = true;
                f->credits = (Stream){f->program.bytes + 0x6969, f->program.bytes + 0x6cb5};
                return true;
            }
            if (!select_group(f))
                return false;
            break;
        case RESET_SCENE:
            memset(f->object, 0, sizeof f->object);
            for (int i = 0; i < OBJECTS; i++)
                f->order[i] = i;
            f->origin = (Motion){0};
            f->copy_screen = false;
            f->paper = 0;
            f->background = false;
            f->fade_period = 0;
            break;
        case TAKE_DISPLAY:
        case GIVE_DISPLAY: // enter/leave Amiga display ownership
            break;
        case DRAW_FRAMES:
            f->frames = read_word(f);
            return true;
        case SET_BACKGROUND: {
            unsigned image = read_word(f);
            unsigned file = read_word(f);
            if (!background(f, image, file))
                return false;
            break;
        }
        case CLEAR_BACKGROUND:
            f->background = false;
            break;
        case SET_PAPER:
            f->paper = read_word(f);
            break;
        case SET_PALETTE:
        case SOLID_PALETTE:
        case IMAGE_PALETTE: {
            int period = read_word(f);
            Word colours[32];
            if (command == IMAGE_PALETTE) {
                palette_change(f, period, f->saved);
                break;
            }
            if (command == SET_PALETTE) {
                for (int i = 0; i < 32; i++)
                    colours[i] = read_word(f);
            } else {
                Word colour = read_word(f);
                for (int i = 0; i < 32; i++)
                    colours[i] = colour;
            }
            palette_change(f, period, colours);
            break;
        }
        case REPAINT_MODE:
            f->copy_screen = read_word(f) == 0;
            break;
        case MOVE_ORIGIN: {
            int x = read_signed(f);
            int y = read_signed(f);
            move_to(&f->origin, x, y, read_word(f));
            break;
        }
        case FRAME_PERIOD:
            f->frame_period = read_word(f);
            break;
        case WAIT_TICKS:
            /* Disk 2 $7fd02 scales explicit pauses from fiftieths.
               $7fc14 tests the frame period directly in video fields. */
            f->wait = (int)read_word(f) * f->rate / 50 + 1;
            return true;
        case PLAY_SAMPLE: {
            unsigned file = read_word(f);
            unsigned index = read_word(f);
            unsigned channel = read_word(f);
            if (!f->sample || file >= FILES || !f->assets[file].bytes || index || channel ||
                f->error || !f->sample(f->context, f->assets[file].bytes, f->assets[file].size))
                return fail(f, "Invalid scene sample");
            break;
        }
        case RELEASE_SAMPLE:
            if (!f->sample || read_word(f) != 0 || !f->sample(f->context, NULL, 0))
                return fail(f, "Invalid sample channel");
            break;
        default:
            if (!configure(f, command))
                return false;
        }
    }
}

static Frontend *new_frontend(const char *directory) {
    if (!directory)
        return NULL;
    Frontend *f = calloc(1, sizeof(*f));
    if (!f)
        return NULL;
    f->directory = malloc(strlen(directory) + 1);
    if (!f->directory) {
        free(f);
        return NULL;
    }
    strcpy(f->directory, directory);
    f->rate = 50;
    return f;
}

Frontend *frontend_scene(const char *directory, const Byte *table, unsigned first, unsigned end,
                         unsigned rate, SampleCommand sample, void *context) {
    Frontend *f = new_frontend(directory);
    if (!f)
        return NULL;
    f->sample = sample;
    f->rate = rate == 60 ? 60 : 50;
    f->context = context;
    if (!sample || !table || first >= end || !load_group(f, table, table + first, table + end)) {
        frontend_close(f);
        return NULL;
    }
    return f;
}

Frontend *frontend_open(const char *directory) {
    Frontend *f = new_frontend(directory);
    if (!f)
        return NULL;
    if (!load(&f->program, directory, "frontend") || f->program.size != 127816 ||
        be32(f->program.bytes) != 1011 || !load_title(f) || !select_group(f)) {
        frontend_close(f);
        return NULL;
    }
    return f;
}

const uint32_t *frontend_title(const Frontend *f) {
    return f ? f->title : NULL;
}

bool frontend_tick(Frontend *f, bool click, uint32_t pixels[320 * 200]) {
    if (!f || !pixels || f->error || click)
        return false;
    if (f->title_wait) {
        /* Keep the 320x200 output for callers with a fixed framebuffer.
           The window can present all six planes at their original size. */
        for (int y = 0; y < HEIGHT; ++y)
            for (int x = 0; x < WIDTH; ++x)
                pixels[y * WIDTH + x] =
                    f->title[(y * TITLE_HEIGHT / HEIGHT) * TITLE_WIDTH + x * TITLE_WIDTH / WIDTH];
        if (!--f->title_wait) {
            memset(f->screen, 0, sizeof f->screen);
            memset(f->palette, 0, sizeof f->palette);
        }
        return true;
    }
    if (f->title) {
        free(f->title);
        f->title = NULL;
    }
    vblank(f);
    if (f->wait > 0)
        f->wait--;
    if (!f->wait) {
        if (!f->credits_running && !f->frames && !execute(f))
            return false;
        if (f->error)
            return false;
        if (f->credits_running) {
            if (!scroll_credits(f))
                return false;
            f->wait = 1;
        } else if (f->frames) {
            if (!frame(f))
                return false;
            f->frames--;
            f->wait = f->frame_period;
        }
    }
    show(f, pixels);
    return true;
}

const char *frontend_error(const Frontend *f) {
    return f ? f->error : "Cannot load frontend";
}

void frontend_close(Frontend *f) {
    if (!f)
        return;
    for (int i = 0; i < FILES; i++)
        release(&f->assets[i]);
    release(&f->program);
    free(f->title);
    free(f->directory);
    free(f);
}
