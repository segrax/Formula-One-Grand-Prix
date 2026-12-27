/* $00ff4, $00f88 and $01054. Types 3 and 4 contain only the block from
   $74038 up to the circuit directory. Types 1 and 2 additionally save a
   running simulation after this block. */
#include "season_file.h"
#include "options.h"
#include "results.h"
#include <string.h>

enum {
    SEASON_DATA = GAME_DATA + 0xf8,
    SEASON_BYTES = TRACK_TABLE - SEASON_DATA,
    SINGLE_SESSION = 1,
    SEASON_SESSION = 2,
    NEXT_ROUND = 3,
    END_OF_SEASON = 4
};

static void season_long(Byte *p, uint32_t value) {
    store_word(p, value >> 16);
    store_word(p + 2, value);
}

/* $29bb6, $29bde, $29c0c..$29d54. Finish and fastest-lap
   orders carry the driver flag. Both time arrays use car number minus one. */
void store_round(Menus *m, const Session *s, const Timing *t) {
    Byte *game = m->program + GAME_DATA;
    game[0x11a] = (Byte)t->leader_lap;
    game[0x12a] = 0x40;
    memcpy(game + 0x83c, m->event.grid, STARTERS);
    memcpy(game + 0x6ba, m->event.grid, 40);
    memset(game + 0x856, 0, 40 * 4);
    for (int i = 0; i < 40; ++i)
        season_long(game + 0x6e2 + i * 4, 0x20000000);
    for (int i = 0; i < STARTERS; ++i) {
        const SessionCar *v = &s->cars[i];
        const Lap *lap = &t->cars[i];
        game[0x822 + i] = s->cars[t->order[i]].driver;
        game[0x6ba + i] = s->cars[t->fastest[i]].driver;
        unsigned number = v->driver & 63;
        if (!number || number > 40)
            continue;
        unsigned index = number - 1;
        uint32_t result = lap->elapsed;
        if (!m->event.standings[index][m->track])
            result = 0x80000000;
        else if (lap->lap <= t->leader_lap)
            result = lap->lap - (t->leader_lap + 1);
        season_long(game + 0x856 + 4 * index, result);
        if (lap->best < 0x20000000)
            season_long(game + 0x6e2 + 4 * index, lap->best);
    }
}

static bool season_names(const Byte *p, int count, int width) {
    for (int i = 0; i < count; ++i, p += width) {
        int j = 0;
        while (j < width && p[j] >= 32 && p[j] <= 126)
            ++j;
        if (j == width || p[j])
            return false;
    }
    return true;
}

/* Validate the fields used as table indices before making the block live. */
static bool valid_season(const Byte *data, bool active) {
    unsigned type = word(data), track = word(data + 6);
    if (active) {
        if ((type != SINGLE_SESSION && type != SEASON_SESSION) || track >= 16)
            return false;
    } else if (!((type == NEXT_ROUND && track < 15) || (type == END_OF_SEASON && track == 16)))
        return false;
    if (!word(data + 0xc) || word(data + 0xc) > 50 || word(data + 0x14) > 4 ||
        word(data + 0x18) > 2 || word(data + 0x1a) < 10 || word(data + 0x1a) > 100 ||
        word(data + 0x1c) < 15 || word(data + 0x1c) > 120 || word(data + 0x1e) < 5 ||
        word(data + 0x1e) > 120)
        return false;
    for (int i = 0; i < 16; ++i) {
        unsigned wet = word(data + 0x3c + i * 2);
        if (wet != 0 && wet != 96)
            return false;
    }
    bool used[41] = {false};
    unsigned entries = 0;
    for (int i = 0; i < 40; ++i) {
        unsigned car = data[0x7fe + i];
        unsigned driver = car & 63;
        if (!car)
            continue;
        if (!driver || driver > 40 || (car & 64) || used[driver])
            return false;
        used[driver] = true;
        ++entries;
    }
    if (entries < STARTERS)
        return false;
    for (int i = 0; i < 40 * 16; ++i)
        if (data[0x342 + i] > STARTERS)
            return false;
    /* Current driver setups, then the two banks of 16 track setups. */
    for (int i = active ? 0 : 40; i < 72; ++i) {
        const Byte *setup = i < 40 ? data + 0x70 + i * 10 : data + 0x202 + (i - 40) * 10;
        if (setup[0] > 64 || setup[1] > 64 || setup[8] > 3 || (int8_t)setup[9] < -32 ||
            (int8_t)setup[9] > 32)
            return false;
        for (int gear = 2; gear < 8; ++gear)
            if (setup[gear] < 16 || setup[gear] > 80)
                return false;
    }
    return season_names(data + 0x826, 40, 24) && season_names(data + 0xbe6, 40, 13);
}

/* $78726, $78770, $77680. Names, setups and weather belong to the saved
   season. The original does not save the random generator in the short file. */
static void pack_game(const Menus *m, Byte *data, unsigned type) {
    _Static_assert(SEASON_BYTES == 0xdee, "Amiga championship block");
    const Event *e = &m->event;
    const Drivers *d = &m->drivers;
    memcpy(data, m->program + SEASON_DATA, SEASON_BYTES);
    store_word(data, type);
    store_word(data + 6, type == END_OF_SEASON ? 16 : (unsigned)m->track);
    for (int i = 0; i < 16; ++i)
        store_word(data + 0x3c + i * 2, e->weather[i]);
    memcpy(data + 0x70, e->setup, sizeof e->setup);
    memcpy(data + 0x342, e->standings, sizeof e->standings);
    memcpy(data + 0x7fe, d->car, sizeof d->car);
    memcpy(data + 0x826, d->name, sizeof d->name);
    memcpy(data + 0xbe6, d->team, sizeof d->team);
    memcpy(data + 0xcea, d->engine, sizeof d->engine);
}

static void unpack_game(Menus *m, const Byte *data) {
    Event *e = &m->event;
    Drivers *d = &m->drivers;
    memcpy(m->program + SEASON_DATA, data, SEASON_BYTES);
    memcpy(d->car, data + 0x7fe, sizeof d->car);
    memcpy(d->name, data + 0x826, sizeof d->name);
    memcpy(d->team, data + 0xbe6, sizeof d->team);
    memcpy(d->engine, data + 0xcea, sizeof d->engine);
    m->track = e->track = word(data) == END_OF_SEASON ? 15 : (int)word(data + 6);
    m->mode = e->mode = word(data) == SINGLE_SESSION ? 4 : 5;
    m->aids = data[0x12];
    m->result_choice = 0;
    m->reload_track = false;
    transfer_options(m, false);
    for (int i = 0; i < 16; ++i)
        e->weather[i] = (uint16_t)word(data + 0x3c + 2 * i);
    memcpy(e->setup, data + 0x70, sizeof e->setup);
    memcpy(e->standings, data + 0x342, sizeof e->standings);
    calculate_standings(&m->standings, e, d, m->program);
}

bool transfer_season(Menus *m, FILE *stream, bool save) {
    Byte data[SEASON_BYTES];
    if (save) {
        pack_game(m, data, m->page == SEASON_COMPLETE ? END_OF_SEASON : NEXT_ROUND);
        return transfer_data(stream, true, SEASON_GAME, &m->drivers, data);
    }
    if (!transfer_data(stream, false, SEASON_GAME, &m->drivers, data) || !valid_season(data, false))
        return false;

    /* $00e98 and $75f8c: offer only the three standings pages on reload. */
    bool review = m->season_review;
    m->season_review = true;
    if (!select_page(m, CHAMPIONSHIP)) {
        m->season_review = review;
        return false;
    }
    unpack_game(m, data);
    return true;
}

/* $0046a..$006d4. Phase is encoded by a flag byte, independently of
   the mask of sessions still available from the Grand Prix menu. */
static const Byte saved_phase[] = {1, 0x40, 2, 0x80};
static const Byte saved_mask[] = {30, 28, 24, 16};

/* $29e02, $29bb6 and $29f9c. Warm-up and race preserve the 26-car
   qualifying grid. The 40-byte fastest-lap list is a different order. */
static bool saved_entries(Event *e, const Byte *data, unsigned phase, unsigned seats) {
    bool used[41] = {false};
    const Byte *car = data + 0x7fe;
    e->entries = 0;
    if (phase == 3 || data[4]) {
        for (unsigned i = 0; i < STARTERS; ++i) {
            unsigned driver = data[0x744 + i], number = driver & 63;
            if (!number || number > 40 || used[number])
                return false;
            unsigned seat = 0;
            while (seat < seats && car[seat] != driver)
                ++seat;
            if (seat == seats)
                return false;
            used[number] = true;
            e->team[i] = (Byte)(seat / 2);
            e->grid[e->entries++] = (Byte)driver;
        }
    }
    for (unsigned i = 0; i < seats; ++i) {
        if (!car[i] || used[car[i] & 63])
            continue;
        e->team[e->entries] = (Byte)(i / 2);
        e->grid[e->entries++] = car[i];
    }
    return e->entries >= STARTERS;
}

bool pack_session_menu(Menus *m, const Session *s, const Timing *t, const Practice *practice,
                       uint8_t *data) {
    if (!m || !s || !t || !data || (m->mode != 4 && m->mode != 5) || s->phase > 3 ||
        s->phase != m->phase || (s->phase != 3 && !practice))
        return false;
    const Event *e = &m->event;
    pack_game(m, data, m->mode == 4 ? SINGLE_SESSION : SEASON_SESSION);
    data[8] = m->mode == 4 ? 0x80 : 0;
    store_word(data + 0xe, e->laps);
    data[0x12] = (Byte)m->aids;
    data[0x22] = (Byte)t->leader_lap;
    store_word(data + 0x26, e->minutes);
    data[0x2a] = saved_mask[s->phase];
    data[0x2c] = s->phase >= 2 ? 0x80 : 0;
    data[0x2e] = saved_phase[s->phase];
    data[0x32] = 0x10;
    store_word(data + 0x38, (unsigned)driver_count(&m->drivers));
    if (s->phase == 3 || data[4])
        memcpy(data + 0x744, e->grid, STARTERS);
    if (s->phase == 3) {
        memset(data + 0x75e, 0, 40 * 4);
        for (int i = 0; i < 40; ++i)
            season_long(data + 0x5ea + i * 4, 0x20000000);
        for (int i = 0; i < STARTERS; ++i) {
            unsigned number = s->cars[i].driver & 63;
            if (!number || number > 40 || t->order[i] >= STARTERS || t->fastest[i] >= STARTERS)
                return false;
            data[0x5c2 + i] = s->cars[t->fastest[i]].driver;
            data[0x72a + i] = s->cars[t->order[i]].driver;
            if (t->cars[i].best < 0x20000000)
                season_long(data + 0x5ea + 4 * (number - 1), t->cars[i].best);
            season_long(data + 0x75e + 4 * (number - 1), t->cars[i].elapsed);
        }
    } else {
        /* $745fa. Preserve live order, including tied lap times. */
        for (int i = 0; i < 40; ++i)
            season_long(data + 0x5ea + 4 * i, practice->best[i]);
        if (s->count > 40)
            return false;
        Byte *order = data + 0x5c2;
        memcpy(order, practice->order[0] ? practice->order : s->entrants, s->count);
        for (unsigned i = 0; i < s->count; ++i) {
            unsigned number = order[i] & 63;
            if (!number || number > 40)
                return false;
        }
        if (!practice->order[0])
            sort_laps(order, s->count, practice->best);
    }
    return valid_season(data, true);
}

bool unpack_session_menu(Menus *m, const uint8_t *data) {
    if (!m || !data || !valid_season(data, true))
        return false;
    unsigned phase = 0;
    while (phase < 4 && data[0x2e] != saved_phase[phase])
        ++phase;
    unsigned laps = word(data + 0xe), minutes = word(data + 0x26);
    unsigned seats = word(m->program + 0x7572a) + 1;
    if (phase >= 4 || data[0x2a] != saved_mask[phase] || seats > 40 || laps < 3 || laps > 255 ||
        !minutes || minutes > 120 || (data[4] && (data[4] != 0x80 || phase < 2)))
        return false;
    Event field = {0};
    if (!saved_entries(&field, data, phase, seats))
        return false;
    unpack_game(m, data);
    m->season_review = false;
    m->resume_after_review = word(data) == SEASON_SESSION && m->track > 0;
    m->phase = phase;
    Event *e = &m->event;
    /* Recover nominal team powers for init_session. The saved simulation
       contains the actual race's team powers and random sequence. */
    Event defaults = *e;
    prepare_event(&defaults, m->program, e->mode, e->track, laps);
    memcpy(e->team_power, defaults.team_power, sizeof e->team_power);
    e->max_power = defaults.max_power;
    e->laps = laps;
    e->minutes = minutes;
    e->allowed_sessions = data[0x2a];
    e->entries = field.entries;
    memcpy(e->grid, field.grid, sizeof e->grid);
    memcpy(e->team, field.team, sizeof e->team);
    store_word(m->program + 0x3a7f2, 12);
    return true;
}

/* $00ce4, $00d68. A completed season stores circuit 16 as its sentinel. */
MenuResult leave_championship_results(Menus *m) {
    /* $eac, $f1c. Continue the saved session on the same circuit. */
    if (m->resume_after_review) {
        m->resume_after_review = m->season_review = false;
        return freeze_session(m) ? MENU_ACTIVE : MENU_ERROR;
    }
    m->result_choice = 7;
    update_circuit_records(m);
    if (m->track < 15)
        return show(m, RACE_COMPLETED);
    store_word(m->program + GAME_DATA + 0xfe, 16);
    /* $f48 enters $d4e on loading a completed season. Clear the type
       before the presentation. Further reviews return via $e0e. */
    bool loaded_final = word(m->program + SEASON_DATA) == END_OF_SEASON;
    if (loaded_final)
        store_word(m->program + SEASON_DATA, 0);
    if ((!m->season_review || loaded_final) && won_championship(m)) {
        m->celebration = 33;
        if (word(m->program + 0x74070) < 2)
            return show(m, FASTEST_LAPS);
    }
    return show(m, SEASON_COMPLETE);
}

/* $7a93c, $7a98a. */
MenuResult season_input(Menus *m, MenuInput key) {
    if (m->page == ABANDON_SEASON) {
        return show(m, key == BACK || m->focus ? RACE_COMPLETED : MAIN_MENU);
    }
    int choice = key == BACK ? 2 : m->focus;
    /* $e0e returns through $7a99e without clearing the button stored
       by $7ab16. Only the between-round menu resets it at $7a95a. */
    if (m->page == SEASON_COMPLETE && key == FIRE)
        store_word(m->program + SEASON_COMPLETE + 4, choice);
    if (choice == 1)
        return FILE_ACTION;
    if (m->page == SEASON_COMPLETE) {
        if (choice == 2)
            return show(m, MAIN_MENU);
        m->season_review = true;
        return show(m, CHAMPIONSHIP);
    }
    if (choice == 2) {
        return show(m, ABANDON_SEASON);
    }
    m->event.track = ++m->track;
    return show_map(m);
}
