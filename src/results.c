/* Results, timing positions, season and points tables and the champion's
   presentation, disk 2 $78c96..$7a9c4. */
#include "results.h"
#include "options.h"
#include "patches.h"
#include <stdio.h>
#include <string.h>

/* The results pages use the fixed-width digit glyphs at $80..$89.
   The rest of the text uses the regular proportional font. */
void result_digits(Byte *s) {
    for (; *s; ++s)
        if (*s >= '0' && *s <= '9')
            *s = (Byte)(*s - '0' + 0x80);
}

static uint32_t result_time(const Byte *p) {
    return (word(p) << 16) | word(p + 2);
}

/* $792ca. Retain the order of tied laps from the timing table, which
   need not match the finishing order. */
void record_fastest_race_lap(Menus *m, const Session *s, const Timing *timing) {
    unsigned slot = timing->fastest[0];
    unsigned number = s->cars[slot].driver & 63;
    /* --fix-bugs: $792d8 compares the zero-based index with CMPI.W #$27
       and BCC, so car 40 never sets the race record. The qualifying
       record at $78c72 and update_circuit_records accept all 40. */
    if (!number || number >= (patches.fix_bugs ? 41u : 40u))
        return;
    uint32_t best = timing->cars[slot].best;
    if (!best || best >= 0x20000000)
        best = 0x20000000;
    Byte *game = m->program + GAME_DATA;
    store_word(game + 0x156, number - 1);
    store_word(game + 0x15c, best >> 16);
    store_word(game + 0x15e, best);
}

/* $7a9c4. Car numbers are not contiguous in the entry list. */
int result_team(const Drivers *drivers, unsigned driver) {
    for (int i = 0; i < drivers->team_count; ++i)
        for (int seat = 0; seat < 2; ++seat)
            if ((drivers->car[i][seat] & 63u) == driver + 1)
                return i;
    return -1;
}

/* $75ecc, $75eda and $7792e. Keep the old times on screen until
   the driver leaves the results. Practice and warm-up have no record. */
void update_circuit_records(Menus *m) {
    if (m->season_review)
        return;
    const Byte *game = m->program + GAME_DATA;
    Byte *records = m->program + 0x75126 + 94 * m->track;
    for (int race = 0; race < 2; ++race) {
        if (race ? word(game + 0x112) < 100 : !word(game + 0xfc))
            continue;
        Byte *record = records + 2 + 46 * race;
        const Byte *time = game + 0x158 + 4 * race;
        uint32_t best = result_time(time);
        if (!best || best >= result_time(record + 38))
            continue;
        unsigned driver = word(game + 0x154 + 2 * race);
        int team = result_team(&m->drivers, driver);
        if (driver >= 40 || team < 0)
            continue;
        memcpy(record, m->drivers.name[driver], 24);
        memcpy(record + 24, m->drivers.team[team], 13);
        memcpy(record + 38, time, 4);
        memcpy(record + 42, m->program + DATE_DAYS, 4);
    }
}

/* $7a782, $7a7e8 and $80588. */
static void result_heading(Menus *m) {
    const char *country = (const char *)track_record(m, m->track) + 10;
    const char *venue = country + strlen(country) + 1;
    const char *short_name = venue + strlen(venue) + 1;
    const char *nationality = short_name + strlen(short_name) + 1;
    Byte buf[128];
    for (int line = 0; line < 2; ++line) {
        if (!line)
            snprintf((char *)buf, sizeof buf, "%.40s%.20s%.40s", nationality,
                     (const char *)m->program + 0x84c95, venue);
        else {
            snprintf((char *)buf, sizeof buf, "(%u%.8s%s)", m->event.laps,
                     (const char *)m->program + 0x84ca4, m->event.laps == 1 ? "" : "s");
            result_digits(buf);
        }
        int x = 160 - string_pixels(m, buf, false) / 2;
        text(m, buf, x + 1, 21 + line * 8, 0, false);
        text(m, buf, x, 20 + line * 8, 14, false);
    }
}

/* $29c48..$29d50. Full-distance times, then lap deficits, then
   unclassified drivers. Equal keys keep the order at the finish. */
static uint32_t finish_key(const Menus *m, int index) {
    unsigned laps = m->result[index].laps;
    unsigned leader = m->program[GAME_DATA + 0x11a];
    if (!m->result[index].number || laps < (leader * 0x3999u >> 14))
        return INT32_MAX;
    if (laps < leader)
        return 0x40000000u + leader - laps;
    return m->result[index].elapsed;
}

/* $79494..$79536 */
static void finish_interval(Menus *m, int place, int y) {
    Byte buf[48];
    uint32_t key = finish_key(m, place);
    uint32_t elapsed = m->result[place].elapsed, winner = m->result[0].elapsed;
    if (!place)
        format_lap_time(buf, winner);
    else if (key == INT32_MAX)
        snprintf((char *)buf, sizeof buf, "%.20s", (const char *)m->program + 0x84740);
    else if (key >= 0x40000000u) {
        unsigned behind = key - 0x40000000u;
        snprintf((char *)buf, sizeof buf, "-%u %.4s%s", behind, (const char *)m->program + 0x84c91,
                 behind == 1 ? "" : "s");
    } else {
        if (elapsed < winner)
            return;
        buf[0] = '+';
        format_lap_time(buf + 1, elapsed - winner);
    }
    result_digits(buf);
    text(m, buf, 318 - string_pixels(m, buf, false), y, 31, false);
}

/* $793c0. Each driver takes two independently scrollable lines.
   The first exposed baseline can overlap the column header. */
static void finish_lines(Menus *m) {
    Byte buf[48];
    Byte saved[WIDTH * 9];
    memcpy(saved, m->screen + WIDTH * 45, WIDTH * 5);
    memcpy(saved + WIDTH * 5, m->screen + WIDTH * 180, WIDTH * 4);
    for (int row = 0; row < 14; ++row) {
        int line = m->grid_top + row, y = 46 + row * 10;
        if (line < 0 || line >= 52)
            continue;
        int place = line / 2;
        int number = m->result[place].number;
        if (number < 1 || number > 40)
            continue;
        if (line & 1) {
            int team = m->result[place].team - 1;
            if (team < 0 || team >= m->drivers.team_count)
                continue;
            snprintf((char *)buf, sizeof buf, "%.12s-%.12s", (const char *)m->drivers.team[team],
                     (const char *)m->drivers.engine[team]);
            text(m, buf, 52, y - 1, 19, false);
        } else {
            int rank = line / 2 + 1;
            int suffix = rank % 10;
            if ((rank >= 11 && rank <= 19) || suffix >= 4)
                suffix = 4;
            snprintf((char *)buf, sizeof buf, "%d%.2s", rank,
                     (const char *)m->program + 0x847e9 + suffix * 3);
            result_digits(buf);
            /* $7aa62 leaves $2a72(a6) set. $803b4 masks the rank digits
               against the photograph, just like the ordinal suffix. */
            int x = rank < 10 ? 9 : 1;
            text(m, buf, x, y, 31, false);
            text(m, m->drivers.name[number - 1], 52, y, 31, false);
            finish_interval(m, place, y);
        }
    }
    /* $793c2 copies only scanlines 50 through 179 to the display. */
    memcpy(m->screen + WIDTH * 45, saved, WIDTH * 5);
    memcpy(m->screen + WIDTH * 180, saved + WIDTH * 5, WIDTH * 4);
}

/* $795fa..$79886. Qualifying and race each have a current lap and
   a historical record. Only a full-distance race can set a record. */
static void fastest_laps(Menus *m) {
    const Byte *game = m->program + GAME_DATA;
    const Byte *records = m->program + 0x75126 + 94 * m->track;
    Byte buf[48];
    for (int race = 0; race < 2; ++race) {
        const Byte *record = records + 2 + 46 * race;
        uint32_t old_time = result_time(record + 38);
        int y = 124 + 22 * race;
        text(m, record, 84, y, 31, false);
        format_lap_time(buf, old_time);
        result_digits(buf);
        text(m, buf, 244, y, 31, false);
        snprintf((char *)buf, sizeof buf, "(%.13s)", (const char *)record + 24);
        text(m, buf, 84, y + 10, 31, false);
        format_record_date(buf, word(record + 44));
        result_digits(buf);
        text(m, buf, 245, y + 11, 0, false);
        text(m, buf, 244, y + 10, 31, false);

        uint32_t time = result_time(game + 0x158 + 4 * race);
        if (!race && !word(game + 0xfc))
            continue;
        unsigned driver = word(game + 0x154 + 2 * race);
        if (driver >= 40)
            continue;
        int team = result_team(&m->drivers, driver);
        y = 52 + 22 * race;
        text(m, m->drivers.name[driver], 84, y, 31, false);
        /* $7961e and $796b4 show the driver and team for a session
           that ran, even if no lap was timed. */
        format_lap_time(buf, time);
        result_digits(buf);
        text(m, buf, 244, y, 31, false);
        if (team >= 0 && team < m->drivers.team_count) {
            snprintf((char *)buf, sizeof buf, "(%.12s)", (const char *)m->drivers.team[team]);
            text(m, buf, 84, y + 10, 31, false);
        }
        if (time && time < old_time && (!race || word(game + 0x112) >= 100))
            text(m, m->program + 0x84d2a, 244, y + 10, 14, false);
    }
}

/* $792f4 and $79594. The sixth finish-time control is the list itself. */
void draw_results(Menus *m) {
    bool times = m->page == FINISH_TIMES;
    text(m, m->program + (times ? 0x84c53 : 0x84ca9), 0, 0, 19, true);
    result_heading(m);
    text(m, m->program + (times ? 0x84c6d : 0x84cbb), 0, 0, times ? 14 : 19, false);
    fill(m, (Rect){0, 48, 319, 48}, 17);
    fill(m, (Rect){0, 181, 319, 181}, times ? 15 : 17);
    if (times)
        finish_lines(m);
    else {
        fill(m, (Rect){0, 120, 319, 120}, 17);
        fastest_laps(m);
    }
    for (int i = 0; i < (times ? 5 : 1); ++i)
        draw_button(m, &m->buttons[i]);
}

/* $78c96 and $78e9c. Accelerated time uses the same two screens on
   the Amiga. The Windows display can redraw both the fixed and variable
   fields in a single pass. */
static void positions_heading(Menus *m, const Session *s, const Timing *t) {
    bool race = s->phase == 3;
    const Byte *title = m->program + (race ? 0x84b81 : 0x84be7);
    const Byte *labels = text(m, title, 0, 0, 19, true);
    text(m, labels, 0, 0, 19, false);
    Byte buf[128];
    if ((unsigned)m->track < 16) {
        const char *country = (const char *)track_record(m, m->track) + 10;
        const char *venue = country + strlen(country) + 1;
        snprintf((char *)buf, sizeof buf, "%.48s%.3s%.48s", venue,
                 (const char *)m->program + 0x84b1f, country);
        centred(m, buf, 160, 40, 19);
    } else {
        centred(m, m->program + 0x84b23, 160, 40, 19);
    }
    fill(m, (Rect){0, 64, 319, 64}, race ? 17 : 15);

    if (race) {
        unsigned laps = t->leader_lap;
        if (laps > m->event.laps)
            laps = m->event.laps;
        const char *end = (const char *)m->program + 0x84bdb;
        if (!laps)
            snprintf((char *)buf, sizeof buf, "(%.7s%.11s", (const char *)m->program + 0x84bce,
                     end);
        else
            snprintf((char *)buf, sizeof buf, "(%u%.4s%s%.11s", laps,
                     (const char *)m->program + 0x84bd6, laps == 1 ? "" : "s", end);
        result_digits(buf);
    } else {
        /* $78ff8 emits the BCD nibbles as proportional ASCII digits. */
        snprintf((char *)buf, sizeof buf, "%.16s%x%.7s%s)", (const char *)m->program + 0x84c3a,
                 (unsigned)s->minutes_bcd, (const char *)m->program + 0x84c4b,
                 s->minutes_bcd == 1 ? "" : "s");
    }
    centred(m, buf, 160, 52, 31);
}

/* $78dda..$78e74. The leader always has a minutes field. Negative
   entries in the race time table encode laps behind the leader. */
static bool position_time(Menus *m, Byte *buf, unsigned rank, uint32_t elapsed, uint32_t leader) {
    if (rank == 1) {
        if (!elapsed || elapsed >= 0x3e7fc18)
            return false;
        if (elapsed >= 3600000)
            format_lap_time(buf, elapsed);
        else
            sprintf((char *)buf, "%02um %02u.%03us", elapsed / 60000, elapsed / 1000 % 60,
                    elapsed % 1000);
    } else if ((int32_t)elapsed < 0) {
        unsigned laps = 0u - elapsed;
        if (laps >= 1000)
            return false;
        sprintf((char *)buf, "-%u %.3s%s", laps, (const char *)m->program + 0x84c91,
                laps == 1 ? "" : "s");
    } else {
        if (elapsed >= 0x3e7fc18 || elapsed < leader)
            return false;
        buf[0] = '+';
        format_lap_time(buf + 1, elapsed - leader);
    }
    return true;
}

/* $79082, $78ce4 and $78ed2. The ten rank labels stay visible even
   when there are fewer than ten qualifying times. */
void draw_positions(Menus *m, const Session *s, const Timing *t, const Practice *practice,
                    uint32_t *pixels) {
    memset(m->screen, 0, sizeof m->screen);
    positions_heading(m, s, t);
    bool race = s->phase == 3;
    uint32_t leader = t->cars[t->order[0]].elapsed;
    for (unsigned i = 0; i < 10; ++i) {
        int y = 80 + (int)i * 10;
        unsigned rank = i + 1;
        Byte buf[48];
        unsigned suffix = rank <= 3 ? rank : 4;
        sprintf((char *)buf, "%u%.2s", rank, (const char *)m->program + 0x847e9 + 3 * suffix);
        result_digits(buf);
        text(m, buf, rank < 10 ? 14 : 6, y, 19, false);

        if (!race && i >= s->count)
            continue;
        unsigned car = t->order[i];
        unsigned number = (race ? s->cars[car].driver : practice->order[i]) & 63;
        const Lap *lap = &t->cars[car];
        if (!number || number > 40 || (!race && practice->best[number - 1] >= 360000))
            continue;
        text(m, m->drivers.name[number - 1], 48, y, 14, false);
        if (race) {
            if (!position_time(m, buf, rank, lap->elapsed, leader))
                continue;
        } else {
            format_lap_time(buf, practice->best[number - 1]);
        }
        result_digits(buf);
        text(m, buf, 314 - string_pixels(m, buf, false), y, 14, false);
    }
    /* $7c9e6 installs a dedicated palette. Leave the frozen menu intact. */
    uint32_t palette[32];
    for (int i = 0; i < 32; ++i) {
        unsigned rgb = word(m->program + 0x841fe + 2 * i);
        palette[i] = 17 * ((rgb & 0xf00) << 8 | (rgb & 0xf0) << 4 | (rgb & 15));
    }
    for (int i = 0; i < WIDTH * HEIGHT; ++i)
        pixels[i] = palette[m->screen[i]];
}

/* $7a3a0. The season grid follows the team entry list, including
   non-scoring drivers, with empty seats removed. */
static int season_drivers(const Menus *m, Byte *list) {
    int count = 0;
    for (int team = 0; team < 20; ++team)
        for (int seat = 0; seat < 2; ++seat) {
            int number = m->drivers.car[team][seat] & 63;
            if (number && number <= 40) {
                if (list)
                    list[count] = (Byte)(number - 1);
                ++count;
            }
        }
    return count;
}

int season_driver_count(const Menus *m) {
    return season_drivers(m, NULL);
}

/* $79b6e. A resumed event is still in progress, so only the previous
   rounds count. The completed season uses the circuit number 16. */
static void season_round(Menus *m) {
    unsigned round = word(m->program + 0x7403e);
    Byte label[40];
    const Byte *heading = m->program + 0x84b23;
    if (round < 16) {
        if (!m->resume_after_review)
            ++round;
        snprintf((char *)label, sizeof label, "%.8s%u%.8s%s", (const char *)m->program + 0x84e29,
                 round, (const char *)m->program + 0x84e30, round == 1 ? "" : "s");
        result_digits(label);
        heading = label;
    }
    /* $79c38 and $79e32 use the shadowed text routine. $79fce does not. */
    if (m->page == SEASON_TABLE)
        centred(m, heading, 64, 44, 31);
    else {
        centred(m, heading, 161, 21, 0);
        centred(m, heading, 160, 20, 31);
    }
}

/* $79fec, $805be. Rotate the third circuit name a quarter turn left,
   advancing up the column by the proportional character width. */
static void season_column(Menus *m, int round) {
    const Byte *name = track_record(m, round) + 10;
    for (int i = 0; i < 2; ++i)
        name += strlen((const char *)name) + 1;
    int x = 146 + 11 * round, y = 72;
    for (; *name; ++name) {
        const Byte *rows = m->program + SMALL_FONT + 8 * *name;
        for (int row = 0; row < 8; ++row)
            for (int bit = 0; bit < 8; ++bit)
                if (rows[row] & (1 << bit))
                    plot(m, x + row, y + bit, 31);
        y -= m->program[SMALL_WIDTH + *name];
    }
}

/* $7a090..$7a190. Only scanlines 84..180 are copied from the list.
   Both the first and last driver can be partially visible. */
static void season_rows(Menus *m) {
    Byte list[40], saved[7 * WIDTH];
    int count = season_drivers(m, list);
    memcpy(saved, m->screen + 80 * WIDTH, 4 * WIDTH);
    memcpy(saved + 4 * WIDTH, m->screen + 181 * WIDTH, 3 * WIDTH);
    for (int row = 0; row < 13; ++row) {
        int index = m->grid_top + row;
        if (index < 0 || index >= count)
            continue;
        int driver = list[index], y = 80 + row * 8;
        text(m, m->drivers.name[driver], 0, y, 31, false);
        for (int round = 0; round < 16; ++round) {
            unsigned place = m->event.standings[driver][round];
            if (!place || place > STARTERS)
                continue;
            /* $80194 uses the five-pixel digit set for the narrow columns. */
            Byte digits[] = {(Byte)(0x90 + place / 10), (Byte)(0x90 + place % 10), 0};
            int single = place < 10;
            text(m, digits + single, 146 + 11 * round + 2 * single, y, 31, false);
        }
    }
    memcpy(m->screen + 80 * WIDTH, saved, 4 * WIDTH);
    memcpy(m->screen + 181 * WIDTH, saved + 4 * WIDTH, 3 * WIDTH);
}

/* $79f86..$7a052. The sixth control at $899cc is the scrollable list. */
void draw_season(Menus *m) {
    text(m, m->program + 0x84d9f, 0, 0, 19, true);
    text(m, m->program + 0x84db8, 0, 0, 19, false);
    season_round(m);
    for (int round = 0; round < 16; ++round)
        season_column(m, round);
    fill(m, (Rect){0, 82, 319, 82}, 17);
    fill(m, (Rect){0, 182, 319, 182}, 17);
    season_rows(m);
    for (int i = 0; i < 5; ++i)
        draw_button(m, &m->buttons[i]);
}

/* $79be6, $79de0. Only championship entries with points are listed. */
int scoring_count(const Menus *m) {
    const Standings *s = &m->standings;
    bool teams = m->page == TEAM_TABLE;
    int count = 0;
    for (int i = 0; i < (teams ? 20 : 40); ++i)
        count += (teams ? s->team_points[i] : s->driver_points[i]) != 0;
    return count;
}

/* $79888, $7999a, $79bd6 and $79dcc. The single-race pages use the
   one-button layout at $897d6. Season totals use a scrollable window. */
void draw_points(Menus *m) {
    const Standings *s = &m->standings;
    bool teams = m->result_choice & 1, totals = m->result_choice >= 4;
    Byte buf[64], saved[8 * WIDTH];
    int title = totals ? (teams ? 0x84e0a : 0x84dc8) : (teams ? 0x84d6d : 0x84d33);
    int labels = totals ? (teams ? 0x84e37 : 0x84de8) : (teams ? 0x84d8a : 0x84d4b);
    text(m, m->program + title, 0, 0, 19, true);
    if (totals)
        season_round(m);
    else
        result_heading(m);
    /* $8042c retains the ink set by the preceding heading. */
    text(m, m->program + labels, 0, 0, totals ? 31 : 14, false);
    int top = totals ? 51 : 48, bottom = totals ? 165 : 181;
    fill(m, (Rect){0, top, 319, top}, 17);
    fill(m, (Rect){0, bottom, 319, bottom}, totals ? 17 : 15);
    /* $79cc6, $79e80. The scroll window copies only lines 54..163.
       The first and last entries can both be partially visible. */
    if (totals) {
        memcpy(saved, m->screen + 50 * WIDTH, 4 * WIDTH);
        memcpy(saved + 4 * WIDTH, m->screen + 164 * WIDTH, 4 * WIDTH);
    }
    for (int row = 0; row < (totals ? 12 : 10); ++row) {
        int rank = totals ? m->grid_top + row : row;
        int y = totals ? 50 + 10 * row : 58 + 12 * row;
        if (rank < 0 || rank >= (teams ? 20 : 40))
            continue;
        int id;
        unsigned points;
        if (teams) {
            id = totals ? s->team_order[rank] : s->round_team_order[rank];
            points = totals ? s->team_points[id] : s->round_team_points[id];
        } else {
            id = totals ? s->driver_order[rank] : (int)s->round_driver[rank] - 1;
            points = totals ? s->driver_points[id] : s->round_points[rank];
        }
        if (!points || id < 0)
            continue;
        if (points & 0x8000)
            text(m, (const Byte *)"=", 52, y, 31, false);
        else {
            snprintf((char *)buf, sizeof buf, "%d", rank + 1);
            if (!totals) {
                int suffix = rank < 3 ? rank + 1 : 4;
                strcat((char *)buf, (const char *)m->program + 0x847e9 + 3 * suffix);
            }
            result_digits(buf);
            text(m, buf, rank < 9 ? 52 : 44, y, 31, false);
        }
        if (teams && !totals && m->drivers.engine[id][0]) {
            snprintf((char *)buf, sizeof buf, "%.12s-%.12s", (const char *)m->drivers.team[id],
                     (const char *)m->drivers.engine[id]);
            text(m, buf, 92, y, 31, false);
        } else
            text(m, teams ? m->drivers.team[id] : m->drivers.name[id], 92, y, 31, false);
        /* $8011c and $80134 reserve two and three digit positions. */
        points &= 0x7fff;
        snprintf((char *)buf, sizeof buf, "%u", points);
        result_digits(buf);
        int x = 252 + (points < 10 ? 8 : 0) + (totals && points < 100 ? 8 : 0);
        text(m, buf, x, y, 31, false);
    }
    if (totals) {
        memcpy(m->screen + 50 * WIDTH, saved, 4 * WIDTH);
        memcpy(m->screen + 164 * WIDTH, saved + 4 * WIDTH, 4 * WIDTH);
    }
    for (int i = 0; i < (totals ? 5 : 1); ++i)
        draw_button(m, &m->buttons[i]);
}

/* $d70..$dc8. The first name in the sorted table must be a human
   driver. In a tie it is the leading entry that gets the presentation. */
bool won_championship(const Menus *m) {
    unsigned winner = m->standings.driver_order[0] + 1;
    for (int team = 0; team < 20; ++team)
        for (int seat = 0; seat < 2; ++seat) {
            unsigned car = m->drivers.car[team][seat];
            if ((car & 128) && (car & 63) == winner)
                return true;
        }
    return false;
}

/* $7ff74. The difficulty and opponent settings are packed strings. */
static const char *champion_setting(const Byte *p, unsigned index) {
    const char *s = (const char *)p;
    for (unsigned i = 0; i < index; ++i)
        s += strlen(s) + 1;
    return s;
}

/* $80588. Shadow the settings and driver's name over UNO.BKG. */
static void champion_line(Menus *m, const Byte *line, int y, int colour) {
    int x = 160 - string_pixels(m, line, false) / 2;
    text(m, line, x + 1, y + 1, 0, false);
    text(m, line, x, y, colour, false);
}

/* $7a192..$7a39e. The Ace message is different at full race distance. */
void draw_champion(Menus *m) {
    const Byte *p = m->program;
    unsigned level = word(p + 0x7404c), spread = word(p + 0x74050);
    unsigned distance = word(p + 0x74052);
    if (level > 4 || spread > 2)
        return;
    const char *difficulty = champion_setting(p + 0x84e59, level);
    const char *opposition = champion_setting(p + 0x84e97, spread);
    Byte line[96];
    text(m, p + 0x84ef7, 0, 0, 19, true);
    snprintf((char *)line, sizeof line, "%.16s%.20s", difficulty, (const char *)p + 0x84e85);
    champion_line(m, line, 24, 19);
    champion_line(m, (const Byte *)opposition, 34, 19);
    snprintf((char *)line, sizeof line, "%u%.16s", distance, (const char *)p + 0x84f0b);
    result_digits(line);
    champion_line(m, line, 44, 19);
    fill(m, (Rect){0, 54, 319, 54}, 15);
    fill(m, (Rect){0, 181, 319, 181}, 15);
    champion_line(m, m->drivers.name[m->standings.driver_order[0]], 60, 14);

    if (level == 4 && distance == 100) {
        text(m, p + 0x84f1b, 0, 0, 31, false);
    } else {
        text(m, p + 0x85053, 0, 0, 31, false);
        snprintf((char *)line, sizeof line, "%.16s%.16s%.7s", (const char *)p + 0x85094, difficulty,
                 (const char *)p + 0x850a5);
        centred(m, line, 160, 98, 31);
        text(m, p + 0x850ad, 0, 0, 31, false);
        if (level == 4)
            centred(m, p + 0x85147, 160, 148, 31);
        else {
            snprintf((char *)line, sizeof line, "%.3s%.16s%.7s", (const char *)p + 0x8513b,
                     champion_setting(p + 0x84e59, level + 1), (const char *)p + 0x8513f);
            centred(m, line, 160, 148, 31);
        }
        text(m, p + 0x85169, 0, 0, 31, false);
    }
    draw_button(m, &m->buttons[0]);
}
