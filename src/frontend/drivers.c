// Disk 2 f1gp, English executable. The team and driver strings are mutable
// in the game. Each button refers to its field instead of storing a copy.
#include "drivers.h"
#include <stdio.h>
#include <string.h>

enum { CAR_NUMBER = 0x3f, HUMAN = 0x80 };
enum {
    GAME_DATA = 0x73f40,
    SUMMARY = 0x848b6,
    SUMMARY_END = 0x848f6,
    CAR_LIST = 0x8f6,
    DRIVER_NAMES = 0x91e,
    TEAM_NAMES = 0xcde,
    ENGINE_NAMES = 0xde2,
    TEAM_COUNT = 0x17e6
};
enum { NO_PLAYERS, DRIVER, SELECTED, VIEW_ONLY, SINGLE_PLAYER, MULTIPLAYER };

// 771f0..77220, 77274..77368, 773bc..7742e. The game keeps twenty
// team records, including two unused records in this version.
bool drivers_init(Drivers *d, const unsigned char *program, size_t length) {
    if (!d || !program || length < SUMMARY_END)
        return false;
    const unsigned char *data = program + GAME_DATA;
    d->team_count = data[TEAM_COUNT] * 256 + data[TEAM_COUNT + 1];
    if (d->team_count < 1 || d->team_count > 20)
        return false;
    memcpy(d->car, data + CAR_LIST, sizeof d->car);
    memcpy(d->name, data + DRIVER_NAMES, sizeof d->name);
    memcpy(d->team, data + TEAM_NAMES, sizeof d->team);
    memcpy(d->engine, data + ENGINE_NAMES, sizeof d->engine);
    for (int t = 0; t < d->team_count; t++) {
        if (!memchr(d->team[t], 0, sizeof d->team[t]) ||
            !memchr(d->engine[t], 0, sizeof d->engine[t]))
            return false;
        for (int s = 0; s < 2; s++) {
            int number = d->car[t][s] & CAR_NUMBER;
            if (number > 40 || (number && !memchr(d->name[number - 1], 0, sizeof d->name[0])))
                return false;
        }
    }
    const unsigned char *p = program + SUMMARY;
    for (int i = 0; i < 6; i++) {
        const unsigned char *end = memchr(p, 0, (size_t)(program + SUMMARY_END - p));
        if (!end || (size_t)(end - p) >= sizeof d->messages[i])
            return false;
        memcpy(d->messages[i], p, (size_t)(end - p) + 1);
        p = end + 1;
    }
    return true;
}

int driver_number(const Drivers *d, int team, int seat) {
    if (team < 0 || team >= d->team_count || (unsigned)seat > 1)
        return 0;
    return d->car[team][seat] & CAR_NUMBER;
}
unsigned char *driver_name(Drivers *d, int team, int seat) {
    int number = driver_number(d, team, seat);
    return number ? d->name[number - 1] : NULL;
}
bool driver_selected(const Drivers *d, int team, int seat) {
    return driver_number(d, team, seat) != 0 && (d->car[team][seat] & HUMAN) != 0;
}

// 7bb58..7bb96: the Select and Deselect handlers touch only the sign bit.
bool driver_select(Drivers *d, int team, int seat, bool select) {
    if (!driver_number(d, team, seat))
        return false;
    if (select)
        d->car[team][seat] |= HUMAN;
    else
        d->car[team][seat] &= (unsigned char)~HUMAN;
    return true;
}

// 775a4..77650 counts all forty slots, including the unused entries.
int driver_count(const Drivers *d) {
    int count = 0;
    for (int t = 0; t < 20; t++)
        for (int s = 0; s < 2; s++)
            if (d->car[t][s] & HUMAN)
                count++;
    return count;
}
void driver_summary(const Drivers *d, unsigned char first[64], unsigned char second[64]) {
    int n = driver_count(d);
    char number[4];
    snprintf(number, sizeof number, "%d", n);
    const unsigned char (*label)[24] = d->messages;
    int mode = n == 0 ? VIEW_ONLY : n == 1 ? SINGLE_PLAYER : MULTIPLAYER;
    snprintf((char *)first, 64, "%s%s%s%s", n ? number : (const char *)label[NO_PLAYERS],
             (const char *)label[DRIVER], n == 1 ? "" : "s", (const char *)label[SELECTED]);
    snprintf((char *)second, 64, "%s", (const char *)label[mode]);
}
