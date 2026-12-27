/* Disk 2 f1gp. Keep times in minutes, weather as the Amiga condition word,
   and power in the engine's fixed point units. */
#include "event.h"
#include <string.h>
#include <stdbool.h>

static unsigned word(const uint8_t *p) {
    return p[0] * 256u + p[1];
}

/* 00104, 3bb94. The season rolls the weather for all rounds at once. */
void start_season(Event *e) {
    e->track = 0;
    memset(e->standings, 0, sizeof e->standings);
    for (int i = 0; i < 16; i++)
        e->weather[i] = race_random(e->random) < 248 ? 0 : 96;
}

/* 2983c..298e6, 293be. The opposition spread selects equal, factory
   or random engine strengths before the difficulty multiplier. */
static void team_power(Event *e, const uint8_t *program) {
    unsigned count = word(program + 0x75726), best = 0;
    unsigned level = word(program + 0x7404c), spread = word(program + 0x74050);
    if (count > 40 || level >= 5)
        return;
    unsigned scale = word(program + 0x298e8 + level * 2);
    for (unsigned i = 0; i < count; i++) {
        unsigned power = word(program + 0x75740 + 2 * i);
        if (power > best)
            best = power;
    }
    e->max_power = 0;
    for (unsigned i = 0; i < count; i++) {
        unsigned power = spread == 1 ? word(program + 0x75740 + 2 * i) : best;
        if (spread > 1)
            power -= race_random(e->random) >> 3;
        e->team_power[i] = (uint16_t)(scale * power / 716);
        if (e->team_power[i] > e->max_power)
            e->max_power = e->team_power[i];
    }
}

/* 297fa..2983a. Two banks of sixteen ten-byte setups. */
static void copy_setups(Event *e, const uint8_t *program, int bank) {
    const uint8_t *src = program + 0x7423a + 160 * bank + 10 * e->track;
    _Static_assert(sizeof(CarSetup) == 10, "Amiga setup layout");
    for (int i = 0; i < 40; i++)
        memcpy(&e->setup[i], src, 10);
}

void prepare_event(Event *e, const uint8_t *program, int mode, int track, unsigned full_laps) {
    e->mode = mode;
    e->track = track;
    team_power(e, program);
    /* 004a8..004e8, 0080a..00822 */
    e->laps = (full_laps * word(program + 0x74052) / 50 + 1) / 2;
    if (e->laps < 3 || mode == 0)
        e->laps = 3;
    e->allowed_sessions = 31;
    copy_setups(e, program, 0);
    if (mode == 0)
        e->minutes = 120;
}

/* 00522, 0055a, 005cc, 00630. Stages cannot be revisited after advancing. */
void select_session(Event *e, const uint8_t *program, int session) {
    static const unsigned masks[] = {30, 28, 24, 16};
    if ((unsigned)session >= 4)
        return;
    /* 0063a. Warm-up has already loaded the second bank. Preserve any
       driver setup edits when going straight from warm-up to the race. */
    bool load_bank = session == 2 || (session == 3 && e->allowed_sessions != 24);
    if (load_bank && (program[0x74238] & 128))
        copy_setups(e, program, 1);
    e->allowed_sessions = masks[session];
    e->minutes = session == 3 ? 120 : word(program + (session == 1 ? 0x74054 : 0x74056));
}

/* 29e02: compact the 20 pairs of seats, preserving the human flag. */
static void collect_entries(Event *e, const uint8_t *program) {
    e->entries = 0;
    unsigned last = word(program + 0x7572a);
    for (unsigned i = 0; i <= last && i < 40; i++) {
        uint8_t driver = program[0x74836 + i];
        if (!driver)
            continue;
        e->team[e->entries] = (uint8_t)(i / 2);
        e->grid[e->entries++] = driver;
    }
}

/* 29902..29a4e. The low byte of the car number includes the human flag.
   Scale the team's output by the driver's rank and a difficulty-dependent
   variation before applying the final random adjustment. */
int driver_power(Event *e, const uint8_t *program, unsigned driver, unsigned team_index,
                 unsigned player, bool race) {
    unsigned level = word(program + 0x7404c);
    unsigned spread = word(program + 0x74050);
    if (team_index >= 40 || level > 4 || (driver & 63) == 0 || (driver & 63) > 40)
        return 0;
    if (driver & 128) {
        int base = driver == player ? 16384 : (int)word(program + 0x298e8 + 2 * level);
        return base - 2 * race_random(e->random);
    }
    /* 0081a sets the race bit before the quick-race grid is drawn. */
    unsigned table = race ? 0x75790 : 0x75768;
    int rank = program[table + (driver & 63) - 1] - 1;
    if (spread == 0)
        rank = 0;
    else if (spread > 1)
        rank = race_random(e->random) & 31;
    int penalty = rank * (int)word(program + 0x299e8 + 2 * level);
    penalty += (race_random(e->random) * word(program + 0x299de + 2 * level)) >> 8;
    int power = e->team_power[team_index] * (16384 - penalty) >> 14;
    power -= 2 * race_random(e->random);
    return power < 4096 ? 4096 : power;
}

/* 29e6a..29f9a. A race without qualifying uses a stable descending sort.
   Players outside the first 26 displace the rearmost computer-controlled car. */
void make_grid(Event *e, const uint8_t *program) {
    int strength[40];
    collect_entries(e, program);
    for (unsigned i = 0; i < e->entries; i++) {
        strength[i] = driver_power(e, program, e->grid[i], e->team[i], program[0x3a7ba],
                                   e->mode == 0 || (program[0x74066] & 128));
        if (e->grid[i] & 128)
            strength[i] += (int8_t)race_random(e->random) - 16384;
    }
    for (unsigned end = e->entries; end > 1; end--) {
        bool changed = false;
        for (unsigned i = 1; i < end; i++) {
            if (strength[i - 1] >= strength[i])
                continue;
            int value = strength[i - 1];
            strength[i - 1] = strength[i];
            strength[i] = value;
            uint8_t car = e->grid[i - 1];
            e->grid[i - 1] = e->grid[i];
            e->grid[i] = car;
            changed = true;
        }
        if (!changed)
            break;
    }
    include_players(e);
}

/* 29f14. This is shared by qualifying and the generated grid. */
void include_players(Event *e) {
    for (unsigned i = 26; i < e->entries; i++) {
        if (!(e->grid[i] & 128))
            continue;
        int j = 25;
        while (j >= 0 && (e->grid[j] & 128))
            --j;
        if (j < 0)
            break;
        memmove(e->grid + j, e->grid + j + 1, (size_t)(25 - j));
        e->grid[25] = e->grid[i];
    }
}

/* $2907c. Retain the current order of equal and untimed entries. */
void sort_laps(uint8_t order[40], unsigned count, const uint32_t best[40]) {
    for (unsigned i = 1; i < count; ++i) {
        uint8_t car = order[i];
        unsigned j = i;
        while (j && best[(order[j - 1] & 63) - 1] > best[(car & 63) - 1]) {
            order[j] = order[j - 1];
            --j;
        }
        order[j] = car;
    }
}

/* $005ac. The live timing order survives the switch to warm-up. */
void qualifying_grid(Event *e, const uint8_t *program, const uint32_t best[40],
                     const uint8_t order[40]) {
    collect_entries(e, program);
    if (order[0])
        memcpy(e->grid, order, e->entries);
    else
        sort_laps(e->grid, e->entries, best);
    include_players(e);
}
