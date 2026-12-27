#include "view.h"
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

/* $6bf4e. F5 reuses the second set of road markings. Each continuous
   run includes its end vertex. The grid markers have reserved codes.
   The road and pit arrays stay separate, so no pit swap is needed. */
void view_racing_line(Circuit *c, bool enabled, const uint8_t *program) {
    uint8_t seed[5];
    memcpy(seed, program + 0x3e, sizeof seed);
    /* $69376..$6937c leave the F5 icon's byte offset in D3. $25758
       preserves it, and $6bfd4 shifts one bit out on each attempt. */
    unsigned shades = 4 * 8;
    int offset = 0;
    uint8_t ink = 0x80;
    bool continuing = false;
    for (int i = 0; i < c->count - 1; ++i) {
        RoadUnit *r = &c->road[i];
        if (!continuing) {
            if (!(r->active & 64) || (uint8_t)(r->displacement[1] - 124) < 8)
                continue;
            if (!enabled) {
                do {
                    race_random(seed);
                    ink = (shades & 1) ? 0xc0 : 0xa0;
                    shades >>= 1;
                    offset = (int8_t)race_random(seed);
                } while (offset <= -62 || offset >= 62);
            }
        }
        if (enabled) {
            int width = (circuit_word(r->edge_x) & 63) * 32;
            if (!width)
                return;
            offset = circuit_word(r->line_offset) * 64 / width;
        }
        r->displacement[1] = (uint8_t)offset;
        r->styles[1] = (r->styles[1] & 15) | ink;
        continuing = (r->active & 64) != 0;
    }
}

/* $25674. Position uses all angle bits. Camera rotation uses whole table steps. */
static int cosine(const DriveTables *tables, int16_t angle, bool interpolate) {
    unsigned a = abs(angle);
    const int16_t *c = &tables->cosine[a >> 3];
    if (!interpolate)
        return c[0];
    return c[0] + (((c[1] - c[0]) * (int)(a & 7)) >> 3);
}

/* $36796 */
void view_suspension(ViewPosition *p, int16_t feedback, int16_t timestep) {
    int16_t spring = feedback - 4 * (p->rate >> 16) - 16 * (p->motion >> 16);
    p->rate = (int32_t)((uint32_t)p->rate + spring * timestep);
    p->motion = (int32_t)((uint32_t)p->motion + (p->rate >> 16) * timestep);
}

/* $26232, $262b2, $33ed2 and $34054 */
void view_camera(Camera *c, const DriveTables *tables, const RoadUnit *r, const RaceCar *car,
                 const ViewPosition *p) {
    int16_t heading = circuit_word(r->heading);
    int16_t angle = car->heading - heading;
    c->reversed = abs(angle) >= 0x4000;
    c->lateral = p->lateral;
    c->heading = car->heading;
    c->road_angle = (uint16_t)(c->reversed ? 0x8000 - abs(angle) : abs(angle));
    if (car->transmission & 1) {
        c->x = (int16_t)(car->x >> 11);
        c->z = (int16_t)(car->z >> 11);
        c->pitch = p->pitch;
        c->y = p->y;
    } else {
        int co = cosine(tables, heading, true);
        int si = cosine(tables, 0x4000 - heading, true);
        int16_t along = p->along - ((p->lateral * circuit_word(r->curvature)) >> 15);
        int16_t dx = (int16_t)((p->lateral * co + along * si) >> 14);
        int16_t dz = (int16_t)((along * co - p->lateral * si) >> 14);
        c->x = circuit_word(r->x) + ((dx + (r->fractions & 7)) >> 3);
        c->z = circuit_word(r->z) + ((dz + (r->fractions >> 4)) >> 3);
        int16_t dy = circuit_word(r[1].y) - circuit_word(r->y);
        c->y = circuit_word(r->y) + ((dy * p->fraction) >> 14) + car->height;
        c->pitch = (int16_t)((circuit_word(r->pitch) * cosine(tables, angle, false)) >> 14);
    }
    c->y += p->eye_height;
    c->pitch += p->pitch_bias;
    if (!p->fixed)
        c->pitch += car->pitch;

    int motion = p->fixed ? 0 : p->motion >> 16;
    c->horizon =
        (int16_t)(80 + (cosine(tables, (int16_t)(0x4000 - c->pitch - motion), false) >> 6));
    /* $340ac clamps to $6cad8, set by $3a274 or $3a39e. */
    int limit = p->fixed ? 164 : 103;
    if (c->horizon > limit)
        c->horizon = (int16_t)limit;
    c->cosine = (int16_t)(cosine(tables, car->heading, false));
    c->sine = (int16_t)(cosine(tables, 0x4000 - car->heading, false));
}

static int saturated(int value) {
    return value < -32768 ? -32768 : value > 32767 ? 32767 : value;
}

static int vertical_clip(int y) {
    return y < 0 ? VIEW_TOP : y >= 164 ? VIEW_BOTTOM : 0;
}

/* $6cb9c. The track uses eighth-scale height units. DIVS overflow shares
   one shift count for both coordinates, preserving the direction of the line.
   $7212e enters at $6cbd6 with a model origin that is already rotated. */
void view_project(const Camera *c, int16_t x, int16_t y, int16_t z, uint16_t flags, ViewPoint *p) {
    int16_t dx = x - c->x, dz = z - c->z;
    int side = dx * c->cosine - dz * c->sine;
    p->lateral = (int16_t)(side >> 14);
    p->depth = (dx * c->sine + dz * c->cosine) >> 14;
    p->vertical = y - c->y;
    if (p->depth < 8) {
        p->clip = flags | VIEW_NEAR | (p->lateral < 0 ? VIEW_LEFT : VIEW_RIGHT) |
                  (p->vertical < 0 ? VIEW_BOTTOM : VIEW_TOP);
        return;
    }
    int nx = side >> 6, ny = p->vertical * ((flags & 0x8000) ? 256 : 32);
    int sx = nx / p->depth, sy;
    if (sx < -32768 || sx > 32767 - 160) {
        if (sx <= 32767 && sx >= -32768)
            nx = (nx % p->depth) * 65536 + (uint16_t)sx;
        while (abs(nx) < 0x38000000) {
            nx *= 2;
            ny = (int32_t)((uint32_t)ny * 2);
        }
        sx = nx >> 16;
        sy = ny >> 16;
    } else {
        sy = saturated(ny / p->depth);
    }
    p->x = (int16_t)(160 + sx);
    p->y = (int16_t)(c->horizon - sy);
    p->clip = (uint16_t)(flags |
                         (p->x < 0      ? VIEW_LEFT
                          : p->x >= 320 ? VIEW_RIGHT
                                        : 0) |
                         vertical_clip(p->y));
}

/* $72b24..$72d02. Cars and scenery use the same projection, including
   the overflow path. Uprights copy the base point and replace only Y. */
void view_model_vertex(ViewPoint *v, int horizon, bool fine, bool upright, const ViewPoint *pair) {
    if (upright) {
        v->clip &= ~(VIEW_TOP | VIEW_BOTTOM);
        if (v->clip & VIEW_NEAR)
            v->clip |= v->vertical < 0 ? VIEW_BOTTOM : VIEW_TOP;
        else {
            int rise = saturated(v->vertical * (fine ? 512 : 64) / v->depth);
            v->y = (int16_t)(horizon - (rise >> 1));
            v->clip |= vertical_clip(v->y);
        }
        return;
    }
    Camera axis = {.horizon = (int16_t)horizon, .cosine = 16384};
    view_project(&axis, v->lateral, v->vertical, v->depth, fine ? 0x8000 : 0, v);
    if (pair && !((v->clip | pair->clip) & VIEW_NEAR) && v->x == pair->x)
        ++v->x;
}

/* $6cdc8 */
static void wall_top(const Camera *c, ViewPoint *top, const ViewPoint *base, int rise) {
    *top = *base;
    top->vertical = (int16_t)(top->vertical + rise);
    top->clip &= ~3;
    if (top->clip & VIEW_NEAR) {
        top->clip |= top->vertical < 0 ? VIEW_BOTTOM : VIEW_TOP;
    } else {
        top->y = (int16_t)(c->horizon - (saturated(top->vertical * 64 / top->depth) >> 1));
        if (top->y == base->y)
            --top->y;
        top->clip |= vertical_clip(top->y);
    }
}

static void vertex(const Camera *c, const RoadUnit *r, RoadRow *row, unsigned slot, int dx,
                   int rise, int dz) {
    view_project(c, (int16_t)(circuit_word(r->x) + dx), (int16_t)(circuit_word(r->y) + rise),
                 (int16_t)(circuit_word(r->z) - dz), 0, &row->point[slot]);
    row->valid |= 1u << slot;
}

typedef struct {
    int16_t x, z;
} WallBase;

static WallBase wall_base(const RoadUnit *r, unsigned right, int sign, int width) {
    width += r->margins[right];
    int dx = (circuit_word(r->edge_x) >> 6) + (int8_t)r->verge_x;
    int dz = (circuit_word(r->edge_z) >> 6) + (int8_t)r->verge_z;
    WallBase base = {(int16_t)(circuit_word(r->x) + sign * ((dx * width) >> 5)),
                     (int16_t)(circuit_word(r->z) - sign * ((dz * width) >> 5))};
    return base;
}

typedef struct {
    const Circuit *track;
    const RoadUnit *road;
    int length;
    bool pit;
} RoadStream;

/* $6cfbe. The margins alternate between the distances to the two ends
   of a straight wall. Interpolate along that wall, even on a bend. */
static WallBase straight_wall(const RoadStream *stream, int index, unsigned right, int width,
                              WallBase *direction) {
    const RoadUnit *r = &stream->road[index];
    int length = stream->length, sign = right ? 1 : -1;
    int ahead, behind;
    bool next = (r[1].flags & (32 >> right)) != 0;
    int adjacent =
        next ? r[1].margins[right] : stream->road[index ? index - 1 : length - 1].margins[right];
    if (r->number[1] & 1) {
        ahead = adjacent + (next ? 1 : -1);
        behind = r->margins[right];
    } else {
        ahead = r->margins[right];
        behind = adjacent + (next ? -1 : 1);
    }
    int total = ahead + behind;
    if (behind < 0 || ahead < 0 || total == 0) {
        if (direction)
            *direction = (WallBase){0, 0};
        return wall_base(r, right, sign, width);
    }
    int fraction = behind * 16384 / total;
    int first = (index - behind % length + length) % length;
    int last = (index + ahead + length) % length;
    WallBase a = wall_base(&stream->road[first], right, sign, width);
    WallBase b = wall_base(&stream->road[last], right, sign, width);
    WallBase delta = {(int16_t)(b.x - a.x), (int16_t)(b.z - a.z)};
    if (direction)
        *direction = delta;
    a.x += (int16_t)((delta.x * fraction) >> 14);
    a.z += (int16_t)((delta.z * fraction) >> 14);
    return a;
}

/* $39bbc. The trackside camera sits four thirty-seconds of the
   road half-width inside the barrier. */
void view_trackside_wall(const Circuit *c, unsigned unit, unsigned right, int16_t *x, int16_t *z) {
    RoadStream stream = {c, c->road, c->count - 1, false};
    if (stream.length < 1 || unit >= (unsigned)stream.length || right > 1) {
        *x = *z = 0;
        return;
    }
    const RoadUnit *r = &c->road[unit];
    WallBase wall = (r->flags & (32 >> right))
                        ? straight_wall(&stream, (int)unit, right, 28, NULL)
                        : wall_base(r, right, right ? 1 : -1, 28);
    *x = wall.x;
    *z = wall.z;
}

/* $33994..$33a4a. Project the vector from car to wall on the wall's
   normal. Clamp before dropping the fraction, then restore eighths. */
int straight_wall_distance(const Circuit *c, bool pit, unsigned unit, unsigned right,
                           const RaceCar *car, const DriveTables *tables) {
    RoadStream stream = {c, pit ? c->pits : c->road, (pit ? c->pit_count : c->count) - 1, pit};
    if (stream.length < 1 || unit >= (unsigned)stream.length || right > 1)
        return 0;
    WallBase direction;
    WallBase wall = straight_wall(&stream, (int)unit, right, 32, &direction);
    int16_t angle = (int16_t)velocity_angle(tables, direction.x, direction.z);
    int16_t dx = (int16_t)(wall.x - (car->x >> 11));
    int16_t dz = (int16_t)(wall.z - (car->z >> 11));
    int distance =
        dx * cosine(tables, angle, false) - dz * cosine(tables, (int16_t)(0x4000 - angle), false);
    if (distance > 0x800000)
        distance = 0x800000;
    if (distance < -0x800000)
        distance = -0x800000;
    return (distance >> 14) * (right ? 8 : -8);
}

/* $6d90c. $6ce5e joins the main straight to a pit wall. */
static void project_wall(const RoadStream *stream, const Camera *c, RoadRow *row, unsigned right) {
    const RoadUnit *r = &stream->road[row->unit];
    const Circuit *track = stream->track;
    unsigned bit = 32 >> right, slot = 8 + 2 * right, side = right;
    bool junction = false;
    if (!stream->pit && (r->markers & bit)) {
        for (unsigned i = 0; i < 4; i++)
            if (track->markers[i] == row->unit) {
                unsigned pit = track->pit_markers[4 + (i >> 1)];
                if (pit < track->pit_count) {
                    r = &track->pits[pit];
                    side = 1 - (i & 1);
                    junction = true;
                }
                break;
            }
    }
    WallBase base = !junction && (r->flags & bit)
                        ? straight_wall(stream, row->unit, right, 32, NULL)
                        : wall_base(r, right, side ? 1 : -1, 32);
    unsigned type = (circuit_word(r->edge_z) >> (3 * side)) & 7;
    view_project(c, base.x, circuit_word(r->y), base.z, 0, &row->point[slot]);
    wall_top(c, &row->point[slot + 1], &row->point[slot], track->colours[type + 8 * side]);
    row->valid |= 3u << slot;
}

/* $6d68c..$6db52. Both halves use the same vector with reversed signs. */
static void road_side(const RoadStream *stream, const Camera *c, RoadRow *row, unsigned right,
                      bool first) {
    const RoadUnit *r = &stream->road[row->unit];
    const Circuit *track = stream->track;
    int sign = right ? 1 : -1;
    int ex = circuit_word(r->edge_x) >> 6, ez = circuit_word(r->edge_z) >> 6;
    int vx = (int8_t)r->verge_x, vz = (int8_t)r->verge_z;
    unsigned kerb = 8 >> right, edge = 2 >> right, wall = 32 >> right;
    if (row->mask & (128 >> right)) {
        static const int16_t grade[8] = {-5228, 0, -5630, 0, -2815, 2815, 7238, 12868};
        int slot = 4 + 2 * right;
        bool marked = (r->markers & (128 >> right)) != 0;
        int i = (uint8_t)(r->displacement[right] - 124);
        int side = (int8_t)r->displacement[right];
        int width_x = vx, width_z = vz, along = 0, rise = 0;
        if (!marked) {
            width_x >>= 1;
            width_z >>= 1;
        } else if (i < 8) {
            along = track->marker_along[i];
            side = track->marker_side[i];
            width_x = (ex * track->marker_width[i]) >> 5;
            width_z = (ez * track->marker_width[i]) >> 5;
            if (along)
                rise = (grade[i] * circuit_word(r->pitch)) >> 16;
        }
        int shift = marked ? 5 : 6;
        int x = ((ez * along) >> 5) + ((ex * side) >> shift);
        int z = ((ez * side) >> shift) - ((ex * along) >> 5);
        vertex(c, r, row, slot, x, rise, z);
        vertex(c, r, row, slot + 1, x + width_x, rise, z + width_z);
        if (marked && i < 8 && ((i & 1) != c->reversed) && !first) {
            for (int j = slot; j < slot + 2; ++j) {
                ViewPoint *p = &row->point[j];
                if (p->y == row[-1].point[j].y) {
                    ++p->y;
                    p->clip = (uint16_t)((p->clip & ~3) | vertical_clip(p->y));
                }
            }
        }
    }
    if (row->mask & kerb) {
        int scale = (r->flags & 4) ? 3 : 2;
        int rise = (r->change & kerb) ? 0 : (r->flags & 4) ? 20 : 32;
        vertex(c, r, row, 13 + right, sign * (ex + scale * vx), rise, sign * (ez + scale * vz));
        vertex(c, r, row, 12 + 3 * right, sign * (ex + vx + ((ex + (ex >> 3)) >> 2)), rise,
               sign * (ez + vz + ((ez + (ez >> 3)) >> 2)));
    }
    if (row->mask & edge)
        vertex(c, r, row, 1 + right, sign * ex, 0, sign * ez);
    if (row->mask & (kerb | edge))
        row->mask |= edge << 8;
    if (row->mask & (edge << 8))
        vertex(c, r, row, 3 * right, sign * (ex + vx), 0, sign * (ez + vz));

    if (row->mask & wall)
        project_wall(stream, c, row, right);
}
/* $6dc34. Once a near segment has passed outside the view, retire its
   component from the sweep. The verge can still be needed by a live kerb. */
static unsigned retire(const RoadRow *row, unsigned enabled) {
    unsigned keep = 0;
    for (unsigned right = 0; right < 2; ++right) {
        unsigned edge = 2 >> right, verge = edge << 8, kerb = 8 >> right;
        if ((row->mask & edge) && !row->point[1 + right].clip)
            keep |= edge;
        if (!row->point[3 * right].clip || (row->mask & kerb) ||
            ((enabled & edge) && (!(row->mask & edge) || (keep & edge))))
            keep |= verge;
        for (unsigned pair = 0; pair < 3; ++pair) {
            unsigned slot = 12 - 4 * pair + 2 * right;
            if (!row->point[slot].clip || !row->point[slot + 1].clip)
                keep |= kerb << (2 * pair);
        }
    }
    return row->mask & ~keep;
}

/* $6da8c and $1ea18. The high bits are separate from feature detail.
   A reversed verge is capped on the side selected by the accumulated
   road heading ($6ca98). */
enum { REVERSED_VERGE = 0x8000, CAP_RIGHT = 0x4000 };

/* $6ca32..$6cb88. The state shared by the view_road routines. The
   original keeps it in globals and in A3/A4/A6. */
typedef struct {
    const RoadStream *stream;
    const Camera *camera;
    RoadView *view;
    int dir;            /* $6caf2: one section toward the camera. */
    int at;             /* A6. */
    int distance;       /* A6 relative to the camera ($6ca74). */
    int limit;          /* $6ca70: the end marker of a pit link. */
    unsigned capacity;  /* $6ca32. */
    unsigned reserve;   /* $6e6a4 extends $6ca32 to b.21b56. */
    unsigned enabled;   /* $6ca9e: strips that may take vertices. */
    unsigned active;    /* $6caa0: strips already drawn. */
    unsigned mask;      /* $6caa2. */
    unsigned pending;   /* $6ca78: the band being opened. */
    unsigned verges;    /* $6caa8. */
    bool closing;       /* $6cab4. */
    int band;           /* $6cac6 and $6cac8 select the colour band. */
    bool polygon;       /* $6ca42. */
    bool overlay;       /* $6ca82: a pit link. */
    bool rear_band;     /* $6ebb2 was reached. */
    int heading_sum;    /* $6ca98. */
} RoadSweep;

/* Where the band routines leave the sweep. $6ec5e and $6e6a4 are
   reached by restoring the stack saved at $6e630. Only the end of the
   passing band reaches the reversed close at $6f41a. */
enum { ROAD_NEXT, ROAD_CLOSE, ROAD_PASSED, ROAD_FULL, ROAD_END, ROAD_STOP };

/* The byte offsets passed in D6. */
enum { ROAD_CHANGE = 0x0a, ROAD_DISTANT = 0x2a, ROAD_OPTIONS = 0x2b, ROAD_BOUNDARY = 0x27 };
_Static_assert(sizeof(RoadUnit) == 0x2e, "road record");
_Static_assert(offsetof(RoadUnit, change) == ROAD_CHANGE, "road change byte");
_Static_assert(offsetof(RoadUnit, distant) == ROAD_DISTANT, "road distant byte");
_Static_assert(offsetof(RoadUnit, options) == ROAD_OPTIONS, "road options byte");
_Static_assert(offsetof(RoadUnit, boundary) == ROAD_BOUNDARY, "road boundary byte");

static const RoadUnit *road_record(const RoadSweep *s) { return &s->stream->road[s->at]; }

/* -$23(a6) forward and $b(a6) in reverse: the side not yet traversed. */
static const RoadUnit *road_ahead(const RoadSweep *s) {
    const RoadUnit *r = road_record(s);
    if (s->camera->reversed)
        return r;
    return s->at ? r - 1 : &s->stream->road[s->stream->length - 1];
}

/* $b(a6) forward and -$23(a6) in reverse: the side already traversed. */
static const RoadUnit *road_behind(const RoadSweep *s) {
    const RoadUnit *r = road_record(s);
    if (!s->camera->reversed)
        return r;
    return s->at ? r - 1 : &s->stream->road[s->stream->length - 1];
}

/* $6caea. One byte selects a feature on both sides. */
static unsigned road_changes(unsigned byte) { return (byte * 0x101) & 0x3ff; }

static unsigned road_byte(const RoadSweep *s, unsigned field) {
    return ((const uint8_t *)road_record(s))[field];
}

/* $6de76..$6deba, repeated after every section. The main road wraps.
   A pit link ends at its marker unless the sweep is already closing. */
static int next_section(RoadSweep *s) {
    int length = s->stream->length;
    s->at += s->dir;
    --s->distance;
    if (!s->overlay)
        s->at = (s->at + length) % length;
    else if (s->at < 0 || s->at > length)
        return ROAD_STOP;
    return s->at == s->limit && !s->closing ? ROAD_CLOSE : ROAD_NEXT;
}

/* $6d3a4. The outer bands enter at $6d68c, $6d90c or $6da8c. Their
   masks already exclude the tiers that are skipped. */
static void project_road_markings(RoadSweep *s, RoadRow *row) {
    const Camera *c = s->camera;
    bool first = s->view->count == 1;
    road_side(s->stream, c, row, 0, first);
    road_side(s->stream, c, row, 1, first);
    if (row->mask & 0x300) {
        int angle = (int16_t)(circuit_word(road_record(s)->heading) - c->heading);
        s->heading_sum += angle;
        if ((int16_t)(s->heading_sum < 0 ? -angle : angle) >= 0x4000)
            row->detail |= REVERSED_VERGE;
    }
}

/* $6dbec, $6cb78. Each nibble selects one side. */
static void remap_road_colours(const RoadSweep *s, unsigned j) {
    static const uint8_t verge[3][3] = {
        {0xdd, 0xee, 0x88}, {0xcd, 0xde, 0xe8}, {0xdc, 0xed, 0x8e}};
    const Camera *c = s->camera;
    RoadView *view = s->view;
    view->colour[j].verge = verge[c->lateral < -512 ? 1 : c->lateral >= 512 ? 2 : 0][s->band];
    if (s->stream->pit)
        view->colour[j].verge = 0x33;
    /* $6b320 patches both near bands of the kerb table from the
       track's colour pairs. The far band is always solid grey. */
    unsigned kerb = road_behind(s)->kerb & 7;
    view->colour[j].kerb =
        s->band ? s->stream->track->palette[(s->band - 1) * 2 + (kerb >> 2)][kerb & 3] : 0x88;
}

/* $6ddfa..$6de72. Each band routine repeats this row write inline. */
static int road_row(RoadSweep *s, unsigned detail) {
    RoadView *view = s->view;
    const Camera *c = s->camera;
    const RoadUnit *r = road_record(s), *surface = road_behind(s);
    if (view->count >= VIEW_ROWS)
        return ROAD_STOP;
    RoadRow *row = &view->row[view->count++];
    memset(row, 0, sizeof *row);
    row->unit = (uint16_t)s->at;
    row->mask = (uint16_t)s->mask;
    row->active = (uint16_t)(((s->verges << 8) | surface->active) & s->active);
    row->detail = (uint16_t)detail;
    project_road_markings(s, row);
    s->mask = row->mask;
    unsigned j = view->count - 1;
    view->colour[j].wall = surface->styles[0];
    view->colour[j].marking = surface->styles[1];
    for (unsigned side = 0; side < 2; side++) {
        int i = (uint8_t)(r->displacement[side] - 124);
        int depth = row->point[4 + side * 2].depth;
        /* $6cd86 wraps the reversed shade write to the final road
           record. The descriptor at zero has already taken its colour
           from the unmodified closing record. */
        if ((r->markers & row->mask & (128 >> side)) && i < 8 && (i & 1) != c->reversed &&
            depth >= 0 && (!c->reversed || s->at)) {
            static const uint8_t shade[4] = {8, 14, 13, 12};
            int colour = shade[depth >= 768 ? 3 : depth >> 8], shift = side * 4;
            view->colour[j].marking =
                (uint8_t)((view->colour[j].marking & ~(15 << shift)) | (colour << shift));
        }
    }
    remap_road_colours(s, j);
    return view->count >= s->capacity - 1 ? ROAD_FULL : ROAD_NEXT;
}

/* $6dc34. Retire every strip whose last vertices have left the view.
   Returns false once no strip is drawn. */
static bool retire_road_features(RoadSweep *s) {
    RoadRow *row = &s->view->row[s->view->count - 1];
    unsigned finished = retire(row, s->enabled);
    /* $6dd80. A road polygon joins the two verges. Its near end stays
       open until both verges can close together. */
    if (s->polygon && (finished & 0x300) != 0x300)
        finished &= ~0x300u;
    row->detail |= (uint16_t)finished;
    s->enabled &= ~finished;
    s->active &= ~finished;
    return s->active != 0;
}

/* $6ddbe. Change the set of strips at one section, adding an endpoint
   for each strip that starts or ends there. */
static int begin_road_detail(RoadSweep *s, unsigned ends, unsigned changes) {
    ends &= s->enabled;
    s->mask = (changes | ends) & s->enabled;
    if (s->mask) {
        int status = road_row(s, (s->mask & road_record(s)->detail) | ends);
        if (status)
            return status;
    }
    return next_section(s);
}

/* $6debc. Beyond the near band each section only adds the features
   named by one byte. Bit 7 queues the section's objects. */
static int project_distant_road(RoadSweep *s, int end, unsigned field) {
    while (s->distance != end) {
        unsigned mask = road_changes(road_byte(s, field) & 0x7f) & s->enabled;
        if (mask) {
            s->mask = mask;
            int status = road_row(s, mask & road_record(s)->detail);
            if (status)
                return status;
        }
        int status = next_section(s);
        if (status)
            return status;
    }
    return ROAD_NEXT;
}

/* $6dfe2. The near band runs to the camera. The fourth section always
   takes kerb and edge vertices, and the fifth starts the near colours. */
static int project_near_road(RoadSweep *s) {
    for (unsigned count = 0; s->distance != 0; ++count) {
        const RoadUnit *r = road_record(s);
        unsigned byte = r->boundary, detail = r->detail;
        if (count == 3) {
            detail |= 15;
            byte |= 3;
        } else if (count == 4) {
            s->band = 2;
            if (!s->overlay)
                s->view->near_row = (uint8_t)s->view->count;
        }
        unsigned mask = road_changes(byte) & s->enabled;
        if (mask) {
            s->mask = mask;
            int status = road_row(s, mask & detail);
            if (status)
                return status;
        }
        int status = next_section(s);
        if (status)
            return status;
    }
    return ROAD_NEXT;
}

/* $6e136. Behind the camera a strip ends once it is out of view. With
   strips still drawn, the first row ends the band and the caller closes
   the band at the same section. Otherwise the band runs to its end. */
static int project_road_range(RoadSweep *s, int end, unsigned field) {
    while (s->distance != end) {
        unsigned mask = road_changes(road_byte(s, field) & 0x7f) & s->enabled;
        if (mask) {
            s->mask = mask;
            int status = road_row(s, mask & road_record(s)->detail);
            if (status)
                return status;
            if (retire_road_features(s))
                return ROAD_NEXT;
        }
        int status = next_section(s);
        if (status)
            return status;
    }
    return ROAD_NEXT;
}

/* $6e278. The sections beside and just behind the camera. The sixth
   always takes kerb and edge vertices, and the seventh returns to the
   middle colours. */
static int project_passing_road(RoadSweep *s) {
    for (unsigned count = 0; s->distance != -9;) {
        const RoadUnit *r = road_record(s);
        unsigned byte = r->boundary, detail = r->detail;
        if (count == 6) {
            detail |= 15;
            byte |= 3;
        } else if (count == 7) {
            s->band = 1;
        }
        unsigned mask = road_changes(byte) & s->enabled;
        int status = ROAD_NEXT;
        if (mask) {
            s->mask = mask;
            status = road_row(s, mask & detail);
            if (status)
                return status;
        }
        status = next_section(s);
        if (status)
            return status;
        ++count;
        if (mask && !retire_road_features(s))
            break;
    }
    return ROAD_NEXT;
}

/* $6e70c, $6e7b4, $6e856 and $6e8f8, mirrored at $6eec8..$6f0b4.
   Open the pending band at the first section that needs it. */
static int open_road_band(RoadSweep *s, unsigned field) {
    unsigned ends = (0x300 | road_ahead(s)->active) & s->pending;
    unsigned changes = road_changes(road_byte(s, field)) & ~s->pending;
    s->enabled |= s->pending;
    int status = begin_road_detail(s, ends, changes);
    if (status)
        return status;
    s->active |= s->pending;
    s->verges = 3;
    return ROAD_NEXT;
}

/* $6e9fa, $6eab2, $6eb58, $6ebfa and $6ec5e, mirrored at $6f1b6..$6f41a.
   End the strips of one band, normally from the side already traversed. */
static int close_road_band(RoadSweep *s, const RoadUnit *side, unsigned ends, unsigned band,
                           unsigned field) {
    ends &= 0x300 | side->active;
    unsigned changes = road_changes(road_byte(s, field)) & ~band;
    int status = begin_road_detail(s, ends, changes);
    if (status)
        return status;
    s->enabled &= ~band;
    s->active &= ~band;
    if (s->mask)
        retire_road_features(s);
    return ROAD_NEXT;
}

#define ROAD_TRY(call)                                                                             \
    do {                                                                                           \
        int status_ = (call);                                                                      \
        if (status_)                                                                               \
            return status_;                                                                        \
    } while (0)

/* $6e61a..$6ec5a, mirrored at $6edd6..$6f416. The road is traversed
   from the visibility limit toward the camera. Each band opens at its
   first section, then a band routine runs it to the next limit. */
static int project_road_bands(RoadSweep *s) {
    RoadView *view = s->view;
    int far = s->distance;
    if (far < 0)
        return ROAD_STOP;
    unsigned tier = far > 58 ? 0 : far > 25 ? 1 : far > 9 ? 2 : far > 0 ? 3 : 4;
    static const unsigned opening[] = {0x300, 0x330, 0x33f, 0x3ff};
    if (tier == 4)
        return ROAD_STOP;
    s->pending = opening[tier];
    switch (tier) {
    case 0:
        ROAD_TRY(open_road_band(s, ROAD_OPTIONS));
        ROAD_TRY(project_distant_road(s, 58, ROAD_OPTIONS));
        s->pending = 0x30;
        /* fall through */
    case 1:
        /* $6e664, $6e7ae. */
        if (!s->overlay)
            view->wall_row = (uint8_t)view->count;
        ROAD_TRY(open_road_band(s, ROAD_CHANGE));
        ROAD_TRY(project_distant_road(s, 25, ROAD_CHANGE));
        s->pending = 0x0f;
        /* fall through */
    case 2:
        ROAD_TRY(open_road_band(s, ROAD_DISTANT));
        ROAD_TRY(project_distant_road(s, 9, ROAD_DISTANT));
        s->pending = 0xc3;
        /* fall through */
    default:
        ROAD_TRY(open_road_band(s, ROAD_BOUNDARY));
        s->band = 1;
        ROAD_TRY(project_near_road(s));
        ROAD_TRY(project_passing_road(s));
        break;
    }
    if (!s->enabled)
        return ROAD_END;
    if (!s->polygon)
        return ROAD_PASSED;
    /* $6ea02, $6ea34. Insert edge vertices at -9 but keep those edges
       alive until the kerbs end at -25. */
    ROAD_TRY(close_road_band(s, road_behind(s), 0xc3, 0xc0, ROAD_BOUNDARY));
    if (!s->enabled)
        return ROAD_END;
    s->band = 0;
    ROAD_TRY(project_road_range(s, -25, ROAD_DISTANT));
    if (!s->enabled)
        return ROAD_END;
    ROAD_TRY(close_road_band(s, road_behind(s), 0x0f, 0x0f, ROAD_CHANGE));
    if (!s->enabled)
        return ROAD_END;
    ROAD_TRY(project_road_range(s, -58, ROAD_CHANGE));
    if (!s->enabled)
        return ROAD_END;
    if (!s->overlay)
        view->distant_after = (uint8_t)-s->distance;
    ROAD_TRY(close_road_band(s, road_behind(s), 0x30, 0x30, ROAD_CHANGE));
    /* $6ebb2. Closing the walls always enters the last scenery band,
       even if no more road vertices are needed. */
    s->rear_band = true;
    ROAD_TRY(project_road_range(s, -118, ROAD_OPTIONS));
    if (!s->enabled)
        return ROAD_END;
    ROAD_TRY(close_road_band(s, road_behind(s), 0x300, 0x300, ROAD_OPTIONS));
    return ROAD_END;
}

/* $6e6a4. The row buffer is full. The reserved rows are allowed, and
   the following section closes every strip. */
static int road_buffer_full(RoadSweep *s) {
    s->capacity = s->reserve;
    s->closing = true;
    int status = next_section(s);
    s->closing = false;
    return status == ROAD_STOP ? ROAD_STOP : ROAD_CLOSE;
}

/* $6ec5e, $6f41a. End any active strips that reached the back of the
   sweep without another change of style or direction. The band
   routines always branch to the forward version, which reads +$0b.
   A closing row that fills the buffer branches to $6e6a4 again. */
static int close_road(RoadSweep *s, bool passed) {
    s->closing = true;
    const RoadUnit *side = passed ? road_behind(s) : road_record(s);
    int status = close_road_band(s, side, 0x3ff, 0x3ff, ROAD_BOUNDARY);
    if (status == ROAD_FULL)
        return ROAD_FULL;
    if (s->mask) {
        RoadRow *row = &s->view->row[s->view->count - 1];
        row->detail |= row->mask;
    }
    s->closing = false;
    return status == ROAD_STOP ? ROAD_STOP : ROAD_END;
}

/* $6e61a with the stack saved for $6ec5e and $6e6a4. */
static void project_road(RoadSweep *s, int origin, int far) {
    RoadView *view = s->view;
    int length = s->stream->length;
    unsigned first_row = view->count;
    /* The row buffer has no room for another pass. */
    if (view->count + 1 >= s->capacity)
        return;
    s->reserve = s->capacity + 2;
    s->at = origin - s->dir * far;
    s->distance = far;
    if (!s->overlay)
        s->at = (s->at % length + length) % length;
    else if (s->at < 0 || s->at > length)
        return;
    int status = project_road_bands(s);
    for (;;) {
        if (status == ROAD_FULL)
            status = road_buffer_full(s);
        else if (status == ROAD_CLOSE || status == ROAD_PASSED)
            status = close_road(s, status == ROAD_PASSED);
        else
            break;
    }
    /* $6ecce. The scan at $6ecde queues the objects of the first 32
       sections behind the camera. A band that ran out of strips has
       already queued the objects as far as its own limit. */
    if (status == ROAD_END && !s->overlay && s->polygon) {
        if (s->rear_band)
            view->rear_limit = 118;
        else if (-s->distance > view->rear_limit)
            view->rear_limit = (uint8_t)-s->distance;
    }
    if (s->heading_sum < 0)
        for (unsigned i = first_row; i < view->count; ++i)
            if (view->row[i].detail & REVERSED_VERGE)
                view->row[i].detail |= CAP_RIGHT;
}

static RoadSweep road_sweep(const RoadStream *stream, const Camera *c, RoadView *view) {
    return (RoadSweep){.stream = stream,
                       .camera = c,
                       .view = view,
                       .dir = c->reversed ? 1 : -1,
                       .limit = -1,
                       .capacity = VIEW_ROWS};
}

/* $6e4ac. */
static void primary_road(const RoadStream *stream, const Camera *c, unsigned unit, RoadView *view) {
    view->count = view->main_count = 0;
    view->rear_limit = 32;
    view->distant_after = 118;
    view->wall_row = 0;
    view->near_row = VIEW_ROWS;
    view->polygon_road = false;
    view->horizon = c->horizon;
    view->reversed = c->reversed;
    view->swapped = stream->pit;
    if (stream->length <= 0 || unit >= (unsigned)stream->length)
        return;
    view->hide_grass = stream->pit || (stream->track->options & 0x8000);
    /* $3404a, $6f52c. Explicit road flags win. Pit views and circuits
       with bit 15 set skip the additional yaw test ($6caae == 12). */
    view->polygon_road = (stream->road[unit].flags_z & (16 << c->reversed)) ||
                         (!view->hide_grass && c->road_angle >= 0x2000);
    int start = (unit + c->reversed) % stream->length;
    const RoadUnit *base = &stream->road[start];
    int offset = (base->number[1] & 1) != c->reversed;
    RoadSweep s = road_sweep(stream, c, view);
    s.polygon = view->polygon_road;
    project_road(&s, start, base[offset].visibility + offset);
    view->main_count = (uint16_t)view->count;
}

void view_road(const Circuit *track, const Camera *c, unsigned unit, RoadView *view) {
    RoadStream main = {track, track->road, track->count - 1, false};
    primary_road(&main, c, unit, view);
}

/* $6e428. Sweep a pit link from $6ca88 toward the camera, ending at
   the marker in $6ca8c. $73ec4 sets polygon mode for the link alone. */
static void project_pit_connection(const RoadStream *lane, const Camera *c, int origin, int far,
                                   int limit, unsigned capacity, RoadView *view) {
    RoadSweep s = road_sweep(lane, c, view);
    s.limit = limit;
    s.capacity = capacity;
    s.overlay = true;
    s.polygon = true;
    project_road(&s, origin, far);
}

/* $73d5c. These short road sections are bounded by the entrance and
   exit markers, with the order reversed when looking back. */
static void pit_overlay(const Circuit *track, const Camera *c, int unit, unsigned pair,
                        unsigned capacity, RoadView *view) {
    RoadStream lane = {track, track->pits, track->pit_count - 1, true};
    int low = track->pit_markers[pair * 2], high = track->pit_markers[pair * 2 + 1];
    if (low >= high || high > lane.length)
        return;
    Camera camera = *c;
    int direction = unit < 0 ? 0 : unit > lane.length ? lane.length : unit;
    camera.reversed =
        (int16_t)(circuit_word(lane.road[direction].heading) - c->heading + 0x4000) < 0;
    if (!view->main_count)
        view->reversed = camera.reversed;
    if (camera.reversed)
        project_pit_connection(&lane, &camera, unit + 1, unit + 1 - low, high, capacity, view);
    else
        project_pit_connection(&lane, &camera, unit, high - unit, low, capacity, view);
}

/* $6af04 swaps the road through the finish line with the pit lane.
   Both the initial sweep and the crest endpoints use this ordering. */
static RoadStream join_pit_road(const Circuit *track, RoadUnit route[ROAD_LIMIT]) {
    int entry = track->pit_entry, exit = track->pit_exit;
    int split = track->pit_count - 1 - exit;
    memcpy(route + exit, track->road + exit, (entry - exit) * sizeof *route);
    memcpy(route, track->pits + split, (exit + 1) * sizeof *route);
    memcpy(route + entry, track->pits, split * sizeof *route);
    route[entry + split] = route[0];
    return (RoadStream){track, route, entry + split, true};
}

/* $26352, $33de8. Keep the driving records intact. */
void view_pits_from(const Circuit *track, const Camera *c, unsigned unit,
                    RoadView *view, bool prior_swapped) {
    view->count = view->main_count = 0;
    view->swapped = false;
    view->rear_limit = 32;
    view->distant_after = 118;
    view->wall_row = 0;
    view->near_row = VIEW_ROWS;
    view->polygon_road = false;
    view->horizon = c->horizon;
    view->reversed = c->reversed;
    int length = track->count - 1, last = track->pit_count - 1;
    if (last < 1 || last >= 220 || unit >= (unsigned)last || length < 1)
        return;
    int entry = track->pit_entry, exit = track->pit_exit, split = last - exit;
    if (exit > entry || entry >= length || split <= 0 || entry + split >= ROAD_LIMIT)
        return;
    unsigned flags = track->pits[unit].flags & 3;
    int at = (int)unit < split ? entry + (int)unit : (int)unit - split;
    int mapped = at % length;
    Camera camera = *c;
    /* $2652e and $33fa0 compute yaw against the road active before
       $3400a exchanges the streams. $33de8 uses the pit heading
       independently to decide whether to make that exchange. */
    if (!prior_swapped) {
        int angle = abs((int16_t)(circuit_word(track->road[mapped].heading) - c->heading));
        camera.reversed = angle >= 0x4000;
        camera.road_angle = (uint16_t)(camera.reversed ? 0x8000 - angle : angle);
    }
    if (!(flags & (c->reversed ? 2 : 1))) {
        view_road(track, &camera, mapped, view);
        unsigned pair = unit < track->pit_markers[1] ? 0 : 1;
        pit_overlay(track, c, (int)unit, pair, VIEW_ROWS, view);
        return;
    }
    RoadUnit route[ROAD_LIMIT];
    RoadStream lane = join_pit_road(track, route);
    primary_road(&lane, &camera, at, view);
}

void view_pits(const Circuit *track, const Camera *c, unsigned unit, RoadView *view) {
    bool swapped = unit < 220 && unit < track->pit_count &&
                   (track->pits[unit].flags & (c->reversed ? 2 : 1));
    view_pits_from(track, c, unit, view, swapped);
}

/* $1e840. Project the intersection with depth 8 before clipping to the
   screen. Retain the fractional bits until the last shift. */
static void near_point(ViewPoint *a, const ViewPoint *b, int horizon) {
    int dz = b->depth - a->depth;
    int f = (8 - a->depth) * 16384 / (dz < 8 ? 8 : dz);
    int x = a->lateral * 32 + (((int16_t)(b->lateral - a->lateral) * f) >> 9);
    int y = a->vertical * 32 + (((int16_t)(b->vertical - a->vertical) * f) >> 9);
    if (!(a->clip & b->clip & 0x8000))
        y >>= 3;
    while (abs(x) >= 0x7000 || abs(y) >= 0x7000) {
        x >>= 1;
        y >>= 1;
    }
    a->x = (int16_t)(160 + x);
    a->y = (int16_t)(horizon - y);
}

/* $1e840 and $1f45c. Keep the closing edge across the view plane.
   A large stand may have both near corners behind the camera. Clipping
   the edges separately would leave one end of every visible span open. */
static int clip_face(const ViewPoint *input[], int count, int horizon, bool marking,
                     const ViewPoint *output[], ViewPoint intersections[]) {
    int n = 0;
    unsigned shared = 0;
    for (int i = 0; i < count; ++i) {
        const ViewPoint *a = input[i], *b = input[(i + 1) % count];
        if ((a->clip ^ b->clip) & VIEW_NEAR)
            shared |= a->clip & b->clip & (VIEW_TOP | VIEW_BOTTOM);
    }
    for (int i = 0; i < count; ++i) {
        const ViewPoint *a = input[i], *b = input[(i + 1) % count];
        if (!(a->clip & VIEW_NEAR))
            output[n++] = a;
        if ((a->clip ^ b->clip) & VIEW_NEAR) {
            ViewPoint *edge = intersections++;
            bool behind = (a->clip & VIEW_NEAR) != 0;
            *edge = behind ? *a : *b;
            /* $1e840, $1f45c. When both crossing edges are already
               outside opposite vertical limits, only the upright is
               rasterised. The other boundary is the screen edge. */
            /* If the two ends cross opposite horizontal limits too,
               only the near-plane intersection tells us which side
               remains visible. Using the hidden corner can fill the
               entire screen with a passing car's wing. */
            unsigned sides = (a->clip | b->clip) & (VIEW_LEFT | VIEW_RIGHT);
            if (shared == (VIEW_TOP | VIEW_BOTTOM) && (a->clip & b->clip & shared) &&
                sides != (VIEW_LEFT | VIEW_RIGHT)) {
                edge->x = edge->clip & VIEW_LEFT ? 0 : 320;
                edge->y = edge->clip & VIEW_TOP ? 0 : 164;
            } else {
                near_point(edge, behind ? b : a, horizon);
                /* $1eb4c. Omit a marking edge wholly beyond the
                   right side when the other edge ends below the view. */
                if (marking && shared == VIEW_BOTTOM && (a->clip & b->clip & VIEW_RIGHT))
                    edge->x = 320;
            }
            edge->clip = 0;
            output[n++] = edge;
        }
    }
    return n;
}

int view_clip_face(const ViewPoint *input[], int count, int horizon,
                   const ViewPoint *output[], ViewPoint intersections[]) {
    return clip_face(input, count, horizon, false, output, intersections);
}

/* $1ec5a..$1ef80. Form the smaller ratio first to fit DIVU.W. */
static int intersection(int distance, int span, int delta) {
    unsigned a = abs(delta), b = span, d = distance;
    /* $1ec5a. A shallow line ending exactly on the boundary
       still truncates the ratio before multiplying by the span. */
    if (b == 0 || d > b)
        return delta;
    unsigned advance = a < b   ? (((a << 16) / b) * d) >> 16
                       : a > b ? (((d << 16) / b) * a) >> 16
                               : d;
    return delta < 0 ? -(int)advance : (int)advance;
}

typedef struct {
    int16_t x[164];
    int top, bottom;
    int start_x, start_y; /* Lower endpoint after horizontal clipping. */
    int end_x, end_y;     /* Upper endpoint of the same visible edge. */
    bool rising;
} ScanEdge;

/* $1ef80. Write one x per scanline, starting one row above the bottom
   endpoint. A tie advances on the following iteration. */
static void raster_edge(ScanEdge *edge, int x, int y, int end_x, int end_y) {
    int dx = abs(end_x - x), dy = y - end_y, step = end_x < x ? -1 : 1;
    if (dy <= 0)
        return;
    if (dx >= dy) {
        int error = ~(dx >> 1);
        while (x != end_x) {
            x += step;
            error += dy;
            if (error >= 0) {
                error -= dx;
                edge->x[--y] = (int16_t)x;
            }
        }
    } else {
        int error = ~(dy >> 1);
        while (y != end_y) {
            edge->x[--y] = (int16_t)x;
            error += dx;
            if (error >= 0) {
                error -= dy;
                x += step;
            }
        }
    }
}

/* $1eae6. The original keeps left/right clipping flags with the edge
   pointer. Here the clipped portions are stored as runs of 0 or 320. */
static void scan_edge(ScanEdge *edge, ViewPoint a, ViewPoint b, int horizon) {
    edge->start_x = -1;
    edge->top = edge->bottom = 0;
    if (a.clip & b.clip & VIEW_NEAR)
        return;
    if (a.clip & VIEW_NEAR)
        near_point(&a, &b, horizon);
    if (b.clip & VIEW_NEAR)
        near_point(&b, &a, horizon);
    int x = a.x, y = a.y, u = b.x, v = b.y;
    edge->rising = y > v;
    if (y < v) {
        x = b.x;
        y = b.y;
        u = a.x;
        v = a.y;
    }
    if (y == v || y <= 0 || v >= 164)
        return;
    if (y > 164) {
        x += intersection(y - 164, y - v, u - x);
        y = 164;
    }
    if (v < 0) {
        u += intersection(-v, y - v, x - u);
        v = 0;
    }
    edge->top = v;
    edge->bottom = y;
    if ((x < 0 && u < 0) || (x >= 320 && u >= 320)) {
        for (int i = v; i < y; ++i)
            edge->x[i] = x <= 0 ? 0 : 320;
        return;
    }
    if (x < 0 || x > 320) {
        int bound = x < 0 ? 0 : 320;
        int cut = y - intersection(abs(x - bound), abs(x - u), y - v);
        while (y > cut)
            edge->x[--y] = (int16_t)bound;
        x = bound;
    }
    edge->start_x = x;
    edge->start_y = y;
    if (u < 0 || u > 320) {
        int bound = u < 0 ? 0 : 320;
        int cut = v + intersection(abs(u - bound), abs(x - u), y - v);
        while (v < cut)
            edge->x[v++] = (int16_t)bound;
        u = bound;
    }
    edge->end_x = u;
    edge->end_y = v;
    raster_edge(edge, x, y, u, v);
}

/* $1f3b4. Join the paired edge lists on each scanline. Windows uses
   colour indices directly in place of the separate Amiga bitplanes. */
static void fill_surface(uint8_t pixels[164][320], const ViewPoint *point[], int count,
                         int horizon, unsigned colour, int winding) {
    int16_t first[164];
    memset(first, 0xff, sizeof first);
    for (int i = 0; i < count; ++i) {
        ScanEdge edge;
        scan_edge(&edge, *point[i], *point[(i + 1) % count], horizon);
        for (int y = edge.top; y < edge.bottom; ++y) {
            int x = edge.x[y], start = first[y];
            if (start < 0)
                first[y] = (int16_t)x;
            else {
                /* $70be6 reverses the left wall's edge list. A span
                   whose directed endpoints cross faces away from us. */
                if (!winding || ((x < start) == edge.rising) == (winding < 0))
                    memset(pixels[y] + (start < x ? start : x), colour & 15, abs(x - start));
                first[y] = -1;
            }
        }
    }
}

void view_surface(uint8_t pixels[164][320], const ViewPoint *point[], int count, int horizon,
                  unsigned colour) {
    fill_surface(pixels, point, count, horizon, colour, 0);
}

/* $1f3fa, $1f7c8. Walk the two chains from the bottom of a model face.
   On nearly horizontal faces, rounding may put several edges from the
   same chain on a scanline. The first one reached from below wins. */
void view_model_surface(uint8_t pixels[164][320], const ViewPoint *point[],
                        const ViewPoint *end[], int count, int horizon, unsigned colour) {
    int16_t left[164], right[164];
    memset(left, 0xff, sizeof left);
    memset(right, 0xff, sizeof right);
    /* $1f3fa. Only an edge in the Amiga list can select the
       bottom of a face. A collapsed or wholly off-screen edge
       may be disconnected from the rest of an open model. */
    int bottom = -1;
    for (int i = 0; i < count; ++i) {
        const ViewPoint *a = point[i], *b = end ? end[i] : point[(i + 1) % count];
        if (end && ((a->x == b->x && a->y == b->y) ||
                    (a->clip & b->clip & (VIEW_LEFT | VIEW_RIGHT))))
            continue;
        if (bottom < 0 || a->y > point[bottom]->y)
            bottom = i;
    }
    if (bottom < 0)
        return;
    /* $1f422. A horizontal base which exits to the left before
       a run of hidden edges wins a tie. Start at its clipped end
       so the next visible edge is the first one on that chain. */
    if (end) {
        for (int i = 0; i < count; ++i) {
            int next = (i + 1) % count;
            if (end[i] == point[next] && point[i]->y == end[i]->y &&
                point[i]->y == point[bottom]->y && (unsigned)point[i]->x < 320 &&
                end[i]->x < 0 && end[next]->x < 0)
                bottom = next;
        }
    }
    /* $1f4dc, $1f686. The inside chain cannot begin below its
       partner if both leave the same side before the bottom row. */
    const ViewPoint *base = point[bottom];
    if ((unsigned)base->x >= 320 && base->y < 164) {
        /* $1eb54 omits edges wholly outside one side, including
           those between the two clipped starts. Follow connected
           edges only. A model can have an open chain. */
        bool on_left = base->x < 0;
        int first = bottom, last = (bottom + count - 1) % count;
        const ViewPoint *a = base, *b = base;
        const ViewPoint *outgoing = end ? end[first] : point[(first + 1) % count];
        const ViewPoint *incoming = point[last];
        while (on_left ? outgoing->x < 0 : outgoing->x >= 320) {
            first = (first + 1) % count;
            if (first == bottom || point[first] != outgoing)
                break;
            a = outgoing;
            outgoing = end ? end[first] : point[(first + 1) % count];
        }
        while (on_left ? incoming->x < 0 : incoming->x >= 320) {
            if (last == bottom || (end && end[last] != b))
                break;
            b = incoming;
            last = (last + count - 1) % count;
            incoming = point[last];
        }
        if ((!end || end[last] == b) && (unsigned)incoming->x < 320 &&
            (unsigned)outgoing->x < 320) {
            ScanEdge left_edge, right_edge;
            scan_edge(&left_edge, *a, *outgoing, horizon);
            scan_edge(&right_edge, *b, *incoming, horizon);
            if (left_edge.start_x >= 0 && left_edge.start_x == right_edge.start_x &&
                (on_left ? left_edge.start_y > right_edge.start_y
                         : right_edge.start_y > left_edge.start_y))
                return;
        }
    }
    /* $1f3b4 omits edges wholly outside the screen. An implicit
       left border yields to the first visible edge on that row. */
    bool visible_left[164] = {false};
    /* $1f714. A clipped horizontal base can start exactly at x=0.
       In that case the screen boundary is an explicit edge. */
    int right_limit = 0;
    bool left_border = false;
    /* Rows whose right chain is the vertical run at x=320. */
    bool right_border[164] = {false};
    if (end && base->x < 0) {
        int prev = (bottom + count - 1) % count;
        left_border = point[prev]->x == 0 && point[prev]->y == base->y && end[prev] == base;
    }
    /* $1f43a, $1f7c8. Both chains start at the lowest edge. If
       the preceding edge ends higher, there is no opposing span
       at that row. Do not restart part way up an open face. */
    if (end) {
        int prev = (bottom + count - 1) % count;
        const ViewPoint *a = point[prev], *b = end[prev];
        /* $1f56a. The descending edge enters from the right.
           If the preceding stored edge ends inside the screen
           without meeting it, stop at the clipped endpoint. */
        if (a->x >= 320 && b == base && (unsigned)b->x < 320 && a->y < b->y) {
            int k = (prev + count - 1) % count;
            while (k != bottom && point[k]->x >= 320 && end[k]->x >= 320)
                k = (k + count - 1) % count;
            if ((unsigned)end[k]->x < 320 && end[k] != point[(k + 1) % count] &&
                point[k]->y > end[k]->y) {
                ScanEdge edge;
                scan_edge(&edge, *a, *b, horizon);
                if (edge.start_x >= 0 && edge.end_x == 320)
                    right_limit = edge.end_y;
            }
        }
        /* $1f56a..$1f59c. A horizontal base entering from the
           right uses a vertical run at x=320. Its upper limit is
           the last stored edge, even if a disconnected upright
           outside the screen ended below it. $1f4b6 also takes
           this path when the lowest edge itself starts beyond the
           right side. Below that limit the run is the right chain
           reached first from the bottom. An inner descending edge
           on a concave face cannot close the span early. */
        int run = -1;
        if (a->x >= 320 && a->y == b->y && b == point[bottom] && (unsigned)b->x < 320)
            run = prev;
        else if (point[bottom]->x >= 320 && point[bottom]->y < 164 &&
                 (unsigned)end[bottom]->x < 320 && end[bottom]->y <= point[bottom]->y)
            run = bottom;
        if (run >= 0) {
            for (int i = 1; i < count; ++i) {
                int k = (run + count - i) % count;
                ScanEdge edge;
                scan_edge(&edge, *point[k], *end[k], horizon);
                if (edge.start_x < 0)
                    continue;
                if (edge.rising && edge.end_x == 320)
                    for (int y = edge.end_y; y < point[bottom]->y && y < 164; ++y) {
                        right[y] = 320;
                        right_border[y] = true;
                    }
                break;
            }
        }
        /* $1f422, $1f714. A clipped horizontal edge wins the tie
           for the bottom. Its partner must meet it at the left
           boundary. An open face can instead start inside the view. */
        if (a->y == b->y && b->x < 0 && a->x >= 0 &&
            point[bottom]->x > 0 && point[bottom]->y == b->y)
            return;
        /* $1f4dc. When the gap itself is clipped to the left, the
           opposite edge can still close against the screen boundary. */
        if (b->y < point[bottom]->y && !(b->x < 0 && point[bottom]->x < 0)) {
            /* $1f3e2, $1f56a. If all edge starts lie off the right,
               an open face can leave a single edge entering the view.
               The other side of its span is the screen boundary. */
            for (int i = 0; i < count; ++i)
                if (point[i]->x < 320)
                    return;
            for (int i = 0; i < count; ++i) {
                ScanEdge edge;
                scan_edge(&edge, *point[i], *end[i], horizon);
                if (edge.rising && edge.start_x == 320)
                    for (int y = edge.end_y; y < edge.start_y; ++y)
                        memset(pixels[y] + edge.x[y], colour & 15, 320 - edge.x[y]);
            }
            return;
        }
    }
    for (int j = 0; j < count; ++j) {
        int i = (bottom + j) % count;
        ScanEdge edge;
        /* $20c5e. The next rising edge must start where the
           preceding one finished vertically. Do not continue a
           visible span onto a disconnected part of the face. */
        if (end && j) {
            int prev = (i + count - 1) % count;
            if (point[prev]->y > end[prev]->y && point[i]->y > end[i]->y &&
                end[prev]->y != point[i]->y && !(point[prev]->clip | end[prev]->clip)) {
                if (!(point[i]->clip | end[i]->clip))
                    continue;
                /* $1f8ac. A disconnected edge leaving on the right
                   ends the face. The preceding edge may have run
                   above that exit before the gap was detected. */
                if (end[prev]->y < point[i]->y && (unsigned)point[i]->x < 320 &&
                    end[i]->x >= 320) {
                    scan_edge(&edge, *point[i], *end[i], horizon);
                    if (edge.start_x >= 0 && edge.end_x == 320)
                        for (int y = 0; y < edge.end_y; ++y)
                            left[y] = -1;
                }
            }
        }
        scan_edge(&edge, *point[i], *(end ? end[i] : point[(i + 1) % count]), horizon);
        for (int y = edge.top; y < edge.bottom; ++y)
            if (!edge.rising) {
                /* $1eb54 omits a descending edge outside the right
                   boundary. A visible span already on this row wins. */
                if (!right_border[y] &&
                    (right[y] < 0 || edge.start_x >= 0 || edge.x[y] != 320))
                    right[y] = edge.x[y];
            } else if (left[y] < 0 || (!visible_left[y] && edge.start_x >= 0)) {
                left[y] = edge.x[y];
                visible_left[y] = edge.start_x >= 0 || (left_border && y < base->y);
            }
    }
    for (int y = right_limit; y < 164; ++y)
        if (left[y] >= 0 && right[y] > left[y])
            memset(pixels[y] + left[y], colour & 15, right[y] - left[y]);
}

/* $1f3fa, $1f7c8. The edge list begins with the closing edge.
   Walk both boundaries from the first lowest edge. Where a raised
   kerb folds over, stop as soon as either chain turns back down. */
static void fill_chains(uint8_t pixels[164][320], const ViewPoint *point[], int count,
                        int horizon, unsigned colour, bool clipped_bottom, bool closed, int base) {
    int16_t left[164], right[164];
    memset(left, 0xff, sizeof left);
    memset(right, 0xff, sizeof right);
    int bottom = 0;
    int y_max = 0;
    /* $1f408..$1f42c. A folded verge may have its lowest vertex
       beyond a side of the screen. Find the lowest surviving edge,
       including a clipped horizontal edge in a tie. */
    if (clipped_bottom) {
        /* $1f408 starts on the first stored edge. If clipping has
           already emitted the closing edge, joining the ends again
           would select a synthetic vertical edge at x=0 or x=320. */
        for (int i = closed ? 1 : 0; i < count; ++i) {
            int previous = i ? i - 1 : count - 1;
            const ViewPoint *a = point[previous], *b = point[i];
            int lower = a->y > b->y ? previous : i;
            int y = point[lower]->y;
            if (a->y == b->y) {
                if ((unsigned)y >= 164 || ((unsigned)a->x < 320) == ((unsigned)b->x < 320))
                    continue;
            } else {
                if (y <= y_max)
                    continue;
                ScanEdge edge;
                scan_edge(&edge, *a, *b, horizon);
                if (edge.start_x < 0)
                    continue;
                y = edge.start_y;
                if (edge.start_y != edge.end_y && y <= y_max)
                    continue;
            }
            if (y >= y_max) {
                bottom = lower;
                y_max = y;
            }
        }
    } else {
        for (int i = 0; i < count; ++i) {
            int previous = i ? i - 1 : count - 1;
            int a = point[previous]->y, b = point[i]->y;
            /* $1f422. A clipped horizontal edge wins the tie. When
               the base runs along one row beyond the left side,
               the last clipped corner still starts the chain. */
            const ViewPoint *before = point[(previous + count - 1) % count];
            if (a == b && a >= y_max && (unsigned)point[previous]->x >= 320 &&
                (unsigned)point[i]->x < 320 &&
                (point[previous]->x >= 320 || (unsigned)before->x < 320 || before->y == a)) {
                bottom = previous;
                y_max = a;
            } else if (a != b && (a > y_max || b > y_max)) {
                bottom = a > b ? previous : i;
                y_max = point[bottom]->y;
            }
        }
    }
    if (base >= 0) {
        bottom = base;
        y_max = point[base]->y;
    }
    if (!y_max)
        return;
    int start_x[2] = {-1, -1}, start_y[2] = {0};
    for (int step = -1; step <= 1; step += 2) {
        int16_t *boundary = step > 0 ? left : right;
        unsigned side = step > 0;
        int i = bottom;
        for (int j = 1; j < count; ++j) {
            int next = (i + count + step) % count;
            const ViewPoint *a = point[i], *b = point[next];
            /* $1eb54, $1f828. Wholly clipped edges do not appear in
               the list. Before the first visible edge the chain can
               fold beyond either side, as on the Interlagos pit link. */
            bool first = start_x[side] < 0;
            /* $1eb54. Several vertices can lie below the screen
               between the two clipped lower endpoints. These edges
               leave no records and cannot terminate either chain. */
            if (first && clipped_bottom && !closed && a->y >= 164 && b->y >= 164) {
                i = next;
                continue;
            }
            if (b->y > a->y && (((step < 0 || first) && a->x >= 320 && b->x >= 320) ||
                                ((step > 0 || first) && a->x < 0 && b->x < 0))) {
                i = next;
                continue;
            }
            if (b->y > a->y) {
                /* $1f8ac. A fold outside the left boundary ends
                   the run where the return edge enters the view. */
                if (first && a->x < 0 && (unsigned)b->x < 320 &&
                    (base >= 0 || (step > 0 && point[bottom]->y == b->y))) {
                    ScanEdge returning;
                    scan_edge(&returning, *a, *b, horizon);
                    if (returning.start_x >= 0)
                        for (int y = 0; y < returning.end_y; ++y)
                            boundary[y] = -1;
                }
                break;
            }
            ScanEdge edge;
            scan_edge(&edge, *a, *b, horizon);
            /* $1f542. A gap between stored edge pairs starts on the
               bottom row. Continue on the side of the screen instead
               of drawing a diagonal to the next edge. */
            if (closed && (i & 1) == (step > 0) && first && a->y == 164 && (unsigned)a->x < 320 &&
                b->y < a->y && b->x == (step > 0 ? 0 : 320))
                for (int y = edge.top; y < edge.bottom; ++y)
                    edge.x[y] = b->x;
            /* $1f4dc, $1f686, $1f8ac. A horizontal edge crossing the
               screen boundary has no scanlines, but its clipping flag
               still starts or terminates the chain. */
            if (a->y == b->y && (unsigned)a->y < 164 &&
                ((unsigned)a->x < 320) != ((unsigned)b->x < 320)) {
                if (first && (unsigned)b->x < 320) {
                    start_x[side] = a->x < 0 ? 0 : 320;
                    start_y[side] = a->y;
                }
                /* $1f8ac. An edge ending exactly at x=320 can
                   return unless the chain has already left that
                   boundary and doubled back on the same row. */
                if (!first && step > 0 && (unsigned)a->x < 320 && b->x == 320 &&
                    start_x[side] == 320 && start_y[side] == a->y)
                    break;
                if (!first && (unsigned)a->x < 320 && (step > 0 ? b->x > 320 : b->x < 0))
                    break;
            }
            if (start_x[side] < 0 && edge.start_x >= 0) {
                start_x[side] = edge.start_x;
                start_y[side] = edge.start_y;
            }
            /* $1f828 skips a wholly clipped edge. A fold on that
               side must not overwrite a span that already reached
               the screen, e.g. the pit entrance at Monaco. A return
               from the right side can supply only the unfilled rows. */
            for (int y = edge.top; y < edge.bottom; ++y)
                if (boundary[y] < 0 || (edge.start_x >= 0 &&
                    !(step < 0 && a->x >= 320 && boundary[y] < 320)))
                    boundary[y] = edge.x[y];
            /* $1f8ac. End the fill when a chain reaches the opposite
               screen edge, even if it would later come back in.
               An edge crossing both sides can start inside the
               screen after clipping to the bottom row. */
            bool enters_bottom = (step > 0 ? a->x < 0 : a->x >= 320) && edge.start_x > 0 &&
                                 edge.start_x < 320 && edge.start_y == 164;
            if (edge.start_x >= 0 && edge.bottom > edge.top &&
                ((unsigned)a->x < 320 || enters_bottom) &&
                (step > 0 ? b->x >= 320 : b->x < 0))
                break;
            i = next;
        }
    }
    /* $1f56a..$1f59c. A clipped horizontal base can start the
       right boundary at x=320. When the preceding edge turns
       away from us, its upper endpoint limits this vertical run. */
    if (start_x[1] == 320 && start_x[0] < 0) {
        for (int j = 1; j < count; ++j) {
            int i = (bottom + count - j) % count;
            if (point[i]->x >= 320)
                continue;
            ScanEdge edge;
            scan_edge(&edge, *point[i], *point[(i + 1) % count], horizon);
            if (edge.start_x >= 0 && edge.rising && edge.end_x == 320)
                for (int y = 0; y < edge.end_y; ++y)
                    right[y] = -1;
            break;
        }
    }
    /* $1f4dc and $1f686. If both chains start on the same side
       of the screen, the outer one cannot begin below the inner. */
    if (start_x[0] == start_x[1] && start_y[0] < 164 && start_y[1] < 164 &&
        ((start_x[0] == 320 && start_y[0] > start_y[1]) ||
         (start_x[0] == 0 && start_y[1] > start_y[0])))
        return;
    for (int y = 0; y < 164; ++y)
        if (left[y] >= 0 && right[y] > left[y])
            memset(pixels[y] + left[y], colour & 15, right[y] - left[y]);
}

/* $1f4dc, $1f686. Looking across a bend, both chains can fold
   below the screen. The visible list then contains only the tip.
   Continue an open boundary down its clipped side to the last row. */
static bool fill_clipped_tip(uint8_t pixels[164][320], const ViewPoint *point[], int count,
                             int horizon, unsigned colour) {
    ScanEdge edge[2];
    bool present[2] = {false};
    int cap[2] = {-1, -1};
    for (int i = 0; i < count; ++i) {
        const ViewPoint *a = point[i], *b = point[(i + 1) % count];
        if (a->y == b->y) {
            if (((unsigned)a->x < 320) != ((unsigned)b->x < 320))
                cap[a->x >= 320 || b->x >= 320] = a->y;
            continue;
        }
        ScanEdge e;
        scan_edge(&e, *a, *b, horizon);
        if (e.start_x < 0)
            continue;
        if (present[e.rising])
            return false;
        edge[e.rising] = e;
        present[e.rising] = true;
    }
    int top;
    if (present[0] && present[1]) {
        if (edge[0].start_x != 320 || edge[1].start_x != 0 ||
            edge[0].end_x != edge[1].end_x || edge[0].end_y != edge[1].end_y)
            return false;
        top = edge[0].end_y;
    } else {
        /* $1f506, $1f6b0. A lone edge reaching the bottom or
           spanning the full screen closes against the side where
           it leaves, including a clipped horizontal cap. */
        unsigned side = present[1];
        const ScanEdge *e = &edge[side];
        if (!present[side] || (e->start_y != 164 && e->start_x != (side ? 0 : 320)) ||
            (e->end_x != (side ? 320 : 0) && cap[side] != e->end_y))
            return false;
        top = e->end_y;
    }
    for (int y = top; y < 164; ++y) {
        int left = present[1] && y < edge[1].start_y ? edge[1].x[y] : 0;
        int right = present[0] && y < edge[0].start_y ? edge[0].x[y] : 320;
        if (right > left)
            memset(pixels[y] + left, colour & 15, right - left);
    }
    return true;
}

/* $1eb54, $1f408. Looking across the road, a verge can leave one
   side of the screen, fold back and leave the other. In that case
   the lowest visible edge can belong to either chain. Select it from
   the clipped edge list, omitting runs wholly beyond the screen. */
static void fill_strip(uint8_t pixels[164][320], const ViewPoint *point[], int count,
                       int horizon, unsigned colour) {
    unsigned sides = 0;
    bool clipped_run = false;
    int flat = -1, base = -1, crossing = -1;
    int bottom = 0, visible = 0;
    int first_step = 0, previous = 0, turns = 0;
    for (int i = 0; i < count; ++i) {
        const ViewPoint *a = point[i], *b = point[(i + 1) % count];
        if (a->y == b->y && a->x >= 320 && b->x < 0)
            crossing = a->y;
        if (a->y > bottom)
            bottom = a->y;
        if ((unsigned)a->x < 320 && a->y > visible)
            visible = a->y;
        if (a->y == b->y && ((unsigned)a->x < 320) != ((unsigned)b->x < 320) && a->y > flat)
            flat = a->y;
        if (a->y == b->y && (unsigned)a->x < 320 && (unsigned)b->x >= 320 && a->y >= flat)
            base = i;
        sides |= a->x < 0 ? VIEW_LEFT : a->x >= 320 ? VIEW_RIGHT : 0;
        if ((a->x < 0 && b->x < 0) || (a->x >= 320 && b->x >= 320))
            clipped_run = true;
        if (a->y != b->y) {
            int step = b->y > a->y ? 1 : -1;
            if (!first_step)
                first_step = step;
            else if (step != previous)
                ++turns;
            previous = step;
        }
    }
    if (first_step != previous)
        ++turns;
    if (bottom > 164 && turns > 2 && clipped_run &&
        fill_clipped_tip(pixels, point, count, horizon, colour))
        return;
    /* $1f422. Preserve the horizontal base across either screen
       edge. Clipping it twice can lose the starting side of a fold. */
    if (base >= 0 && point[base]->y == flat && flat >= visible && turns > 2 &&
        (sides & VIEW_RIGHT)) {
        /* $1f418. A sloping edge may enter below every visible
           vertex. It takes priority over the horizontal edge. */
        for (int i = 0; i < count && visible <= flat; ++i) {
            const ViewPoint *a = point[i], *b = point[(i + 1) % count];
            if (a->y > flat || b->y > flat) {
                ScanEdge edge;
                scan_edge(&edge, *a, *b, horizon);
                if (edge.start_x >= 0 && edge.start_y > visible)
                    visible = edge.start_y;
            }
        }
        if (flat >= visible) {
            fill_chains(pixels, point, count, horizon, colour, false, false, base);
            return;
        }
    }
    /* $701d4, $1f422. A horizontal base crossing both screen
       edges leaves a full-width cap in the clipped edge list. */
    if (flat == bottom && crossing != bottom) {
        fill_chains(pixels, point, count, horizon, colour, false, false, -1);
        return;
    }
    /* Monotone strips need no intermediate edge list. For a fold
       whose base is not visible, retain the off-screen vertices and
       use the visible edge heights to select the start of each chain. */
    if (turns <= 2 || !clipped_run ||
        ((visible < bottom || bottom >= 164) && sides != (VIEW_LEFT | VIEW_RIGHT))) {
        bool clipped_bottom = turns > 2 && (bottom < 164 || visible > 0);
        fill_chains(pixels, point, count, horizon, colour, clipped_bottom, false, -1);
        return;
    }

    /* draw_strip supplies at most four vertices per row after clipping
       against the near plane. Each edge contributes two endpoints. */
    ViewPoint corners[8 * VIEW_ROWS];
    const ViewPoint *chain[8 * VIEW_ROWS];
    int n = 0;
    /* $713e6, $1f408. Start with the closing edge, just as in
       fill_chains. A folded kerb can have two lower endpoints on
       the same scanline. The first non-horizontal edge wins the tie. */
    for (int i = 0; i < count; ++i) {
        const ViewPoint *a = point[i ? i - 1 : count - 1], *b = point[i];
        if ((unsigned)a->x < 320 && (unsigned)b->x < 320) {
            chain[n++] = a;
            chain[n++] = b;
            continue;
        }
        ScanEdge edge;
        scan_edge(&edge, *a, *b, horizon);
        if (a->y == b->y && (unsigned)a->y < 164 &&
            (((unsigned)a->x < 320) != ((unsigned)b->x < 320) ||
             (a->x >= 320 && b->x < 0))) {
            ViewPoint *lower = corners + n, *upper = lower + 1;
            *lower = *a;
            *upper = *b;
            if ((unsigned)a->x >= 320)
                lower->x = a->x < 0 ? 0 : 320;
            if ((unsigned)b->x >= 320)
                upper->x = b->x < 0 ? 0 : 320;
            chain[n++] = lower;
            chain[n++] = upper;
            continue;
        }
        if (edge.start_x < 0)
            continue;
        ViewPoint *lower = corners + n, *upper = lower + 1;
        *lower = (ViewPoint){.x = (int16_t)edge.start_x, .y = (int16_t)edge.start_y};
        *upper = (ViewPoint){.x = (int16_t)edge.end_x, .y = (int16_t)edge.end_y};
        chain[n++] = edge.rising ? lower : upper;
        chain[n++] = edge.rising ? upper : lower;
    }
    if (n >= 2)
        fill_chains(pixels, chain, n, horizon, colour, bottom < 164, true, -1);
}

/* $6f86e and $6fef2. The two boundaries of a strip can have different
   vertex counts. The detail bit closes the polygon and selects its ink. */
typedef struct {
    unsigned a, b, feature;
    unsigned shift;
} Surface;

/* $1eb54, $1f3b4. A wall can surround the entire viewport. When
   all four edges miss the screen the Amiga has no edge list to fill.
   A horizontal rail spanning both sides still enters that list. */
static bool wall_has_edge(const ViewPoint *corner[], int horizon) {
    for (int i = 0; i < 4; ++i) {
        const ViewPoint *a = corner[i], *b = corner[(i + 1) % 4];
        if ((unsigned)a->x < 320 ||
            (a->y == b->y && (unsigned)a->y <= 164 && (a->x < 0) != (b->x < 0)))
            return true;
        ScanEdge edge;
        scan_edge(&edge, *a, *b, horizon);
        if (edge.start_x >= 0)
            return true;
    }
    return false;
}

/* $70c4e, $711b6, $1f506 and $1f6b0. When one upright lies behind
   the camera, the edge list contains only the rails and possibly the
   far upright. The missing upright cannot connect their intersections
   across the screen. Return true if the list has been consumed. */
static bool open_wall(const ViewPoint *points[], const ViewPoint *clipped[], bool left,
                      int horizon, uint8_t pixels[164][320], unsigned ink) {
    if (!(points[1]->clip & points[2]->clip & VIEW_NEAR) || (points[0]->clip & VIEW_NEAR))
        return false;
    unsigned own = left ? VIEW_LEFT : VIEW_RIGHT;
    unsigned opposite = left ? VIEW_RIGHT : VIEW_LEFT;
    ScanEdge lower, upper;
    scan_edge(&lower, *clipped[0], *clipped[1], horizon);
    scan_edge(&upper, *clipped[2], *clipped[3], horizon);
    /* $1f6b0. A single upper rail can leave through the top
       without reaching the right edge. Keep the span open to x=320. */
    if (!left && (points[0]->clip & opposite) && lower.start_x < 0 && upper.start_x >= 0 &&
        (points[2]->clip & VIEW_TOP) && (points[1]->clip & VIEW_RIGHT) &&
        (unsigned)clipped[2]->x < 320 && clipped[2]->y <= 0 && clipped[1]->y >= 164) {
        for (int y = 0; y < 164; ++y) {
            int x = y < upper.start_y ? upper.x[y] : 0;
            memset(pixels[y] + x, ink, 320 - x);
        }
        return true;
    }
    if ((points[0]->clip & opposite) && lower.start_x < 0 && upper.start_x < 0)
        return true;
    if (!(points[2]->clip & VIEW_TOP))
        return false;
    if ((points[0]->clip & own) && (points[1]->clip & opposite)) {
        /* The rail touching the bottom row takes precedence. With
           only the upper rail visible the fill starts at the top. */
        if ((lower.start_x >= 0 && lower.start_y == 164) ||
            (lower.start_x < 0 && upper.start_x >= 0)) {
            const ScanEdge *edge = lower.start_x >= 0 ? &lower : &upper;
            for (int y = edge == &upper ? 0 : edge->end_y; y < edge->start_y; ++y) {
                int x = y < edge->end_y ? (left ? 320 : 0) : edge->x[y];
                memset(pixels[y] + (left ? 0 : x), ink, left ? x : 320 - x);
            }
        }
        return true;
    }
    if (left || points[0]->clip || points[3]->clip || !(points[1]->clip & VIEW_RIGHT) ||
        clipped[1]->y < 164 || clipped[2]->y > 0 || lower.start_x < 0 ||
        lower.start_y != 164 || upper.start_x < 0)
        return false;
    /* The far upright remains on screen. Join the rails to it,
       closing their spans against x=320. */
    for (int y = lower.start_x ? 0 : upper.end_y; y < 164; ++y) {
        int x = y >= lower.end_y ? lower.x[y] : y < upper.start_y ? upper.x[y] : clipped[0]->x;
        memset(pixels[y] + x, ink, 320 - x);
    }
    return true;
}

static void draw_strip(const RoadView *v, uint8_t pixels[164][320], Surface s, unsigned first,
                       unsigned end, unsigned colour) {
    const ViewPoint *points[2 * VIEW_ROWS];
    int count = 0;
    /* $6ffda, $700ea, $701ce, $70288, $70dda. Road, verge, markings
       and kerbs can cross a scanline several times on a bend. Their
       edge lists start at the near end of the first boundary and return
       along the second. Only walls use the upright span filler. */
    bool two_chains = s.feature != 16 && s.feature != 32;
    /* $713e6. Looking back swaps which chain runs towards the far
       endpoint. The list still starts with the near closing edge,
       important when both ends round to the same scanline. */
    if (two_chains && v->reversed) {
        unsigned a = s.a;
        s.a = s.b;
        s.b = a;
    }
    for (unsigned j = 0; j <= end - first; ++j) {
        unsigned i = two_chains ? end - j : first + j;
        if (v->row[i].valid & (1u << s.a))
            points[count++] = &v->row[i].point[s.a];
    }
    for (unsigned j = 0; j <= end - first; ++j) {
        unsigned i = two_chains ? first + j : end - j;
        if (v->row[i].valid & (1u << s.b))
            points[count++] = &v->row[i].point[s.b];
    }
    if (count >= 3) {
        int winding = s.feature == 32 ? -1 : 1;
        const ViewPoint *clipped[4 * VIEW_ROWS];
        ViewPoint intersections[2 * VIEW_ROWS];
        int vertices = count;
        count = clip_face(points, count, v->horizon, s.feature == 64 || s.feature == 128,
                          clipped, intersections);
        if ((s.feature == 32 || s.feature == 16) && vertices == 4) {
            /* $1eb54, $1f714. A wall upright wholly behind the camera
               contributes no edge. When its two rails run off the top
               and bottom, the left clip bit closes the spans at x=0.
               Connecting the projected intersections would leave a gap
               beside the car on the way to the pit stand. */
            bool left_wall = (s.feature == 32) != v->reversed;
            if (count == 4 && open_wall(points, clipped, left_wall, v->horizon, pixels,
                                        (colour >> s.shift) & 15))
                return;
            if (left_wall && count == 4 && !points[0]->clip && !points[3]->clip &&
                (points[1]->clip & points[2]->clip & VIEW_NEAR) &&
                (points[1]->clip & VIEW_LEFT) && clipped[1]->y >= 164 && clipped[2]->y <= 0) {
                ScanEdge lower, upper;
                scan_edge(&lower, *clipped[0], *clipped[1], v->horizon);
                scan_edge(&upper, *clipped[2], *clipped[3], v->horizon);
                if (lower.start_x >= 0 && lower.start_y == 164 &&
                    upper.start_x >= 0 && upper.end_y == 0) {
                    ViewPoint bottom = {.y = clipped[1]->y}, top = {.y = clipped[2]->y};
                    const ViewPoint *wall[] = {clipped[0], clipped[1], &bottom,
                                               &top, clipped[2], clipped[3]};
                    fill_surface(pixels, wall, 6, v->horizon, colour >> s.shift,
                                 v->reversed ? -winding : winding);
                    return;
                }
            }
            /* $70c4e, $70d0e and $1f714. The wall list supplies
               bottom and right clipping. Closing an open span on the
               left requires a left flag from an original endpoint. */
            unsigned flags = 0;
            bool open_top = false;
            for (int i = 0; i < vertices; ++i) {
                unsigned a = points[i]->clip, b = points[(i + 1) % vertices]->clip;
                flags |= a;
                if (((a ^ b) & VIEW_NEAR) && (a & b & VIEW_TOP))
                    open_top = true;
            }
            if (count == 4 && (flags & VIEW_LEFT) && (flags & VIEW_RIGHT) &&
                !wall_has_edge(clipped, v->horizon))
                return;
            /* $70d18. The open end behind the camera cannot close
               against x=320 when both original endpoints were on
               the left, even if both intersections project right. */
            if (count == 4 && open_top && !(flags & VIEW_RIGHT) && (flags & VIEW_LEFT) &&
                clipped[1]->x >= 320 && clipped[1]->y >= 164 && clipped[2]->y <= 0)
                return;
            if (open_top && !(flags & VIEW_LEFT))
                for (int i = 0; i < count; ++i)
                    if (clipped[i]->x < 0 && clipped[i]->y > 0)
                        return;
        }
        if (two_chains) {
            if (count >= 3)
                fill_strip(pixels, clipped, count, v->horizon, colour >> s.shift);
            return;
        }
        fill_surface(pixels, clipped, count, v->horizon, colour >> s.shift,
                     v->reversed ? -winding : winding);
    }
}

static void draw_grass(const RoadView *v, uint8_t pixels[164][320], unsigned start, unsigned end,
                       int top, int bottom) {
    for (unsigned side = 0; side < 2; ++side) {
        unsigned slot = 3 * side;
        /* $1e996, $1ea40. Only a verge closing against the opposite
           screen edge needs a cap at the crest. A verge entering from
           its own side can still have a visible tip above that row. */
        bool right = side != v->reversed;
        unsigned opposite = right ? VIEW_LEFT : VIEW_RIGHT;
        unsigned flags = v->row[start].detail;
        unsigned clip = v->row[start].point[slot].clip;
        /* $1e9a0 rejects a point beyond its own edge before the
           heading test. A reversed verge may enter above the crest. */
        bool cap = !clip && (flags & REVERSED_VERGE) && right == ((flags & CAP_RIGHT) != 0);
        int first = cap || (clip & opposite) ? top : 0;
        /* $7044a, $7050a, $70a9c and $70b58. The edge list restarts
           at a row whose verge ends there while its edge is inactive.
           Anything collected before that row is discarded unfilled. */
        unsigned first_row = start, bit = 0x200u >> side;
        for (unsigned j = end; j > start; --j) {
            const RoadRow *row = &v->row[j];
            if ((row->mask & bit) && (row->detail & bit) && !(row->active & bit)) {
                first_row = j;
                break;
            }
        }
        /* $1f3b4 walks both chains up from the lowest vertex and stops
           where either one turns down. The verge stops at the first
           vertex it doubles back from. */
        const ViewPoint *nearer = NULL;
        for (unsigned j = end + 1; j > first_row;) {
            const RoadRow *row = &v->row[--j];
            if (!(row->valid & (1u << slot)))
                continue;
            const ViewPoint *p = &row->point[slot];
            if (nearer && p->y > nearer->y && nearer->y < bottom && !p->clip && !nearer->clip) {
                first_row = j + 1;
                break;
            }
            nearer = p;
        }
        /* $1e99c. The other chain is the screen edge and the cap along
           this side's own start vertex, so nothing above it is filled. */
        int tip = clip ? first : v->row[start].point[slot].y;
        const ViewPoint *last = NULL, *active = NULL;
        for (unsigned i = first_row; i <= end; ++i) {
            const RoadRow *r = &v->row[i];
            if (!(r->valid & (1u << slot)))
                continue;
            const ViewPoint *p = &r->point[slot];
            if (last && (r->active & (0x200 >> side))) {
                active = p;
                ScanEdge e;
                scan_edge(&e, *last, *p, v->horizon);
                for (int y = e.top; y < e.bottom; ++y) {
                    if (y < first || y < tip || y >= bottom)
                        continue;
                    int limit = right ? 320 : 0;
                    int a = right ? e.x[y] : limit;
                    int b = right ? limit : e.x[y];
                    if (b > a)
                        memset(pixels[y] + a, 4, b - a);
                }
            }
            last = p;
        }
        /* $6fe08, $6fe4e, $70a9c. Only an active edge updates the
           verge endpoint. A trailing descriptor can project another
           vertex after the verge has crossed the whole screen. */
        if (end + 1 == v->main_count && active && (active->clip & opposite) &&
            !(active->clip & VIEW_NEAR)) {
            int y = active->y > first ? active->y : first;
            for (y = y < 0 ? 0 : y; y < bottom && y < 164; ++y)
                memset(pixels[y], 4, 320);
        }
    }
}

typedef struct {
    unsigned row;
    int y;
} Crest;

static void road_layers(const RoadView *v, uint8_t pixels[164][320], unsigned first, unsigned end,
                        unsigned start, const Crest *grass, ViewObjects objects, void *context) {
    static const Surface surfaces[] = {
        {0, 1, 2, 0},    {2, 3, 1, 4},   {4, 5, 128, 0}, {6, 7, 64, 4},  {8, 9, 32, 0},
        {10, 11, 16, 4}, {12, 13, 8, 0}, {13, 0, 8, 4},  {14, 15, 4, 0}, {3, 14, 4, 4}};
    for (unsigned layer = 0; layer < 2; ++layer) {
        unsigned begin[10];
        for (unsigned k = 0; k < 10; ++k)
            begin[k] = first;
        /* $70ba0. The two wall edge lists survive a crest. Straight
           walls have no extra vertices at the crest itself, so retain
           the endpoint from the preceding section of the road. */
        if (layer && first < v->main_count)
            for (unsigned k = 4; k < 6; ++k)
                while (begin[k] && !(v->row[begin[k]].mask & surfaces[k].feature))
                    --begin[k];
        for (unsigned i = first; i < end; ++i) {
            const RoadRow *row = &v->row[i];
            for (unsigned k = layer ? 4 : 0; k < (layer ? 10u : 4u); ++k) {
                Surface s = surfaces[k];
                if (!(row->mask & s.feature))
                    continue;
                /* $71864. Only the walls cross the first visible crest. */
                /* $70e00, $70faa. The inner kerb strip also needs
                   its adjoining road edge to still be active. */
                if ((k == 7 && !(row->active & 0x200)) || (k == 9 && !(row->active & 0x100)) ||
                    !(row->active & s.feature) || ((k < 4 || k >= 6) && i <= start)) {
                    begin[k] = i;
                    continue;
                }
                if (!(row->detail & s.feature))
                    continue;
                unsigned colour = k < 2   ? v->colour[i].verge
                                  : k < 4 ? v->colour[i].marking
                                  : k < 6 ? v->colour[i].wall
                                          : v->colour[i].kerb;
                draw_strip(v, pixels, s, begin[k], i, colour);
                begin[k] = i;
            }
            /* $71092, $715f4. Wait for both wall edges before placing
               a car or foreground object from an earlier row. */
            if (objects && layer && (!first || i != first) && (row->mask & 0x30) == 0x30)
                objects(context, true, i);
        }
        /* $70388..$70548. Both grass edges mask the road markings
           before the scenery, walls and kerbs are painted. */
        if (!layer && grass && !v->hide_grass)
            draw_grass(v, pixels, start, end - 1, grass[0].y, grass[1].y);
        if (objects)
            objects(context, layer != 0, end);
    }
}

/* $6d12c and $6d268. Each side records the last descending edge.
   A reversal on either side finishes a crest. The lowest screen y
   determines which of the recorded crests starts the visible road. */
typedef struct {
    int previous, y, depth, height;
    bool descending;
} HorizonEdge;

static unsigned find_crests(const RoadView *v, Crest crest[12], int16_t verge_y[2]) {
    /* $6d12c, $6d268 and $6dba6. A verge behind the near plane
       retains its last projected height until a visible vertex
       replaces it. The distance limit starts at the horizon. */
    HorizonEdge edges[2] = {{32767, verge_y[0], -32768, v->horizon, false},
                            {32767, verge_y[1], -32768, v->horizon, false}};
    unsigned count = 0, first = 0;
    int highest = 32767;
    for (unsigned i = 0; i < v->main_count && count < 11; i++) {
        const RoadRow *row = &v->row[i];
        if ((row->mask & 0x300) != 0x300)
            continue;
        bool save = false, finish = false;
        for (unsigned side = 0; side < 2; side++) {
            const ViewPoint *p = &row->point[side * 3];
            HorizonEdge *e = &edges[side];
            if (p->clip & VIEW_NEAR)
                continue;
            e->y = p->y;
            if (i < v->near_row) {
                int y = p->y;
                if (p->clip & (VIEW_LEFT | VIEW_RIGHT)) {
                    uint32_t d =
                        (uint32_t)(p->lateral * p->lateral) + (uint32_t)(p->depth * p->depth);
                    int distance = (int16_t)circuit_root(d);
                    y = v->horizon - (saturated(p->vertical * 64 / (distance ? distance : 1)) >> 1);
                }
                if (p->depth >= e->depth || y <= e->height) {
                    e->depth = p->depth;
                    e->height = y;
                }
            }
            if (i < v->near_row && p->y <= highest) {
                highest = p->y;
                first = count;
                save = e->descending = true;
            } else if (p->y < e->previous) {
                if (i >= v->near_row && !e->descending)
                    continue;
                save = e->descending = true;
            } else if (e->descending)
                finish = true;
            e->previous = p->y;
        }
        if (save) {
            crest[count].row = i;
            crest[count].y = edges[0].y < edges[1].y ? edges[0].y : edges[1].y;
            if (v->polygon_road && !count)
                finish = true;
        }
        if (finish) {
            ++count;
            edges[0].descending = edges[1].descending = false;
        }
    }
    verge_y[0] = (int16_t)edges[0].y;
    verge_y[1] = (int16_t)edges[1].y;
    if (!count)
        return 0;
    if (v->polygon_road)
        first = 0;
    if (first >= count)
        first = count - 1;
    const ViewPoint *p = v->row[crest[first].row].point;
    bool distant = !(p[0].clip | p[3].clip) && p[0].depth >= 0x1400;
    int floor = edges[0].height;
    if ((edges[1].height > floor) == distant)
        floor = edges[1].height;
    for (unsigned i = first; i < count; i++) {
        crest[i - first] = crest[i];
        if (crest[i - first].y < floor)
            crest[i - first].y = floor;
    }
    return count - first;
}

/* $6f672. A crest splits all active road features, even when a
   feature would otherwise have no vertex there. The straight walls
   are exempt because their endpoints already define the full span. */
static void close_crests(RoadStream stream, const Camera *camera, RoadView *v,
                         const int16_t verge_y[2]) {
    Crest crest[12] = {{0}};
    int16_t projected[2] = {verge_y[0], verge_y[1]};
    unsigned count = find_crests(v, crest, projected);
    for (unsigned i = 0; i < count; ++i) {
        unsigned at = crest[i].row;
        RoadRow *row = &v->row[at];
        if (at + 1 >= v->main_count || row->unit >= stream.length)
            continue;
        unsigned straight = stream.road[row->unit].flags & 0x30;
        unsigned missing = row[1].active & ~straight & ~row->mask;
        if (missing) {
            uint16_t mask = row->mask;
            row->mask = (uint16_t)missing;
            road_side(&stream, camera, row, 0, at == 0);
            road_side(&stream, camera, row, 1, at == 0);
            row->mask |= mask;
        }
        row->detail |= row->mask;
    }
}

void view_close_crests(const Circuit *track, const Camera *camera, RoadView *v,
                       int16_t verge_y[2]) {
    if (v->swapped) {
        RoadUnit route[ROAD_LIMIT];
        close_crests(join_pit_road(track, route), camera, v, verge_y);
    } else {
        RoadStream main = {track, track->road, track->count - 1, false};
        close_crests(main, camera, v, verge_y);
    }
}

/* $6ff0a. The surface itself is bounded by the outside verges in a
   pit connection or in a view nearly perpendicular to the road. */
static void road_surface(const RoadView *v, uint8_t pixels[164][320], unsigned first,
                         unsigned end) {
    unsigned previous = first;
    for (unsigned i = first; i < end; i++) {
        const RoadRow *r = &v->row[i];
        if ((r->mask & 0x300) != 0x300)
            continue;
        if ((r->active & 0x300) == 0x300)
            draw_strip(v, pixels, (Surface){0, 3, 0x300, 0}, previous, i, 7);
        previous = i;
    }
}

/* $7166e, $7179c. The background panorama and objects are separate
   passes. This routine only renders the solid fills and road layers. */
bool view_draw_layers(const RoadView *v, uint8_t pixels[164][320], unsigned ground,
                      ViewObjects objects, void *context, int16_t verge_y[2]) {
    Crest crest[12] = {{0}};
    unsigned count = find_crests(v, crest, verge_y);
    bool polygon = v->polygon_road || !count;
    /* $6f7bc. After closing the strips, discard the final crest in
       polygon mode if its two verges differ by at least eight rows. */
    if (polygon && count > 1) {
        const RoadRow *last = &v->row[crest[count - 1].row];
        if (abs(last->point[0].y - last->point[3].y) >= 8)
            --count;
    }
    int top = count ? crest[0].y : v->horizon;
    for (int y = 0; y < 164; y++)
        memset(pixels[y], y < top && y < v->horizon ? (objects ? 16 : 6) : ground, 320);
    if (!v->main_count)
        return false;
    if (polygon && (!objects || !count)) {
        road_surface(v, pixels, 0, v->main_count);
        road_layers(v, pixels, 0, v->main_count, 0, NULL, objects, context);
    } else {
        crest[count] = (Crest){v->main_count - 1, 164};
        /* $71840. Scenery beyond the first visible crest is painted
           before the near road covers the lower part of the image. */
        if (objects && v->wall_row < crest[0].row)
            road_layers(v, pixels, v->wall_row, crest[0].row + 1, crest[0].row, NULL, objects,
                        context);
        for (unsigned i = 0; i < count; i++) {
            unsigned start = crest[i].row, end = crest[i + 1].row;
            if (polygon)
                road_surface(v, pixels, start, end + 1);
            else {
                for (int y = crest[i].y < 0 ? 0 : crest[i].y; y < crest[i + 1].y && y < 164; y++)
                    memset(pixels[y], 7, 320);
            }
            road_layers(v, pixels, i || objects ? start : 0, end + 1, start,
                        polygon ? NULL : &crest[i], objects, context);
        }
    }
    if (v->main_count < v->count) {
        road_surface(v, pixels, v->main_count, v->count);
        road_layers(v, pixels, v->main_count, v->count, v->main_count, NULL, objects, context);
    }
    /* $68096..$680b0. Only a grey fill spanning the full cockpit
       opening uses $6798e, which also restores the mirror rim. In
       polygon mode that is the ground fill at $71762 on circuits
       with grey ground, otherwise the last strip at $718e8. */
    if (polygon)
        return ground == 7 && (top < v->horizon ? top : v->horizon) <= 103;
    return crest[count - 1].y <= 103;
}

void view_draw(const RoadView *v, uint8_t pixels[164][320]) {
    int16_t verge_y[2] = {0};
    view_draw_layers(v, pixels, 4, NULL, NULL, verge_y);
}

/* $73d5c..$73ee6. Objects zero and one draw a short section of pit
   road in the middle of the ordinary scenery pass. The viewpoint may
   lie outside the pit stream, including across the start line. */
int view_pit_link(const Circuit *track, const Camera *camera, int unit, unsigned pair,
                  unsigned used, RoadView *lane) {
    lane->main_count = 0;
    lane->count = 0;
    lane->horizon = camera->horizon;
    if (pair > 1 || track->pit_count < 2 || track->pit_count > 220 || used >= VIEW_ROWS - 1)
        return 0;
    int length = track->count - 1;
    if (!pair) {
        if (unit < 256)
            unit += length;
        unit -= track->pit_entry;
    } else {
        if (unit >= length - 256)
            unit -= length;
        unit += track->pit_count - 1 - track->pit_exit;
    }
    pit_overlay(track, camera, unit, pair, VIEW_ROWS - used, lane);
    return unit;
}

void view_draw_pit_link(const RoadView *lane, uint8_t pixels[164][320], ViewObjects objects,
                        void *context) {
    if (lane->count > 1) {
        road_surface(lane, pixels, 0, lane->count);
        road_layers(lane, pixels, 0, lane->count, 0, NULL, objects, context);
    }
}
