/* File offsets in the disk 2 f1gp executable. All names are reconstructed.
   Each routine of the original circuit initialiser has one C function, named
   after the IDA name and cited by file offset. Workspace that only the
   original's runtime uses is left out and noted where it is written. */
#include "circuit.h"
#include "data_file.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

_Static_assert(sizeof(RoadUnit) == ROAD_BYTES, "Amiga road record layout");

/* $6c5a0. Eight scenery patterns for straights, then eight for bends. */
typedef struct {
    uint16_t bit, mask, delay, duration[4][2], style[2][2], period;
    uint16_t remaining, tick, wait, gap, repeat, cycle;
} Pattern;
_Static_assert(sizeof(Pattern) == 44, "Amiga scenery pattern layout");

/* $694ec..$69519, the block that $6ab82 SavePitEntryState copies. */
typedef struct {
    uint16_t count;                   /* 694ec */
    uint16_t last_surface, surface;   /* 694ee, 694f0 */
    uint8_t active;                   /* 694f2 */
    uint16_t margin_target;           /* 694f4 */
    uint8_t special;                  /* 694f6 */
    uint8_t displacement[2];          /* 694f8, 694fa */
    uint16_t width_left, width, verge; /* 694fc, 694fe, 69500 */
    int16_t width_step;               /* 69502 */
    uint32_t style;                   /* 69504 */
    uint16_t tangent, heading, pitch; /* 69508, 6950a, 6950c */
    int32_t x, y, z;                  /* 6950e, 69512, 69516 */
} Generator;

typedef struct {
    Circuit *c;
    const uint8_t *cursor, *end; /* a1 */
    DriveTables tables;          /* 2231c and 24320 */
    Pattern patterns[16];        /* 6c5a0 */
    uint8_t styles[14];          /* 6c860 */
    uint8_t boards[32];          /* 69f08 */
    uint8_t random[5];           /* 3a7dc, seeded from $3e by $6975a */
    Generator s, saved;          /* saved lives in b.2bfa until the pit lane */
    RoadUnit *road;              /* b.53de or b.2bfa */
    RoadUnit before[2];          /* the records before them, b.53b0 and b.2bcc */
    int limit;                   /* records available after road */
    int at;                      /* a6 as an index */
    int end_index, span;         /* 693d6 and 693da as indices */
    bool second_pass;            /* 694a4 */
    bool pit;                    /* 694a2 */
    uint16_t number_base;        /* 69498 */
    uint16_t pit_visibility;     /* 69496, read as its high byte */
    int16_t bend, grade;         /* 694dc, 694de */
    uint16_t previous;           /* 694da */
    uint16_t raw, hold;          /* 694d0, 694d6 */
    uint8_t first_mask;          /* 694d8 */
    uint8_t surface_low;         /* 694d2 */
    uint8_t section_units;       /* 694d4 */
    uint16_t next_margins;       /* 694c6 */
    uint16_t margins[2];         /* 694c8, 694ca */
    int16_t margin_step[2];      /* 694cc, 694ce */
    bool midpoint;               /* 6953e */
    uint8_t edge_style[2];       /* 694aa, 694ac */
    uint8_t scenery_mask;        /* 694e6 */
    uint8_t boundary, change, distant, current; /* 694e0, 694e2, 694e4, 694c4 */
    uint8_t stored[3];           /* 69542, 69544, 69546 */
    uint8_t phase[8], bank[8];   /* 69578, 69588 */
    uint8_t kerbs[5];            /* 6b40b: the last colour, then 6b40c */
    uint16_t kerb_index, kerb_count; /* 6b410, 6b412 */
    uint16_t side_flags, side_runs;  /* 6955e, 69560 */
    int16_t side_start, side_value, side_step; /* 69562, 69564, 69566 */
    uint8_t side_length, side_gap;   /* 69568, 69569 */
    bool road_mode;                  /* 69540 */
    int32_t delta[3];                /* 6951a, 6951e, 69522 */
    int32_t remainder[3], carry[3];  /* 69526, 69532 */
    int32_t lateral[2];              /* 69570, 69574 */
    int16_t exit_offset;             /* 6956c */
    RoadUnit *first, *last, *previous_unit, *goal, *closing; /* 6954a..6955a */
    bool failed;
} Builder;

static uint16_t word(const uint8_t *p) {
    return (uint16_t)circuit_word(p);
}
static uint32_t longword(const uint8_t *p) {
    return (uint32_t)word(p) << 16 | word(p + 2);
}
static void put(uint8_t *p, int value) {
    p[0] = (uint8_t)((uint16_t)value >> 8);
    p[1] = (uint8_t)value;
}
static uint16_t next(Builder *b) {
    if (b->end - b->cursor < 2) {
        b->failed = true;
        return 0;
    }
    b->cursor += 2;
    return word(b->cursor - 2);
}
typedef struct {
    uint8_t *bytes;
    size_t size;
} Contents;
static bool read_at(const Contents *f, size_t offset, void *p, size_t n) {
    if (offset > f->size || n > f->size - offset)
        return false;
    memcpy(p, f->bytes + offset, n);
    return true;
}
/* The record at a6 - $2e can be the scratch record before the road. */
static RoadUnit *unit(Builder *b, int i) {
    return i < 0 ? &b->before[b->pit] : &b->road[i];
}
/* The record at a6 in the second pass, wrapped as the old port did when a
   command follows the last section. */
static RoadUnit *stream_unit(const Builder *b) {
    return &b->road[b->at < b->end_index ? b->at : b->at - b->span];
}
/* adda.l #$2e, a0 with one wrap at 693d6. */
static int forward(const Builder *b, int i) {
    return ++i >= b->end_index ? i - b->span : i;
}
/* The cosine table indexed by |angle| / 8, as (|a| lsr 2) bclr 0. */
static int cosine(const Builder *b, uint16_t angle) {
    int16_t a = (int16_t)angle;
    return b->tables.cosine[(a < 0 ? -(int)a : a) >> 3];
}

/* $69646 RelocateLoadedTrack. Model references become offsets into c->data,
   since native pointers would overwrite the next field on a 64-bit host. */
static bool RelocateLoadedTrack(Circuit *c, const uint8_t *header) {
    uint32_t base = longword(header);
    uint32_t scene = longword(header + 4) - base;
    if (scene >= c->data_size)
        return false;
    c->scene_offset = (uint16_t)scene;
    c->object_table = word(header + 10);
    c->stream_offset = word(header + 12);
    c->object_count = word(header + 14);
    if (c->object_table >= c->stream_offset || c->stream_offset >= c->data_size ||
        c->object_count * 4 > c->object_table)
        return false;
    for (int i = 0; i < c->object_count; i++) {
        uint32_t model = longword(c->data + i * 4);
        if (model > c->object_table || c->object_table - model < 32)
            return false;
        for (uint32_t offset = 2;;) {
            if (offset + 4 > c->object_table - model)
                return false;
            uint8_t *field = c->data + model + offset;
            uint32_t relative = longword(field) - base;
            if (relative >= c->data_size)
                return false;
            put(field, 0);
            put(field + 2, (int)relative);
            if (offset >= 28 && word(field - 6) == 0x7fff)
                break;
            offset = offset < 14 ? offset + 4 : offset == 14 ? 28 : offset + 10;
        }
    }
    return true;
}

/* $695ac UnpackRoadPosition. Three extra bits per horizontal coordinate. */
static void UnpackRoadPosition(Builder *b, const RoadUnit *r) {
    b->s.x = (int32_t)circuit_word(r->x) * 8 | (r->fractions & 7);
    b->s.y = circuit_word(r->y);
    b->s.z = (int32_t)circuit_word(r->z) * 8 | (r->fractions >> 4);
}
/* $695e8 PackRoadPosition. */
static void PackRoadPosition(const Builder *b, RoadUnit *r) {
    r->fractions = (uint8_t)((b->s.x & 7) | (b->s.z & 7) << 4);
    put(r->x, b->s.x >> 3);
    put(r->y, b->s.y);
    put(r->z, b->s.z >> 3);
}
/* $69622 SetPreviousRoadCurvature. */
static void SetPreviousRoadCurvature(Builder *b) {
    int turn = (int16_t)(b->s.tangent - b->previous);
    put(unit(b, b->at - 1)->curvature, turn * 0x6488 >> 14);
}

/* $6c080 ClearSceneryPhases. */
static void ClearSceneryPhases(Builder *b) {
    memset(b->phase, 0, sizeof b->phase);
    memset(b->bank, 0, sizeof b->bank);
    b->s.last_surface = 0;
}
/* $6c09c InitialiseSectionScenery. Patterns 4 and 5 run on across a
   section boundary when both sections keep bit 2 and the pattern's bit. */
static void InitialiseSectionScenery(Builder *b) {
    unsigned both = b->s.last_surface & b->s.surface;
    for (int i = 0; i < 8; i++)
        if (!(both & 4) || !((i == 5 && (b->s.surface & 0x400)) ||
                             (i == 4 && (b->s.surface & 0x800))))
            b->phase[i] = 0;
    b->scenery_mask = (uint8_t)(b->s.surface >> 8);
    b->current = 0;
}
/* $6c16c ReplaceSceneryNibble. Bit 0 is the top nibble of $69504. */
static bool ReplaceSceneryNibble(Builder *b, unsigned value, unsigned bit) {
    unsigned shift = 28 - 4 * (bit & 7);
    uint32_t mask = 15u << shift, bits = (uint32_t)(value & 15) << shift;
    bool changed = (b->s.style & mask) != bits;
    b->s.style = (b->s.style & ~mask) | bits;
    return changed;
}
/* $6c100 ChooseSceneryStyle. A repeat is rejected when there is a choice. */
static void ChooseSceneryStyle(Builder *b, const Pattern *p, int which) {
    int choices = (int16_t)p->style[which][0] - 1;
    unsigned first = p->style[which][1];
    if (choices < 0 || choices > 7 || first + choices >= 14) {
        b->failed = true;
        return;
    }
    for (int tries = 0; tries < 1024; tries++) {
        int i = choices;
        if (choices >= 1)
            do
                i = race_random(b->random) & (choices < 4 ? 3 : 7);
            while (i > choices);
        if (ReplaceSceneryNibble(b, b->styles[first + i], p->bit) || choices < 1)
            return;
    }
    b->failed = true;
}
/* $6c1a6 RandomiseSceneryDisplacement. */
static void RandomiseSceneryDisplacement(Builder *b, const Pattern *p) {
    for (int k = 0; k < 2; k++) {
        if (p->bit != 7u - k)
            continue;
        int8_t r;
        do
            r = (int8_t)race_random(b->random);
        while (r >= 62 || r <= -62);
        b->s.displacement[k] = (uint8_t)r;
    }
}
/* $6c1f4 AdvanceSceneryPatterns. Two alternating visible runs, each
   followed by a gap. A zero length falls through into the following
   state on the same unit. */
static void AdvanceSceneryPatterns(Builder *b) {
    for (int i = 0; i < 8; i++) {
        uint8_t mask = (uint8_t)(128u >> i);
        if (!(b->scenery_mask & mask))
            continue;
        uint8_t *phase = &b->phase[i];
        if (!*phase)
            b->bank[i] = b->bend && !((i == 4 || i == 5) && (b->s.surface & 4)) ? 8 : 0;
        Pattern *p = &b->patterns[i + b->bank[i]];
        if (!*phase) {
            *phase = 1;
            if ((p->wait = p->delay) != 0)
                continue;
        } else if (*phase == 1) {
            if (--p->wait)
                continue;
        } else if (*phase == 3 || *phase == 5) {
            if (--p->gap)
                continue;
        } else if (--p->remaining) {
            b->current |= mask;
            if (!--p->tick) {
                b->boundary |= mask;
                p->tick = p->period;
                if (!--p->cycle) {
                    b->distant |= mask;
                    p->cycle = p->repeat;
                }
            }
            continue;
        } else {
            b->boundary |= mask;
            b->change |= mask;
            b->distant |= mask;
        }
        for (int k = 0; k < 8; k++) {
            *phase = *phase == 5 ? 2 : *phase + 1;
            uint16_t *duration = p->duration[*phase - 2];
            unsigned length = duration[1];
            if (duration[0])
                length += race_random(b->random) & duration[0];
            if (!length)
                continue;
            if (*phase & 1)
                p->gap = (uint16_t)length;
            else {
                p->remaining = (uint16_t)length;
                b->current |= mask;
                b->boundary |= mask;
                b->change |= mask;
                b->distant |= mask;
                p->tick = p->period;
                p->cycle = p->repeat;
                RandomiseSceneryDisplacement(b, p);
                ChooseSceneryStyle(b, p, (*phase - 2) / 2);
            }
            break;
        }
    }
    b->stored[0] = b->boundary;
    b->s.active = b->current;
    b->stored[1] = b->change;
    b->stored[2] = b->distant;
    b->boundary = b->current = b->change = b->distant = 0;
}

/* $6b320 InitialiseKerbColours. Colour 8 is the striped kerb. */
static void InitialiseKerbColours(Builder *b) {
    static const uint8_t striped[4] = {0xe8, 0x88, 0xd8, 0xe8};
    Circuit *c = b->c;
    for (int i = 0; i < b->kerb_count; i++) {
        uint16_t colour = next(b);
        b->kerbs[1 + i] = (uint8_t)colour;
        if (colour != 8) {
            uint8_t mixed = (uint8_t)((colour & 15) | next(b) << 4);
            for (int j = 0; j < 4; j++)
                c->palette[j][i] = mixed;
        } else
            for (int j = 0; j < 4; j++)
                c->palette[j][i] = striped[j];
    }
    if (b->kerb_count)
        b->kerbs[0] = b->kerbs[b->kerb_count];
}
/* $6b390 AdvanceKerbColour. A colour change marks both kerb details. */
static void AdvanceKerbColour(Builder *b, RoadUnit *r) {
    unsigned offset = b->s.surface & 4 ? 4 : 0;
    if (!(r->boundary & 12 & (b->s.surface >> 8))) {
        b->kerb_index = 0xffff;
        r->kerb = (uint8_t)offset;
        return;
    }
    uint16_t i = (uint16_t)(b->kerb_index + 1);
    if ((int16_t)i >= (int16_t)b->kerb_count)
        i = 0;
    b->kerb_index = i;
    if (b->kerbs[1 + (i & 3)] != b->kerbs[i & 3])
        r->detail |= 12;
    r->kerb = (uint8_t)(i + offset);
}
/* $6b414 InitialiseRoadMargins. DIVS only runs for a nonzero change; an
   overflow on a one-unit section keeps the low word, as the cast does. */
static void InitialiseRoadMargins(Builder *b, int length) {
    b->section_units = 0;
    b->surface_low = (uint8_t)b->s.surface;
    for (int k = 0; k < 2; k++) {
        b->margins[k] = (uint16_t)((k ? b->s.margin_target & 255 : b->s.margin_target >> 8) << 8);
        int end = (k ? b->next_margins & 255 : b->next_margins >> 8) << 8;
        int change = end - b->margins[k];
        b->margin_step[k] = (int16_t)(change ? change / length : 0);
    }
}
/* $6b476 AdvanceWidthAndMargins. */
static void AdvanceWidthAndMargins(Builder *b) {
    b->s.count++;
    b->section_units++;
    for (int k = 0; k < 2; k++)
        b->margins[k] = (uint16_t)(b->margins[k] + b->margin_step[k]);
    if (b->s.width_left) {
        b->s.width_left--;
        b->s.width = (uint16_t)(b->s.width + b->s.width_step);
        b->s.verge = (uint16_t)(b->s.width + 80);
    }
}
/* $6b4c8 SetRoadEdgeVectors. MULS, SWAP and ASR round negative halves down. */
static void SetRoadEdgeVectors(Builder *b, RoadUnit *r) {
    int co = cosine(b, b->s.tangent), si = cosine(b, (uint16_t)(0x4000 - b->s.tangent));
    int width = (int16_t)b->s.width, verge = (int16_t)b->s.verge;
    int16_t x = (int16_t)((int16_t)(co * width >> 16) >> 1);
    int16_t z = (int16_t)((int16_t)(si * width >> 16) >> 1);
    put(r->edge_x, x << 6 | ((b->s.width >> 5) & 63));
    put(r->edge_z, z << 6);
    r->verge_x = (uint8_t)(((int16_t)(co * verge >> 16) >> 1) - (circuit_word(r->edge_x) >> 6));
    r->verge_z = (uint8_t)(((int16_t)(si * verge >> 16) >> 1) - (circuit_word(r->edge_z) >> 6));
}
/* $6b1a6 StoreRoadUnit. */
static void StoreRoadUnit(Builder *b, RoadUnit *r) {
    put(r->heading, b->s.heading);
    put(r->pitch, b->s.pitch);
    PackRoadPosition(b, r);
    r->boundary = b->stored[0];
    r->change = b->stored[1] & 63;
    r->distant = b->stored[2] & 63;
    r->active = b->s.active | (b->surface_low & 0x30);
    r->flags_z = 0;
    r->flags_x = 0;
    r->edge_z[1] |= b->edge_style[0] | b->edge_style[1];
    put(r->line_offset, 0);
    put(r->line_angle, 0);
    unsigned number = b->s.count;
    if (b->pit)
        number = (number + b->number_base) | 0x2000;
    put(r->number, (int)number);
    r->displacement[0] = b->s.displacement[0];
    r->displacement[1] = b->s.displacement[1];
    r->object = 0;
    r->markers = 0;
    r->visibility = b->pit ? (uint8_t)(b->pit_visibility >> 8) : 60;
    r->flags = b->surface_low | (b->s.special ? 8 : 0);
    r->options = 0;
    if (!b->section_units) {
        r->flags &= b->first_mask | 0xcf;
        if (b->raw & 0x4000)
            r->options = 3;
        if (b->hold >> 8)
            r->change &= (uint8_t)~(b->hold >> 8);
    }
    /* $22..$25 receive the detail byte and the low three bytes of $69504. */
    r->detail = (b->stored[1] & 0xfc) | ((r->boundary | r->distant) & 0x30);
    r->kerb = (uint8_t)(b->s.style >> 16);
    put(r->styles, (int)(b->s.style & 65535));
    r->margins[0] = (uint8_t)(b->margins[0] >> 8);
    r->margins[1] = (uint8_t)(b->margins[1] >> 8);
    AdvanceKerbColour(b, r);
    if (!(r->active & 12))
        r->flags &= ~4;
    put(r->extra, 0xee00);
}

/* $6c87c ExpandRoadSection. The heading and pitch are sampled at the middle
   of each unit. Midpoint mode starts on the previous section's tangent. */
static void ExpandRoadSection(Builder *b, int length) {
    /* A zero length would run 65536 units through DBRA. */
    if (!length || length > b->limit - b->at) {
        b->failed = true;
        return;
    }
    b->boundary = b->change = b->distant = b->s.active;
    InitialiseRoadMargins(b, length);
    InitialiseSectionScenery(b);
    bool midpoint = b->midpoint;
    if (midpoint) {
        b->s.heading = (uint16_t)(b->s.heading - (b->bend >> 1));
        b->s.pitch = (uint16_t)(b->s.pitch - (b->grade >> 1));
        b->midpoint = false;
    } else {
        b->previous = b->s.tangent;
        b->s.tangent = b->s.heading;
        b->s.heading = (uint16_t)(b->s.heading + (b->bend >> 1));
        b->s.pitch = (uint16_t)(b->s.pitch + (b->grade >> 1));
    }
    for (int n = 0; n < length && !b->failed; n++) {
        if (n || midpoint) {
            b->s.heading = (uint16_t)(b->s.heading + b->bend);
            b->previous = b->s.tangent;
            b->s.tangent = (uint16_t)(b->s.tangent + b->bend);
            b->s.pitch = (uint16_t)(b->s.pitch + b->grade);
        }
        RoadUnit *r = &b->road[b->at];
        AdvanceSceneryPatterns(b);
        SetRoadEdgeVectors(b, r);
        StoreRoadUnit(b, r);
        SetPreviousRoadCurvature(b);
        b->delta[0] = cosine(b, (uint16_t)(0x4000 - b->s.heading)) * 0x400 >> 14;
        b->delta[2] = cosine(b, b->s.heading) * 0x400 >> 14;
        b->delta[1] = cosine(b, (uint16_t)(0x4000 - b->s.pitch)) * 0x400 >> 14;
        b->s.x += b->delta[0];
        b->s.z += b->delta[2];
        b->s.y += b->delta[1];
        AdvanceWidthAndMargins(b);
        b->at++;
    }
    b->s.heading = (uint16_t)(b->s.heading + (b->bend >> 1));
    b->s.pitch = (uint16_t)(b->s.pitch + (b->grade >> 1));
    b->s.margin_target = b->next_margins;
}

/* $69f3c PlaceRoadsideObject. The object's type byte decides how far away
   it is drawn. $6942c and $69430 keep objects 0 and 1 for the runtime. */
static void PlaceRoadsideObject(Builder *b, int at, uint16_t value) {
    Circuit *c = b->c;
    unsigned id = value >> 4, entry = c->object_table + 16 * id;
    if (entry >= c->data_size) {
        b->failed = true;
        return;
    }
    uint8_t type = c->data[entry];
    RoadUnit *r = &b->road[at];
    r->object = (uint8_t)id;
    if (type & 128)
        r->flags |= 64;
    r->flags |= 128;
    if (!(type & 8)) {
        r->distant |= 128;
        if (!(type & 16)) {
            r->change |= 128;
            if (!(type & 32))
                r->options |= 128;
        }
    }
}
/* $69e68 PlaceCornerDistanceBoards. Boards stand 18 units apart before a
   flagged section. A gentle corner shows board 4 in place of board 3. */
static void PlaceCornerDistanceBoards(Builder *b, uint16_t length) {
    const uint8_t *resume = b->cursor;
    int16_t bend = (int16_t)next(b);
    next(b);
    unsigned controls = next(b) & 0xc8;
    if (controls && !b->failed) {
        int16_t angle = (int16_t)((bend >> 1) * (int16_t)length);
        int16_t size = angle < 0 ? (int16_t)-angle : angle; /* NEG.W keeps $8000 */
        unsigned base = angle < 0 ? 0xb0 : 0x60;
        int at = b->at;
        for (unsigned i = (controls >> 4) | (controls & 8 ? 16 : 0);; i++) {
            if (i >= sizeof b->boards) {
                b->failed = true;
                return;
            }
            unsigned sign = b->boards[i];
            if (sign & 128)
                break;
            if ((at -= 18) < 0 && (at += b->span) < 0) {
                b->failed = true;
                return;
            }
            if (sign == 3 && size < 16)
                sign = 4;
            PlaceRoadsideObject(b, at, (uint16_t)(base + sign * 16));
            if (b->failed)
                return;
        }
    }
    b->cursor = resume + 8;
}

/* $69f2a DecodeRoadsideObject. */
static void DecodeRoadsideObject(Builder *b, int at) {
    uint16_t value = next(b);
    if (b->second_pass && !b->failed)
        PlaceRoadsideObject(b, at, value);
}
/* $69fb4 DecodeSightDistance. */
static void DecodeSightDistance(Builder *b, int op, int at) {
    uint16_t value = next(b);
    if (b->second_pass)
        b->road[at].line_offset[op - 1] = (uint8_t)value;
}
/* $69fdc DecodeRelativeSightDistance. MULS by $2e, then one wrap. */
static void DecodeRelativeSightDistance(Builder *b, int op, int at) {
    int16_t value = (int16_t)next(b);
    if (!b->second_pass)
        return;
    if (op == 16) {
        if ((at -= value) < 0)
            at += b->span;
    } else if ((at += value) >= b->end_index)
        at -= b->span;
    if (at < 0 || at >= b->end_index) {
        b->failed = true;
        return;
    }
    b->road[at].line_offset[op - 16] = (uint8_t)value;
}
/* $6a02e DecodeRoadFlagRange. DBRA covers value + 1 units; setting bits
   is idempotent, so one lap is enough. */
static void DecodeRoadFlagRange(Builder *b, int op, int at) {
    uint16_t value = next(b);
    if (!b->second_pass || !value)
        return;
    for (long n = 0; n <= value && n < b->end_index; n++, at = forward(b, at))
        b->road[at].flags_z |= op == 18 ? 16 : 32;
}
/* $6a07a SetRoadOption. */
static void SetRoadOption(Builder *b, int op) {
    if (!b->second_pass)
        b->s.special = op == 3 ? 0x80 : 0;
}
/* $6a0a6 SetWidthTransition. DIVS takes a signed unit count. */
static void SetWidthTransition(Builder *b) {
    uint16_t units = next(b), width = next(b);
    if (b->second_pass)
        return;
    if (!units) {
        b->s.width = width;
        b->s.verge = (uint16_t)(width + 80);
        b->s.width_left = 0;
        b->s.width_step = 0;
    } else {
        b->s.width_left = units;
        b->s.width_step = (int16_t)((int16_t)(width - b->s.width) / (int16_t)units);
    }
}
/* $6ab82 SavePitEntryState. */
static void SavePitEntryState(Builder *b) {
    b->saved = b->s;
}
/* $6a0fa MarkPitConnection. */
static void MarkPitConnection(Builder *b, int op, int at) {
    if (b->second_pass)
        return;
    if (op == 7) {
        b->c->pit_exit = (uint16_t)at;
        return;
    }
    SavePitEntryState(b);
    b->c->pit_entry = (uint16_t)at;
}

/* $6a706, the second half of $6a702 StartSidePattern. */
static void MarkSidePatternEdge(const Builder *b, RoadUnit *r, uint8_t m) {
    r->boundary |= m;
    r->detail |= m;
    if (!b->road_mode) {
        r->distant |= m;
        r->change |= m;
    }
}
/* $6a73a, the second half of $6a736 ClearSidePattern. */
static void ClearSidePatternEdge(const Builder *b, RoadUnit *r, uint8_t m) {
    r->boundary &= (uint8_t)~m;
    r->detail &= (uint8_t)~m;
    if (!b->road_mode) {
        r->distant &= (uint8_t)~m;
        r->change &= (uint8_t)~m;
    }
}
/* $6a6fa EndSidePattern. */
static void EndSidePattern(const Builder *b, RoadUnit *r, uint8_t m) {
    r->active &= (uint8_t)~m;
    MarkSidePatternEdge(b, r, m);
}
/* $6a702 StartSidePattern. */
static void StartSidePattern(const Builder *b, RoadUnit *r, uint8_t m) {
    r->active |= m;
    MarkSidePatternEdge(b, r, m);
}
/* $6a722 ContinueSidePattern. */
static void ContinueSidePattern(const Builder *b, RoadUnit *r, uint8_t m) {
    r->active |= m;
    ClearSidePatternEdge(b, r, m);
}
/* $6a736 ClearSidePattern. */
static void ClearSidePattern(const Builder *b, RoadUnit *r, uint8_t m) {
    r->active &= (uint8_t)~m;
    ClearSidePatternEdge(b, r, m);
}
/* $6a72a ClearSidePatternUnlessHeld. */
static void ClearSidePatternUnlessHeld(const Builder *b, RoadUnit *r, uint8_t m) {
    if (!(b->side_flags & 0x1000))
        ClearSidePattern(b, r, m);
}
/* $6a756, reached by JMP from $6a77c and not a function in IDA. The pit
   boxes take their style nibble from the low byte of the flags. */
static void SetPitSidePatternStyle(const Builder *b, RoadUnit *r, int bit) {
    uint8_t style = (uint8_t)b->side_flags;
    if (bit == 5)
        r->styles[0] = (uint8_t)((r->styles[0] & 0xf0) | style);
    else
        r->styles[0] = (uint8_t)((r->styles[0] & 0x0f) | style << 4);
}
/* $6a866 ScalePatternByWidth. Bytes in 1/64 of the road width. */
static int16_t ScalePatternByWidth(const Builder *b, int8_t value) {
    int width = (word(stream_unit(b)->edge_x) & 63) << 5;
    return (int16_t)(((int32_t)value << 11) / width);
}
/* $6a822 UpdateSidePatternTable. $6a894 holds offsets along the road and
   $6a89c the widths, both before scaling. */
static void UpdateSidePatternTable(Builder *b, unsigned i, uint8_t displacement) {
    static const int8_t along[8] = {-13, 0, -14, 0, -7, 7, 18, 32};
    static const int8_t width[8] = {0, 0, 10, 10, 10, 10, 10, 10};
    Circuit *c = b->c;
    i &= 7;
    c->marker_along[i] = (int8_t)ScalePatternByWidth(b, along[i]);
    if (width[i]) {
        int8_t w = (int8_t)(ScalePatternByWidth(b, width[i]) & ~1);
        c->marker_width[i] = w;
        c->marker_side[i] = (int8_t)(displacement - (w >> 1));
    }
}
/* $6a77c SetSidePatternDisplacement. The roadside offset is in 1/64 of the
   width at the pattern's section. */
static void SetSidePatternDisplacement(Builder *b, RoadUnit *r, int bit) {
    if (!b->road_mode) {
        SetPitSidePatternStyle(b, r, bit);
        return;
    }
    uint8_t value = (uint8_t)(b->side_value / (word(stream_unit(b)->edge_x) & 63));
    uint8_t style = (uint8_t)b->side_flags;
    if (bit != 6) {
        r->displacement[0] = value;
        r->styles[1] = (uint8_t)((r->styles[1] & 0xf0) | (style & 15));
    } else {
        r->displacement[1] = value;
        r->styles[1] = (uint8_t)((r->styles[1] & 0x0f) | style << 4);
    }
    r->markers |= (uint8_t)(1u << bit);
    b->side_value = (int16_t)(b->side_value + b->side_step);
}
/* $6a7e4 SetSidePatternEndpoint. Marker ends replace the displacement with
   $7c plus an index into the table at $6a87c. */
static void SetSidePatternEndpoint(Builder *b, RoadUnit *r, int bit, unsigned mask) {
    if (!(b->side_flags & 0x2000))
        return;
    uint8_t i = (uint8_t)(mask & (b->side_flags >> 8));
    uint8_t *displacement = &r->displacement[bit == 6];
    uint8_t old = *displacement;
    *displacement = (uint8_t)(i + 0x7c);
    UpdateSidePatternTable(b, i, old);
}
/* $6a2c2, entered from both $6a20a and $6a26c. Runs of length + 1 units
   are separated by gaps of gap - 1 units. Byte counters wrap from zero. */
static void ExpandSidePattern(Builder *b, int at, int bit) {
    uint8_t m = (uint8_t)(1u << bit);
    uint8_t units = b->side_length, gap = b->side_gap;
    b->side_value = b->side_start;
    if (b->road[at].active & m)
        EndSidePattern(b, &b->road[at], m);
    for (;;) {
        at = forward(b, at);
        if (b->side_flags & 0x8000)
            b->side_value = b->side_start;
        StartSidePattern(b, &b->road[at], m);
        SetSidePatternDisplacement(b, &b->road[at], bit);
        SetSidePatternEndpoint(b, &b->road[at], bit, 7);
        for (;;) {
            at = forward(b, at);
            if (!--units)
                break;
            RoadUnit *r = &b->road[at];
            if (units == 1 && (b->side_flags & 0x4000)) {
                StartSidePattern(b, r, m);
                SetSidePatternDisplacement(b, r, bit);
                b->side_value = (int16_t)(b->side_value - b->side_step);
            } else {
                ContinueSidePattern(b, r, m);
                SetSidePatternDisplacement(b, r, bit);
            }
        }
        units = b->side_length;
        EndSidePattern(b, &b->road[at], m);
        SetSidePatternDisplacement(b, &b->road[at], bit);
        SetSidePatternEndpoint(b, &b->road[at], bit, 6);
        if ((int16_t)b->side_runs <= 1)
            break;
        while (--gap) {
            at = forward(b, at);
            ClearSidePatternUnlessHeld(b, &b->road[at], m);
        }
        gap = b->side_gap;
        if (!--b->side_runs)
            break;
    }
    for (int n = 0; n <= b->end_index; n++) {
        at = forward(b, at);
        RoadUnit *r = &b->road[at];
        if (r->detail & m) {
            if (!(r->active & m))
                ClearSidePattern(b, r, m);
            return;
        }
        ClearSidePatternUnlessHeld(b, r, m);
    }
    b->failed = true;
}
/* $6a20a DecodePitSidePattern. Runs of three units for the pit boxes. */
static void DecodePitSidePattern(Builder *b, int op, int at) {
    uint16_t runs = next(b);
    if (!b->second_pass)
        return;
    b->c->pit_boxes = (uint16_t)b->at; /* 693f2, and 693f6 its number */
    b->side_runs = runs;
    b->side_length = 2;
    b->side_gap = 1;
    b->side_flags = 0;
    b->road_mode = false;
    ExpandSidePattern(b, at, op == 8 ? 5 : 4);
}
/* $6a26c DecodeRoadsidePattern. */
static void DecodeRoadsidePattern(Builder *b, int op, int at) {
    uint16_t flags = next(b), runs = next(b), start = next(b), step = next(b), lengths = next(b);
    if (!b->second_pass)
        return;
    /* DIVS by zero, or a byte counter run through 256 values. */
    if (!(word(stream_unit(b)->edge_x) & 63) || !(uint8_t)lengths || !(lengths >> 8) ||
        runs > b->end_index) {
        b->failed = true;
        return;
    }
    b->side_flags = flags;
    b->side_runs = runs;
    b->side_start = (int16_t)start;
    b->side_step = (int16_t)step;
    b->side_length = (uint8_t)lengths;
    b->side_gap = (uint8_t)(lengths >> 8);
    b->road_mode = true;
    ExpandSidePattern(b, at, op == 10 ? 7 : 6);
}
/* $6a41a DecodeEdgeFlagRange. SUBQ.W #1 and BMI skip counts of zero and
   above $8000; DBRA then covers the count. Setting bits is idempotent. */
static void DecodeEdgeFlagRange(Builder *b, int op, int at) {
    uint16_t value = next(b);
    long units = (int16_t)(value - 1) < 0 ? 0 : value;
    if (!b->second_pass)
        return;
    for (int n = 0; n < units && n < b->end_index; n++, at = forward(b, at))
        b->road[at].edge_z[1] |= op == 12 ? 32 : 16;
}
/* $6a468 SetPatternDelayAndDuration. Patterns 4 and 5 on straights. */
static void SetPatternDelayAndDuration(Builder *b, int op) {
    uint16_t delay = next(b), duration = next(b);
    if (b->second_pass)
        return;
    Pattern *p = &b->patterns[op == 15 ? 5 : 4];
    p->delay = delay;
    p->duration[0][1] = duration;
}
/* $6a4a2 SetBendPatternDuration. Patterns 2 and 3 in bends. */
static void SetBendPatternDuration(Builder *b, int op) {
    uint16_t duration = next(b);
    if (b->second_pass)
        return;
    Pattern *p = &b->patterns[op == 21 ? 11 : 10];
    p->duration[0][1] = p->duration[2][1] = duration;
}
/* $6a4da SetSectionMarkerIndex. */
static void SetSectionMarkerIndex(Builder *b, int op, int at) {
    if (b->second_pass)
        *(op == 23 ? &b->c->box_end : &b->c->box_start) = word(b->road[at].number) & 0x7ff;
}
/* $6a50c SetRoadEdgeStyle. */
static void SetRoadEdgeStyle(Builder *b, int op) {
    uint16_t style = next(b);
    if (!b->second_pass)
        b->edge_style[op == 25] = (uint8_t)(((style - 1) & 7) << (op == 25 ? 3 : 0));
}
/* $6a540 UpdateCircuitColour. */
static void UpdateCircuitColour(Builder *b) {
    uint16_t index = next(b), colour = next(b);
    if (b->second_pass)
        b->c->colours[(index - 1) & 15] = colour;
}
/* $6a568 SetRoadMarkerGroup. */
static void SetRoadMarkerGroup(Builder *b, int op, int at) {
    if (b->second_pass)
        b->c->pit_markers[(op - 27) & 3] = (uint16_t)at;
}
/* $6a594 SetMarkerPair. */
static void SetMarkerPair(Builder *b, int op, int at) {
    if (b->second_pass)
        b->c->pit_markers[op == 32 ? 5 : 4] = (uint16_t)at;
}
/* $6a5be SetPitRoadMarker. Options bits 1 and 3 swap the side. */
static void SetPitRoadMarker(Builder *b, int op, int at) {
    if (!b->second_pass)
        return;
    unsigned i = (op - 33) & 3;
    bool swapped = b->c->options & (i < 2 ? 2 : 8);
    b->road[at].markers |= swapped ? 32 : 16;
    b->c->markers[i] = (uint16_t)at;
}
/* $6a61e SetSectionMidpointMode. */
static void SetSectionMidpointMode(Builder *b) {
    if (!b->second_pass)
        b->midpoint = true;
}
/* $6a63a SetStyleRange. The count is tested as in $6a41a. */
static void SetStyleRange(Builder *b, int op, int at) {
    uint16_t count = next(b), style = next(b);
    long units = (int16_t)(count - 1) < 0 ? 0 : count;
    if (!b->second_pass)
        return;
    uint8_t keep = op == 39 ? 0x0f : 0xf0;
    uint8_t value = (uint8_t)(op == 39 ? style << 4 : style & 15);
    for (int n = 0; n < units && n < b->end_index; n++, at = forward(b, at))
        b->road[at].styles[0] = (uint8_t)((b->road[at].styles[0] & keep) | value);
}
/* $6a694 MarkSixRoadUnits. No wrap; records past the end are skipped. */
static void MarkSixRoadUnits(Builder *b, int at) {
    if (!b->second_pass)
        return;
    for (int n = 0; n < 6 && at + n < b->end_index; n++)
        b->road[at + n].flags_z |= 2;
}
/* $6a6ba SetPitSightDistance. A word write; $6b268 reads the high byte. */
static void SetPitSightDistance(Builder *b) {
    uint16_t value = next(b);
    if (b->second_pass)
        b->pit_visibility = value;
}
/* $6a6d4 SetCircuitParameters. */
static void SetCircuitParameters(Builder *b) {
    uint16_t a = next(b), d = next(b), e = next(b);
    if (!b->second_pass) {
        b->c->parameters[0] = a;
        b->c->parameters[1] = d;
        b->c->parameters[2] = e;
    }
}

/* $69be2 DecodeRoadStream. Non-negative tags are sections of that many
   units. Commands address units from a6 in the second pass, after all
   units exist; unknown commands are ignored and consume nothing. */
static void DecodeRoadStream(Builder *b) {
    while (!b->failed) {
        uint16_t tag = next(b);
        if (b->failed)
            return;
        if (!(tag & 0x8000)) {
            if (b->second_pass) {
                PlaceCornerDistanceBoards(b, tag);
                b->at += tag;
                continue;
            }
            b->bend = (int16_t)next(b);
            b->grade = (int16_t)next(b);
            b->hold = 0;
            b->raw = next(b);
            uint16_t last = b->s.surface;
            uint16_t surface = (uint16_t)(((b->raw | 0xc300) ^ 0x3000) & 0xff37);
            b->s.last_surface = last;
            b->s.surface = surface;
            uint16_t hold = surface & last & 0xc00;
            if (hold && !((last ^ surface) & 4))
                b->hold = hold;
            b->first_mask = (uint8_t)last;
            b->next_margins = next(b);
            if (!b->failed)
                ExpandRoadSection(b, tag);
            continue;
        }
        if (tag == 0xffff)
            return;
        int op = (tag >> 8) & 127, at = b->at;
        if (b->second_pass) {
            if ((at += tag & 255) >= b->end_index)
                at -= b->span;
            if (at >= b->end_index) {
                b->failed = true;
                return;
            }
        }
        if (op <= 0)
            DecodeRoadsideObject(b, at);
        else if (op <= 2)
            DecodeSightDistance(b, op, at);
        else if (op <= 4)
            SetRoadOption(b, op);
        else if (op <= 5)
            SetWidthTransition(b);
        else if (op <= 7)
            MarkPitConnection(b, op, at);
        else if (op <= 9)
            DecodePitSidePattern(b, op, at);
        else if (op <= 11)
            DecodeRoadsidePattern(b, op, at);
        else if (op <= 13)
            DecodeEdgeFlagRange(b, op, at);
        else if (op <= 15)
            SetPatternDelayAndDuration(b, op);
        else if (op <= 17)
            DecodeRelativeSightDistance(b, op, at);
        else if (op <= 19)
            DecodeRoadFlagRange(b, op, at);
        else if (op <= 21)
            SetBendPatternDuration(b, op);
        else if (op <= 23)
            SetSectionMarkerIndex(b, op, at);
        else if (op <= 25)
            SetRoadEdgeStyle(b, op);
        else if (op <= 26)
            UpdateCircuitColour(b);
        else if (op <= 30)
            SetRoadMarkerGroup(b, op, at);
        else if (op <= 32)
            SetMarkerPair(b, op, at);
        else if (op <= 36)
            SetPitRoadMarker(b, op, at);
        else if (op <= 37)
            SetSectionMidpointMode(b);
        else if (op <= 39)
            SetStyleRange(b, op, at);
        else if (op <= 40)
            MarkSixRoadUnits(b, at);
        else if (op <= 41)
            SetPitSightDistance(b);
        else if (op <= 42)
            SetCircuitParameters(b);
    }
}
/* $69ba6 ExpandRoadTwoPass. The first pass generates the units, the
   second decorates them from the same stream. */
static bool ExpandRoadTwoPass(Builder *b) {
    const uint8_t *stream = b->cursor;
    b->at = 0;
    b->second_pass = false;
    DecodeRoadStream(b);
    b->end_index = b->span = b->at;
    b->second_pass = true;
    b->cursor = stream;
    b->at = 0;
    if (!b->failed)
        DecodeRoadStream(b);
    return !b->failed && b->at && b->at == b->end_index && b->s.count == b->at;
}

/* Constant tables from the executable: $2231c cosine, $24320 arctangent,
   the random seed at file offset $3e, $6c5a0 patterns, $6c860 styles,
   $6cafc colours and $69f08 distance boards. */
static bool tables(Builder *b, const Contents *game) {
    uint8_t data[8196];
    DriveTables *t = &b->tables;
    if (!read_at(game, 0x2231c, data, sizeof(data)))
        return false;
    for (int i = 0; i < 4098; i++)
        t->cosine[i] = circuit_word(data + 2 * i);
    if (t->cosine[0] != 16384 || t->cosine[2048] != 0 || t->cosine[4096] != -16384)
        return false;
    if (!read_at(game, 0x24320, data, 4098))
        return false;
    for (int i = 0; i <= 2048; i++)
        t->arctan[i] = circuit_word(data + 2 * i);
    if (!read_at(game, 0x3e, b->random, 5) || !longword(b->random))
        return false;
    if (!read_at(game, 0x6c5a0, data, 16 * 44 + 28))
        return false;
    for (int i = 0; i < 16; i++) {
        uint16_t words[22];
        for (int j = 0; j < 22; j++)
            words[j] = word(data + 44 * i + 2 * j);
        if (words[0] != 7 - i % 8 || words[1] != (128u >> (i % 8)))
            return false;
        memcpy(&b->patterns[i], words, sizeof(words));
    }
    for (int i = 0; i < 14; i++)
        b->styles[i] = (uint8_t)(word(data + 704 + i * 2) & 15);
    if (!read_at(game, 0x6cafc, data, 16))
        return false;
    for (int i = 0; i < 16; i++)
        b->c->colours[i] = word(data + (i % 8) * 2);
    return read_at(game, 0x69f08, b->boards, 32);
}

/* $6a8b4 CloseRoadsidePattern. The closing record ends a pattern that the
   record before it continues. */
static void CloseRoadsidePattern(RoadUnit *r, uint8_t m) {
    r->active &= (uint8_t)~m;
    if (r[-1].active & m) {
        r->boundary |= m;
        r->detail |= m;
    } else {
        r->boundary &= (uint8_t)~m;
        r->detail &= (uint8_t)~m;
    }
}
/* $6a90c MergeRoadsideFlags. */
static void MergeRoadsideFlags(RoadUnit *r, uint8_t flags) {
    flags |= 3;
    r->boundary |= flags;
    r->detail |= flags;
    flags &= 63;
    r->change |= flags;
    r->distant |= flags;
    r->options |= flags & 3;
}
/* $6a8d4 JoinRoadsideFlags. */
static void JoinRoadsideFlags(Builder *b) {
    RoadUnit *r = b->previous_unit;
    uint8_t flags = r->active;
    if (flags & 128)
        CloseRoadsidePattern(r, 128);
    if (flags & 64)
        CloseRoadsidePattern(r, 64);
    MergeRoadsideFlags(b->goal, flags);
}
/* $6a92e CalculateRoadClosure. The error between the goal and the closing
   record goes into the step registers. */
static void CalculateRoadClosure(Builder *b) {
    const RoadUnit *goal = b->goal, *end = b->closing;
    b->s.heading = word(goal->heading);
    b->s.pitch = word(goal->pitch);
    UnpackRoadPosition(b, goal);
    if (b->pit) {
        b->s.x += b->lateral[0];
        b->s.z += b->lateral[1];
    }
    int32_t goal_position[3] = {b->s.x, b->s.y, b->s.z};
    b->s.heading = (uint16_t)(b->s.heading - word(end->heading));
    b->s.pitch = (uint16_t)(b->s.pitch - word(end->pitch));
    UnpackRoadPosition(b, end);
    b->delta[0] = goal_position[0] - b->s.x;
    b->delta[1] = goal_position[1] - b->s.y;
    b->delta[2] = goal_position[2] - b->s.z;
}
/* $6a9c4 DistributeRoadClosure. The error is spread with a carry, which
   truncates i * error / count towards zero for the i-th record. */
static void DistributeRoadClosure(Builder *b) {
    int32_t count = (int16_t)b->s.count;
    for (int k = 0; k < 3; k++)
        b->remainder[k] = b->carry[k] = 0;
    for (RoadUnit *r = b->first + 1; r <= b->last; r++) {
        UnpackRoadPosition(b, r);
        int32_t *position[3] = {&b->s.x, &b->s.y, &b->s.z};
        for (int k = 2; k >= 0; k--) {
            int32_t sum = (b->delta[k] < 0 ? -b->delta[k] : b->delta[k]) + b->remainder[k];
            while (sum >= count) {
                sum -= count;
                b->carry[k] += b->delta[k] < 0 ? -1 : 1;
            }
            b->remainder[k] = sum;
            *position[k] += b->carry[k];
        }
        PackRoadPosition(b, r);
    }
}
/* $6aa64 CopyRoadUnit. */
static void CopyRoadUnit(RoadUnit *to, const RoadUnit *from) {
    memcpy(to, from, sizeof *to);
}
/* $6aa58 CopyCircuitEndRecord. */
static void CopyCircuitEndRecord(Builder *b) {
    CopyRoadUnit(b->closing, b->goal);
}
/* $6aaa0 CopyMainRoadSeam. */
static void CopyMainRoadSeam(Builder *b) {
    Circuit *c = b->c;
    CopyRoadUnit(&c->road[c->count - 1], &c->road[0]);
    CopyRoadUnit(&b->before[0], &c->road[c->count - 2]);
}
/* $6aace CopyPitApproachRecord. */
static void CopyPitApproachRecord(Builder *b) {
    Circuit *c = b->c;
    CopyRoadUnit(&b->before[1], c->pit_entry ? &c->road[c->pit_entry - 1] : &b->before[0]);
}
/* $6aaea CopyPitStartRacingLine. */
static void CopyPitStartRacingLine(Circuit *c) {
    const RoadUnit *entry = &c->road[c->pit_entry];
    RoadUnit *pit = &c->pits[0];
    memcpy(pit->heading, entry->heading, 2);
    memcpy(pit->line_offset, entry->line_offset, 2);
    memcpy(pit->line_angle, entry->line_angle, 2);
    memcpy(pit->margins, entry->margins, 2);
}

static void LimitEvenSightDistances(Builder *b);
static void LimitOddSightDistances(Builder *b);
/* $6b68e ExpandForwardSightDistances. Distances of 60 and more spread
   forwards one unit at a time. Forward and reverse visibility share a
   byte, selected by the parity of the road number. */
static void ExpandForwardSightDistances(Builder *b) {
    Circuit *c = b->c;
    int end = c->count - 1, distance = 0;
    for (int n = 0, at = 0; n <= c->count + 256; n++) {
        RoadUnit *r = &c->road[at];
        unsigned d = r->line_offset[0];
        if (!d || d >= 60) {
            if (d >= (unsigned)distance)
                distance = (int)d;
            if (!(r->number[1] & 1) && distance >= r->visibility)
                r->visibility = (uint8_t)distance;
            if (--distance < 0)
                distance = 0;
        }
        if (++at >= end)
            at -= end;
    }
    LimitEvenSightDistances(b);
}
/* $6b6f8 ExpandReverseSightDistances. */
static void ExpandReverseSightDistances(Builder *b) {
    Circuit *c = b->c;
    int end = c->count - 1, distance = 0;
    for (int n = 0, at = 0; n <= c->count + 256; n++) {
        RoadUnit *r = &c->road[at];
        unsigned d = r->line_offset[1];
        if (!d || d >= 60) {
            if (d >= (unsigned)distance)
                distance = (int)d;
            if ((r->number[1] & 1) && distance >= r->visibility)
                r->visibility = (uint8_t)distance;
            if (--distance < 0)
                distance = 0;
        }
        if (--at < 0)
            at += end;
    }
    LimitOddSightDistances(b);
}
/* $6b582 LimitEvenSightDistances. Distances below 60 cap the forward
   visibility of the units leading up to them. */
static void LimitEvenSightDistances(Builder *b) {
    Circuit *c = b->c;
    int end = c->count - 1;
    for (int n = 0, at = 0; n <= c->count + 256; n++) {
        unsigned d = c->road[at].line_offset[0];
        if (d && d < 60)
            for (int i = at; d < 60; d++) {
                RoadUnit *r = &c->road[i];
                if (!(r->number[1] & 1) && d < r->visibility)
                    r->visibility = (uint8_t)d;
                if (--i < 0)
                    i += end;
            }
        if (++at >= end)
            at -= end;
    }
}
/* $6b608 LimitOddSightDistances. */
static void LimitOddSightDistances(Builder *b) {
    Circuit *c = b->c;
    int end = c->count - 1;
    for (int n = 0, at = 0; n <= c->count + 256; n++) {
        unsigned d = c->road[at].line_offset[0];
        if (d && d < 60)
            for (int i = at; d < 60; d++) {
                RoadUnit *r = &c->road[i];
                if ((r->number[1] & 1) && d < r->visibility)
                    r->visibility = (uint8_t)d;
                if (++i >= end)
                    i -= end;
            }
        if (--at < 0)
            at += end;
    }
}
/* $6b762 CountRoadMarginRuns. Run lengths of flagged margins, counted
   backwards into even records and forwards into odd records. */
static void CountRoadMarginRuns(RoadUnit *first, RoadUnit *from) {
    for (int forwards = 0; forwards < 2; forwards++) {
        unsigned run[2] = {0};
        for (RoadUnit *r = forwards ? first : from; r != (forwards ? from : first);
             r += forwards ? 1 : -1)
            for (int k = 0; k < 2; k++) {
                if (!(r->flags & (32 >> k)))
                    run[k] = 0;
                else if (++run[k], (r->number[1] & 1) == forwards)
                    r->margins[k] = (uint8_t)run[k];
            }
    }
}
/* $6b814 MarkStartAndHalfway. $6945c keeps the halfway number. */
static void MarkStartAndHalfway(Circuit *c) {
    RoadUnit *start = c->road, *half = &c->road[(c->count - 1) >> 1];
    for (int i = 0; i < 8; i++) {
        start[i].flags_z |= 1;
        half[i].flags_z |= 1;
        start[i].flags_z |= 2;
    }
}
/* $6b87c MarkCircuitOrigin. */
static void MarkCircuitOrigin(Circuit *c) {
    c->road[0].markers |= 8;
}

/* $255a0 fixed_square_root and $255e8 square_root_64. Match the fixed
   number of iterations and the truncation of both halves. Replacing this
   with sqrt() changes racing line records. */
uint32_t circuit_root(uint64_t x) {
    if (!x)
        return 0;
    int small = x <= UINT32_MAX;
    unsigned bits = small ? 16 : 32, scale = 0;
    while (x < (UINT64_C(1) << (bits * 2 - 2))) {
        x <<= 2;
        scale++;
    }
    x >>= 1;
    uint64_t q = (x >> bits) + (UINT64_C(1) << (bits - 1));
    for (int i = 0; i < (small ? 3 : 5); i++)
        q = (q >> 1) + x / q;
    return (uint32_t)(q >> scale);
}

/* $25674 interpolate_angle. A private copy: the one in powertrain.c is static. */
static int16_t interpolate_angle(const DriveTables *t, int16_t angle) {
    uint16_t a = angle < 0 ? (uint16_t)-angle : (uint16_t)angle;
    int k = a >> 3;
    int16_t difference = (int16_t)(t->cosine[k + 1] - t->cosine[k]);
    return (int16_t)(t->cosine[k] + ((int32_t)difference * (a & 7) >> 3));
}

/* $256a8 interpolate_absolute_angle_fixed. Angles are modulo 65536, the
   result is a signed Q30 value. */
static int32_t interpolate_absolute_angle_fixed(const DriveTables *t, int16_t angle) {
    uint16_t a = angle < 0 ? (uint16_t)-angle : (uint16_t)angle;
    int k = a >> 3, frac = a & 7;
    int32_t value = (int32_t)((uint32_t)(uint16_t)t->cosine[k] << 16);
    return (int32_t)((uint32_t)value + ((uint32_t)(t->cosine[k + 1] - t->cosine[k]) * frac << 13));
}

/* $6baaa ComplementDirectionComponent. The other component of a unit
   vector, with the sign of the plain table value pushed by the caller. */
static int32_t ComplementDirectionComponent(int32_t component, int16_t sign) {
    int64_t square = (INT64_C(1) << 60) - (int64_t)component * component;
    int32_t other = square > 0 ? (int32_t)circuit_root((uint64_t)square) : 0;
    return sign < 0 ? -other : other;
}

/* $6ba04 RacingLineDirection. Interpolate the smaller component and
   derive the larger one from the unit circle to keep long arcs stable. */
static void RacingLineDirection(const DriveTables *t, int16_t angle, int32_t *co, int32_t *si) {
    int16_t complement = (int16_t)(0x4000 - angle);
    int16_t sine = t->cosine[(complement < 0 ? (uint16_t)-complement : (uint16_t)complement) >> 3];
    int16_t cosine = t->cosine[(angle < 0 ? (uint16_t)-angle : (uint16_t)angle) >> 3];
    if ((sine < 0 ? -sine : sine) < 0x2000) {
        *si = interpolate_absolute_angle_fixed(t, complement);
        *co = ComplementDirectionComponent(*si, cosine);
    } else {
        *co = interpolate_absolute_angle_fixed(t, angle);
        *si = ComplementDirectionComponent(*co, sine);
    }
}

/* The planning car of $6be9a: heading $0(a0), offset $a(a0), and the
   workspace words 6959e (lead), 695a0 (radius) and 695a4/695a8. */
typedef struct {
    int x, z, heading, offset, radius;
} Line;
static int road_x(const RoadUnit *r) {
    return circuit_word(r->x) * 8 + (r->fractions & 7);
}
static int road_z(const RoadUnit *r) {
    return circuit_word(r->z) * 8 + (r->fractions >> 4);
}

/* $6bb1a InitialiseRacingLineArc. Locate either a point on the straight
   or the centre of the arc. The 64-bit products are $2543c
   signed_multiply_32x32. */
static void InitialiseRacingLineArc(const DriveTables *t, Line *l, const RoadUnit *r, int lead) {
    int16_t angle = circuit_word(r->heading);
    int dx = l->offset;
    int dz = (int16_t)(dx * circuit_word(r->curvature) >> 14) >> 1;
    int co = interpolate_angle(t, angle);
    int si = interpolate_angle(t, (int16_t)(0x4000 - angle));
    l->x = road_x(r) + (int16_t)((dx * co + dz * si) >> 14);
    l->z = road_z(r) + (int16_t)((dz * co - dx * si) >> 14);
    si = interpolate_angle(t, (int16_t)(0x4000 - l->heading));
    co = interpolate_angle(t, (int16_t)l->heading);
    l->x += (int16_t)(si * lead >> 14);
    l->z += (int16_t)(co * lead >> 14);
    if (l->radius) {
        int radius = l->radius < 0 ? -l->radius : l->radius;
        int32_t c, s;
        RacingLineDirection(t, (int16_t)(l->heading + (l->radius > 0 ? 0x4000 : -0x4000)), &c, &s);
        l->x += (int)((int64_t)radius * s >> 30);
        l->z += (int)((int64_t)radius * c >> 30);
    }
}

/* $6bc86 AdvanceRacingLineArc. Intersect the active line with the next
   road cross-section. $254fe signed_divide_64_by_32 and $255e8
   square_root_64 work on the 64-bit products. */
static bool AdvanceRacingLineArc(const DriveTables *t, Line *l, const RoadUnit *r) {
    int16_t angle =
        (int16_t)(circuit_word(r->heading) - ((circuit_word(r->curvature) >> 1) * 0x517d >> 15));
    int32_t co, si;
    RacingLineDirection(t, angle, &co, &si);
    int64_t x = l->x - road_x(r), z = l->z - road_z(r);
    int lateral = (int)((x * co - z * si) >> 30);
    int along = (int)((z * co + x * si) >> 30);
    if (!l->radius) {
        int16_t difference = (int16_t)(l->heading - angle);
        si = interpolate_absolute_angle_fixed(t, (int16_t)(0x4000 - difference));
        co = interpolate_absolute_angle_fixed(t, difference);
        if (!co)
            return false;
        l->offset = (int16_t)(lateral - (int64_t)along * si / co);
    } else {
        int radius = l->radius < 0 ? -l->radius : l->radius;
        int64_t square = (int64_t)radius * radius - (int64_t)along * along;
        if (square < 0)
            return false;
        int across = (int)circuit_root((uint64_t)square);
        if (l->radius < 0)
            across = -across;
        l->offset = (int16_t)(lateral - across);
        while (radius >= 0x7f00) {
            across >>= 1;
            along >>= 1;
            radius >>= 1;
        }
        l->heading = (int16_t)(velocity_angle(t, (int16_t)across, (int16_t)along) +
                               (l->radius < 0 ? 0x4000 : -0x4000) + angle);
    }
    return true;
}

/* $6be9a DecodeRacingLine. Distance and offset share two words in the
   Amiga workspace. The previous contents are consumed by the visibility
   passes first. */
static bool DecodeRacingLine(Builder *b) {
    Circuit *c = b->c;
    Line line = {0};
    line.heading = circuit_word(c->road[0].heading);
    int at = 0, total = 0;
    while (!b->failed) {
        unsigned length = next(b);
        if (!length)
            return !b->failed;
        if (length & 0x8000)
            line.offset = (int16_t)next(b);
        int lead = (int16_t)next(b);
        uint32_t value = (uint32_t)(int16_t)next(b);
        if (length & 0x4000)
            value = (value << 16) | next(b);
        line.radius = (int32_t)(value << 3);
        if (line.radius > 0x10000000 || line.radius < -0x10000000)
            return false;
        if (line.radius)
            lead = (int16_t)(lead * 4);
        else {
            line.heading = (int16_t)(line.heading + lead);
            lead = 0;
        }
        length &= 0x3fff;
        total += length;
        if (b->failed || !length || total > 2 * c->count)
            return false;
        InitialiseRacingLineArc(&b->tables, &line, &c->road[at], lead);
        for (unsigned i = 0; i < length; i++) {
            RoadUnit *r = &c->road[at];
            put(r->line_angle, line.heading - circuit_word(r->heading));
            put(r->line_offset, line.offset);
            if (++at == c->count - 1)
                at = 0;
            if (!AdvanceRacingLineArc(&b->tables, &line, &c->road[at]))
                return false;
        }
    }
    return false;
}

/* The planning car that $2c7e2 setup_test_car builds in workspace: full
   power, no damage or draft, and neutral $4000 multipliers, so the
   multiplications by $a8, $6e and $be in the routines below are identity. */
typedef struct {
    Circuit *c;
    RoadUnit *road;  /* b.53de or b.2bfa */
    int end;         /* 693ce or 693e2 as an index */
    bool pits;       /* 694a2 */
    int16_t speed;   /* $10(a0) */
    uint16_t grip;   /* 2704c */
    uint16_t factor; /* 26f8e */
    bool failed;
} Planner;
enum { LOAD_BASE = 1254 }; /* $44(a0), copied from 341ea */

/* $2ca3e steering_grip. The tyre load grows with speed squared. */
static void steering_grip(Planner *p, int16_t speed) {
    const Performance *perf = &p->c->performance;
    int16_t square = (int16_t)((int32_t)speed * speed >> 15);
    int16_t load = (int16_t)((int16_t)((int32_t)square * perf->total_lift >> 14) + LOAD_BASE);
    uint32_t dividend = (uint32_t)((int32_t)load << 13);
    uint32_t quotient = dividend / 0x297f;
    int16_t loss = (int16_t)(quotient > 0xffff ? dividend : quotient); /* DIVU overflow */
    if (loss > 0x1333)
        loss = 0x1333;
    p->grip = (uint16_t)(int16_t)(perf->grip - loss);
}

/* $2cb0a CalculateLateralSpeedLimit. */
static int16_t CalculateLateralSpeedLimit(Planner *p, int16_t turn) {
    const Performance *perf = &p->c->performance;
    int16_t magnitude = turn < 0 ? (int16_t)-turn : turn; /* NEG.W */
    uint32_t dividend = (uint32_t)((int32_t)magnitude * 0x6488) << 1;
    if (!p->grip)
        return 0x7700; /* DIVU by zero traps on the Amiga. */
    uint32_t quotient = dividend / p->grip;
    int32_t force = (int16_t)(quotient > 0xffff ? dividend : quotient) * 8;
    quotient = ((uint32_t)(uint16_t)perf->total_lift << 11) / LOAD_BASE;
    if (quotient > 0xffff)
        return 0x7700;
    force -= (int16_t)quotient;
    if (force <= 0)
        return 0x7700;
    uint16_t root = fixed_square_root((uint32_t)force << 10);
    if (!root)
        return 0x7700;
    int32_t limit = 0x2000000 / (int16_t)root;
    if (limit < -32768 || limit > 32767 || limit > 0x7700)
        return 0x7700;
    return (int16_t)limit;
}

/* $2ca8a CalculateCornerSpeed. The grip changes with speed as the wings
   load up, so the first estimate is refined, then subsequent estimates
   average both loads. */
static int16_t CalculateCornerSpeed(Planner *p, int16_t turn) {
    if (!turn)
        return 0x7700;
    p->grip = (uint16_t)p->c->performance.grip;
    int16_t speed = CalculateLateralSpeedLimit(p, turn);
    steering_grip(p, speed);
    speed = CalculateLateralSpeedLimit(p, turn);
    for (int i = 0; i < 8; i++) {
        int16_t last = speed;
        uint16_t grip = p->grip;
        steering_grip(p, speed);
        p->grip = (uint16_t)(p->grip + grip) >> 1;
        speed = CalculateLateralSpeedLimit(p, turn);
        int16_t change = (int16_t)(speed - last);
        if (change < 0)
            change = (int16_t)-change;
        if (change < 0x60)
            break;
    }
    return speed;
}

/* $2bd70 SetLowerSpeedLimit. The low six bits are an index in the bend table. */
static bool SetLowerSpeedLimit(Planner *p, RoadUnit *r) {
    uint16_t limit = (word(r->extra) & 0xffc0) >> 1;
    if ((int16_t)limit <= p->speed)
        return false;
    put(r->extra, (((uint16_t)p->speed << 1) & 0xffc0) | (uint8_t)p->c->bend_count);
    return true;
}

/* $2be94..$2beb6 and $2bf36..$2bf5a. Integrate the change in speed over a
   unit of road. Workspace 34392 holds $2000. */
static int16_t integrate_speed(int16_t change, int16_t speed) {
    int32_t dividend = (int32_t)((uint32_t)(int32_t)change << 17);
    int32_t quotient = dividend / 0x2000;
    if (quotient < -32768 || quotient > 32767)
        quotient = (int16_t)dividend; /* DIVS overflow leaves the dividend */
    uint32_t square = (uint32_t)((int32_t)(int16_t)quotient * 1024) + (uint32_t)((int32_t)speed * speed);
    return (int16_t)fixed_square_root(square);
}

/* $2bdac AdvancePlannedSpeed. */
static void AdvancePlannedSpeed(Planner *p) {
    Performance *perf = &p->c->performance;
    int16_t speed = p->speed, capped = speed > 0x5800 ? 0x5800 : speed;
    uint16_t magnitude = capped < 0 ? (uint16_t)-capped : (uint16_t)capped;
    if (magnitude >> 6 >= 360) {
        p->failed = true;
        return;
    }
    uint16_t sample = perf->acceleration[magnitude >> 6];
    int16_t change = (int16_t)(sample & 0x7fff);
    uint8_t *flags = &perf->flags_bc;
    if (((*flags & 8) != 0) == ((sample & 0x8000) != 0))
        *flags &= ~4;
    else if (!(*flags & 4)) {
        *flags ^= 8;
        *flags |= 4;
        change = 0;
    }
    if (change > 0x6000)
        change = 0x6000;
    int16_t next = (int16_t)(magnitude + change);
    if (next < 0)
        next = 0;
    p->speed = integrate_speed((int16_t)(next - capped), speed);
}

/* $2bed6 ApproachUnderBraking. */
static void ApproachUnderBraking(Planner *p) {
    const Performance *perf = &p->c->performance;
    int16_t speed = p->speed, capped = speed > 0x5800 ? 0x5800 : speed;
    uint16_t magnitude = capped < 0 ? (uint16_t)-capped : (uint16_t)capped;
    if (magnitude >> 6 >= 360) {
        p->failed = true;
        return;
    }
    int16_t sample = perf->braking[magnitude >> 6];
    if (sample < -0x4000)
        sample = -0x4000;
    int16_t next = (int16_t)(capped + sample);
    if (next < 0)
        next = 0;
    int16_t change = (int16_t)((int32_t)(int16_t)(next - capped) * (int16_t)p->factor >> 14);
    p->speed = integrate_speed((int16_t)-change, speed);
}

/* $2beb8 ApproachUnderLightBraking. 26f90 holds $0400. */
static void ApproachUnderLightBraking(Planner *p) {
    uint16_t factor = p->factor;
    p->factor = 0x0400;
    ApproachUnderBraking(p);
    p->factor = factor;
}

static int16_t line_heading(const RoadUnit *r) {
    return (int16_t)(circuit_word(r->line_angle) + circuit_word(r->heading));
}
static int planner_forward(const Planner *p, int at) {
    if (++at < p->end)
        return at;
    return p->pits ? at - 1 : at - p->end;
}
static int planner_back(const Planner *p, int at) {
    if (--at >= 0)
        return at;
    return p->pits ? 0 : at + p->end;
}

/* $2bf5c PlanTargetSpeeds. The main road takes bends from the racing line
   stream. The pit stream has no line commands, so bends come from runs of
   equal heading changes. Each bend runs forward to its exit, then works
   backwards until the approach meets a limit imposed by another bend. */
static bool PlanTargetSpeeds(Circuit *c, bool pits) {
    /* $2c7e2 setup_test_car; 3a804 is saved and cleared. */
    Planner p = {c, pits ? c->pits : c->road, pits ? c->pit_count - 1 : c->count - 1, pits, 0, 0,
                 0x3666, false};
    const uint8_t *line = c->data + c->line_offset; /* 69598, checked by DecodeRacingLine */
    if (!pits) {
        c->bends[0].turn = 0;
        c->bends[0].speed = 0x7700;
        c->bend_count = 0;
    }
    int at = 0;
    for (;;) {
        int start = at; /* 2bb70 */
        int16_t turn = 0;
        unsigned length;
        if (pits) {
            int unit = at + 1, before_end = p.end - 1;
            if (unit >= before_end)
                break;
            length = 2;
            turn = (int16_t)(line_heading(&p.road[unit + 1]) - line_heading(&p.road[unit]));
            while (++unit < before_end &&
                   (int16_t)(line_heading(&p.road[unit + 1]) - line_heading(&p.road[unit])) == turn)
                length++;
            if (turn < 0)
                turn = (int16_t)-turn;
        } else {
            uint16_t tag = word(line);
            line += 2;
            if (!tag)
                break;
            if (tag & 0x8000) {
                tag &= 0x7fff;
                line += 2;
            }
            line += 2;
            int16_t radius = (int16_t)word(line);
            line += 2;
            length = tag & 0x3fff;
            if (tag & 0x4000)
                line += 2;
            else {
                if (radius < 0)
                    radius = (int16_t)-radius;
                uint32_t quotient = radius ? 0x145f30u / (uint16_t)radius : 0x10000;
                if (quotient <= 0xffff) /* DIVU overflow is a straight */
                    turn = (int16_t)quotient;
            }
        }
        if (!length)
            return false;
        if (turn < 60) {
            for (unsigned i = 0; i < length; i++)
                at = planner_forward(&p, at);
            continue;
        }
        if (c->bend_count + 1 >= 64)
            return false; /* $2c30c hangs */
        int bend = ++c->bend_count;
        c->bends[bend].turn = (uint16_t)turn;
        int16_t speed = CalculateCornerSpeed(&p, turn);
        if (speed > 0x4a00)
            speed = 0x4a00;
        c->bends[bend].speed = (uint16_t)speed;
        int16_t gentle = 5; /* 2bb7c */
        int quarter = (int)length / 4, three_quarters = (int)length * 3 / 4;
        p.speed = speed;
        int first = at; /* 2bb74 */
        bool blocked = false;
        for (int left = (int)length - 1; left >= 0; left--) {
            if (!blocked) {
                if (left >= three_quarters)
                    first = at;
                else if (!SetLowerSpeedLimit(&p, &p.road[at]))
                    blocked = true;
                else if (left < quarter)
                    AdvancePlannedSpeed(&p);
            }
            at = planner_forward(&p, at);
        }
        int after = at;
        p.speed = speed;
        at = first;
        if (at != start)
            for (int n = 0;; n++) {
                if (n > 0x10000)
                    return false;
                ApproachUnderLightBraking(&p);
                SetLowerSpeedLimit(&p, &p.road[at]);
                if (at == start)
                    break;
                at = planner_back(&p, at);
            }
        for (int n = 0;; n++) {
            if (n > 0x7fff || p.failed)
                return false; /* the original never stops on a speed that does not rise */
            int16_t change = line_heading(&p.road[at]);
            at = planner_back(&p, at);
            change = (int16_t)(change - line_heading(&p.road[at]));
            if (change < 0)
                change = (int16_t)-change;
            if (change >= 256) {
                gentle++;
                ApproachUnderLightBraking(&p);
            } else if ((int16_t)n >= gentle)
                ApproachUnderBraking(&p);
            else
                ApproachUnderLightBraking(&p);
            if (p.speed < 0x4800)
                p.road[at].flags_z |= 8;
            if (!SetLowerSpeedLimit(&p, &p.road[at]))
                break;
        }
        if (p.failed)
            return false;
        at = after;
    }
    return !p.failed;
}

/* $2bb82 UpdateRoadClearance. How many road units are clear on either side
   of the line? The high bit of flags_x selects the side with more room. */
static void UpdateRoadClearance(Circuit *c, int at, int16_t clear[2]) {
    RoadUnit *r = &c->road[at];
    int16_t x = (int16_t)((circuit_word(r->edge_x) >> 6) + (int8_t)r->verge_x);
    int16_t z = (int16_t)((circuit_word(r->edge_z) >> 6) + (int8_t)r->verge_z);
    uint32_t square = (uint32_t)((int32_t)x * x) + (uint32_t)((int32_t)z * z);
    int16_t room = (int16_t)((uint16_t)(fixed_square_root(square) << 3) - 0x340);
    int16_t line = circuit_word(r->line_offset);
    clear[0] = (int16_t)(line + room) >= 0 ? (int16_t)(clear[0] + 1) : 0;
    clear[1] = (int16_t)(room - line) >= 0 ? (int16_t)(clear[1] + 1) : 0;
    if (clear[0] >= clear[1])
        r->flags_x = (uint8_t)((clear[0] >= 128 ? 127 : clear[0]) | 0x80);
    else
        r->flags_x = (uint8_t)(clear[1] >= 128 ? 127 : clear[1]);
    int16_t magnitude = line < 0 ? (int16_t)-line : line;
    if (magnitude < room)
        return;
    for (int k = 0, j = at; k < 12; k++) {
        c->road[j].flags_z |= r->line_offset[0] & 0x80 ? 0x80 : 0x40;
        j = j ? j - 1 : c->count - 1;
    }
}

/* $2bc68 CalculateRoadClearance. Runs backwards for a lap and 257 units. */
static void CalculateRoadClearance(Circuit *c) {
    int16_t clear[2] = {0, 0}; /* 2bb7e, 2bb80 */
    for (int n = 0, at = 0; n <= c->count - 1 + 256; n++) {
        UpdateRoadClearance(c, at, clear);
        at = at ? at - 1 : c->count - 1;
    }
}

/* $2bca6 MarkOvertakingRestrictions. */
static void MarkOvertakingRestrictions(Circuit *c) {
    uint8_t previous = 0, base = 0;
    for (int n = 0, at = 0; n <= c->count - 1 + 256; n++) {
        RoadUnit *r = &c->road[at];
        uint8_t clear = r->flags_x;
        if (!n || ((clear ^ previous) & 0x80))
            base = (uint8_t)((clear & 0x7f) >> 4);
        previous = clear;
        int16_t speed = (int16_t)(((word(r->extra) & 0xffc0) >> 1) - 0x2000);
        speed = speed > 0x2000 ? 0x2000 : speed < 0 ? 0 : speed;
        speed >>= 10;
        uint16_t curvature = word(r->curvature);
        uint8_t limit;
        if (curvature && ((curvature >> 8) ^ clear) & 0x80) {
            int16_t magnitude = (int16_t)curvature;
            if (magnitude < 0)
                magnitude = (int16_t)-magnitude;
            if (magnitude > 0x800)
                magnitude = 0x800;
            limit = (uint8_t)(14 + ((uint16_t)magnitude >> 6) + speed);
        } else
            limit = (uint8_t)(14 + base + speed);
        if ((int8_t)(clear & 0x7f) < (int8_t)limit)
            r->flags_z |= 4;
        else
            r->flags_z &= ~4;
        if (++at >= c->count)
            at -= c->count;
    }
}

/* $2c314 MergePitExitSpeeds. Take the lower main road limits back along
   the pit lane from the exit until the end of the boxes. */
static void MergePitExitSpeeds(Circuit *c) {
    for (int n = 0, at = c->pit_exit, pit = c->pit_count - 1; n < 61; n++) {
        if (--at < 0)
            at += c->count - 1;
        if (--pit < 0)
            return;
        RoadUnit *r = &c->pits[pit];
        if ((int16_t)(word(r->number) & 0x7ff) < (int16_t)c->box_end ||
            word(c->road[at].extra) >> 6 >= word(r->extra) >> 6)
            return;
        memcpy(r->extra, c->road[at].extra, 2);
    }
}

/* $6aea8 PreparePitStopAngles. Temporary directions through the boxes for
   the speed planner, replaced by $6ae04 ApplyPitStopLine. */
static void PreparePitStopAngles(Circuit *c) {
    static const int16_t angles[12] = {0,     0,     0,      12000,  18000, 24000,
                                       -4000, -8000, -12000, -16000, 0,     0};
    for (int i = 0; i < 12; i++)
        put(c->pits[c->pit_boxes + 23 + i].line_angle, angles[i]);
}

/* $6ab2a ReadCircuitCarSetup. The car setup follows the racing line. */
static void ReadCircuitCarSetup(Builder *b) {
    Circuit *c = b->c;
    for (int i = 0; i < 10; i++)
        c->car_setup[i] = (uint8_t)(*b->cursor++ - (i < 8 ? 0x97 : i == 8 ? 0x34 : 0));
    for (int i = 0; i < 9; i++)
        c->tuning[i] = next(b);
}

/* $6aba0 CalculatePitLateralOffset. The offset of a road of the current
   width from the 640-wide pit lane, mirrored by an options bit. */
static int16_t CalculatePitLateralOffset(Builder *b, const RoadUnit *r, unsigned bit,
                                         int32_t *across, int32_t *along) {
    int16_t offset = (int16_t)(b->s.width - 640);
    if (b->c->options & (1u << bit))
        offset = (int16_t)-offset;
    uint16_t heading = word(r->heading);
    *across = cosine(b, heading) * offset >> 14;
    *along = cosine(b, (uint16_t)(0x4000 - heading)) * offset >> 14;
    return offset;
}
/* $6abfc RestorePitEntryState. The pit lane starts beside the entry record
   with the generator state saved there, and closes beside the exit. */
static void RestorePitEntryState(Builder *b) {
    Circuit *c = b->c;
    const RoadUnit *entry = &c->road[c->pit_entry], *exit = &c->road[c->pit_exit];
    b->s = b->saved;
    memset(&b->saved, 0, sizeof b->saved);
    b->s.x = (int32_t)circuit_word(entry->x) * 8;
    b->s.y = circuit_word(entry->y);
    b->s.z = (int32_t)circuit_word(entry->z) * 8;
    int32_t across, along;
    c->pit_entry_offset = CalculatePitLateralOffset(b, entry, 1, &across, &along);
    b->s.x += across;
    b->s.z -= along;
    b->s.width = (uint16_t)((word(exit->edge_x) & 63) << 5);
    b->exit_offset = CalculatePitLateralOffset(b, exit, 3, &across, &along);
    b->lateral[0] = across;
    b->lateral[1] = -along;
    b->s.width = 640;
    b->s.verge = 720;
    b->s.width_left = 0;
}
/* $6acb8 CalculatePitDistances. The original also keeps road and pit lane
   distances between the connections in $69434..$6944c and $694a0, which
   $6ad48 ConvertPitDistancesToUnits, $6adc8 SetExtendedRoadEnd and $6ade6
   SetExtendedPitEnd turn into runtime workspace. Only the pit record
   beside the exit is needed here. */
static int CalculatePitDistances(const Circuit *c) {
    return c->pit_count - 1 - c->pit_exit;
}

/* $6a12a MarkPitEntryAndExit. Flags the main road beside the pit lane and
   the units where the pit connections are visible. */
static void MarkPitEntryAndExit(Circuit *c) {
    int end = c->count - 1, last = c->pit_count - 1;
    int i = c->pit_entry, stop = c->pit_entry + c->pit_markers[4] + 6;
    do {
        c->road[i].flags |= 1;
        c->road[i].markers |= 1;
    } while (++i < end && i != stop);
    stop = c->pit_exit - (last - c->pit_markers[5] + 6);
    for (i = c->pit_exit; --i >= 0;) {
        c->road[i].flags |= 2;
        c->road[i].markers |= 2;
        if (i == stop)
            break;
    }
    i = c->pit_entry;
    for (int n = 0; n <= c->parameters[0] && n < end; n++) {
        if (--i < 0)
            i += end;
        c->road[i].markers |= 1;
    }
    i = c->pit_exit;
    for (int n = 0; n <= c->parameters[1] && n < end; n++) {
        c->road[i].markers |= 2;
        if (++i >= end)
            i -= end;
    }
    c->pits[last].markers |= 2;
}
/* $6ae04 ApplyPitStopLine. The racing line swings into the boxes using the
   offset and angle pairs at $6ae78 and the bend bits at $6ae72. */
static void ApplyPitStopLine(Circuit *c) {
    static const int16_t lane[12][2] = {{0, 0},       {77, 1638},   {358, 4041},   {845, 5643},
                                        {1567, 6044}, {1940, 1600}, {1940, -1600}, {1567, -6044},
                                        {845, -5643}, {358, -4041}, {77, -1638},   {0, 0}};
    static const uint16_t bends[3] = {0x1000, 0x0b00, 0x0800};
    RoadUnit *pit = &c->pits[c->pit_boxes];
    int sign = c->options & 2 ? -1 : 1;
    for (int i = 0; i < 12; i++) {
        put(pit[23 + i].line_offset, sign * lane[i][0]);
        put(pit[23 + i].line_angle, sign * lane[i][1]);
    }
    int bits = word(pit[27].extra) & 63;
    for (int i = 0; i < 3; i++)
        put(pit[26 + i].extra, bits | bends[i]);
}
/* $6b85c MarkPitStart. */
static void MarkPitStart(Circuit *c) {
    for (int i = 0; i < 6; i++)
        c->pits[c->pit_boxes + i].flags_z |= 3;
}
/* $6b88a MarkPitConnections. */
static void MarkPitConnections(Circuit *c, int origin) {
    c->pits[origin].markers |= 8;
    c->pits[0].markers |= 8;
    c->road[c->pit_entry].markers |= 8;
    c->road[c->pit_exit].markers |= 8;
    c->pits[c->pit_count - 1].markers |= 8;
}
/* $6b92e PlacePitStall. */
static void PlacePitStall(Circuit *c, int stall) {
    RoadUnit *r = &c->pits[c->pit_boxes + 1 + 3 * stall];
    r->object = (uint8_t)(180 + stall);
    r->flags |= 0xc0;
    r->distant |= 0x80;
}
/* $6b918 PlacePitStalls. */
static void PlacePitStalls(Circuit *c) {
    for (int stall = 0; stall < 18; stall++)
        PlacePitStall(c, stall);
}

/* $6b95a ApplyRoadMarkerExceptions. Every 16th record is marked, then the
   byte stream clears marks, moves them, or flags ranges with bit 6. */
static bool ApplyRoadMarkerExceptions(Builder *b) {
    Circuit *c = b->c;
    for (int i = 0; i < c->count - 1; i += 16)
        c->road[i].number[0] |= 128;
    for (;;) {
        if (b->end - b->cursor < 2)
            return false;
        uint8_t code = *b->cursor++;
        if (code == 0xff) {
            b->cursor++;
            return true;
        }
        if (code & 128) {
            unsigned i = code & 127;
            uint8_t n = (uint8_t)(*b->cursor++ - i);
            for (unsigned k = 0; k <= n; k++, i++)
                if (i * 16 < c->count)
                    c->road[i * 16].number[0] |= 64;
            continue;
        }
        unsigned i = code * 16u;
        if (i >= c->count)
            return false;
        c->road[i].number[0] &= 127;
        uint8_t d = *b->cursor++;
        if (!d)
            continue;
        if ((i += d & 127) >= c->count)
            return false;
        c->road[i].number[0] |= d & 128 ? 192 : 128;
    }
}
/* $6b9ea LoadCircuitRemap. The original keeps two copies. */
static void LoadCircuitRemap(Builder *b) {
    memcpy(b->c->remap, b->cursor, 16);
    b->cursor += 16;
}

/* $69748 InitialiseLoadedCircuit. $696ee ClearCircuitWorkspace is covered
   by the zeroed Circuit and Builder. */
static bool InitialiseLoadedCircuit(Builder *b, const uint8_t *header, unsigned race_percent) {
    Circuit *c = b->c;
    if (!RelocateLoadedTrack(c, header))
        return false;
    b->cursor = c->data + c->stream_offset;
    b->end = c->data + c->data_size;
    b->pit_visibility = 90 << 8;
    /* The pattern overrides of the previous circuit are reset. */
    b->patterns[4].delay = 1;
    b->patterns[4].duration[0][1] = 12;
    b->patterns[5].delay = 1;
    b->patterns[5].duration[0][1] = 12;
    for (int i = 10; i < 12; i++)
        b->patterns[i].duration[0][1] = b->patterns[i].duration[2][1] = 16;
    b->edge_style[0] = b->edge_style[1] = 0;
    b->midpoint = false;
    c->parameters[0] = 23;
    c->parameters[1] = 7;
    c->parameters[2] = 0x1a00;
    b->s.heading = next(b);
    b->s.pitch = next(b);
    b->s.x = (int16_t)next(b) * 8;
    b->s.y = (int16_t)next(b);
    b->s.z = (int16_t)next(b) * 8;
    b->s.width = next(b);
    b->s.verge = (uint16_t)(b->s.width + 80);
    ClearSceneryPhases(b);
    c->grid = next(b);
    c->options = next(b);
    b->s.margin_target = next(b);
    b->kerb_count = next(b);
    if (b->kerb_count < 1 || b->kerb_count > 4)
        return false;
    InitialiseKerbColours(b);

    /* The main road. */
    b->pit = false;
    b->road = c->road;
    b->limit = ROAD_LIMIT;
    b->s.active = 3;
    b->s.style = 0x88953daa;
    b->s.tangent = b->s.heading;
    b->s.count = 0;
    if (b->failed || !ExpandRoadTwoPass(b))
        return false;
    c->count = (uint16_t)b->at;
    if (c->count < 16)
        return false;
    b->first = &c->road[0];
    b->last = b->closing = &c->road[c->count - 1];
    b->previous_unit = &c->road[c->count - 2];
    b->goal = &c->road[0];
    CalculateRoadClosure(b);
    DistributeRoadClosure(b);
    CalculateRoadClosure(b);
    JoinRoadsideFlags(b);
    ExpandForwardSightDistances(b);
    ExpandReverseSightDistances(b);
    CountRoadMarginRuns(&c->road[0], &c->road[c->count - 2]);
    MarkStartAndHalfway(c);
    MarkCircuitOrigin(c);
    c->line_offset = (uint16_t)(b->cursor - c->data);
    if (!DecodeRacingLine(b))
        return false;
    if (b->end - b->cursor < 28 || c->pit_entry >= c->count || c->pit_exit >= c->count)
        return false;
    ReadCircuitCarSetup(b);
    /* $6999c..$699b6 sets $74066 to $40 while the alternate engine curve
       samples acceleration and braking. RPM variation advances the
       scenery generator. */
    setup_performance(c->car_setup, c->tuning, 1, b->random, &c->performance, NULL);
    if (!PlanTargetSpeeds(c, false))
        return false;
    CalculateRoadClearance(c);
    MarkOvertakingRestrictions(c);
    CopyMainRoadSeam(b);
    c->pit_offset = (uint16_t)(b->cursor - c->data);

    /* The pit lane. */
    ClearSceneryPhases(b);
    b->pit = true;
    RestorePitEntryState(b);
    b->number_base = b->s.count;
    b->road = c->pits;
    b->limit = 220;
    b->s.count = 0;
    if (!ExpandRoadTwoPass(b))
        return false;
    c->pit_count = (uint16_t)b->at;
    if (c->pit_count < 16 || c->pit_count > 220)
        return false;
    int last = c->pit_count - 1;
    b->first = &c->pits[0];
    b->last = b->closing = &c->pits[last];
    b->previous_unit = &c->pits[last - 1];
    b->goal = &c->road[c->pit_exit];
    CalculateRoadClosure(b);
    DistributeRoadClosure(b);
    CalculateRoadClosure(b);
    CopyCircuitEndRecord(b);
    b->goal = &c->pits[last];
    JoinRoadsideFlags(b);
    int origin = CalculatePitDistances(c);
    if (origin < 0 || origin >= last || c->pit_boxes + 52 >= last ||
        c->pit_entry >= c->count - 1)
        return false;
    MergeRoadsideFlags(&c->pits[origin], 0);
    MarkPitEntryAndExit(c);
    PreparePitStopAngles(c);
    if (!PlanTargetSpeeds(c, true))
        return false;
    MergePitExitSpeeds(c);
    ApplyPitStopLine(c);
    CountRoadMarginRuns(&c->pits[0], &c->pits[last - 1]);
    MarkPitStart(c);
    MarkPitConnections(c, origin);
    CopyPitApproachRecord(b);
    CopyPitStartRacingLine(c);
    /* $6b8c8 CalculatePitDistanceScale and $694c2 (options bit 1) are
       runtime workspace. */
    PlacePitStalls(c);
    if (!ApplyRoadMarkerExceptions(b) || b->end - b->cursor != 28)
        return false;
    LoadCircuitRemap(b);

    /* $69b24..$69b74. Race length and per-circuit scaling. $69b94
       ClearCircuitLongTable clears runtime workspace. */
    const uint8_t *p = b->end - 12;
    if (b->cursor > p)
        return false;
    c->first_word = word(p);
    c->setting = longword(p + 2);
    c->laps = word(p + 6);
    c->scaled_value = (uint16_t)(word(p + 8) * race_percent / 100);
    c->final_word = word(p + 10);
    unsigned divisor = (unsigned)c->laps * (c->count - 1) >> 2;
    if (divisor < 12000)
        divisor = 12000;
    if (divisor > 65535)
        return false;
    c->race_factor = (uint16_t)(0x10000000u / divisor);
    return true;
}

bool circuit_load(Circuit *c, const char *game_file, const char *track_file,
                  unsigned race_percent) {
    if (!c || !game_file || !track_file || race_percent > 100)
        return false;
    Builder b = {0};
    memset(c, 0, sizeof(*c));
    c->marker_side[0] = c->marker_side[1] = -32;
    c->marker_width[0] = c->marker_width[1] = 64;
    b.c = c;
    Contents file = {0};
    file.bytes = read_data_file(game_file, &file.size);
    if (!file.bytes)
        return false;
    bool ok = tables(&b, &file);
    free(file.bytes);
    if (!ok)
        return false;
    /* The track is a header at $a00, the data and a four byte checksum. */
    uint8_t header[16];
    file.bytes = read_data_file(track_file, &file.size);
    if (!file.bytes)
        return false;
    ok = read_at(&file, 0xa00, header, sizeof(header));
    if (ok) {
        c->data_size = word(header + 8);
        ok = c->data_size >= 30 && c->data_size < TRACK_DATA_LIMIT && !(c->data_size & 1) &&
             file.size == 0xa10 + (size_t)c->data_size + 4 &&
             read_at(&file, 0xa10, c->data, c->data_size);
    }
    free(file.bytes);
    return ok && InitialiseLoadedCircuit(&b, header, race_percent);
}
