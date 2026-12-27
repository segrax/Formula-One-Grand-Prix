/* Disk 2 f1gp, championship results. Driver indices are car numbers
   minus one. The season table stores places, never points. */
#include "standings.h"
#include <string.h>

/* $29c6a..$29cc6, $7927c. classify_race has already put the cars in
   finishing order. The Amiga leaves the round blank for a time of
   $80000000, assigned below the 90 percent classification threshold. */
void record_round(Event *e, const Session *s, const Timing *t) {
    if ((unsigned)e->track >= 16 || s->phase != 3)
        return;
    for (int place = 0; place < STARTERS; ++place) {
        unsigned car = t->order[place];
        if (car >= STARTERS || finish_value(&t->cars[car], t->leader_lap) == 0x80000000u)
            continue;
        unsigned number = s->cars[car].driver & 63;
        if (number && number <= 40)
            e->standings[number - 1][e->track] = (uint8_t)(place + 1);
    }
}

typedef struct {
    uint8_t count[STARTERS];
} Finishes;

/* $7a3cc and $7a70c. Take the highest places first until the configured
   number of counting races is reached. Zero removes the limit. */
static uint16_t driver_points(const Finishes *finishes, const uint8_t *awards, unsigned limit) {
    int points = 0;
    if (!limit)
        limit = 255;
    for (int place = 0; place < STARTERS && limit; ++place) {
        unsigned count = finishes->count[place];
        if (count > limit)
            count = limit;
        points += (int)count * (int8_t)awards[place];
        limit -= count;
    }
    return (uint16_t)points;
}

/* $7a452, $7a508, $7a5da and $7a688. Count back through every place,
   including non-scoring finishes. Equal zero totals keep entry order. */
static void rank_standings(uint16_t *points, uint8_t *order, const Finishes *finishes, int count) {
    for (int i = 0; i < count; ++i) {
        int j = i;
        while (j) {
            int other = order[j - 1];
            if (points[other] > points[i])
                break;
            if (points[other] == points[i] &&
                (!points[i] || memcmp(finishes[other].count, finishes[i].count, STARTERS) >= 0))
                break;
            order[j] = order[j - 1];
            --j;
        }
        order[j] = (uint8_t)i;
    }
    for (int i = 1; i < count; ++i) {
        int a = order[i - 1], b = order[i];
        if (points[b] && (points[a] & 0x7fff) == points[b] &&
            !memcmp(finishes[a].count, finishes[b].count, STARTERS))
            points[b] |= 0x8000;
    }
}

/* $7999a..$79a48. For a single Grand Prix, equal team scores are
   separated by the larger individual award, then by team order. */
static void rank_round(Standings *out, const uint8_t best[20]) {
    for (int i = 0; i < 20; ++i) {
        int j = i;
        while (j) {
            int other = out->round_team_order[j - 1];
            if (out->round_team_points[other] > out->round_team_points[i] ||
                (out->round_team_points[other] == out->round_team_points[i] &&
                 best[other] >= best[i]))
                break;
            out->round_team_order[j] = out->round_team_order[j - 1];
            --j;
        }
        out->round_team_order[j] = (uint8_t)i;
    }
}

/* $798da and $799aa read the finishing order at game+$822 directly.
   The 90% cutoff at $792ae applies only to the season grid. */
static void round_points(Standings *out, const Drivers *drivers, const uint8_t *order,
                         const uint8_t *awards) {
    uint8_t best[20] = {0};
    for (int rank = 0; rank < STARTERS; ++rank) {
        int number = order[rank] & 63;
        if (!number || number > 40)
            continue;
        uint8_t points = awards[rank];
        out->round_driver[rank] = (uint8_t)number;
        out->round_points[rank] = points;
        for (int team = 0; team < 20; ++team) {
            if ((drivers->car[team][0] & 63) != number && (drivers->car[team][1] & 63) != number)
                continue;
            out->round_team_points[team] += points;
            if (points > best[team])
                best[team] = points;
            break;
        }
    }
    rank_round(out, best);
}

/* $75f98..$75fac. Sum both drivers before marking tied championship
   totals. The two standings screens also run their own halves of this pass. */
void calculate_standings(Standings *out, const Event *e, const Drivers *drivers,
                         const uint8_t *program) {
    Finishes driver[40] = {0}, team[20] = {0};
    unsigned limit = (uint16_t)circuit_word(program + 0x75706);
    const uint8_t *awards = program + 0x75708;
    memset(out, 0, sizeof *out);
    for (int i = 0; i < 40; ++i) {
        for (int round = 0; round < 16; ++round) {
            unsigned place = e->standings[i][round];
            if (!place || place > STARTERS)
                continue;
            ++driver[i].count[place - 1];
        }
        out->driver_points[i] = driver_points(&driver[i], awards, limit);
    }

    /* $7a58c and $7a73e. Empty seats and player flags are not car numbers. */
    for (int i = 0; i < 20; ++i) {
        for (int seat = 0; seat < 2; ++seat) {
            unsigned number = drivers->car[i][seat] & 63;
            if (!number || number > 40)
                continue;
            unsigned car = number - 1;
            out->team_points[i] += out->driver_points[car];
            for (int place = 0; place < STARTERS; ++place)
                team[i].count[place] += driver[car].count[place];
        }
    }
    round_points(out, drivers, program + 0x74762, awards);
    rank_standings(out->driver_points, out->driver_order, driver, 40);
    rank_standings(out->team_points, out->team_order, team, 20);
}
