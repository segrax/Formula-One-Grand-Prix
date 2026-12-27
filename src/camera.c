/* Amiga disk 2, f1gp. Addresses in comments are file offsets. */
#include "launcher.h"
#include "race/contact.h"
#include <stdlib.h>

/* $3bfc2 and $3c2be select a car by road order,
   independently of the timing table and of the driver receiving input. */
static void activate_view(GrandPrix *gp, int slot, unsigned mode, uint32_t elapsed) {
    Session *s = &gp->session;
    Broadcast *b = &gp->broadcast;
    if (s->cars[slot].car.direction & 0x60)
        mode = COCKPIT_VIEW;
    if (b->mode != mode)
        b->aligned = false;
    b->fixed = false;
    b->mode = mode;
    b->placed = false;
    /* $3c438..$3c48c. A camera change clears the displayed stop
       watch, cancels the time hold and restarts only the new engine. */
    gp->service[slot].stop_time = 0;
    gp->turns.pit_clock = false;
    /* $3c48c calls $7392c even when the camera mode is unchanged.
       A new cockpit must never inherit the previous crew or signs. */
    gp->scenery.crew_offset = 0;
    gp->signs = (PitSigns){.angle = INT16_MIN, .travel = INT16_MIN};
    if (s->phase == 1)
        s->monitor_angle = 0x8000;
    gp->cockpit.lap_display.until = 0;
    gp->cockpit.redraw = 0xc0; /* $3c52e and $3c56a */
    gp->cockpit.speed_delay = 0;
    gp->cockpit.tachometer_active = false;
    /* $3c480 stops DMA even when the user has muted the mixer. */
    set_race_pause(&gp->sound, true, NULL);
    set_race_pause(&gp->sound, false, &s->cars[slot].car);
    gp->turns.view_until = elapsed + 3500;
}

static bool change_view(GrandPrix *gp, ViewChoice choice, uint32_t elapsed) {
    Session *s = &gp->session;
    Broadcast *b = &gp->broadcast;
    int slot = viewed_driver(gp);
    unsigned mode = b->mode;
    if (choice == CAR_AHEAD || choice == CAR_BEHIND) {
        int pos = 0;
        while (pos < STARTERS && s->car_order[pos] != slot)
            ++pos;
        if (pos == STARTERS)
            return false;
        /* $3c3fa. Exhausting the list rejects the request. */
        int i;
        for (i = 0; i < STARTERS; ++i) {
            pos = (pos + (choice == CAR_AHEAD ? STARTERS - 1 : 1)) % STARTERS;
            int next = s->car_order[pos];
            const RaceCar *car = &s->cars[next].car;
            if (!(car->status & 0xa0) && !(car->flags_bc & 32)) {
                slot = next;
                break;
            }
        }
        if (i == STARTERS)
            return false;
        b->watch = slot + 1;
    } else if (choice == PLAYER_VIEW) {
        if (s->player < 0)
            return false;
        b->watch = 0;
        slot = s->player;
        if (viewed_driver(gp) != slot)
            b->watch = slot + 1;
    } else {
        /* $3c2f6..$3c392. An unavailable camera leaves the old view,
           stopwatch and displayed messages untouched. */
        const RaceCar *car = &s->cars[slot].car;
        if (choice == COCKPIT_VIEW ? (car->status & 32) : (car->direction & 0x60))
            return false;
        mode = choice;
    }
    activate_view(gp, slot, mode, elapsed);
    return true;
}

/* A direct redraw has no intervening simulation pass to position
   the pit signs. In the frame loop this happens after $3c1c0. */
bool select_view(GrandPrix *gp, ViewChoice choice) {
    Session *s = &gp->session;
    if (!change_view(gp, choice, s->elapsed))
        return false;
    int slot = viewed_driver(gp);
    if (!gp->broadcast.mode && (s->cars[slot].car.engine & 64)) {
        /* $73bca and $73c8c resume at the held pose on first paint. */
        const uint8_t *program = gp->sound.program;
        advance_pit_signs(&gp->signs, &s->cars[slot].car, program, gp->eye.motion);
        advance_pit_monitor(s, slot, program);
    }
    return true;
}

/* $3c006..$3c1ba collects the down edges before calling $3c2be once.
   A rejected higher-priority key consumes the entire request. */
bool camera_input(GrandPrix *gp, uint32_t elapsed) {
    unsigned keys = gp->camera_keys;
    gp->camera_keys = 0;
    if (!keys)
        return false;
    ViewChoice choice = keys & 0x10 ? COCKPIT_VIEW
                      : keys & 0x08 ? PLAYER_VIEW
                      : keys & 0x20 ? TRACKSIDE_VIEW
                      : keys & 0x04 ? CHASE_VIEW
                      : keys & 0x02 ? FRONT_VIEW
                      : keys & 0x80 ? CAR_AHEAD : CAR_BEHIND;
    return change_view(gp, choice, elapsed);
}

/* $3c1c0..$3c2a2. Follow a retiring car from behind until it is
   parked. A retired car on the pit road loses the camera immediately. */
void update_camera_target(GrandPrix *gp, uint32_t elapsed) {
    const RaceCar *car = &gp->session.cars[viewed_driver(gp)].car;
    Broadcast *b = &gp->broadcast;
    if (b->fixed || (car->status & 128) ||
        ((car->status & 32) && ((car->direction & 0x60) || (car->status & 64)))) {
        /* $3c1da..$3c216. Retry the field each frame, but initialise
           the empty stand only once while no car can be followed. */
        if (change_view(gp, CAR_BEHIND, elapsed) || b->fixed)
            return;
        gp->pit_view = false;
        b->mode = TRACKSIDE_VIEW;
        b->fixed = true;
        gp->service[viewed_driver(gp)].stop_time = 0;
        gp->turns.pit_clock = false;
        gp->cockpit.lap_display.until = 0;
        gp->session.monitor_angle = 0x8000;
        b->aligned = b->placed = false;
        gp->scenery.crew_offset = 0;
        gp->signs = (PitSigns){.angle = INT16_MIN, .travel = INT16_MIN};
        set_race_pause(&gp->sound, true, NULL);
        set_race_pause(&gp->sound, false, NULL);
    } else if (car->status & 32) {
        if (b->mode == COCKPIT_VIEW)
            change_view(gp, CHASE_VIEW, elapsed);
    } else if ((car->direction & 0x60) && gp->broadcast.mode != COCKPIT_VIEW)
        change_view(gp, COCKPIT_VIEW, elapsed);
}

/* $3bfc2. These are three separate requests. A key may change
   the view selected by the stand or a driver handover in this pass. */
void dispatch_views(GrandPrix *gp, uint32_t elapsed, bool handover, bool retirement) {
    if (gp->stand_advance) {
        gp->stand_advance = false;
        change_view(gp, CAR_AHEAD, elapsed);
    }
    Broadcast *b = &gp->broadcast;
    if (handover || retirement) {
        b->watch = 0;
        b->queued_car = (uint8_t)(viewed_driver(gp) + 1);
        b->queued_mode = retirement ? TRACKSIDE_VIEW : COCKPIT_VIEW;
    }
    if (b->queued_car) {
        /* $3bfd2 overwrites the subject and mode before $3c2be.
           With no key bits set, $3c408 accepts even a retired driver
           and redirects external views on pit road to the cockpit. */
        int slot = b->queued_car - 1;
        if (viewed_driver(gp) != slot)
            b->watch = b->queued_car;
        b->mode = b->queued_mode;
        activate_view(gp, slot, b->mode, elapsed);
        b->queued_car = 0;
    }
    camera_input(gp, elapsed);
    update_camera_target(gp, elapsed);
}

static int camera_cosine(const DriveTables *t, int angle) {
    return t->cosine[abs((int16_t)angle) >> 3];
}

/* $398d6, $39938. Follow the car's direction of travel. The camera
   lags behind at speed and keeps its bearing when the car stops. */
static void follow_car(GrandPrix *gp, const SessionCar *v, const uint8_t *p) {
    Broadcast *b = &gp->broadcast;
    const RaceCar *car = &v->car;
    SessionCar *eye = &b->eye;
    if (!b->aligned) {
        b->heading = car->course;
        if (gp->session.player != viewed_driver(gp))
            b->heading = car->heading + ((race_random(gp->sound.effects) & 128) ? -0x6000 : 0x6000);
        b->aligned = true;
    }
    if (car->speed >= circuit_word(p + 0x34)) {
        int limit = (circuit_word(p + 0x3a980) * circuit_word(p + 0x34394)) >> 16;
        int delta = (int16_t)(car->course - b->heading);
        /* $399a8. NEG.W leaves a half-turn negative, so the signed
           comparison takes the full turn instead of limiting it. */
        int step = delta;
        if (delta != INT16_MIN)
            step = delta < -limit ? -limit : delta > limit ? limit : delta;
        b->heading = (uint16_t)(b->heading + step);
    }
    int angle = b->heading + (b->mode == FRONT_VIEW ? 0x8000 : 0);
    int offset = circuit_word(p + 0x3a938);
    eye->unit = v->unit;
    eye->car.x = car->x + ((offset * camera_cosine(&gp->tables, 0x4000 - angle)) >> 6);
    eye->car.z = car->z + ((offset * camera_cosine(&gp->tables, angle)) >> 6);
    locate_car(eye, &gp->circuit, &gp->tables);
}

/* $39a68. Snap to a 16-section boundary then seek the next wall
   marked for a television camera. */
static bool place_trackside(Broadcast *b, const Circuit *c, unsigned unit) {
    int length = c->count - 1;
    int lead = b->range >> 7;
    int index = ((int)unit + (b->speed < 0 ? -lead : lead) + length) % length;
    if (b->fixed)
        index = (16 + 20) % length; /* $8001 selects block one, looking 20 units ahead */
    index -= circuit_word(c->road[index].number) & 15;
    if (!b->fixed && b->speed < 0)
        index += 16;
    index = (index + length) % length;
    for (int i = 0; i < length; ++i, index = (index + 1) % length) {
        const RoadUnit *r = &c->road[index];
        if (!(r->number[0] & 128))
            continue;
        unsigned right = (circuit_word(r->curvature) < 0) ^ !!(r->number[0] & 64);
        int16_t x, z;
        view_trackside_wall(c, index, right, &x, &z);
        b->eye.unit = (uint16_t)index;
        b->eye.car.x = x * 2048;
        b->eye.car.z = z * 2048;
        b->distance = 32767;
        b->placed = true;
        return true;
    }
    return false;
}

/* $39810, $39bfc and $39cea. Turn the camera towards the selected
   car, then release the stand when it passes out of range. */
bool external_camera(GrandPrix *gp, const SessionCar *v, const uint8_t *p) {
    Broadcast *b = &gp->broadcast;
    SessionCar *eye = &b->eye;
    if (!b->mode)
        return false;
    if (!b->fixed && (v->pit_lane || (v->car.direction & 0x60))) {
        b->mode = COCKPIT_VIEW;
        return false;
    }
    eye->car.transmission = 1;
    if (b->mode == TRACKSIDE_VIEW) {
        if (!b->placed && !place_trackside(b, &gp->circuit, v->unit))
            return false;
        const RoadUnit *road = gp->circuit.road;
        road_position(eye, road + eye->unit, &gp->tables);
        if (!b->fixed) {
            int delta = v->car.course - circuit_word(road[v->unit].heading);
            int speed = v->car.speed * camera_cosine(&gp->tables, delta) >> 14;
            b->speed = speed * circuit_word(p + 0x3a926) >> 14;
            b->range = abs(b->speed) < 1024 ? 1024 : abs(b->speed);
        }
    } else
        follow_car(gp, v, p);
    int16_t dx = (int16_t)((v->car.x - eye->car.x) >> 11);
    int16_t dz = (int16_t)((v->car.z - eye->car.z) >> 11);
    if (b->fixed) {
        /* $39c9a aims at the centre of unit 16, even on a bend. */
        const RoadUnit *target = gp->circuit.road + 16;
        dx = (int16_t)(circuit_word(target->x) - (eye->car.x >> 11));
        dz = (int16_t)(circuit_word(target->z) - (eye->car.z >> 11));
    }
    eye->car.heading = velocity_angle(&gp->tables, dx, dz);
    const RoadUnit *r = gp->circuit.road + eye->unit;
    int h = circuit_word(r->y);
    eye->elevation = (int16_t)(h + (((circuit_word(r[1].y) - h) * eye->fraction) >> 14));
    /* $39bf4 sets trackside pitch while the freshly placed camera
       still has heading zero. Follow views turn before setting pitch. */
    int angle = (b->mode == TRACKSIDE_VIEW ? 0 : eye->car.heading) - circuit_word(r->heading);
    eye->pitch = (int16_t)(circuit_word(r->pitch) * camera_cosine(&gp->tables, angle) >> 14);
    if (b->mode == TRACKSIDE_VIEW) {
        if (b->fixed) {
            contact_progress(eye, &gp->session, &gp->circuit);
            return true;
        }
        int d = fixed_square_root((uint32_t)(dx * dx) + (uint32_t)(dz * dz));
        if (d > b->distance && d >= b->range)
            b->placed = false;
        b->distance = d;
        contact_progress(eye, &gp->session, &gp->circuit);
    }
    return true;
}
