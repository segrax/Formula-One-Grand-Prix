#include "cars.h"
#include <stdlib.h>
#include <string.h>

enum { SPRITES = 0x3808, CAR_MODEL = 0x31a10, TEAM_COLOURS = 0x757b8 };

static uint32_t offset(const uint8_t *p) {
    return ((uint32_t)(uint16_t)circuit_word(p) << 16) | (uint16_t)circuit_word(p + 2);
}

/* $1376, $139e and $14a8. The sprite directory contains relative offsets.
   Runs describe half-open intervals around the origin. Bit 7 starts a new
   interval after a transparent gap, otherwise the previous endpoint is reused. */
static void sprite_rows(const uint8_t *program, unsigned number, const uint8_t *colours, int x,
                        int y, int depth, bool mirror, int bottom, uint8_t pixels[164][320]) {
    if (number > 228 || depth <= 0)
        return;
    const uint8_t *directory = program + SPRITES;
    unsigned address = offset(directory + 4 * number);
    if (address > 0x20000)
        return;
    const uint8_t *shape = directory + address;
    int rows = circuit_word(shape + 2) / 2, origin = circuit_word(shape + 6);
    int numerator = circuit_word(shape) * 8192;
    int scale = numerator / depth;
    /* $14ce..$14d4. On DIVU.W overflow the dividend survives.
       MOVE.W then takes its low word as the sprite scale. */
    if (scale > 65535)
        scale = (uint16_t)numerator;
    if (rows <= 0 || rows > 256 || origin < 0 || origin > 256 || scale < 0)
        return;
    if (scale == 0)
        scale = 1;
    if (scale > 32768)
        scale = 32768;
    int step = 0x1000000 / scale;
    if (step > 65535)
        step = 65535;
    step *= 32;
    int below = origin * scale >> 13;
    int row = origin * 65536 - below * step;
    while (row < 0)
        row += step;
    int column[256];
    for (int i = -128; i < 128; ++i) {
        int distance = abs(i) * scale >> 13;
        int pos = x + ((i < 0) != mirror ? -distance : distance);
        column[(uint8_t)i] = pos < 0 ? 0 : pos > 320 ? 320 : pos;
    }
    for (y += below; y >= 0 && (row >> 16) < rows; --y, row += step) {
        if (y >= bottom)
            continue;
        const uint8_t *p = shape + (uint16_t)circuit_word(shape + 8 + 2 * (row >> 16));
        int end = 0;
        bool first = true;
        while (p < shape + 65533 && *p) {
            unsigned run = *p++;
            int start = first || (run & 128) ? column[*p++] : end;
            first = false;
            end = column[*p++];
            unsigned ink = (run & 126) / 2 - 2;
            int left = mirror ? end : start, right = mirror ? start : end;
            if (right > left && ink < 16)
                memset(pixels[y] + left, colours[ink], (size_t)(right - left));
        }
    }
}

void object_sprite(const uint8_t *program, unsigned number, const uint8_t *colours, int x, int y,
                   int depth, bool mirror, uint8_t pixels[164][320]) {
    sprite_rows(program, number, colours, x, y, depth, mirror, 164, pixels);
}

/* $73bb4. The cockpit limit at $6cad8 clips the stand sprites before
   the road openings in the dashboard. $3a274 sets it to 103. */
void stand_sprite(const uint8_t *program, unsigned number, int x, int y, int depth,
                  uint8_t pixels[164][320]) {
    const uint8_t *inks = program + 0x757b8 + (number == 0xae ? 0x570 : 0x520);
    sprite_rows(program, number, inks, x, y, depth, false, 103, pixels);
}

typedef struct {
    int x, y, depth, angle;
    int side, height, distance, heading;
    bool fine;
    const SessionCar *entry;
} CarView;

static int bearing(const DriveTables *tables, int x) {
    int a = tables->arctan[8 * (abs(x) > 255 ? 255 : abs(x))];
    return x < 0 ? -a : a;
}

/* $71f5e, $72008 and $72f50. Nearby objects keep the low three position
   bits during projection. The sprite scale always uses whole depth units. */
static bool project_car(CarView *v, const SessionCar *entry, const Camera *c,
                        const DriveTables *tables, const uint8_t *model, int dx, int dz,
                        bool part) {
    int radius = circuit_word(model);
    bool fine = abs(dx) + radius < 16000 && abs(dz) + radius < 16000;
    if (!fine) {
        dx >>= 3;
        dz >>= 3;
    }
    int lateral = (int16_t)dx * c->cosine - (int16_t)dz * c->sine;
    int depth = ((int16_t)dx * c->sine + (int16_t)dz * c->cosine) >> 14;
    v->fine = fine;
    v->depth = fine ? depth >> 3 : depth;
    if (!part && v->depth < 26)
        return false;
    /* $26232. Only the racing-line path adds lift during projection. */
    int lift = entry->car.transmission & 1 ? 0 : entry->car.height;
    int height = entry->elevation + lift + circuit_word(model + 20) - c->y;
    int side = depth < 8 ? (lateral < 0 ? -160 : 160) : (lateral >> 6) / depth;
    v->x = 160 + side;
    v->y = c->horizon - (depth < 8 ? 0 : height * (fine ? 256 : 32) / depth);
    v->heading = (int16_t)(entry->car.heading - c->heading);
    v->angle = (int16_t)(v->heading - bearing(tables, side));
    v->side = lateral >> 14;
    v->height = height + circuit_word(model + 18) - circuit_word(model + 20);
    v->distance = depth;
    v->entry = entry;
    return true;
}

typedef struct {
    int co[32], si[32], rise[32];
    ViewPoint point[84];
    bool used[84];
    int horizon;
    const CarView *car;
    const uint8_t *vertices;
    const Debris *debris;
} CarShape;

/* $71ae4. Vertices on the same upright share their transformed X and Z.
   The alternate Y projection uses one extra fractional bit. */
static ViewPoint *vertex(CarShape *s, unsigned index) {
    if (index >= 84)
        index = 0;
    ViewPoint *v = s->point + index;
    if (s->used[index])
        return v;
    s->used[index] = true;
    const uint8_t *p = s->vertices + 8 * index;
    int x = circuit_word(p), z = circuit_word(p + 2);
    int height = circuit_word(p + 4);
    if (s->debris && index < 8) {
        x = s->debris->x[index];
        z = s->debris->z[index];
        height = s->debris->height[index];
    }
    unsigned pair = (uint16_t)circuit_word(p + 6);
    if (x < 0) {
        unsigned base = x & 0x7fff;
        if (base >= 84 || circuit_word(s->vertices + 8 * base) < 0)
            return v;
        *v = *vertex(s, base);
        z = circuit_word(s->vertices + 8 * base + 2);
    }
    if (z < 0 || z >= 64 || x >= 64)
        return v;
    z /= 2;
    if (x >= 0) {
        x /= 2;
        v->lateral = (int16_t)(s->car->side + s->co[x] + s->si[z]);
        v->depth = (int16_t)(s->car->distance + s->co[z] - s->si[x]);
    }
    v->vertical = (int16_t)(s->car->height + height + s->rise[z]);
    const ViewPoint *other = pair && pair < 84 && s->used[pair] ? s->point + pair : NULL;
    view_model_vertex(v, s->horizon, s->car->fine, x < 0, other);
    return v;
}

/* $724a6..$72646. The front wheels turn with the steering. The helmet
   has its own nine views and a separate driver colour table. */
static void detail(CarShape *s, const DriveTables *tables, const uint8_t *program,
                   const uint8_t *colours, const uint8_t *p, uint8_t pixels[164][320]) {
    const CarView *car = s->car;
    const SessionCar *entry = car->entry;
    ViewPoint *v = vertex(s, p[1]);
    int depth = v->depth >> (car->fine ? 3 : 0);
    if (depth <= 0 || depth > p[2] * 128)
        return;
    int steer = entry->car.steering_angle, amount = abs(steer);
    amount = amount < 512 ? amount * 4 : 2048 + (amount - 512) / 2;
    if (steer < 0)
        amount = -amount;
    int angle, number = p[3];
    bool mirror;
    if (s->debris) {
        if (p[1] >= 8)
            return;
        number = s->debris->sprite[p[1]];
        mirror = (int16_t)(car->heading + 0x4000) < 0;
    } else if (number == 66) {
        unsigned driver = entry->driver & 63;
        if (!driver || driver > 40 || (entry->car.status & 32))
            return;
        colours = program + TEAM_COLOURS + 320 + (driver - 1) * 16;
        angle = (int16_t)(car->angle + amount + 2 * steer);
        mirror = angle < 0;
        number += (abs(angle) + 2048) >> 12;
    } else {
        angle = (car->heading - bearing(tables, v->x - 160) + (number >= 33 ? amount : 0)) & 32767;
        mirror = angle >= 16384;
        if (mirror)
            angle = 32768 - angle;
        number += (angle + 256) >> 9;
    }
    object_sprite(program, number, colours, v->x, v->y, depth, mirror, pixels);
}

/* $72284..$72478 and $7269a..$72f40. The close model is a set of
   directed edges, with a separate draw order for each aspect. */
static void car_model(const CarView *v, int horizon, const DriveTables *tables,
                      const uint8_t *program, const uint8_t *colours, uint8_t pixels[164][320],
                      unsigned id, const Debris *debris) {
    const uint8_t *model = program + 44 + offset(program + 0x2e31c + id * 4);
    const uint8_t *dimensions = program + 44 + offset(model + 2);
    const uint8_t *faces = program + 44 + offset(model + 6);
    const uint8_t *edges = program + 44 + offset(model + 14);
    const uint8_t *order = program + 44 + offset(model + 28);
    CarShape shape = {0};
    shape.car = v;
    shape.horizon = horizon;
    shape.vertices = program + 44 + offset(model + 10);
    shape.debris = debris;
    int cosine = tables->cosine[abs(v->heading) >> 3];
    int sine = tables->cosine[abs((int16_t)(16384 - v->heading)) >> 3];
    int pitch = tables->cosine[abs((int16_t)(16384 - v->entry->pitch)) >> 3];
    int shift = v->fine ? 14 : 17;
    unsigned sizes = (uint16_t)circuit_word(model + 24);
    for (int i = 1; i <= 15 && (sizes & (0x8000 >> i)); ++i) {
        int size = debris ? debris->distance[i - 1] : circuit_word(dimensions + 2 * (i - 1));
        shape.co[i] = size * cosine >> shift;
        shape.si[i] = size * sine >> shift;
        shape.rise[i] = size * pitch >> 14;
        shape.co[i + 16] = -shape.co[i];
        shape.si[i + 16] = -shape.si[i];
        shape.rise[i + 16] = -shape.rise[i];
    }
    int mask = VIEW_NEAR | VIEW_LEFT | VIEW_RIGHT;
    if (*faces < 128) {
        /* $72412. Stop projecting as soon as the model is visible.
           When paired vertices round to the same column, $71ea0
           moves the second one a pixel to the right. Their order
           must follow the faces that actually reference them. */
        while (*faces < 128 && mask)
            mask &= vertex(&shape, *faces++)->clip;
        if (mask)
            return;
        while (*faces < 128)
            ++faces;
    }
    ++faces;
    if (!id && v->entry->team == 1)
        faces = program + 0x31bc4;
    int start = circuit_word(order + (((uint16_t)v->angle >> circuit_word(model + 26)) & ~1));
    for (int i = start; i >= 0 && i < 0x35c; i += 2) {
        int face = circuit_word(order + i);
        if (face < 0 || face > 0x15d)
            break;
        const uint8_t *p = faces + face;
        if (*p & 128) {
            detail(&shape, tables, program, colours, p, pixels);
            continue;
        }
        unsigned ink = *p++;
        const ViewPoint *points[8];
        int count = 0;
        while (*p && count < 8) {
            int edge = (int8_t)*p++;
            const uint8_t *pair = edges + abs(edge) * 2;
            ViewPoint *a = vertex(&shape, pair[0]);
            ViewPoint *b = vertex(&shape, pair[1]);
            points[count++] = edge < 0 ? b : a;
        }
        if (ink & 64) {
            unsigned a = p[1];
            if (a >= 84)
                continue;
            unsigned b = (uint16_t)circuit_word(shape.vertices + 8 * a + 6);
            /* $72ef4..$72f14. The horizontal ordering test is valid
               only when both ends lie in front of the near plane. */
            if (b >= 84 || (!((shape.point[a].clip | shape.point[b].clip) & VIEW_NEAR) &&
                            shape.point[a].x > shape.point[b].x))
                continue;
        }
        ViewPoint intersections[8];
        const ViewPoint *clipped[16];
        /* $1f3b4 tests each directed span. A narrow triangle may still
           expose a pixel even when rounding reverses its signed area. */
        count = view_clip_face(points, count, horizon, clipped, intersections);
        if (count >= 3)
            view_model_surface(pixels, clipped, NULL, count, horizon, colours[ink & 15]);
    }
}

/* $73042..$730e2. Shape zero has two angle quantisations with the finer
   steps centred on the rear wing. Its other half is drawn in reverse. */
void car_sprite(const uint8_t *program, int team, int x, int y, int depth, int16_t aspect,
                uint8_t pixels[164][320]) {
    if (team < 1 || team > 20)
        return;
    const uint8_t *model = program + CAR_MODEL;
    const uint8_t *colours = program + TEAM_COLOURS + 16 * (team - 1);
    int angle = abs(aspect);
    unsigned table = offset(model + 38);
    if (table != 0x3241c - 44 || circuit_word(model + 36) != 12)
        return;
    const uint8_t *views = program + 44 + table;
    int group = circuit_word(views + (angle >> 13) * 2);
    if (group != 10 && group != 16)
        return;
    const uint8_t *range = views + group;
    unsigned shift = (uint16_t)circuit_word(range + 4);
    if (shift > 15)
        return;
    int number = circuit_word(range + 2) + ((angle + circuit_word(range)) >> shift);
    object_sprite(program, number, colours, x, y, depth, aspect < 0, pixels);
}

static void paint_car(const CarView *v, const Camera *camera, const DriveTables *tables,
                      const uint8_t *program, uint8_t pixels[164][320], bool external) {
    int team = v->entry->team;
    /* $3c520 and $3c562 change the model's first distance threshold
       when switching between the cockpit and external cameras. */
    if (v->depth <= (external ? 416 : circuit_word(program + CAR_MODEL + 22))) {
        const uint8_t *colours = program + TEAM_COLOURS + 16 * (team - 1);
        car_model(v, camera->horizon, tables, program, colours, pixels, 0, NULL);
    } else
        car_sprite(program, team, v->x, v->y, v->depth, (int16_t)v->angle, pixels);
}

/* $7365a. The five mounts at $73738 are in the car's local frame.
   The forward offset contributes to height on a gradient. */
static void car_part(const SessionCar *entry, const Camera *camera, const DriveTables *tables,
                     const uint8_t *program, uint8_t pixels[164][320], int dx, int dz, int part,
                     const Debris *debris, bool *behind) {
    const uint8_t *mount = program + 0x73738 + 16 * part;
    int z = circuit_word(mount + 2);
    int co = tables->cosine[abs((int16_t)entry->car.heading) >> 3];
    int si = tables->cosine[abs((int16_t)(16384 - entry->car.heading)) >> 3];
    int x_offset = z * si >> 14, z_offset = z * co >> 14;
    if (behind) {
        /* $73474 compares the two squared distances by their difference. */
        *behind = (int16_t)((dx * 2 + x_offset) >> 4) * x_offset +
                      (int16_t)((dz * 2 + z_offset) >> 4) * z_offset >= 0;
        if (!*behind)
            return;
    }
    SessionCar piece = *entry;
    int slope = tables->cosine[abs((int16_t)(16384 - entry->pitch)) >> 3];
    piece.elevation = (int16_t)(entry->elevation + circuit_word(mount + 4) + (z * slope >> 14));
    piece.car.heading += circuit_word(mount + 6);
    piece.pitch += circuit_word(mount + 8);
    unsigned id = (uint16_t)circuit_word(mount + 12);
    if (id != 8 && id != 14 && id != 15 && id != 16)
        return;
    const uint8_t *model = program + 44 + offset(program + 0x2e31c + 4 * id);
    int palette = part == 2 || part == 3 ? 16 * (entry->team - 1) : circuit_word(mount + 10);
    const uint8_t *colours = program + TEAM_COLOURS + palette;
    CarView v;
    project_car(&v, &piece, camera, tables, model, dx + x_offset, dz + z_offset, true);
    if (id == 8) {
        const uint8_t *order = program + 44 + offset(model + 28);
        const uint8_t *range = order + circuit_word(order);
        int sprite = circuit_word(range + 2) + ((abs(v.angle) + circuit_word(range)) >>
                                               circuit_word(range + 4));
        object_sprite(program, sprite, colours, v.x, v.y, v.depth, v.angle < 0, pixels);
    } else
        car_model(&v, camera->horizon, tables, program, colours, pixels, id, debris);
}

/* $7332c..$73656. A missing wing is a separate polygon overlay. The front
   patch goes under the body in side views and over it from the front. */
void draw_car_with_debris(const SessionCar *eye, const SessionCar *entry, const Camera *camera,
                          const DriveTables *tables, const uint8_t *program,
                          uint8_t pixels[164][320], bool external, const Debris *debris) {
    if (!entry->team || entry->team > 20 || (entry->car.status & 128))
        return;
    int dx = (entry->car.x >> 8) - (eye->car.x >> 8);
    int dz = (entry->car.z >> 8) - (eye->car.z >> 8);
    int damage = entry->car.damage;
    int part = -1;
    if (entry->car.engine & 128)
        part = 0;
    else if ((damage & 16) && debris && debris->until && debris->sprite[0])
        part = damage & 4 ? 1 : 4;
    bool behind = false;
    if (part >= 0) {
        bool own = eye == entry && part == 4;
        car_part(entry, camera, tables, program, pixels, dx, dz, part, part ? debris : NULL,
                 own ? NULL : &behind);
        if (own)
            return;
    }
    int aspect = 0;
    if ((damage & 0xc0) == 0xc0) {
        int direction = velocity_angle(tables, (int16_t)dx >> 3, (int16_t)dz >> 3);
        int angle = (int16_t)(direction - camera->heading);
        angle = angle < -0x16c2 ? -0x16c2 : angle > 0x16c2 ? 0x16c2 : angle;
        aspect = (int16_t)abs((int16_t)(camera->heading + angle - entry->car.heading));
        if (aspect >= 0x1000 && aspect < 0x4000)
            car_part(entry, camera, tables, program, pixels, dx, dz, 3, NULL, NULL);
    }
    CarView v;
    if (project_car(&v, entry, camera, tables, program + CAR_MODEL, dx, dz, false))
        paint_car(&v, camera, tables, program, pixels, external);
    if (aspect >= 0x4000)
        car_part(entry, camera, tables, program, pixels, dx, dz, 3, NULL, NULL);
    else if ((damage & 0xa0) == 0xa0)
        car_part(entry, camera, tables, program, pixels, dx, dz, 2, NULL, NULL);
    if (part >= 0 && !behind)
        car_part(entry, camera, tables, program, pixels, dx, dz, part, part ? debris : NULL, NULL);
}

void draw_car_at(const SessionCar *eye, const SessionCar *entry, const Camera *camera,
                 const DriveTables *tables, const uint8_t *program, uint8_t pixels[164][320],
                 bool external) {
    draw_car_with_debris(eye, entry, camera, tables, program, pixels, external, NULL);
}

/* $73788 and $7332c. Use a separate list instead of overwriting the road
   object bytes. The session keeps the $26232 world coordinates on each car. */
void draw_cars(const Session *s, const Circuit *circuit, const Camera *camera,
               const DriveTables *tables, const uint8_t *program, uint8_t pixels[164][320]) {
    int player = s->player < 0 ? 0 : s->player;
    if (player >= STARTERS)
        return;
    const SessionCar *eye = &s->cars[player];
    int length = (eye->pit_lane ? circuit->pit_count : circuit->count) - 1;
    if (length <= 0 || length >= (eye->pit_lane ? 220 : ROAD_LIMIT) || eye->unit >= length)
        return;
    const RoadUnit *road = eye->pit_lane ? circuit->pits : circuit->road;
    int start = (eye->unit + camera->reversed) % length;
    int adjust = (road[start].number[1] & 1) != camera->reversed;
    int limit = road[start + adjust].visibility + adjust;
    CarView list[STARTERS];
    int count = 0;
    for (int i = 0; i < STARTERS; ++i) {
        const SessionCar *entry = &s->cars[i];
        if (i == player || !entry->team || entry->team > 20 || (entry->car.status & 128) ||
            entry->pit_lane != eye->pit_lane || entry->unit >= length)
            continue;
        int units = entry->unit - eye->unit;
        if (camera->reversed)
            units = -units;
        if ((units + length) % length > limit)
            continue;
        int dx = (entry->car.x >> 8) - (eye->car.x >> 8);
        int dz = (entry->car.z >> 8) - (eye->car.z >> 8);
        CarView v;
        if (!project_car(&v, entry, camera, tables, program + CAR_MODEL, dx, dz, false))
            continue;
        int j = count++;
        while (j && list[j - 1].depth < v.depth) {
            list[j] = list[j - 1];
            --j;
        }
        list[j] = v;
    }
    for (int i = 0; i < count; ++i) {
        const RaceCar *car = &list[i].entry->car;
        if ((car->engine | car->damage) & 128)
            draw_car_at(eye, list[i].entry, camera, tables, program, pixels, false);
        else
            paint_car(&list[i], camera, tables, program, pixels, false);
    }
}
