#ifndef F1GP_DRIVERS_H
#define F1GP_DRIVERS_H

#include <stdbool.h>
#include <stddef.h>

typedef struct Drivers {
    int team_count;
    unsigned char car[20][2];
    unsigned char name[40][24];
    unsigned char team[20][13];
    unsigned char engine[20][13];
    unsigned char messages[6][24];
} Drivers;

// Team and seat are zero based. The race numbers in the file are one based.
bool drivers_init(Drivers *d, const unsigned char *program, size_t length);
int driver_number(const Drivers *d, int team, int seat);
bool driver_selected(const Drivers *d, int team, int seat);
bool driver_select(Drivers *d, int team, int seat, bool select);
unsigned char *driver_name(Drivers *d, int team, int seat);
int driver_count(const Drivers *d);
void driver_summary(const Drivers *d, unsigned char first[64], unsigned char second[64]);

#endif
