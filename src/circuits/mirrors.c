/* Amiga disk 2, f1gp. Addresses in comments are file offsets. */
#include "mirrors.h"
#include "../launcher.h"
#include "../cars.h"
#include <stdlib.h>
#include <string.h>

/* $72080..$721ca. Rotate into the appropriate mirror, reversing X.
   The second projection multiplies depth by four and discards elevation. */
typedef struct {
    int x, depth, team;
    int16_t aspect;
} Reflection;

static bool reflect_car(Reflection *r, const GrandPrix *gp, const uint8_t *program,
                        const SessionCar *eye, const SessionCar *other) {
    const Camera *camera = &gp->camera;
    const DriveTables *tables = &gp->tables;
    int dx = (other->car.x >> 8) - (eye->car.x >> 8);
    int dz = (other->car.z >> 8) - (eye->car.z >> 8);
    int radius = circuit_word(program + 0x31a10);
    int shift = 17;
    if (abs(dx) + radius >= 16000 || abs(dz) + radius >= 16000) {
        dx = (int16_t)(dx >> 3);
        dz = (int16_t)(dz >> 3);
        shift = 14;
    }
    int x = (dx * camera->cosine - dz * camera->sine) >> shift;
    int z = (dx * camera->sine + dz * camera->cosine) >> shift;
    if (z >= circuit_word(program + 0x71ab8))
        return false;
    int offset = x < 0 ? -140 : 140;
    int angle = circuit_word(program + (x < 0 ? 0x71ab2 : 0x71ab4));
    int co = tables->cosine[abs(angle) >> 3];
    int si = tables->cosine[abs((int16_t)(16384 - angle)) >> 3];
    r->depth = (int16_t)((x * si + z * co) >> 12);
    if (r->depth < 8)
        return false;
    int lateral = ((z * si - x * co) >> 6) / r->depth;
    r->x = 160 + offset + lateral;
    if ((r->x < 160) != (offset < 0))
        return false;
    int bearing = tables->arctan[8 * (abs(lateral) > 255 ? 255 : abs(lateral))];
    r->aspect = (int16_t)(angle - other->car.heading + camera->heading +
                          (lateral < 0 ? bearing : -bearing));
    r->team = other->team;
    return true;
}

/* $3a5d6, $68e6e, $15f8 and $1ee6. Restore the two rim strips from
   the top of the sheet and clip reflected sprites to their curved edges. */
void draw_mirrors(GrandPrix *gp, const Session *s, const uint8_t *program) {
    const SessionCar *eye = &s->cars[s->player < 0 ? 0 : s->player];
    uint8_t image[164][320];
    const Cockpit *c = &gp->cockpit;
    for (int y = 116; y < 138; ++y) {
        memset(image[y], y < 124 ? 6 : 7, 320);
        for (int x = 32; x < 48 && c->sheet[y][x] != 3; ++x) {
            gp->pixels[320 * y + x] = c->colour[c->sheet[y - 100][x]];
            /* $6798e can replace the rim written by $68e6e with
               the cockpit sheet's slightly different right edge. */
            unsigned ink = gp->scenery.road_mask ? c->sheet[y][319 - x] : c->sheet[y - 100][111 - x];
            gp->pixels[320 * y + 319 - x] = c->colour[ink];
        }
    }
    /* $73788 limits the field before the road pass. Cars that shared
       a road section keep the order of their assigned object slots. */
    for (int j = 0; j < gp->scenery.mirror_count; ++j) {
        unsigned slot = gp->scenery.mirror_slot[j];
        Reflection r;
        if (!reflect_car(&r, gp, program, eye, &s->cars[slot]))
            continue;
        /* $73352 adds the turn since the last step before $72174
           negates the heading for the reflected sprite. */
        r.aspect = (int16_t)(r.aspect - gp->scenery.turn[slot]);
        car_sprite(program, r.team, r.x, 123, r.depth, r.aspect, image);
    }
    for (int y = 116; y < 138; ++y) {
        for (int x = 0; x < 160 && (c->sheet[y][x] == 6 || c->sheet[y][x] == 7); ++x) {
            gp->pixels[320 * y + x] = c->colour[image[y][x] & 15];
            gp->pixels[320 * y + 319 - x] = c->colour[image[y][319 - x] & 15];
        }
    }
    /* $7195c calls $6915c after the road pass. The two mirror
       supports cross the road opening. The first plane of the
       adjacent word masks the sixteen pixels in each row. */
    for (int side = 0; side < 2; ++side) {
        for (int y = 0; y < 4; ++y) {
            const uint8_t *row = c->sheet[48 + 4 * side + y];
            uint32_t *out = gp->pixels + 320 * (140 + y) + (side ? 288 : 16);
            for (int x = 0; x < 16; ++x)
                if (!(row[x + 16] & 1))
                    out[x] = c->colour[row[x]];
        }
    }
}
