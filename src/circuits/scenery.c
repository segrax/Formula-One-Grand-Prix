#include "scenery.h"
#include "../cars.h"
#include <stdlib.h>
#include <string.h>

enum {
    FIRST_TRACK_MODEL = 17,
    MODEL_DIRECTORY = 0x2e31c,
    COLOURS = 0x757b8,
    MAX_VERTICES = 86,
    MAX_EDGES = 16
};

typedef struct {
    const uint8_t *bytes;
    unsigned length, relocation;
} Library;

typedef struct {
    Library library;
    const DriveTables *tables;
    const uint8_t *program, *colours;
    uint8_t (*pixels)[320];
    unsigned vertices, edges;
    int16_t heading, aspect;
    int co[32], si[32], rise[32];
    int horizon, scale, replacement;
    SceneryState *state;
    unsigned id;
    ViewPoint centre, point[MAX_VERTICES];
    bool used[MAX_VERTICES];
} Object;

/* $69646. Built-in models are relative to the first code hunk. The circuit
   loader has already converted the other addresses into TRK data offsets. */
static unsigned address(const Library *lib, unsigned offset) {
    if (offset + 4 > lib->length)
        return lib->length;
    const uint8_t *p = lib->bytes + offset;
    if (p[0] || p[1] >= 16)
        return lib->length;
    return lib->relocation + ((unsigned)p[1] << 16) + ((unsigned)p[2] << 8) + p[3];
}

static int bearing(const DriveTables *tables, int side) {
    int angle = tables->arctan[8 * (abs(side) > 255 ? 255 : abs(side))];
    return side < 0 ? -angle : angle;
}

/* $71ae4. A negative X index reuses an upright, including its exact screen
   column. These points have one extra bit in the vertical division. */
static ViewPoint *vertex(Object *s, unsigned index) {
    if (index >= MAX_VERTICES || s->vertices + 8 * index + 8 > s->library.length)
        return NULL;
    ViewPoint *v = &s->point[index];
    if (s->used[index])
        return v;
    const uint8_t *vertices = s->library.bytes + s->vertices;
    const uint8_t *p = vertices + index * 8;
    int x = circuit_word(p), z = circuit_word(p + 2);
    if (x < 0) {
        unsigned base = x & 0x7fff;
        if (base >= MAX_VERTICES || s->vertices + 8 * base + 8 > s->library.length ||
            circuit_word(vertices + 8 * base) < 0)
            return NULL;
        ViewPoint *foot = vertex(s, base);
        if (!foot)
            return NULL;
        *v = *foot;
        z = circuit_word(vertices + 8 * base + 2);
    }
    if (x >= 64 || z < 0 || z >= 64)
        return NULL;
    z /= 2;
    if (x >= 0) {
        x /= 2;
        v->lateral = (int16_t)(s->centre.lateral + s->co[x] + s->si[z]);
        v->depth = (int16_t)(s->centre.depth + s->co[z] - s->si[x]);
    }
    v->vertical = (int16_t)(s->centre.vertical + circuit_word(p + 4) + s->rise[z]);
    unsigned pair = (uint16_t)circuit_word(p + 6);
    const ViewPoint *other =
        pair && pair < MAX_VERTICES && s->used[pair] ? s->point + pair : NULL;
    view_model_vertex(v, s->horizon, s->scale != 0, x < 0, other);
    s->used[index] = true;
    return v;
}

/* $724a6..$72646. Signs use the sprite selected by the placement record.
   Wheels on the pit crew models use the same angular steps as the cars. */
static void decoration(Object *s, const uint8_t *p) {
    ViewPoint *v = vertex(s, p[1]);
    if (!v || (v->clip & VIEW_NEAR))
        return;
    int depth = v->depth >> s->scale;
    if (depth > p[2] * 128)
        return;
    int number = s->replacement ? s->replacement : p[3];
    bool mirror;
    if (number >= 75) {
        int angle = p[0] & 4 ? 1 : s->heading + 0x4000;
        mirror = (int16_t)(p[0] & 8 ? -angle : angle) < 0;
    } else {
        int angle = (s->heading - bearing(s->tables, v->x - 160)) & 32767;
        mirror = angle >= 16384;
        if (mirror)
            angle = 32768 - angle;
        number += (angle + 256) >> 9;
    }
    object_sprite(s->program, number, s->colours, v->x, v->y, depth, mirror, s->pixels);
}

/* $7264e..$72696 and $71eb0. Thin posts clear all four planes. */
static void post(Object *s, unsigned edge) {
    unsigned at = s->edges + 2 * edge;
    if (at + 2 > s->library.length)
        return;
    ViewPoint *bottom = vertex(s, s->library.bytes[at]);
    ViewPoint *top = vertex(s, s->library.bytes[at + 1]);
    if (!top || !bottom || (top->clip & bottom->clip & 31) || (top->clip & VIEW_NEAR) ||
        (unsigned)top->x >= 320)
        return;
    /* $71eee subtracts one before clipping, then DBRA includes
       both rows. A post ending at y=0 still clears the first pixel. */
    int last = bottom->y - 1;
    last = last < 0 ? 0 : last > 163 ? 163 : last;
    int first = top->y < 0 ? 0 : top->y > 163 ? 163 : top->y;
    for (int y = first; y <= last; ++y)
        s->pixels[y][top->x] = 0;
}

/* $20ae8, $21df4 and $22088. The crowd texture restarts on each face,
   advancing by one group of four plane words per visible 16-pixel word.
   Use a temporary mask to obtain the spans from the common edge walker. */
static void spectators(Object *s, const ViewPoint *points[], const ViewPoint *ends[], int count) {
    uint8_t mask[164][320] = {0};
    /* $22088 rejects reversed spans before advancing the texture. */
    view_model_surface(mask, points, ends, count, s->horizon, 1);
    unsigned offset = 0;
    for (int y = 163; y >= 0; --y) {
        bool visible = false;
        for (int x = 0; x < 320; x += 16) {
            const uint8_t *word = s->program + 0x3cd5e + offset;
            bool used = false;
            for (int i = 0; i < 16; ++i) {
                if (!mask[y][x + i])
                    continue;
                used = true;
                unsigned ink = 0;
                for (unsigned plane = 0; plane < 4; ++plane)
                    if (word[2 * plane + i / 8] & (128 >> (i & 7)))
                        ink |= 1 << plane;
                s->pixels[y][x + i] = (uint8_t)ink;
            }
            if (used) {
                visible = true;
                offset += 8;
            }
        }
        if (visible)
            offset &= 0x7ff;
    }
}

/* $7269a..$72f38. Signed edge numbers select their direction. The original
   span filler consumes the directed left and right chains in winding order. */
static void polygon(Object *s, unsigned offset) {
    const uint8_t *data = s->library.bytes;
    unsigned ink = data[offset++];
    const ViewPoint *points[MAX_EDGES];
    const ViewPoint *ends[MAX_EDGES];
    bool near_plane = false, open_top = false;
    unsigned flags = 0;
    const ViewPoint *previous = NULL;
    int count = 0, mask = 31;
    while (offset < s->library.length && data[offset]) {
        int edge = (int8_t)data[offset++];
        unsigned pair = s->edges + abs(edge) * 2;
        if (pair + 2 > s->library.length || count == MAX_EDGES)
            return;
        ViewPoint *a = vertex(s, data[pair]);
        ViewPoint *b = vertex(s, data[pair + 1]);
        if (!a || !b)
            return;
        /* The Amiga traces both endpoints of each edge independently.
           TRACK13 model 19 reverses the top of a doorway. Follow the
           shared endpoint so the horizontal edge stays intact. When
           clipped, the reversed edge leaves both ends on one chain
           ($1f45c), with no opposing edge to fill against. */
        if (previous == (edge < 0 ? a : b) && ((a->clip ^ b->clip) & (VIEW_LEFT | VIEW_RIGHT)))
            return;
        if (previous == b || (previous != a && edge < 0)) {
            points[count++] = b;
            previous = a;
        } else {
            points[count++] = a;
            previous = b;
        }
        /* $7269a consumes independent edge pairs. Joining the start of
           one edge to the next can add a diagonal across an open face. */
        ends[count - 1] = previous;
        flags |= a->clip | b->clip;
        if (((a->clip ^ b->clip) & VIEW_NEAR) && (a->clip & b->clip & VIEW_TOP))
            open_top = true;
        near_plane |= ((a->clip | b->clip) & VIEW_NEAR) != 0;
        mask &= a->clip & b->clip;
    }
    if (count < 3 || mask)
        return;
    const ViewPoint *clipped[MAX_EDGES * 2];
    ViewPoint intersections[MAX_EDGES];
    /* $72f32 calls $1f3b4. Test each directed span after rounding.
       A distant face with negative signed area can still cover a row. */
    count = view_clip_face(points, count, s->horizon, clipped, intersections);
    if (count < 3)
        return;
    /* $1f56a, $1f714. Close an open face against a screen edge
       only if an original endpoint carried that side's clip flag.
       The near-plane intersection can project onto the other side. */
    if (open_top)
        for (int i = 0; i < count; ++i)
            if (clipped[i]->y > 0 && ((clipped[i]->x < 0 && !(flags & VIEW_LEFT)) ||
                                      (clipped[i]->x >= 320 && !(flags & VIEW_RIGHT))))
                return;
    if (s->colours[ink & 15] == 27)
        spectators(s, clipped, near_plane ? NULL : ends, count);
    else
        view_model_surface(s->pixels, clipped, near_plane ? NULL : ends, count, s->horizon,
                           s->colours[ink & 15]);
}

/* $7224c..$72478. Rotate only the dimensions selected by the detail mask.
   A placement can change one dimension, for example the length of a stand. */
static void model_faces(Object *s, unsigned model, unsigned level, unsigned resize, int pitch) {
    const Library *lib = &s->library;
    const uint8_t *data = lib->bytes;
    unsigned dimensions = address(lib, model + 2), faces = address(lib, model + 6);
    s->vertices = address(lib, model + 10);
    s->edges = address(lib, model + 14);
    s->centre.vertical += circuit_word(data + model + 18) - circuit_word(data + model + 20);
    int co = s->tables->cosine[abs(s->heading) >> 3];
    int si = s->tables->cosine[abs((int16_t)(16384 - s->heading)) >> 3];
    int slope = s->tables->cosine[abs((int16_t)(16384 - pitch)) >> 3];
    unsigned mask = (uint16_t)circuit_word(data + level + 24);
    /* $72264. The override indexes the dimension table before the
       detail mask packs the selected sizes into the rotation arrays. */
    int slot = 1, index = 0;
    unsigned replace = resize & 15;
    if (s->state && replace) {
        s->state->changed[s->id] |= (uint16_t)(1u << (replace - 1));
        s->state->dimensions[s->id][replace - 1] = (uint16_t)((resize & 0xfff0) >> 1);
    }
    for (unsigned bit = 0x4000; bit; bit >>= 1, dimensions += 2, ++index) {
        if (!(mask & bit))
            continue;
        if (dimensions + 2 > lib->length)
            return;
        int size = circuit_word(data + dimensions);
        if (s->state && (s->state->changed[s->id] & (1u << index)))
            size = s->state->dimensions[s->id][index];
        else if (replace == (unsigned)index + 1)
            size = (int)(resize & 0xfff0) / 2;
        s->co[slot] = size * co >> (17 - s->scale);
        s->si[slot] = size * si >> (17 - s->scale);
        s->rise[slot] = size * slope >> 14;
        s->co[slot + 16] = -s->co[slot];
        s->si[slot + 16] = -s->si[slot];
        s->rise[slot + 16] = -s->rise[slot];
        ++slot;
    }
    int clip = VIEW_NEAR | VIEW_LEFT | VIEW_RIGHT;
    unsigned start = faces;
    while (faces < lib->length && data[faces] < 128) {
        if (clip) {
            ViewPoint *p = vertex(s, data[faces]);
            if (!p)
                return;
            clip &= p->clip;
        }
        ++faces;
    }
    if (faces >= lib->length || (faces != start && clip))
        return;
    ++faces;
    unsigned order = address(lib, level + 28);
    unsigned shift = (uint16_t)circuit_word(data + level + 26);
    if (shift > 15)
        return;
    unsigned lookup = order + (((uint16_t)s->aspect >> shift) & ~1u);
    if (lookup + 2 > lib->length)
        return;
    unsigned list = order + (uint16_t)circuit_word(data + lookup);
    while (list + 2 <= lib->length) {
        int offset = circuit_word(data + list);
        if (offset < 0 || faces + offset + 4 > lib->length)
            return;
        const uint8_t *p = data + faces + offset;
        if (*p < 128)
            polygon(s, faces + offset);
        else if (*p & 32)
            post(s, p[2]);
        else
            decoration(s, p);
        list += 2;
    }
}

/* $72f50..$730ee. The TRK sprite models have one forward quadrant. A
   negative sprite number requests the polygon model at oblique angles. */
static void model_sprite(Object *s, unsigned model, unsigned level, int depth, unsigned resize,
                         int pitch) {
    if (s->centre.clip & VIEW_NEAR)
        return;
    const uint8_t *data = s->library.bytes;
    int selector = circuit_word(data + level + 26);
    int number = selector & 0x7fff;
    bool mirror = (int16_t)(s->aspect + 0x4000) < 0;
    if (selector >= 0) {
        if (selector > 15 || circuit_word(data + level + 24) != 0xc01)
            return;
        int angle = s->aspect;
        if (angle < 0)
            angle = angle > -16384 ? 0 : 32768;
        mirror = angle > 16384;
        if (mirror)
            angle = 32768 - angle;
        unsigned order = address(&s->library, level + 28);
        unsigned lookup = order + ((angle >> selector) & ~1);
        if (lookup + 2 > s->library.length)
            return;
        unsigned range = order + (uint16_t)circuit_word(data + lookup);
        if (range + 6 > s->library.length)
            return;
        int shift = circuit_word(data + range + 4);
        number = circuit_word(data + range + 2);
        if (shift < 0) {
            if (number < 0) {
                model_faces(s, model, model, resize, pitch);
                return;
            }
            mirror = (int16_t)(s->aspect + 0x4000) < 0;
        } else if (shift <= 15)
            number += (uint16_t)(angle + circuit_word(data + range)) >> shift;
    }
    object_sprite(s->program, s->replacement ? s->replacement : number, s->colours, s->centre.x,
                  s->centre.y, depth, mirror, s->pixels);
}

/* $7323a and $71f5e. Offsets use the local road normal, with three more
   fractional bits than the road surface. Switch precision outside the
   model's bounding radius, before rotating into camera space. */
static void place_object(const Circuit *track, const Camera *camera, const RoadUnit *r,
                         const uint8_t *entry, const DriveTables *tables, const uint8_t *program,
                         uint8_t pixels[164][320], SceneryState *state, unsigned team,
                         unsigned crew_offset, const RaceCar *eye, const Marshal *post) {
    Object s = {0};
    s.tables = tables;
    s.program = program;
    s.pixels = pixels;
    s.horizon = camera->horizon;
    unsigned id = entry[1], palette = (uint16_t)circuit_word(entry + 2);
    s.state = state;
    s.id = id;
    if (team)
        palette = 0x3c0 + 16 * (team - 1);
    if (!id || id >= FIRST_TRACK_MODEL + (unsigned)track->object_count || palette > 1376)
        return;
    uint8_t flag_colours[16];
    /* $6b9ea copies the circuit's remap to both object palettes. */
    s.colours = palette == 0x500 || palette == 0x510 ? track->remap : program + COLOURS + palette;
    /* $731f6 writes the current flag ink into $75ccb for this model. */
    if (post) {
        memcpy(flag_colours, s.colours, sizeof flag_colours);
        flag_colours[3] = post->colour;
        s.colours = flag_colours;
    }
    unsigned model;
    if (id < FIRST_TRACK_MODEL) {
        s.library = (Library){program, 582992, 44};
        model = address(&s.library, MODEL_DIRECTORY + id * 4);
    } else {
        s.library = (Library){track->data, track->object_table, 0};
        model = address(&s.library, (id - FIRST_TRACK_MODEL) * 4);
    }
    if (model + 32 > s.library.length)
        return;
    int width = post ? post->offset : circuit_word(entry + 4);
    int offset = circuit_word(entry + 8);
    int x = circuit_word(r->edge_x) >> 6, z = circuit_word(r->edge_z) >> 6;
    int dx = 8 * (circuit_word(r->x) - camera->x) + ((x * width) >> 5);
    int dz = 8 * (circuit_word(r->z) - camera->z) - ((z * width) >> 5);
    /* $33f6e retains three fractional bits at $3a83c and $3a844
       for models. The road uses the rounded-down camera coordinates. */
    if (eye) {
        dx -= (eye->x >> 8) & 7;
        dz -= (eye->z >> 8) & 7;
    }
    unsigned resize = 0;
    if (id == 1 || id == 5 || id == 13) {
        s.replacement = entry[9];
        if (state) {
            if (offset)
                state->sprite[id] = entry[9];
            s.replacement = state->sprite[id];
        }
    } else if (id >= 4)
        resize = (uint16_t)offset;
    else {
        dx += z * offset >> 5;
        dz += x * offset >> 5;
    }
    const uint8_t *data = s.library.bytes;
    if (team && id >= FIRST_TRACK_MODEL) {
        unsigned dimensions = address(&s.library, model + 2);
        if (track->scene_offset >= dimensions && track->scene_offset - dimensions < 30)
            resize = (crew_offset << 1) | (1 + (track->scene_offset - dimensions) / 2);
    }
    int radius = (uint16_t)circuit_word(data + model);
    s.scale = abs(dx) + radius < 16000 && abs(dz) + radius < 16000 ? 3 : 0;
    Camera origin = *camera;
    origin.x = origin.z = 0;
    int16_t height =
        circuit_word(r->y) + circuit_word(entry + 12) + circuit_word(data + model + 20);
    view_project(&origin, (int16_t)(dx >> (3 - s.scale)), height, (int16_t)(dz >> (3 - s.scale)),
                 s.scale ? 0x8000 : 0, &s.centre);
    int depth = s.centre.depth >> s.scale;
    s.heading = (int16_t)(circuit_word(r->heading) + circuit_word(entry + 6) - camera->heading);
    int side = (s.centre.clip & VIEW_NEAR) ? (s.centre.lateral < 0 ? -160 : 160) : s.centre.x - 160;
    s.aspect = (int16_t)(s.heading - bearing(tables, side));
    unsigned level = model;
    while (depth > circuit_word(data + level + 22)) {
        level += 10;
        if (level + 32 > s.library.length)
            return;
    }
    int pitch = circuit_word(entry + 14);
    if (circuit_word(data + level + 24) < 0)
        model_faces(&s, model, level, resize, pitch);
    else
        model_sprite(&s, model, level, depth, resize, pitch);
}

/* $6e4ac, $6ecce and $6fe80. Object visibility has four distance bands
   independent of the polygon detail masks. The second list contains the
   foreground objects. $731a4 drops objects once their rear extent passes. */
void draw_scenery(const Circuit *track, const Camera *camera, unsigned unit, bool pit_lane,
                  const DriveTables *tables, const uint8_t *program, uint8_t pixels[164][320]) {
    const RoadUnit *road = pit_lane ? track->pits : track->road;
    int length = (pit_lane ? track->pit_count : track->count) - 1;
    if (length < 1 || length >= (pit_lane ? 220 : ROAD_LIMIT) || unit >= (unsigned)length)
        return;
    int start = (unit + camera->reversed) % length;
    int adjust = (road[start].number[1] & 1) != camera->reversed;
    int far = road[start + adjust].visibility + adjust;
    for (int pass = 0; pass <= 64; pass += 64) {
        for (int distance = far; distance > -32; --distance) {
            int index = start + (camera->reversed ? -distance : distance);
            const RoadUnit *r = road + ((index % length + length) % length);
            unsigned flags = distance > 58   ? r->options
                             : distance > 25 ? r->change
                             : distance > 9  ? r->distant
                                             : r->flags;
            if (!(flags & 128) || (r->flags & 64) != pass || r->object < 2 || r->object >= 128)
                continue;
            unsigned at = track->object_table + 16 * r->object;
            if (at + 16 > track->stream_offset)
                continue;
            const uint8_t *entry = track->data + at;
            if (distance <= 0 &&
                (camera->reversed - distance) * ROAD_BYTES >= circuit_word(entry + 10))
                continue;
            place_object(track, camera, r, entry, tables, program, pixels, NULL, 0, 0, NULL, NULL);
        }
    }
}

/* $73788 overlays the object bytes with cars, moving to the next
   unoccupied section when several objects share one position. */
typedef struct {
    unsigned row;
    const RoadUnit *road;
    const uint8_t *entry;
    const SessionCar *car;
    unsigned team;
    const Marshal *post;
    bool past_extent;
} SceneItem;

typedef struct {
    const SessionCar *eye;
    const SessionCar *field;
    bool external, trackside;
    SceneryState *state;
    const Circuit *track;
    const Camera *camera;
    const DriveTables *tables;
    const uint8_t *program;
    uint8_t (*pixels)[320];
    /* $6f57a truncates the combined list at 64 entries. */
    SceneItem items[64];
    const SessionCar *pit_cars[220];
    unsigned count, cursor[2];
    unsigned descriptors;
    bool link_cutoff;
    RoadUnit finish_line;
    uint8_t finish_placement[16];
} Scene;

/* $73352. Extrapolate body heading from the last change of course.
   The scale comes from $348c0, independently of the current view. */
void view_car_turns(SceneryState *state, const Opponent opponents[STARTERS], int scale) {
    for (int i = 0; i < STARTERS; ++i)
        state->turn[i] = (int16_t)((opponents[i].turn * scale) >> 13);
}

static void paint_objects(void *context, bool foreground, unsigned before);
static int scene_unit(const SessionCar *v, const Circuit *c, bool swapped);

/* $6ddbe, $6e136. Changes to the road detail bands also choose which
   object flag to inspect. The trailing scan at $6ed4e always uses +26. */
static unsigned object_flags(const RoadUnit *r, int distance, bool polygon) {
    if (polygon && distance < -9)
        return distance > -25 ? r->distant : distance >= -58 ? r->change : r->options;
    return distance > 58   ? r->options
           : distance > 25 ? r->change
           : distance > 9  ? r->distant
                           : r->flags;
}

/* $7317c..$731e6. Compare road record addresses only when the next
   pending descriptor is strictly beyond the camera's descriptor. */
static bool object_visible(const Scene *scene, const uint8_t *entry, bool behind, int delta) {
    unsigned less = scene->state ? scene->state->less_detail : 0;
    if (less && (less == 1 ? (entry[0] & 64) != 0 : !(entry[0] & 4)))
        return false;
    if (!behind)
        return true;
    if (delta < 0)
        delta += (scene->track->count - 1) * ROAD_BYTES;
    if (scene->external)
        delta -= 10 * ROAD_BYTES;
    return (int16_t)delta < circuit_word(entry + 10);
}

/* $73df0. A connecting road has its own scenery list in addition to
   the two lists for the main straight. */
static void pit_objects(Scene *scene, const RoadView *lane, unsigned row, unsigned pair,
                        int unit, bool reversed) {
    const Circuit *c = scene->track;
    int first = c->pit_markers[2 * pair + !reversed];
    int last = c->pit_markers[2 * pair + reversed];
    if (first >= c->pit_count || last >= c->pit_count || c->pit_count > 220)
        return;
    bool reaches_eye = reversed ? unit + 1 < last : unit > last;
    unsigned cutoff = row;
    for (int i = first; row < lane->count && scene->count < 64; i += reversed ? 1 : -1) {
        if (reversed ? i > last : i < last)
            break;
        const RoadUnit *r = c->pits + i;
        int distance = reversed ? unit + 1 - i : i - unit;
        if (distance == 0)
            cutoff = row;
        unsigned flags = object_flags(r, distance, true);
        unsigned offset = c->object_table + 16 * r->object;
        if (scene->pit_cars[i] && distance <= 58 && distance >= -58) {
            scene->items[scene->count++] = (SceneItem){row, r, NULL, scene->pit_cars[i], 0};
        } else if ((flags & 128) && r->object >= 2 && r->object < 128 &&
                   offset + 16 <= c->stream_offset) {
            /* $731a4. A link that stops short of the camera never
               replaces the main road's cutoff at $6ca4c. Its objects
               therefore use the signed distance between the two
               original record addresses ($53de and $2bfa). */
            int at = scene_unit(scene->eye, c, false);
            int delta = 0x53de - 0x2bfa + (at - i) * ROAD_BYTES;
            if (reversed)
                delta = -delta;
            const uint8_t *entry = c->data + offset;
            bool behind = !reaches_eye || (distance < 0 && row > cutoff);
            if (object_visible(scene, entry, behind, delta))
                scene->items[scene->count++] = (SceneItem){row, r, entry, NULL, 0};
        }
        while (row < lane->count && lane->row[row].unit == i)
            ++row;
    }
}

static void paint_pit_link(Scene *scene, unsigned pair) {
    RoadView lane = {0};
    int at = scene_unit(scene->eye, scene->track, false);
    /* $73db6 advances one descriptor beyond the preceding list.
       Both pit links can appear in the same pass in France. */
    int unit = view_pit_link(scene->track, scene->camera, at, pair,
                             scene->descriptors + 1, &lane);
    /* $73db6 reserves the separator without advancing $6ca44.
       A link with no rows leaves that slot for the next link. */
    if (lane.count)
        scene->descriptors += 1 + lane.count;
    /* $6e9a6, $6f162. When the pit sweep reaches the camera it
       moves $6ca4c into the appended descriptors. $73ef2 restores
       the other pointers but leaves this cutoff in place. The
       remaining main-road objects now all precede it. */
    if (lane.count) {
        int tail = lane.row[lane.count - 1].unit;
        /* The end marker stops the sweep before the cutoff is
           written when it coincides with the eye itself. */
        int last = scene->track->pit_markers[2 * pair + lane.reversed];
        if (lane.reversed ? unit + 1 < last && tail >= unit + 1 : unit > last && tail <= unit)
            scene->link_cutoff = true;
    }
    if (lane.count < 2)
        return;
    Scene link = *scene;
    link.count = link.cursor[0] = link.cursor[1] = 0;
    pit_objects(&link, &lane, 0, pair, unit, lane.reversed);
    view_draw_pit_link(&lane, scene->pixels, paint_objects, &link);
}

static void paint_objects(void *context, bool foreground, unsigned before) {
    Scene *scene = context;
    unsigned *next = &scene->cursor[foreground];
    while (*next < scene->count && scene->items[*next].row < before) {
        const SceneItem *item = &scene->items[(*next)++];
        if (item->past_extent && !scene->link_cutoff)
            continue;
        if (item->car) {
            if (foreground) {
                /* $7332c projects each car in road-object order. $72080
                   uses that same order for the reflected sprites. Keep
                   the slots until the cockpit sheet has been copied. */
                if (scene->state && !scene->external && item->car != scene->eye &&
                    scene->state->mirror_count < STARTERS)
                    scene->state->mirror_slot[scene->state->mirror_count++] =
                        (uint8_t)(item->car - scene->field);
                SessionCar model = *item->car;
                if (scene->state)
                    model.car.heading += scene->state->turn[item->car - scene->field];
                const SessionCar *eye = scene->eye == item->car ? &model : scene->eye;
                draw_car_with_debris(eye, &model, scene->camera, scene->tables, scene->program,
                                     scene->pixels, scene->external,
                                     scene->state ? &scene->state->debris : NULL);
            }
        } else {
            bool in_front = item->post ? (item->post->position & 128) != 0
                                      : (item->road->flags & 64) != 0;
            /* $33dc0 sets bit 6 on both pit junctions for the
               approach. The foreground pass still obeys row order. */
            if (scene->eye->pit_lane && !item->post && item->road->object < 2)
                in_front = true;
            if (in_front != foreground)
                continue;
            if (!item->post && item->road->object < 2) {
                paint_pit_link(scene, item->road->object);
                continue;
            }
            unsigned offset = 0;
            if (item->team && scene->eye->pit_lane && abs(scene->eye->lateral) >= 1024)
                offset = 448;
            if (item->team == scene->eye->team && scene->state)
                offset = scene->state->crew_offset;
            place_object(scene->track, scene->camera, item->road, item->entry, scene->tables,
                         scene->program, scene->pixels, scene->state, item->team, offset,
                         &scene->eye->car, item->post);
        }
    }
}

/* $730fc. There can be two cars sharing a team's stand. Select the
   occupied stand if either has entered the pits. Empty boxes are skipped. */
static unsigned stand_model(const Session *s, unsigned box, unsigned *team) {
    for (unsigned i = 0; i < STARTERS; ++i) {
        const SessionCar *v = &s->cars[i];
        if (v->box != box || !v->team || v->team > 20 || (v->car.status & 128))
            continue;
        *team = v->team;
        if (v->car.direction & 32)
            return 4;
    }
    return *team ? 5 : 0;
}

/* $6b0b4, $73822. Project the active stream around the finish line
   without rewriting the road in memory. */
static const RoadUnit *scene_road(const Circuit *c, int unit, bool swapped) {
    if (!swapped || (unit >= c->pit_exit && unit < c->pit_entry))
        return &c->road[unit];
    int split = c->pit_count - 1 - c->pit_exit;
    return &c->pits[unit >= c->pit_entry ? unit - c->pit_entry : unit + split];
}

static int scene_unit(const SessionCar *v, const Circuit *c, bool swapped) {
    int unit = v->unit;
    if (!v->pit_lane)
        return swapped && (unit < c->pit_exit || unit >= c->pit_entry) ? -1 : unit;
    int split = c->pit_count - 1 - c->pit_exit;
    if (unit >= split)
        return unit - split;
    unit += c->pit_entry;
    if (!swapped && unit >= c->count - 1)
        unit -= c->count - 1;
    return unit;
}

/* $39e98 installs object 2 in the main road's object slot before cars
   join the list. Keep the slot occupied without rewriting track data. */
static const Marshal *marshal_post(const Scene *scene, int unit, bool swapped) {
    const Circuit *c = scene->track;
    if (!scene->state || unit >= c->count - 1 ||
        (swapped && (unit < c->pit_exit || unit >= c->pit_entry)) ||
        unit / 32 >= (c->count - 1) / 32)
        return NULL;
    const Marshal *post = &scene->state->marshals.post[unit / 32];
    return post->offset && (post->position & 31) == (unit & 31) ? post : NULL;
}

/* $39d2a. Put the chequered flag opposite the racing line at unit 0.
   The object occupies the slot before the cars are queued. */
static void finish_post(Scene *scene) {
    const Circuit *c = scene->track;
    unsigned offset = c->object_table + 16 * 16;
    if (!scene->state || !scene->state->finish_flag || offset + 16 > c->stream_offset)
        return;
    RoadUnit *line = &scene->finish_line;
    *line = c->road[0];
    line->object = 16;
    line->flags |= 192;
    line->distant |= 128;
    line->change |= 128;
    uint8_t *entry = scene->finish_placement;
    memcpy(entry, c->data + offset, 16);
    bool right = circuit_word(line->line_offset) < 0;
    entry[4] = right ? 0 : 255;
    entry[5] = right ? 192 : 64;
    entry[6] = right ? 0 : 128;
    entry[7] = 0;
}

static void queue_cars(const Session *s, Scene *scene, bool swapped, const SessionCar **cars,
                       int length) {
    const Circuit *c = scene->track;
    int eye = 0, player = s->player < 0 ? 0 : s->player;
    /* $39a36. A fixed camera sees the group at its own section.
       $3992a keeps the watched car as the centre of a follow view. */
    if (scene->trackside) {
        for (; eye < STARTERS - 1; ++eye) {
            unsigned slot = s->car_order[eye];
            if (slot < STARTERS && s->cars[slot].section <= scene->eye->section)
                break;
        }
    } else {
        for (int i = 0; i < STARTERS; ++i)
            if (s->car_order[i] == player)
                eye = i;
    }
    /* $7378e, $73818. The camera car remains in the list while its
       debris is visible. Inactive cars do not consume the draw limit. */
    int limit = circuit_word(scene->program + 0x3a7f2);
    if (limit <= 0 || limit > STARTERS)
        limit = STARTERS;
    int position = eye + (scene->camera->reversed ? limit - 3 : 2);
    for (int i = 0; i < STARTERS && limit > 0; ++i, --position) {
        unsigned slot = s->car_order[(position + 2 * STARTERS) % STARTERS];
        if (slot >= STARTERS)
            continue;
        const SessionCar *v = &s->cars[slot];
        if (v->car.status & 128)
            continue;
        --limit;
        if ((!scene->external && v == scene->eye && !(v->car.damage & 8)) || !v->team)
            continue;
        /* $73830. Cars between the link markers stay on the separate
           pit road. Occupied slots advance towards the pit exit and
           continue on the main road when the pit stream ends. */
        int unit = scene_unit(v, c, swapped);
        if (!swapped && v->pit_lane && v->unit >= c->pit_markers[0] &&
            v->unit < c->pit_markers[3] && c->pit_count <= 220) {
            int pit = v->unit;
            while (pit < c->pit_count - 1 &&
                   (scene->pit_cars[pit] || (c->pits[pit].flags & 128)))
                ++pit;
            if (pit < c->pit_count - 1) {
                scene->pit_cars[pit] = v;
                continue;
            }
            unit = c->pit_exit;
        }
        if (unit < 0 || unit >= length)
            continue;
        for (int j = 0; j < length; ++j) {
            if (!cars[unit] && (unit || !scene->finish_line.object) &&
                !(scene_road(scene->track, unit, swapped)->flags & 128) &&
                !marshal_post(scene, unit, swapped)) {
                cars[unit] = v;
                break;
            }
            unit = (unit + 1) % length;
        }
    }
}

/* $6ddbe and $6e136 associate each object with the next pending
   descriptor, even when the object itself creates no road vertices. */
static void visible_objects(Scene *scene, const Session *s, const RoadView *view) {
    const Circuit *c = scene->track;
    const SessionCar *eye = scene->eye;
    if (!view->main_count || c->count < 2 || c->count > ROAD_LIMIT ||
        eye->unit >= (eye->pit_lane ? c->pit_count : c->count) - 1)
        return;
    bool swapped = view->swapped;
    int length = swapped ? c->pit_entry + c->pit_count - 1 - c->pit_exit : c->count - 1;
    if (length <= 0 || length >= ROAD_LIMIT)
        return;
    int start = (scene_unit(eye, c, swapped) + view->reversed) % length;
    int adjust = (scene_road(c, start, swapped)->number[1] & 1) != view->reversed;
    int far = scene_road(c, (start + adjust) % length, swapped)->visibility + adjust;
    const SessionCar *cars[ROAD_LIMIT] = {0};
    if (!swapped)
        finish_post(scene);
    queue_cars(s, scene, swapped, cars, length);
    /* $6e9a6 saves the eye descriptor only if the sweep reaches it.
       The Monaco pits can exhaust the list before that point. On a
       fresh view $731aa then tests every placement's rear extent. */
    int tail = view->row[view->main_count - 1].unit;
    int remaining = view->reversed ? start - tail : tail - start;
    bool full = swapped && view->main_count == VIEW_ROWS &&
                (remaining + length) % length < far;
    unsigned row = 0, cutoff = 0;
    bool link = false;
    for (int distance = far; (distance > -(int)view->rear_limit || row + 1 < view->main_count) &&
                               distance >= -118 && scene->count < 64; --distance) {
        int at = start + (view->reversed ? -distance : distance);
        int unit = (at % length + length) % length;
        bool finish = !unit && scene->finish_line.object;
        const RoadUnit *r = finish ? &scene->finish_line : scene_road(c, unit, swapped);
        const Marshal *post = !finish && distance <= 58 ? marshal_post(scene, unit, swapped) : NULL;
        if (!distance)
            cutoff = row;
        bool behind = full || (distance < 0 && row > cutoff);
        int delta = (view->reversed - distance) * ROAD_BYTES;
        /* $6ebb8 and $6f374 select byte $2b for the final band.
           Car slots are present only in the closer detail bands. */
        bool distant = view->rear_limit == 118 && distance < -(int)view->distant_after;
        unsigned flags = distant ? r->options
                                 : object_flags(r, distance, view->polygon_road &&
                                                             row + 1 < view->main_count);
        if (!distant && cars[unit] && distance <= 58 && distance >= -58)
            scene->items[scene->count++] = (SceneItem){row, r, NULL, cars[unit], 0};
        else if (!post && (flags & 128) && r->object < 2 && !swapped) {
            /* $731e2 precedes the branch to $73d5c. The two pit
               triggers have their own visibility distances too. */
            unsigned offset = c->object_table + 16 * r->object;
            unsigned skip = eye->pit_lane ? c->pits[eye->unit].flags & 3 : 0;
            if (skip != r->object + 1u && offset + 16 <= c->stream_offset &&
                object_visible(scene, c->data + offset, behind, delta)) {
                link = true;
                scene->items[scene->count++] = (SceneItem){row, r, NULL, NULL, 0};
            }
        } else if (post || ((flags & 128) && r->object >= 2)) {
            /* $73214. The two placements face opposite sides of the road. */
            unsigned number = post ? (post->offset < 0 ? 2 : 3) : r->object, team = 0;
            if (number >= 180 && number < 198)
                number = stand_model(s, number - 180, &team);
            unsigned offset = c->object_table + 16 * number;
            if (number && number < 128 && offset + 16 <= c->stream_offset) {
                const uint8_t *entry = finish ? scene->finish_placement : c->data + offset;
                /* $731aa tests the cutoff at draw time. Keep distant
                   objects after a link in case it moves the cutoff,
                   still respecting $7317c's scenery detail filter. */
                bool past = !object_visible(scene, entry, behind, delta);
                if (!past || (link && object_visible(scene, entry, false, 0)))
                    scene->items[scene->count++] =
                        (SceneItem){row, r, entry, NULL, team, post, past};
            }
        }
        while (row + 1 < view->main_count && unit == view->row[row].unit)
            ++row;
    }
}

/* $71a02 and $7179c. Composite each crest in drawing order. Index 16
   leaves the existing panorama visible through the uncovered sky. */
static void render_world(const Session *s, const Circuit *track, const Camera *camera,
                         const RoadView *view, const DriveTables *tables, const uint8_t *program,
                         uint8_t pixels[164][320], SceneryState *state, const SessionCar *eye,
                         bool trackside) {
    int player = s->player < 0 ? 0 : s->player;
    if (player >= STARTERS)
        player = 0;
    Scene scene = {.eye = eye ? eye : &s->cars[player],
                   .field = s->cars,
                   .external = eye != NULL,
                   .trackside = trackside,
                   .state = state,
                   .track = track,
                   .camera = camera,
                   .tables = tables,
                   .program = program,
                   .pixels = pixels};
    if (state)
        state->mirror_count = 0;
    visible_objects(&scene, s, view);
    scene.descriptors = view->main_count;
    RoadView projected = *view;
    /* $73d5c draws the link from its object slot, before nearer walls
       and cars. The appended pit rows serve the road-only renderer. */
    projected.count = projected.main_count;
    int16_t verge_y[2] = {state ? state->left_verge_y : 0, state ? state->right_verge_y : 0};
    view_close_crests(track, camera, &projected, verge_y);
    /* $71752, $71784. Monaco uses road grey up to the horizon. */
    unsigned ground = track->options & 0x8000 ? 7 : 4;
    bool road_mask = view_draw_layers(&projected, pixels, ground, paint_objects, &scene, verge_y);
    if (state) {
        state->road_mask = road_mask;
        state->left_verge_y = verge_y[0];
        state->right_verge_y = verge_y[1];
    }
    /* $34038, $7190a. The link under the car was skipped in the
       scenery pass. Draw it last when the main road is still active. */
    if (scene.eye->pit_lane && !view->swapped && scene.eye->unit < track->pit_count) {
        unsigned link = track->pits[scene.eye->unit].flags & 3;
        if (link == 1 || link == 2)
            paint_pit_link(&scene, link - 1);
    }
    /* $73cda. The team steps back during phase six. Apply the step
       after painting the frame, as in the cockpit drawing sequence. */
    if (state && !scene.external && scene.eye->pit_lane) {
        int phase = scene.eye->car.shift_phase;
        if (phase == 6) {
            int step = circuit_word(program + 0x3a97c) * circuit_word(program + 0x34394) >> 16;
            int next = state->crew_offset + step;
            state->crew_offset = (uint16_t)(next > 448 ? 448 : next);
        } else if (phase >= 0 && phase <= 5)
            state->crew_offset = 0;
    }
}

void draw_world(const Session *s, const Circuit *track, const Camera *camera, const RoadView *view,
                const DriveTables *tables, const uint8_t *program, uint8_t pixels[164][320],
                SceneryState *state) {
    render_world(s, track, camera, view, tables, program, pixels, state, NULL, false);
}

void draw_external_world(const Session *s, const Circuit *track, const Camera *camera,
                         const RoadView *view, const DriveTables *tables, const uint8_t *program,
                         uint8_t pixels[164][320], SceneryState *state, const SessionCar *eye,
                         bool trackside) {
    render_world(s, track, camera, view, tables, program, pixels, state, eye, trackside);
}
