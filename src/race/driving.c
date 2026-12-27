/* Each original routine is one function here, named from the IDA
   database. Where an IDA name is already taken by the public interface,
   the comment gives the original name. */
#include "driving.h"
#include "pit.h"
#include "sound.h"
#include "../circuits/view.h"
#include <stdlib.h>
#include <string.h>

/* $2b9fa update_section_fraction. Reached by falling through from $2b986.
   On entry +0c holds the distance along the section's axis. */
static void update_section_fraction(SessionCar *driver, const RoadUnit *r) {
    int curve = driver->lateral * circuit_word(r->curvature);
    driver->distance = (int16_t)(driver->distance + (curve >> 15));
    int16_t length = (int16_t)(1024 - (curve >> 14));
    if (length < 16)
        length = 16;
    int fraction = (int16_t)(driver->distance - 1024) * 16384 / length;
    if (fraction < INT16_MIN || fraction > INT16_MAX)
        fraction = 0;
    driver->fraction = (int16_t)(fraction + 16384);
    driver->width = (circuit_word(r->edge_x) & 63) * 32 - 256;
}

/* $2b986 road_position. The course coordinates wrap at 16 bits. The car
   carries another eleven low bits per coordinate until the road lookup.
   This port keeps one distance field: the projected distance replaces
   the axial one at $2b9fa. */
static void project_road_position(SessionCar *driver, const RoadUnit *r,
                                  const DriveTables *tables) {
    int16_t dx = (int16_t)(((driver->car.x >> 11) - circuit_word(r->x)) * 8);
    int16_t dz = (int16_t)(((driver->car.z >> 11) - circuit_word(r->z)) * 8);
    int16_t heading = circuit_word(r->heading);
    int co = tables->cosine[abs(heading) >> 3];
    int si = tables->cosine[abs((int16_t)(16384 - heading)) >> 3];
    driver->lateral = (int16_t)((dx * co - dz * si) >> 14);
    driver->distance = (int16_t)((dx * si + dz * co) >> 14);
    update_section_fraction(driver, r);
}

/* $2ba6e interpolate_line_offset. $2ba98 interpolate_selected_line_offset
   is the same with the record in A1, modelled by shift_line. */
static void interpolate_line_offset(SessionCar *driver, const RoadUnit *r) {
    int16_t start = circuit_word(r->line_offset);
    int16_t change = circuit_word(r[1].line_offset) - start;
    driver->line_offset = (driver->flags & 16) ? 0 : start + ((change * driver->fraction) >> 14);
}

/* The $2b986, $2ba6e pair that the callers make. */
void road_position(SessionCar *driver, const RoadUnit *r, const DriveTables *tables) {
    project_road_position(driver, r, tables);
    interpolate_line_offset(driver, r);
}

/* $34a70 surface_at. The two kerb flags apply to different sides of the
   road. */
static unsigned surface_at(const SessionCar *driver, const RoadUnit *r, int16_t offset,
                           const uint8_t *program, unsigned options) {
    int edge = driver->width + 336;
    if (offset < edge)
        return 0;
    if (r->active & (driver->lateral < 0 ? 8 : 4)) {
        if (offset < edge + 32)
            return 0;
        if (offset < edge + (edge >> 2) + 80)
            return (r->flags & 4) ? 1 : 2;
    }
    if ((options & 0x8000) || (driver->car.direction & 32) || driver->pit_surface ||
        (program[0x3a72a] & 128))
        return 0;
    return 3;
}

/* $34b3c surface_impulse. Returns D5. */
static int16_t surface_impulse(DriveFrame *f, const uint8_t *program) {
    unsigned pair = (f->surface[0] & 3) * 4 + (f->surface[1] & 3);
    f->road_height = circuit_word(program + 0x34b1c + 2 * pair);
    int16_t impulse = circuit_word(program + 0x34afc + 2 * pair);
    if (impulse < 0)
        impulse = ((impulse & 32767) * race_random(f->random)) >> 8;
    return impulse;
}

/* $34b7a update_kerb_bounce. Launch from a kerb or settle in two half
   steps. */
static void update_kerb_bounce(SessionCar *driver, const RoadUnit *r, const DriveTables *tables,
                               DriveFrame *f, const uint8_t *program) {
    RaceCar *car = &driver->car;
    if (!car->height) {
        if (!f->surface[0] && !f->surface[1])
            return;
        if ((car->engine & 64) || (car->status & 8))
            return;
        int16_t impulse = surface_impulse(f, program);
        int16_t speed = car->speed;
        if (f->surface[0] == 2 || f->surface[1] == 2) {
            int angle = abs((int16_t)(car->course - circuit_word(r->heading)));
            if (angle >= 16384)
                angle = 32768 - angle;
            speed = (speed * tables->cosine[(16384 - angle) >> 3]) >> 14;
        }
        if (speed >= circuit_word(program + 0x34470))
            speed = (speed >> 1) + circuit_word(program + 0x3446e);
        car->pitch = (impulse * speed) >> 14;
        car->height = (car->pitch * f->timestep) >> 16;
        return;
    }
    if ((car->engine & 64) || (car->status & 8))
        return;
    surface_impulse(f, program);
    int step = (uint16_t)f->timestep >> 1;
    for (int i = 0; i < 2; i++) {
        car->pitch -= (2048 * step) >> 16;
        car->height += (car->pitch * step) >> 16;
        if (car->height <= f->road_height) {
            car->pitch = (int16_t)-car->pitch >> 1;
            int rebound = (int16_t)(f->road_height - car->height) >> 1;
            if (rebound < 8 && abs(car->pitch) < 96) {
                car->pitch = 0;
                car->height = f->road_height;
                break;
            }
            car->height = (int16_t)(f->road_height + rebound);
        }
    }
}

/* $34a30 tyre_surface. The options word is $693cc, or the circuit's copy. */
void tyre_surface_on_track(SessionCar *driver, const RoadUnit *r, const DriveTables *tables,
                           DriveFrame *f, const uint8_t *program, unsigned options) {
    int16_t side = (int16_t)(abs(driver->lateral));
    if (side >= driver->width) {
        f->surface[0] = (uint8_t)(surface_at(driver, r, side - 356, program, options));
        f->surface[1] = (uint8_t)(surface_at(driver, r, side + 156, program, options));
    }
    update_kerb_bounce(driver, r, tables, f, program);
}

void tyre_surface(SessionCar *driver, const RoadUnit *r, const DriveTables *tables, DriveFrame *f,
                  const uint8_t *program) {
    tyre_surface_on_track(driver, r, tables, f, program, (uint16_t)circuit_word(program + 0x693cc));
}

/* $2654a. The plane test used by $26432 locate_car_road_unit. */
int plane_distance(const RaceCar *car, const RoadUnit *r) {
    int16_t dx = (int16_t)((car->x >> 11) - circuit_word(r->x));
    int16_t dz = (int16_t)((car->z >> 11) - circuit_word(r->z));
    return dx * (circuit_word(r->edge_z) >> 6) + dz * (circuit_word(r->edge_x) >> 6);
}

/* $26422, $26432 and the following $2b986, $2ba6e. Search from the
   current road plane, not from the geometrically nearest point (which
   may be on the other side of a bridge). The original walks record
   pointers through the wrap routines $267c6 and $26806. This port walks
   indices instead. */
void locate_car(SessionCar *v, const Circuit *track, const DriveTables *tables) {
    int n = (v->pit_lane ? track->pit_count : track->count) - 1, i = v->unit;
    const RoadUnit *road = v->pit_lane ? track->pits : track->road;
    if (plane_distance(&v->car, road + i) >= 0) {
        for (int j = 0; j < n; ++j) {
            if (v->pit_lane && i + 1 == n) {
                /* 267d8. The end of the pit stream links to the exit. */
                if (plane_distance(&v->car, road + n) >= 0) {
                    v->pit_lane = 0;
                    v->unit = track->pit_exit;
                    v->car.direction &= (uint8_t)~0x20;
                    v->car.shift_phase = 0;
                    v->flags &= (uint8_t)~16;
                    locate_car(v, track, tables);
                    return;
                }
                break;
            }
            int next = i + 1 == n ? 0 : i + 1;
            if (plane_distance(&v->car, road + next) < 0)
                break;
            i = next;
        }
    } else {
        for (int j = 0; j < n; ++j) {
            if (v->pit_lane && !i) {
                /* $2681e. A driver reversing across the pit entrance
                   can project the far steering probe onto the main road. */
                v->pit_lane = 0;
                v->car.direction &= (uint8_t)~32;
                v->flags &= (uint8_t)~16;
                road = track->road;
                n = track->count - 1;
                i = track->pit_entry;
            }
            i = i ? i - 1 : n - 1;
            if (plane_distance(&v->car, road + i) >= 0)
                break;
        }
    }
    v->unit = (uint16_t)i;
    road_position(v, road + i, tables);
    /* $2ada4 can park a car between half steps. Leave +04 and +08
       unchanged until the completed movement pass calls $2bac2. */
}

/* $2bac2 update_car_elevation_and_pitch. Absolute car records cache the
   height including suspension travel. Project the slope along the car's
   heading after wall contact. */
void update_car_elevation_and_pitch(SessionCar *v, const RoadUnit *r, const DriveTables *tables) {
    int y = circuit_word(r->y);
    int16_t rise = (int16_t)(circuit_word(r[1].y) - y);
    int angle = abs((int16_t)(v->car.heading - circuit_word(r->heading)));
    v->elevation = (int16_t)(y + ((rise * v->fraction) >> 14) + v->car.height);
    v->pitch = (int16_t)((circuit_word(r->pitch) * tables->cosine[angle >> 3]) >> 14);
}

/* $34fcc..$35032, the body shared by $34f4c weight_probe_line and
   $34f84 weight_car_line. Both entries clear bit 3 at +23 first. */
int weight_line(SessionCar *v, int line, int edge) {
    v->car.direction &= (uint8_t)~8;
    if (v->lateral < line) {
        v->car.direction |= 8;
        edge = -edge;
    }
    int16_t a = (int16_t)(v->lateral - edge), b = (int16_t)(line - edge);
    int q = b ? a * 16384 / b : a < 0 ? -16384 : 16384;
    /* $3500e. NEG.W leaves -32768 negative, so the signed comparison
       skips the clamp for this exact DIVS result. */
    if (q < -16384 && q != INT16_MIN)
        q = -16384;
    v->line_weight = (int16_t)(q > 16384 ? 16384 : q);
    return edge;
}

/* $34f4c weight_probe_line. The grid-lane average at $34f54 reads +b3 of
   the scratch record, which this port does not model; the probes are
   weighted against their own line as before. */
static void weight_probe_line(SessionCar *v) {
    weight_line(v, v->line_offset, v->width);
}

/* $34f84 weight_car_line. The two grid lanes have separate references
   until the traffic pass clears bit six of the drive flags. */
static void weight_car_line(SessionCar *v) {
    int line = v->line_offset;
    if (v->car.drive_flags & 64)
        line = (line + (v->car.drive_flags & 16 ? -v->width : v->width)) >> 1;
    int edge = abs(line) + 512;
    weight_line(v, line, edge > v->width ? edge : v->width);
}

/* $34ea8 restore_line_position. Place the probe at its weighted distance
   from the racing line. The grid-lane average at $34eac is not modelled,
   as in weight_probe_line. */
static void restore_line_position(SessionCar *v) {
    int edge = (v->car.direction & 8) ? -v->width : v->width;
    v->lateral = (int16_t)(edge + (((v->line_offset - edge) * v->line_weight) >> 14));
}

/* $2ac0e set_probe_route_flags with $288e4 and $2ba98. Shift only the line
   reference, keeping the section and interpolating fraction of the actual
   projected position. */
static void shift_line(SessionCar *v, const Circuit *c, int line_shift) {
    if (v->pit_lane && !(c->pits[v->unit].flags & 3))
        v->line_offset = 0;
    else if (line_shift) {
        int count = (v->pit_lane ? c->pit_count : c->count) - 1;
        int index = v->unit + line_shift;
        if (!v->pit_lane)
            index = (index % count + count) % count;
        if (index >= 0 && index < count) {
            const RoadUnit *path = (v->pit_lane ? c->pits : c->road) + index;
            int line = circuit_word(path->line_offset);
            int delta = circuit_word(path[1].line_offset) - line;
            v->line_offset = (int16_t)(line + ((delta * v->fraction) >> 14));
        }
    }
}

/* $351b2 advance_probe. Scratch cars advance on the current heading. */
static void advance_probe(SessionCar *v, int distance, int line_shift, const DriveFrame *f,
                          const Circuit *c, const DriveTables *tables) {
    v->car.x = (int32_t)((uint32_t)v->car.x + ((distance * f->sine) >> 6));
    v->car.z = (int32_t)((uint32_t)v->car.z + ((distance * f->cosine) >> 6));
    /* $351cc. The steering probes can follow the pit road before
       the car itself has crossed the merge. */
    bool pit = (v->car.direction & 64) != 0;
    if (pit != !!v->pit_lane && c->pit_count > 1) {
        int unit = alternate_road_unit(c, v);
        if (unit >= 0 && unit < (pit ? c->pit_count : c->count) - 1) {
            v->unit = (uint16_t)unit;
            v->pit_lane = (uint8_t)pit;
        }
    }
    locate_car(v, c, tables);
    shift_line(v, c, line_shift);
}

/* $35230 near_road_probe. The scratch car at BSS 1a16 starts from the
   car's position. */
static void near_road_probe(const SessionCar *v, SessionCar *near_car, SteeringState *s,
                            int line_shift, const DriveFrame *f, const Circuit *c,
                            const DriveTables *tables, const uint8_t *program) {
    *near_car = *v;
    near_car->flags = 0;
    advance_probe(near_car, circuit_word(program + 0x341e6), line_shift, f, c, tables);
    weight_probe_line(near_car);
    s->near_x = near_car->car.x;
    s->near_z = near_car->car.z;
}

/* $35104 copy_probe_weight. Pit guidance and the near probe in the pits
   both override the car's usual distance from the racing line. Returns the
   offset at $3a90a. */
static int copy_probe_weight(SessionCar *near_car, SessionCar *far_car, bool centre, int offset,
                             const Circuit *c) {
    if (centre || near_car->pit_lane)
        near_car->line_weight = 16384;
    far_car->line_weight = near_car->line_weight;
    /* $35156..$351a4. Across a pit junction, project the near point
       onto its line, then rebase it on the far road's centre. */
    if (near_car->pit_lane != far_car->pit_lane) {
        restore_line_position(near_car);
        int shift = far_car->pit_lane ? 384 - near_car->width : far_car->width - 384;
        far_car->lateral = (int16_t)(near_car->lateral + ((c->options & 2) ? -shift : shift));
        weight_probe_line(far_car);
        offset = 8192;
    }
    return offset;
}

/* $35060 limit_probe_crossing */
static void limit_probe_crossing(SessionCar *far_car, const RoadUnit *target, SteeringState *s,
                                 int offset, const uint8_t *program) {
    if ((target->number[0] & 32) && !(target->flags & 3))
        return;
    int change = (int16_t)(circuit_word(target[1].heading) - circuit_word(target->heading));
    int bend =
        (int16_t)(circuit_word(target[1].line_angle) - circuit_word(target->line_angle) + change);
    int limit = circuit_word(program + 0x344b4);
    if (abs(bend) < limit && abs(change) < limit)
        return;
    int diff = abs(far_car->line_offset - far_car->lateral) - abs(offset);
    if (diff < 0)
        s->crossing = 128;
    else if (diff >= circuit_word(program + 0x344b6)) {
        far_car->lateral = (int16_t)(far_car->line_offset - offset);
        weight_probe_line(far_car);
        s->adjusted = 128;
    }
}

/* $260bc road_offset_to_world. Along is +0c as $2b986 stored it. */
static void road_offset_to_world(SessionCar *probe, const RoadUnit *target, int16_t along,
                                 const DriveTables *tables) {
    RaceCar heading = {0};
    DriveFrame direction = {0};
    heading.heading = (uint16_t)circuit_word(target->heading);
    car_direction(&heading, &direction, tables);
    int x = circuit_word(target->x) * 8 | (target->fractions & 7);
    int z = circuit_word(target->z) * 8 | (target->fractions >> 4);
    probe->car.x = (x + ((along * direction.sine + probe->lateral * direction.cosine) >> 14)) * 256;
    probe->car.z = (z + ((along * direction.cosine - probe->lateral * direction.sine) >> 14)) * 256;
}

/* $35264 far_road_probe. Its tail $3534c..$354a2 is projected_steering.
   Returns the guide in D0. */
static int16_t far_road_probe(const SessionCar *v, SessionCar *near_car, DriveFrame *f,
                              SteeringState *s, bool centre, int line_shift, const Circuit *c,
                              const DriveTables *tables, const uint8_t *program) {
    /* Pit guidance shortens both the speed-dependent distance and its
       minimum when the near probe found a marked line. */
    bool pit_line = (v->car.direction & 32) && (v->flags & 128) && near_car->line_offset;
    int distance = v->car.speed >> (pit_line ? 3 : 1);
    int minimum = pit_line ? 640 : 2048;
    if (distance < minimum)
        distance = minimum;
    if (distance > 8192)
        distance = 8192;
    /* 352d0, 352dc. The car's reverse bit and the projection word
       negate the distance independently. */
    if (v->car.direction & 4)
        distance = -distance;
    if (s->projection_sign < 0)
        distance = -distance;
    s->lookahead = (int16_t)distance;
    int offset = near_car->line_offset - near_car->lateral;
    SessionCar far_car = *near_car;
    advance_probe(&far_car, s->lookahead, line_shift, f, c, tables);
    const RoadUnit *target = (far_car.pit_lane ? c->pits : c->road) + far_car.unit;
    int16_t along =
        (int16_t)(far_car.distance - ((far_car.lateral * circuit_word(target->curvature)) >> 15));
    offset = copy_probe_weight(near_car, &far_car, centre, offset, c);
    restore_line_position(&far_car);
    limit_probe_crossing(&far_car, target, s, offset, program);
    road_offset_to_world(&far_car, target, along, tables);
    s->far_x = far_car.car.x;
    s->far_z = far_car.car.z;
    /* $3533c. A far point on the pit road drops the near-edge flag. */
    if (far_car.pit_lane)
        s->pit_side = 0;
    return projected_steering(&v->car, f, s, tables);
}

/* $36850. Follow the bend directly when traffic supplies a lateral target. */
static void steer_to_line(SessionCar *v, const RoadUnit *r, const uint8_t *p, int longitudinal) {
    int entry = circuit_word(r->heading);
    int exit_angle = circuit_word(r[1].heading);
    int offset = -v->lateral;
    /* $36852. Route bit 4 selects the road centre, omitting both
       the lateral line offset and the line's own change of heading. */
    if (!(v->flags & 16)) {
        entry += circuit_word(r->line_angle);
        exit_angle += circuit_word(r[1].line_angle);
        offset += v->line_offset;
    }
    int turn = (int16_t)(exit_angle - entry);
    int delta = (int16_t)-turn * v->fraction >> 14;
    int angle = (int16_t)(exit_angle + delta - v->car.heading);
    if (abs(angle) >= 0x4000) {
        angle = circuit_word(p + 0x34490);
        if ((int16_t)offset >= 0)
            angle = -angle;
    } else {
        angle = (int16_t)(angle + offset + turn) >> 1;
        if (longitudinal < 0)
            angle = -angle;
    }
    int limit = circuit_word(p + 0x3448e);
    v->car.steering_angle = (int16_t)(angle < -limit ? -limit : angle > limit ? limit : angle);
}

/* $3550a choose_steering. The caller sets s->road_angle from road +00. */
static void choose_steering(SessionCar *v, DriveFrame *f, SteeringState *s, const Circuit *c,
                            const DriveTables *tables, const uint8_t *program) {
    const RoadUnit *r = (v->pit_lane ? c->pits : c->road) + v->unit;
    RaceCar *car = &v->car;
    bool centre = false; /* $3a918 */
    /* $35516 branches to $35860. A retiring driver steers directly
       towards the verge without the normal racing-line correction. */
    if (car->status & 32) {
        car->steering_angle = (int16_t)(f->steering * circuit_word(program + 0x3448c) >> 14);
        return;
    }
    {
        /* $3551a..$35610. The near edge of a marked merge engages pit
           guidance. Keep it engaged across adjoining merge units until
           the lane ends. */
        bool active = (car->direction & 32) != 0;
        int merge = r->flags & 3;
        s->pit_side = 0;
        if (!active && !(car->drive_flags & 4) && (car->direction & 64) && merge)
            active = true;
        if (!active && ((car->drive_flags & 4) || (car->direction & 64)) && (r->markers & 3)) {
            int angle = abs((int16_t)(car->heading - circuit_word(r->heading)));
            if (r->markers & ((int16_t)(2 * angle) < 0 ? 2 : 1))
                s->pit_side = 128;
            if (merge) {
                int edge = v->width - 768;
                bool left = (c->options & (merge & 1 ? 2 : 8)) != 0;
                active = (car->direction & 64) || (left ? v->lateral <= -edge : v->lateral >= edge);
            }
        }
        if (active)
            car->direction |= 64;
        else
            car->direction &= (uint8_t)~64;
    }
    /* $35616. 28896: both probes share the same shift for this team's
       pit box. */
    int line_shift = (v->flags & 128) && v->pit_lane ? pit_line_shift(c, v) : 0;
    /* $3562e..$35682. A merge can engage guidance on this step.
       In that case centre the steering and follow the projected line. */
    if ((car->transmission & COMPUTER_CONTROL) && f->steering && s->mode == 1 &&
        !(car->direction & 0x21) && !(car->transmission & 8)) {
        if (!(car->direction & 64)) {
            steer_to_line(v, r, program, f->longitudinal);
            return;
        }
        centre = true;
        f->steering = 0;
    }
    /* Native copies of the road and car words that $356a0 reads. */
    s->next_angle = circuit_word(r[1].heading);
    s->road_detail = r->flags_x;
    s->grip_scale = (int16_t)v->grip_scale;
    s->lateral = v->lateral;
    s->line_offset = v->line_offset;
    s->line_weight = v->line_weight;
    s->route_flags = v->flags;
    SessionCar near_car;
    near_road_probe(v, &near_car, s, line_shift, f, c, tables, program);
    s->crossing = s->adjusted = 0;
    int16_t guide = far_road_probe(v, &near_car, f, s, centre, line_shift, c, tables, program);
    blend_steering(car, f, s, guide); /* $356a0 */
}

/* $36b4c..$36b60 of $3694e. The latch branches straight to $367d0,
   bypassing $3550a entirely and preserving the previous pit guidance
   bit. */
void steer_on_road(SessionCar *v, DriveFrame *f, SteeringState *s, const Circuit *c,
                   const DriveTables *tables, const uint8_t *program) {
    const RoadUnit *r = (v->pit_lane ? c->pits : c->road) + v->unit;
    s->road_angle = circuit_word(r->heading);
    if (v->car.transmission & NEUTRAL_LATCH)
        latched_steering(&v->car, f, s->road_angle);
    else
        choose_steering(v, f, s, c, tables, program);
}

static int wall_cos(const DriveTables *tables, int heading) {
    return tables->cosine[abs((int16_t)heading) >> 3];
}

/* $3386e apply_wall_impact. Apply angular impulse using the car's
   orientation relative to the barrier. The leading end determines which
   wing takes the hit. */
static bool impact_yaw(SessionCar *v, const DriveTables *tables, const uint8_t *p, int heading,
                       int normal, int tangent, bool protected) {
    RaceCar *car = &v->car;
    int angle = (int16_t)(car->heading - heading);
    bool rear = (v->lateral ^ angle) < 0;
    angle += (angle & 0x4000) ? -0x12e4 : 0x12e4;
    if (rear)
        angle += 0x8000;
    int x = (wall_cos(tables, angle) * normal) >> 14;
    int z = (wall_cos(tables, 16384 - angle) * tangent) >> 14;
    int weight = abs(x) > 8192 ? 16384 : 2 * abs(x);
    z = (((z * weight) >> 14) * circuit_word(p + 0x32b42)) >> 14;
    int impulse = (int16_t)(z - x);
    int limit = circuit_word(p + 0x32b40);
    if (abs(impulse) > limit)
        impulse = impulse < 0 ? -limit : limit;
    int yaw = (impulse * 8 * circuit_word(p + 0x32b3e)) >> 14;
    car->yaw_rate = (int16_t)(car->yaw_rate + yaw);
    if (yaw < 0 || abs(normal) / 2 < circuit_word(p + 0x32b3c))
        return false;
    /* 33964..3398c. Play the impact even if damage protection is on. */
    if (!protected)
        car->damage |= rear ? 0xb4 : 0xd8;
    return true;
}

/* $336ec calculate_wall_response. Return the car to the road side of the
   barrier, reverse half its normal speed and retain $3999/$4000 of the
   tangential speed. The clamped normal speed is the word at $32b44. */
static int hit_wall(SessionCar *v, const RoadUnit *r, const DriveTables *tables, const uint8_t *p,
                    int penetration, int slope, bool protected, int16_t *wall_normal) {
    RaceCar *car = &v->car;
    if (penetration < 16)
        penetration = 16;
    if (v->lateral < 0)
        penetration = -penetration;
    int lateral = (v->lateral >> 3) - (penetration >> 3);
    int along = v->distance >> 3;
    int heading = circuit_word(r->heading);
    int co = wall_cos(tables, heading), si = wall_cos(tables, 16384 - heading);
    car->x = (int16_t)(circuit_word(r->x) + ((lateral * co + along * si) >> 14)) * 2048;
    car->z = (int16_t)(circuit_word(r->z) + ((along * co - lateral * si) >> 14)) * 2048;
    int width = (circuit_word(r->edge_x) & 63) * 32;
    heading += ((slope * width >> 15) * 0x517d) >> 15;
    co = wall_cos(tables, heading);
    si = wall_cos(tables, 16384 - heading);
    int normal = (int16_t)((car->vx * co - car->vz * si) >> 14);
    int tangent = (int16_t)((car->vx * si + car->vz * co) >> 14);
    if (abs(normal) < 16)
        normal = normal < 0 ? -16 : 16;
    *wall_normal = (int16_t)normal;
    int x = -normal >> 1, z = tangent * 0x3999 >> 14;
    car->vx = (int16_t)((x * co + z * si) >> 14);
    car->vz = (int16_t)((z * co - x * si) >> 14);
    bool crash = impact_yaw(v, tables, p, heading, normal, tangent, protected);
    return crash ? abs(normal) / 2 : 0;
}

/* $2cc38 stop_car_engine. sound.c derives the $2cc4e wind-down for the
   sound channel's car from ENGINE_ON. */
static void stop_car_engine(RaceCar *car) {
    car->engine &= (uint8_t)~ENGINE_ON;
    car->drive_flags &= (uint8_t)~32;
}

/* $365c2 disable_car_after_impact. A protected player keeps going. */
static void disable_car_after_impact(SessionCar *v, bool protected) {
    if (protected)
        return;
    v->flags |= 0x30;
    stop_car_engine(&v->car);
}

/* $33a54 check_wall_collision. Ordinary verge widths are specified in
   32nds of road width. Straight walls spanning several curved sections
   use $33994 measure_wall_clearance. */
static int check_wall(SessionCar *v, const RoadUnit *r, const DriveTables *tables,
                      const uint8_t *program, const Circuit *track, unsigned assists) {
    v->flags &= 127;
    /* $33a64. Suppress the main-road barrier over the pit surface. */
    if (!(v->car.direction & 32) && v->pit_surface)
        return 0;
    int distance = abs(v->lateral);
    if (distance < v->width)
        return false;
    unsigned right = v->lateral >= 0;
    unsigned bit = 32 >> right;
    /* $33a54 reads the next packed record at +46. In the pit
       view the first pit unit follows the approach to the fork. */
    const RoadUnit *next_unit = r + 1;
    if (track && v->pit_view && !v->pit_lane && v->unit + 1 == track->pit_entry &&
        track->pit_count > 1)
        next_unit = track->pits;
    int wall, slope;
    if (r->flags & bit) {
        if (!track)
            return false;
        slope = 40 + right;
        wall =
            distance + straight_wall_distance(track, v->pit_lane, v->unit, right, &v->car, tables);
    } else {
        int margin = r->margins[right];
        slope = (next_unit->flags & bit) ? 0 : next_unit->margins[right] - margin;
        margin += slope * v->fraction >> 14;
        int width = (circuit_word(r->edge_x) & 63) * 32;
        int next = (circuit_word(next_unit->edge_x) & 63) * 32;
        width += (next - width) * v->fraction >> 14;
        wall = (int16_t)(width + ((uint16_t)margin * (unsigned)(uint16_t)width >> 5) + 80);
    }
    distance += 512;
    if (distance < wall)
        return false;
    int heading = circuit_word(r->heading);
    int change = (int16_t)(circuit_word(next_unit->heading) - heading);
    heading += change * v->fraction >> 14;
    int angle = abs((int16_t)(heading - v->car.heading));
    distance += (wall_cos(tables, 16384 - angle) >> 6) - 256;
    if (distance < wall)
        return false;
    v->flags |= 128;
    if (v->car.status & 2) {
        /* $33bb0 calls $2a214 park_unused_car. Only its status bits are
           modelled here. */
        if (distance - wall >= 1280)
            v->car.status |= 0xa0;
        return false;
    }
    bool protected = (v->driver & 128) && (assists & 8);
    int16_t normal;
    int impact = hit_wall(v, r, tables, program, distance - wall, slope, protected, &normal);
    /* $33bbe. NEG.W leaves -32768 negative, below the threshold. */
    if ((int16_t)abs(normal) >= circuit_word(program + 0x32b34))
        disable_car_after_impact(v, protected);
    return impact;
}

bool wall_contact(SessionCar *v, const RoadUnit *r, const DriveTables *tables,
                  const uint8_t *program) {
    return check_wall(v, r, tables, program, NULL,
                      program[0x7404a] & program[0x3a960 + program[0x7404d]]);
}

int track_wall_contact(SessionCar *v, const Circuit *c, const DriveTables *tables,
                       const uint8_t *program) {
    return check_wall(v, (v->pit_lane ? c->pits : c->road) + v->unit, tables, program, c,
                      program[0x7404a] & program[0x3a960 + program[0x7404d]]);
}

/* The routines that $3694e update_car_physics reaches through the
   caller's hooks during one half step. */
typedef struct PhysicsStep {
    SessionCar *v;
    Driving *drive;
    const Circuit *c;
    const DriveTables *tables;
    const uint8_t *program;
    const RoadUnit *r;
    RaceSound *sound;
} PhysicsStep;

static void step_tyre_surface(void *context) {
    PhysicsStep *p = context;
    tyre_surface_on_track(p->v, p->r, p->tables, &p->drive->frame, p->program, p->c->options);
}

static void step_choose_steering(void *context) {
    PhysicsStep *p = context;
    choose_steering(p->v, &p->drive->frame, &p->drive->steering, p->c, p->tables, p->program);
}

/* $370f8 uses each half step's axle demands and the speed before $25f7a.
   Both calls advance the effects generator. */
static void step_skid(void *context) {
    PhysicsStep *p = context;
    play_skid(p->sound, &p->v->car, p->drive);
}

/* 2ad74..2ae16. The player car runs two half steps per simulation frame.
   Collision handling is a separate pass. */
int drive_with_sound(SessionCar *v, Driving *drive, const Circuit *c, const DriveTables *tables,
                     const uint8_t *program, Event *event, RaceSound *sound, unsigned pit_phase) {
    if (v->unit + 1 >= (v->pit_lane ? c->pit_count : c->count) || (v->car.status & 0xc0))
        return false;
    int impact = 0;
    DriveFrame *f = &drive->frame;
    RaceCar *car = &v->car;
    const CarSetup *setup = &event->setup[(v->driver & 63) - 1];
    PhysicsStep step = {v, drive, c, tables, program, NULL, sound};
    PhysicsCalls calls = {.context = &step,
                          .tyre_surface = step_tyre_surface,
                          .choose_steering = step_choose_steering,
                          .skid = step_skid};
    /* 2af66. Clear the departure request once past the pit exit. */
    if (!v->pit_lane && (car->direction & 128) && (car->engine & 4) &&
        !(c->road[v->unit].markers & 3)) {
        car->direction &= 127;
        car->drive_flags &= (uint8_t)~4;
    }
    memcpy(f->random, event->random, 5);
    /* 2af92 and 28882. The pit route flags at +18 are temporary.
       In particular the guide bit is independent of wall contact at +5e. */
    int shift = v->pit_lane && (pit_phase >= 1 && pit_phase <= 8) ? pit_line_shift(c, v) : 0;
    if (v->pit_lane && car->shift_phase == 8) {
        int number = circuit_word(c->pits[v->unit].number) & 2047;
        if (number < c->box_start || number >= c->box_end)
            car->shift_phase = 9;
    }
    for (int i = 0; i < 2; i++) {
        const RoadUnit *r = (v->pit_lane ? c->pits : c->road) + v->unit;
        uint8_t flags = v->flags;
        v->flags = v->pit_lane && !(r->flags & 3) ? 16 : 0;
        /* $28d44..28dc6. The dispatch phase precedes service changes.
           Entering phase one only selects the box line on the next tick. */
        if (v->pit_lane && (pit_phase >= 1 && pit_phase <= 8))
            v->flags |= 128;
        step.r = r;
        calls.road_heading = circuit_word(r->heading);
        drive->steering.road_angle = calls.road_heading;
        update_car_physics(car, setup, f, &drive->rear, &drive->front, tables, &calls);
        locate_car(v, c, tables);
        if (shift)
            shift_line(v, c, shift);
        v->flags = flags;
        /* $3a7d6 follows recorded F4 changes during a replay. */
        const RoadUnit *wall = (v->pit_lane ? c->pits : c->road) + v->unit;
        /* $3373e reads the unprojected +0c on each half step. */
        v->distance -= (int16_t)(circuit_word(wall->curvature) * v->lateral >> 15);
        int hit = check_wall(v, wall, tables, program, c, f->assists);
        if (hit)
            impact = hit;
    }
    update_car_elevation_and_pitch(v, (v->pit_lane ? c->pits : c->road) + v->unit, tables);
    weight_car_line(v); /* $2ae00 calls $34f84 */
    update_car_speed(car);
    memcpy(event->random, f->random, 5);
    return impact;
}

int drive_on_road(SessionCar *v, Driving *drive, const Circuit *c, const DriveTables *tables,
                  const uint8_t *program, Event *event) {
    return drive_with_sound(v, drive, c, tables, program, event, NULL, v->car.shift_phase);
}
