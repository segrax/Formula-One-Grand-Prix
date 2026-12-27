#ifndef F1GP_DEBRIS_H
#define F1GP_DEBRIS_H

#include <stdint.h>

/* $328dc model dimensions, $328fe sprites and their $1b7e velocities. */
typedef struct Debris {
    uint32_t until;
    int16_t distance[15], speed[15], x[8], z[8], height[8], rise[8];
    uint8_t sprite[8];
} Debris;

#endif
