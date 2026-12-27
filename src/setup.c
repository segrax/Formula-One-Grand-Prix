/* Car setup, disk 2 $784cc..$786da. All three pages share a working copy
   of the driver's ten bytes at $29c2(a6). */
#include "setup.h"
#include <string.h>

bool setup_active(const Menus *m) {
    return m->page == SETUP_MENU || m->page == ALTER_SETUP || m->page == GEAR_RATIOS;
}

bool open_setup(Menus *m, unsigned driver) {
    if (driver < 1 || driver > 40)
        return false;
    _Static_assert(sizeof(CarSetup) == 10, "Amiga driver setup");
    store_word(m->program + SETUP_DRIVER, driver);
    memcpy(m->program + WORK_SETUP, &m->event.setup[driver - 1], sizeof(CarSetup));
    store_word(m->program + SETUP_MENU + 4, 0);
    return select_page(m, SETUP_MENU);
}

static bool race_setup(const Menus *m) {
    int phase = m->program[GAME_DATA + 0x126];
    return phase == 2 || phase == 0x80;
}

static Byte *track_setup(Menus *m, bool race) {
    unsigned track = word(m->program + GAME_DATA + 0xfe) & 15;
    return m->program + SETUP_BANK + (track + (race ? 16 : 0)) * sizeof(CarSetup);
}

/* $78546. Without separate setups both banks follow the last change. */
static MenuResult finish_setup(Menus *m) {
    unsigned driver = word(m->program + SETUP_DRIVER);
    if (driver < 1 || driver > 40)
        return MENU_ERROR;
    Byte *work = m->program + WORK_SETUP;
    memcpy(&m->event.setup[driver - 1], work, sizeof(CarSetup));
    memcpy(m->program + GAME_DATA + 0x168 + (driver - 1) * sizeof(CarSetup), work,
           sizeof(CarSetup));
    bool separate = (m->program[GAME_DATA + 0x2f8] & 128) != 0;
    if (!separate || !race_setup(m))
        memcpy(track_setup(m, false), work, sizeof(CarSetup));
    if (!separate || race_setup(m))
        memcpy(track_setup(m, true), work, sizeof(CarSetup));
    /* $7853a..$78542. Only leaving the outer setup menu runs SETUP3.
       The race animation preference applies to scenes 32 and 33. */
    m->celebration = 23;
    if (m->wet_setup) {
        m->wet_setup = false;
        return show_grid(m);
    }
    return RESUME_SESSION;
}

/* $7863c and $7868c. A single setup is a ten-byte block and four check bytes. */
bool transfer_setup(Menus *m, FILE *stream, bool save) {
    Byte data[sizeof(CarSetup)];
    memcpy(data, m->program + WORK_SETUP, sizeof data);
    if (!transfer_data(stream, save, SINGLE_SETUP, &m->drivers, data))
        return false;
    if (!save)
        memcpy(m->program + WORK_SETUP, data, sizeof data);
    return true;
}

/* $7b6c0 uses the signed display limits at +28 and +29. The next two
   bytes bound the value entered with the arrows or mouse. */
static const int8_t *setup_limits(const Menus *m, const Button *b) {
    const Byte *page = m->program + m->page;
    return (const int8_t *)(page + word(page) + 32 * b->id + 28);
}

void draw_setup_field(Menus *m, const Button *b) {
    Rect box = b->box;
    int value = (int8_t)m->program[b->variable];
    const int8_t *limit = setup_limits(m, b);
    int width = box.right - box.left - 2;
    int end = box.left + 1 + (value - limit[0]) * width / (limit[1] - limit[0]);
    if (end > box.right - 1)
        end = box.right - 1;
    fill(m, box, 20);
    fill(m, (Rect){box.left + 1, box.top + 1, box.right - 1, box.bottom - 1}, 18);
    fill(m, (Rect){box.left + 1, box.top + 1, end, box.bottom - 1}, 15);

    /* $7b4f2, $7b57a and $7b62c use the fixed-width numerals at $80. */
    unsigned n = (unsigned)abs(value);
    Byte digits[] = {(Byte)(128 + n / 10), (Byte)(128 + n % 10), 0};
    if (m->page == GEAR_RATIOS) {
        fill(m, (Rect){248, box.top + 3, 263, box.top + 11}, 21);
        text(m, digits, 248, box.top + 3, 31, false);
    } else
        text(m, digits, (box.left + box.right) / 2 - 7, box.top + 4, 31, false);
}

/* $7aecc, $7af14, $7bae4. A click may reach an adjacent gear's ratio. The
   increment and decrement buttons instead stop one step short of it. */
bool setup_slider(Menus *m, int x, int y) {
    if (m->page != ALTER_SETUP && m->page != GEAR_RATIOS && m->page != RACE_OPTIONS &&
        m->page != PREFERENCES)
        return false;
    for (int i = 0; i < m->count; ++i) {
        const Button *b = &m->buttons[i];
        Rect r = b->box;
        if (!(b->flags & 8) || x < r.left || x > r.right || y < r.top || y > r.bottom)
            continue;
        const int8_t *limit = setup_limits(m, b);
        int value = limit[0] + (x - r.left) * (limit[1] - limit[0]) / (r.right - r.left);
        if (value < limit[2])
            value = limit[2];
        if (value > limit[3])
            value = limit[3];
        Byte *field = m->program + b->variable;
        if (m->page == GEAR_RATIOS) {
            if (i / 3 > 0 && value < field[-1])
                value = field[-1];
            if (i / 3 < 5 && value > field[1])
                value = field[1];
        }
        *field = (Byte)value;
        return true;
    }
    return false;
}

/* $7ba2c..$7bae2 */
static void setup_arrow(Menus *m, const Button *b) {
    int step = b->action == 0x7ba2c || b->action == 0x7ba76 ? 1 : -1;
    const Button *bar = &m->buttons[b->id - step];
    const int8_t *limit = setup_limits(m, bar);
    Byte *field = m->program + bar->variable;
    int value = (int8_t)*field + step;
    if (value < limit[2] || value > limit[3])
        return;
    if (m->page == GEAR_RATIOS) {
        if (step > 0 && b->id / 3 < 5 && value >= field[1])
            return;
        if (step < 0 && b->id / 3 > 0 && value <= field[-1])
            return;
    }
    *field = (Byte)value;
}

MenuResult setup_input(Menus *m, MenuInput key) {
    const Button *b = &m->buttons[m->focus];
    if (m->page == SETUP_MENU) {
        if (key == BACK || b->id == 3)
            return finish_setup(m);
        if (b->id == 0)
            return show(m, ALTER_SETUP);
        return FILE_ACTION;
    }
    /* $7ab16 saves the terminating control. $7862a returns to the
       gear selector, while $78518 resets only the outer setup menu. */
    if (key == BACK || b->id == m->count - 1) {
        store_word(m->program + m->page + 4, (unsigned)m->count - 1);
        return show(m, m->page == GEAR_RATIOS ? ALTER_SETUP : SETUP_MENU);
    }
    if (m->page == ALTER_SETUP && b->id == 13) {
        store_word(m->program + m->page + 4, (unsigned)b->id);
        return show(m, GEAR_RATIOS);
    }
    if (b->action == 0x7bb98) {
        /* $7bb98 reads the circuit's stored ratios for this session. */
        memcpy(m->program + WORK_SETUP + 2, track_setup(m, race_setup(m)) + 2, 6);
    } else if (option_value(b->action) >= 0)
        change_option(m, b);
    else if (b->flags & 2)
        setup_arrow(m, b);
    return MENU_ACTIVE;
}
