/* Ordinary race opponents. 2ac60..2b7fa and the road branches of 277e2.
   Pit service and contacts are separate. The fixed step is $34392 = 8192. */
#include "opponents.h"
#include "driving.h"
#include "sound.h"
#include "pit.h"
#include <stdlib.h>
#include <string.h>

static int minimum(int a, int b) {
    return a < b ? a : b;
}
static int maximum(int a, int b) {
    return a > b ? a : b;
}
static int scale(int x, int y) {
    return (int16_t)((x * y) >> 14);
}
static int bounded(int a, int m) {
    return minimum(m, maximum(a, -m));
}

/* $2c9ee remaining_lift. Damage halves or quarters each wing's share. */
static int remaining_lift(const RaceCar *car) {
    int rear = car->rear_lift, front = car->total_lift - rear;
    if (car->damage & 128) {
        if (car->damage & 32)
            rear >>= (car->transmission & 1) ? 1 : 2;
        if (car->damage & 64)
            front >>= (car->transmission & 1) ? 1 : 2;
    }
    return rear + front;
}

/* $2ca3e steering_grip */
static int steering_grip(const SessionCar *v, int speed) {
    int load = v->car.mass + scale(remaining_lift(&v->car), speed * speed >> 15);
    return scale(v->car.grip - minimum(0x1333, load * 8192 / 0x297f), v->grip_scale);
}

/* $2cb0a CalculateLateralSpeedLimit. The setup car in circuit.c has fixed
   mass and unscaled grip. Here both the driver's grip and the fuel load
   affect the estimate. */
static int calculate_lateral_speed_limit(const SessionCar *v, int turn, int grip,
                                         int *slide_factor) {
    if (grip <= 0)
        return 0x7700;
    /* $2cb18. On overflow DIVU leaves the dividend in D1. This
       occurs when slicks are fitted in the wet. EXT.L then keeps
       the signed low word, just as on a successful division. */
    uint32_t dividend = (uint32_t)turn * 0x6488 * 2;
    uint32_t quotient16 = dividend / (uint16_t)grip;
    int force = (int16_t)(quotient16 > 65535 ? dividend : quotient16) * 8;
    force -= (int16_t)(remaining_lift(&v->car) * 2048 / v->car.mass);
    if (force <= 0)
        return 0x7700;
    int divisor = fixed_square_root((uint32_t)force * 1024);
    if (!divisor)
        return 0x7700;
    int quotient = 0x2000000 / divisor;
    /* 2cb58. DIVS leaves the dividend in D3 on overflow. Otherwise
       the uncapped quotient survives into the sliding calculation. */
    if (slide_factor)
        *slide_factor = quotient > 32767 ? 0 : quotient;
    return minimum(0x7700, quotient);
}

/* $2ca8a CalculateCornerSpeed. Both the computer and the suggested gear
   display use this speed. */
int bend_speed(const SessionCar *v, const Circuit *c, int bend, int *slide_factor) {
    int turn = abs((int16_t)c->bends[bend].turn);
    int speed = 0x7700;
    if (turn) {
        speed = calculate_lateral_speed_limit(v, turn, scale(v->car.grip, v->grip_scale),
                                              slide_factor);
        int grip = steering_grip(v, speed);
        speed = calculate_lateral_speed_limit(v, turn, grip, slide_factor);
        for (int i = 0; i < 8; ++i) {
            int old = speed;
            grip = (grip + steering_grip(v, speed)) / 2;
            speed = calculate_lateral_speed_limit(v, turn, grip, slide_factor);
            if (abs(speed - old) < 96)
                break;
        }
    }
    return speed;
}

/* $25e56 vary_target_speed. Only bends slower than $6000 vary. Races
   use the tuning word at $69488, practice and qualifying $69486. */
static int vary_target_speed(const SessionCar *v, const Circuit *c, Event *e, int speed,
                             bool practice) {
    if (speed >= 0x6000)
        return speed;
    int roll = (int8_t)race_random(e->random) * 128;
    int variation;
    if (roll > v->error_threshold)
        variation = race_random(e->random) * 32;
    else
        variation = scale(roll >= 2048 ? -roll : roll, v->variation);
    return minimum(0x7700, (speed * (c->tuning[practice ? 1 : 2] + variation)) >> 14);
}

/* $25f1a select_target_speed. The call to $25dc8 display_target_gear for
   the viewed car is drawn by the cockpit (draw_suggested_gear). */
static int select_target_speed(const SessionCar *v, const Circuit *c, Event *e, int bend,
                               bool practice, int *slide_factor) {
    int speed = bend_speed(v, c, bend, slide_factor);
    if (v->car.transmission & COMPUTER_CONTROL)
        speed = vary_target_speed(v, c, e, speed, practice);
    if ((v->car.drive_flags & 64) && speed != 0x7700)
        speed = scale(speed, 12288);
    return speed - c->bends[bend].speed;
}

/* $34ef0 restore_extended_line_position. On the grid the assigned lane
   is halfway to an edge. */
static int restore_extended_line_position(SessionCar *v) {
    int line = v->line_offset;
    if (v->car.drive_flags & 64)
        line = (line + (v->car.drive_flags & 16 ? -v->width : v->width)) >> 1;
    int edge = maximum(v->width, abs(line) + 512);
    if (v->car.direction & 8)
        edge = -edge;
    v->lateral = (int16_t)(edge + scale(line - edge, v->line_weight));
    return edge;
}

/* $34f84 weight_car_line. Shares the tail at $34fcc with weight_line. */
static int weight_car_line(SessionCar *v) {
    int line = v->line_offset;
    if (v->car.drive_flags & 64)
        line = (line + (v->car.drive_flags & 16 ? -v->width : v->width)) >> 1;
    int edge = maximum(v->width, abs(line) + 512);
    return weight_line(v, line, edge);
}

/* 2af98. Apply the lateral request from the traffic pass. */
static int change_line(SessionCar *v, Opponent *ai) {
    int angle = v->car.steering_angle;
    int previous = angle;
    int step = 400 - (ai->travel >> 3);
    if (!ai->travel)
        return angle;
    if (ai->manoeuvre & 64)
        step *= 2;
    if (ai->manoeuvre & 128) {
        int delta = bounded(ai->target - v->lateral, 896);
        if (ai->manoeuvre & 32) {
            step *= 2;
            delta *= 2;
        }
        /* $2b00e clears the previous angle before adding the new
           request. If both are zero, D3 stays zero for the slide pass. */
        if ((angle ^ delta) < 0)
            previous = angle = 0;
        else
            delta -= ((8192 + (v->car.speed >> 1)) * angle) >> 15;
        angle += bounded(delta, step);
    } else {
        angle -= bounded(angle, step);
    }
    v->car.steering_angle = (int16_t)angle;
    if (angle) {
        v->lateral += (int16_t)scale(angle + (angle >> 1), ai->travel);
        int edge = weight_car_line(v);
        if (v->line_weight < 0)
            v->line_weight = 0;
        return edge;
    }
    return (ai->manoeuvre & 128) ? -previous : previous;
}

/* 2b170. Traffic and braking constraints from 348ac. */
static int requested_change(Opponent *ai, int delta) {
    int flags = ai->manoeuvre, limit = delta;
    if ((flags & 9) == 9)
        limit = ai->gap + ai->ahead_accel;
    else if ((flags & 8) && ai->gap < -64 && ai->gap + ai->ahead_accel < -384)
        limit = ai->gap + ai->ahead_accel;
    else if ((flags & 1) && ai->ahead_accel < -384)
        limit = ai->ahead_accel;
    else if (flags & 2)
        limit = -256;
    return limit < delta ? maximum(limit, -768) : delta;
}

/* $2b7cc. For isolated movements without the contact pass, the
   current speed is still the speed at the end of movement. */
static int speed_square(const SessionCar *v, const Opponent *a) {
    return a->speed_saved ? (int)a->speed_squared : v->car.speed * v->car.speed;
}

/* 2b26a. Odd gears are marked by bit 15 of the acceleration table. */
static void change_speed(SessionCar *v, Opponent *ai, const Circuit *c, int change) {
    RaceCar *car = &v->car;
    int speed = car->speed;
    int slot = minimum(abs(speed) >> 6, 359);
    int amount;
    if (change < 0) {
        if (change < -128)
            ai->flags |= 64;
        amount = maximum(c->performance.braking[slot], change);
    } else {
        /* $2b2c6. Arrival at the stand clears +10, leaving +68
           available for drag and the drive-disabled path at $2b2e6. */
        int square = speed_square(v, ai) >> 15;
        int drag = ((car->drag - car->draft) * square) >> 16;
        int drive = 0;
        if (car->drive_flags & 32) {
            int value = c->performance.acceleration[slot];
            int parity = (value >> 12) & 8;
            if ((car->flags_bc & 8) == parity) {
                car->flags_bc &= 251;
                drive = scale(value & 32767, car->power);
            } else if (car->flags_bc & 4) {
                drive = scale(value & 32767, car->power);
            } else {
                car->flags_bc ^= 8;
                car->flags_bc |= 4;
            }
        } else {
            speed = square;
        }
        amount = minimum(change, scale(drive - drag, car->draft_scale));
    }
    ai->acceleration = (int16_t)amount;
    car->speed = (int16_t)maximum(0, speed + amount);
}

/* $2656a pit_lane_lateral_offset. Displacement of the pit lane centre
   from the road centre at unit R. */
static int pit_lane_lateral_offset(const Circuit *c, const RoadUnit *r) {
    int offset = (circuit_word(r->edge_x) & 63) * 32 - 640;
    return (c->options & 2) ? -offset : offset;
}

/* $2ba6e interpolate_line_offset */
static void interpolate_line_offset(SessionCar *v, const Opponent *a, const RoadUnit *r) {
    int line = circuit_word(r->line_offset);
    int delta = (int16_t)(circuit_word(r[1].line_offset) - line);
    v->line_offset = (a->flags & 16) ? 0 : (int16_t)(line + scale(delta, v->fraction));
}

/* $265fe leave_pit_lane. Rebase the lateral coordinate on the main road
   at pit exit. The callers have already tested the pit lane bit. */
static void leave_pit_lane(SessionCar *v, Opponent *ai, const Circuit *c) {
    const RoadUnit *r = c->road + c->pit_exit;
    v->unit = c->pit_exit;
    v->pit_lane = 0;
    v->car.shift_phase = 0;
    ai->lane = 0;
    v->car.direction &= (uint8_t)~32;
    ai->flags &= (uint8_t)~16;
    v->lateral += (int16_t)pit_lane_lateral_offset(c, r);
    v->width = (int16_t)((circuit_word(r->edge_x) & 63) * 32 - 256);
    interpolate_line_offset(v, ai, r);
    weight_car_line(v);
}

/* $26652 advance_with_pit_transition. The original runs this only for
   units marked at +1f bit 3, which are the three units tested here.
   The branch for $693c6 is the same transition with the road and pit
   streams exchanged in memory; the port keeps one layout (normalize_road).
   Returns true when the car has just entered the pit lane. */
static bool advance_with_pit_transition(SessionCar *v, Opponent *ai, const Circuit *c) {
    if (!v->pit_lane && v->unit == c->count - 1) {
        v->unit = 0;
        return false;
    }
    if (!v->pit_lane && v->unit == c->pit_entry) {
        if (!(v->car.direction & 128))
            return false;
        enter_pit_lane(v, ai, c);
        return true;
    }
    if (v->pit_lane && v->unit == c->pit_count - 1)
        leave_pit_lane(v, ai, c);
    return false;
}

/* 2b42e..2b588. A curve shortens the inside line. The line reference
   in A1 can be several sections ahead of the actual pit road in A6. */
static const RoadUnit *advance_section(SessionCar *v, Opponent *ai, const Circuit *c, int distance,
                                       const RoadUnit **path) {
    const RoadUnit *r = (v->pit_lane ? c->pits : c->road) + v->unit;
    const RoadUnit *line_unit = *path;
    int pit_line = v->pit_lane ? (int)(line_unit - c->pits) : -1;
    /* D2 retains the width from 2b416 even when the car joins the road. */
    int width = v->width;
    for (int i = 0; distance >= 1024 && i < c->count; ++i) {
        ++v->unit;
        bool entering = advance_with_pit_transition(v, ai, c);
        r = (v->pit_lane ? c->pits : c->road) + v->unit;
        /* $2b42e..$2b45a. The exit changes A6 to the main road.
           With a shifted box path, A1 still advances along the pit
           line for this step, even after $265fe clears the lane bit. */
        if (entering)
            pit_line = v->unit;
        else if (pit_line >= 0 && (v->pit_lane || (ai->flags & 128)))
            ++pit_line;
        else
            pit_line = -1;
        line_unit = pit_line >= 0 && pit_line < c->pit_count - 1 ? c->pits + pit_line : r;
        int line = (ai->flags & 16) ? 0
                                    : circuit_word(line_unit->line_offset) +
                                          circuit_word(line_unit[1].line_offset);
        if (v->car.drive_flags & 64)
            line = (line >> 1) + (v->car.drive_flags & 16 ? -width : width);
        int edge = v->car.direction & 8 ? -width : width;
        int lateral = edge + (((line - 2 * edge) * v->line_weight) >> 15);
        int span = 1024 - scale(circuit_word(r->curvature), lateral);
        distance -= span;
        ai->span = (int16_t)maximum(span, 16);
    }
    ai->advance = (int16_t)distance;
    int fraction = (distance - 1024) * 16384 / ai->span;
    if (fraction < -32768 || fraction > 32767)
        fraction = 0;
    v->fraction = (int16_t)(fraction + 16384);
    *path = line_unit;
    int line = circuit_word(line_unit->line_offset);
    v->line_offset =
        (ai->flags & 16)
            ? 0
            : (int16_t)(line + scale(circuit_word(line_unit[1].line_offset) - line, v->fraction));
    if (v->car.drive_flags & 8)
        weight_car_line(v);
    else
        restore_extended_line_position(v);
    v->car.drive_flags &= 247;
    return r;
}

/* $2cb76 update_turn_limit, with the constant at $348ac. Store the speed of the last grip check. */
static void update_turn_limit(SessionCar *v, Opponent *ai) {
    ai->check_speed = v->car.speed;
    int speed = maximum(abs(ai->check_speed), 2048);
    int grip = steering_grip(v, speed);
    int load = 0x1000000 / speed + ((remaining_lift(&v->car) * speed >> 5) / v->car.mass);
    int limit = scale((int16_t)load, v->grip_scale);
    limit = (int16_t)((limit * grip) >> 13);
    ai->turn_limit = (int16_t)((limit * (0x517d >> 1)) >> 16);
}

/* $26004 enter_world_coordinates. Crossing the edge hands this opponent to the full physics pass. */
void switch_to_full_physics(SessionCar *v, Opponent *ai, const DriveTables *tables) {
    RaceCar *car = &v->car;
    car->transmission |= 1;
    ai->turn = 0;
    int sin_index = abs((int16_t)(16384 - car->course)) >> 3;
    int cos_index = abs((int16_t)car->course) >> 3;
    int vx = tables->cosine[sin_index] * car->speed * 4;
    int vz = tables->cosine[cos_index] * car->speed * 4;
    car->vx = (int16_t)(vx >> 16);
    car->vz = (int16_t)(vz >> 16);
    car->vx_frac = (uint16_t)vx;
    car->vz_frac = (uint16_t)vz;
    v->flags |= 32;
    car->rpm = 11500;
    int speed = abs(car->speed);
    car->gear = (int8_t)((car->drive_flags & 32)
                             ? (speed < 8192 ? 1 : minimum(6, 2 + ((speed - 8192) >> 11)))
                             : 0);
}

/* 2aeec, 2b5f6. Interpolate the line heading before adding the steering angle. */
static int line_heading(const SessionCar *v, const RoadUnit *r, const RoadUnit *path) {
    int shift = (v->car.drive_flags & 64) ? 1 : 0;
    int angle = circuit_word(r->heading), next = circuit_word(r[1].heading);
    if (path) {
        angle += scale(circuit_word(path->line_angle) >> shift, v->line_weight);
        next += scale(circuit_word(path[1].line_angle) >> shift, v->line_weight);
    }
    return angle + scale((int16_t)(next - angle), v->fraction);
}

static void steer(SessionCar *v, Opponent *ai, const RoadUnit *r, const RoadUnit *path,
                  const DriveTables *tables) {
    int course = line_heading(v, r, ai->flags & 16 ? NULL : path);
    v->car.heading = (uint16_t)(course + v->car.steering_angle);
    ai->turn = (int16_t)(course - v->car.course);
    int change = abs(ai->turn);
    int penalty = -abs(ai->acceleration) >> 2;
    int limit = ai->turn_limit + penalty;
    if (!(v->car.drive_flags & 64) && !(v->pit_lane && change >= limit)) {
        if ((change >= limit && !(ai->flags & 64)) ||
            (change < limit && change >= 256 && ai->check_speed + 128 < v->car.speed)) {
            update_turn_limit(v, ai);
            limit = ai->turn_limit + penalty;
        }
        if (change >= limit) {
            v->car.transmission |= 224;
            int drift = scale(scale(change - limit, 0x6488), ai->travel);
            restore_extended_line_position(v);
            v->lateral += (int16_t)(ai->turn < 0 ? drift : -drift);
            int previous = v->line_weight;
            weight_car_line(v);
            v->car.course += (uint16_t)(ai->turn < 0 ? -limit : limit);
            if (previous < 0 || v->line_weight < 0)
                switch_to_full_physics(v, ai, tables);
            return;
        }
    }
    v->car.course = (uint16_t)course;
    v->car.transmission &= 31;
}

/* $260a0, $262b2. Project the racing-line distance at +1c. */
static void world_position(SessionCar *v, const Opponent *ai, const RoadUnit *r,
                           const DriveTables *tables) {
    RaceCar axis = {0};
    DriveFrame frame = {0};
    axis.heading = (uint16_t)circuit_word(r->heading);
    car_direction(&axis, &frame, tables);
    int d = ai->advance - ((circuit_word(r->curvature) * v->lateral) >> 15);
    v->distance = (int16_t)d;
    int x = circuit_word(r->x) * 8 | (r->fractions & 7);
    int z = circuit_word(r->z) * 8 | (r->fractions >> 4);
    v->car.x = (x + ((d * frame.sine + v->lateral * frame.cosine) >> 14)) * 256;
    v->car.z = (z + ((d * frame.cosine - v->lateral * frame.sine) >> 14)) * 256;
    int y = circuit_word(r->y);
    v->elevation = (int16_t)(y + scale(circuit_word(r[1].y) - y, v->fraction));
    int index = abs((int16_t)(v->car.heading - axis.heading)) >> 3;
    v->pitch = (int16_t)scale(circuit_word(r->pitch), tables->cosine[index]);
}

/* $3b1ea calls $26004 even if the new driver is already in full
   physics. Rebuild the position from +1c just as on initial entry,
   including the suspension height added by $2bad8. */
void take_control(SessionCar *v, Opponent *ai, const Circuit *c, const DriveTables *tables) {
    v->car.transmission &= (uint8_t)~COMPUTER_CONTROL;
    switch_to_full_physics(v, ai, tables);
    if (v->unit + 1 >= (v->pit_lane ? c->pit_count : c->count))
        return;
    const RoadUnit *r = (v->pit_lane ? c->pits : c->road) + v->unit;
    if (!ai->span)
        ai->advance = (int16_t)(v->distance + ((circuit_word(r->curvature) * v->lateral) >> 15));
    world_position(v, ai, r, tables);
    v->elevation += v->car.height;
}

/* $2629e, called by the external cameras and car projection. On return
   from full physics, +28/+2c still describe the old trajectory. Derive
   positions on a display copy so the live car records remain intact. */
void project_field(Session *display, const Session *s, const Opponent ai[STARTERS],
                   const Circuit *c, const DriveTables *tables) {
    *display = *s;
    for (int i = 0; i < STARTERS; ++i) {
        SessionCar *v = &display->cars[i];
        if ((v->car.transmission & 1) || (v->car.status & 128) || !ai[i].span)
            continue;
        if (v->unit + 1 < (v->pit_lane ? c->pit_count : c->count))
            world_position(v, ai + i, (v->pit_lane ? c->pits : c->road) + v->unit, tables);
    }
}

/* 2ae46 and 2b16c. The driver's automatic brakes use the same bend
   correction and off-line penalty as a car on the computer racing line. */
static int planned_speed(SessionCar *v, Opponent *ai, const Circuit *c, Event *e,
                         const RoadUnit *path, int *slide_factor) {
    RaceCar *car = &v->car;
    const RoadUnit *r = (v->pit_lane ? c->pits : c->road) + v->unit;
    /* 2ae1a, 2b0cc. Track command 42 sets the pit approach speed. */
    if ((r->markers & 1) && (car->direction & 160) == 128) {
        ai->correction = 0;
        car->target_speed = (int16_t)maximum(939, (int16_t)c->parameters[2]);
        /* $2b0f4 bypasses the marked-corner penalty. D3 still
           holds the previous lateral calculation for $2b242. */
        return slide_factor ? *slide_factor : 0;
    }
    unsigned plan = (uint16_t)circuit_word(path->extra);
    if ((plan & 63) != ai->bend) {
        ai->bend = (uint8_t)(plan & 63);
        ai->correction =
            (int16_t)select_target_speed(v, c, e, ai->bend, ai->practice != 0, slide_factor);
    }
    int target = (int)(plan >> 6) * 32 + ai->correction;
    int deviation = (r->flags_z & 8) ? abs(v->lateral - v->line_offset) >> 1 : 0;
    target -= deviation;
    car->target_speed = (int16_t)minimum(32767, maximum(939, target));
    return deviation;
}

/* $2b986..2ba52 and $2ae06. The projected distance at +1c includes
   curvature. Keep the unadjusted value at +0c. A following driver's
   braking decision uses this car's actual change of speed at +72. */
void update_player_motion(SessionCar *v, Opponent *ai, const Circuit *c, Event *e, int speed,
                          int shift) {
    if (v->unit + 1 >= (v->pit_lane ? c->pit_count : c->count))
        return;
    const RoadUnit *r = (v->pit_lane ? c->pits : c->road) + v->unit;
    int curve = circuit_word(r->curvature) * v->lateral;
    ai->advance = (int16_t)(v->distance + (curve >> 15));
    ai->span = (int16_t)maximum(16, 1024 - (curve >> 14));
    ai->acceleration = (int16_t)(v->car.speed - speed);
    /* $2ae1a. The braking aid follows the current road even when
       the driver enters the pit lane without requesting service. */
    if (v->pit_lane && v->unit + shift >= 0 && v->unit + shift < c->pit_count - 1)
        r += shift;
    planned_speed(v, ai, c, e, r, NULL);
}

/* $2c56c check_downshift_rpm. True when the next lower gear stays
   below the rpm at $34374 at the current speed. */
static bool check_downshift_rpm(const RaceCar *car, const CarSetup *setup, const uint8_t *p) {
    return car->gear >= 2 &&
           (gear_ratio(setup, car->gear - 1) * car->speed >> 13) < circuit_word(p + 0x34374);
}

/* $2c372 choose_test_gear. In a live race, ask for a gear change by
   pressing fire. The direct gear changes and $2c5ac check_upshift_rpm
   are taken only in the setup test ($2c370 nonzero; powertrain.c). */
static void choose_test_gear(RaceCar *car, const CarSetup *setup, const uint8_t *p) {
    if (car->transmission & SHIFT_HELD)
        return;
    int gear = car->gear;
    if (car->controls & ACCELERATE) {
        if (gear < 1 || car->rpm < 8000 ||
            (car->rpm >= circuit_word(p + 0x34372) && !(car->transmission & SLIDING) &&
             abs(car->speed) >= circuit_word(p + 0x34388) && gear < 6))
            car->controls |= SHIFT;
    } else if (car->rpm < circuit_word(p + 0x34376 + gear * 2) &&
               ((car->controls & BRAKE) || !(car->transmission & SLIDING)) && gear > 1 &&
               check_downshift_rpm(car, setup, p)) {
        car->controls |= SHIFT;
    }
}

/* $359ec check_following_car_gap. True when the car in the next slot of
   the physical order is fewer than four sections behind. The 2ac40 pass
   moves cars in that order, so the car behind hasn't moved yet and the
   value cached at the end of update_flagged_traffic is the same. */
static bool check_following_car_gap(const Opponent *a) {
    return a->close_behind != 0;
}

/* $35a3a select_computer_direction. Return true when normal steering
   can take over. */
static bool select_computer_direction(SessionCar *v, const Opponent *a, int angle) {
    RaceCar *car = &v->car;
    bool backwards = abs(angle) >= 16384;
    bool away = (angle ^ v->lateral) >= 0;
    int error = backwards ? 32768 - abs(angle) : abs(angle);
    if (!(car->direction & 1) && (v->flags & 128) && away && abs(car->speed) < 939 &&
        error >= 8192) {
        car->direction |= 1;
        car->transmission &= (uint8_t)~NEUTRAL_LATCH;
        car->gear = -1;
    }
    if (car->direction & 1) {
        if (error >= 4096 && away)
            car->controls = ACCELERATE;
        else if (car->speed >= 469)
            car->controls = BRAKE;
        else {
            car->direction &= (uint8_t)~1;
            car->gear = 1;
            return true;
        }
        return false;
    }
    if (!(car->transmission & NEUTRAL_LATCH)) {
        if (!backwards || (v->flags & 128))
            return true;
        if (car->speed >= 469) {
            car->controls = BRAKE;
            return false;
        }
        if (check_following_car_gap(a)) {
            if (!(v->flags & 64)) {
                v->flags |= 64;
                v->release_time = a->elapsed + 20000;
            }
            return false;
        }
        car->transmission |= NEUTRAL_LATCH;
        car->gear = 1;
    }
    if (!backwards && error < 8192 && !(v->flags & 128)) {
        car->transmission &= (uint8_t)~NEUTRAL_LATCH;
        return true;
    }
    bool right = abs(car->yaw_rate) >= 512 ? car->yaw_rate >= 0 : (v->lateral < 0) != backwards;
    car->controls = (uint8_t)(ACCELERATE | (right ? TURN_RIGHT : TURN_LEFT));
    return false;
}

/* $35bf8 computer_controls. The return flag ($3a8da) is set before
   forces are applied. Only a settled car pointing along the road can
   regain the line. */
static bool computer_controls(SessionCar *v, const Opponent *a, const RoadUnit *r,
                             const CarSetup *setup, const uint8_t *p) {
    RaceCar *car = &v->car;
    int heading = circuit_word(r->heading);
    int angle = (int16_t)(car->heading - heading);
    car->controls = 0;
    if (select_computer_direction(v, a, angle)) {
        bool brake;
        if (a->manoeuvre & 8) {
            int closing = a->gap + a->ahead_accel;
            brake = (a->manoeuvre & 1) ? closing < -64 : a->gap < -64 && closing < -384;
        } else {
            brake = (a->manoeuvre & 2) || ((a->manoeuvre & 1) && a->ahead_accel < -384);
        }
        car->controls =
            (brake || scale(car->target_speed, 0x3d00) <= car->speed) ? BRAKE : ACCELERATE;
        choose_test_gear(car, setup, p);
        if (abs(angle) >= 16384)
            car->controls |= v->lateral < 0 ? TURN_LEFT : TURN_RIGHT;
        else if (a->manoeuvre & 128)
            car->controls |= a->target < v->lateral ? TURN_LEFT : TURN_RIGHT;
    }
    if (abs(v->lateral) >= v->width) {
        v->line_weight = 16384;
        return false;
    }
    return !(car->transmission & SLIDING) && abs(angle) <= 8192 &&
           abs((int16_t)(heading - car->course)) <= 8192 &&
           abs((int16_t)(car->heading - car->course)) <= 3584 && car->speed >= 0 &&
           !(v->flags & 64) && (car->drive_flags & 32) && !(car->status & 32) && !car->height;
}

/* $2a9c0..$2aa94. Both recovery paths share the 15 second warning. */
static void recovery_warning(SessionCar *v, uint32_t elapsed, bool warning) {
    RaceCar *car = &v->car;
    if (warning || (car->status & 32)) {
        car->damage &= (uint8_t)~2;
        if (!(v->flags & 64)) {
            v->flags |= 64;
            v->release_time = elapsed + 15000;
        }
    } else
        v->flags &= (uint8_t)~64;
    /* $2aa56. A slow or off-road car is a hazard for traffic. */
    if (((uint16_t)car->target_speed >> 2) >= car->speed ||
        (int16_t)(abs(v->lateral) - 412) >= v->width || (v->flags & 64))
        v->flags |= 16;
    else
        v->flags &= (uint8_t)~16;
}

/* $2a934 compares the car pointer with $3a74c, independently of
   computer control. The player keeps this timeout on the run down. */
void active_driver_recovery(SessionCar *v, bool race, uint32_t elapsed, const uint8_t *program) {
    RaceCar *car = &v->car;
    /* $2a926. In timed sessions the parked pit car can wait indefinitely. */
    bool warning = !(car->engine & ENGINE_ON);
    if (!warning && car->speed < circuit_word(program + 0x34)) {
        if (v->flags & 64)
            warning = true;
        else if (race || !(car->direction & 32) || (car->flags_bc & 1)) {
            if (!(car->damage & 2)) {
                car->damage |= 2;
                v->release_time = elapsed + 20000;
            } else
                warning = v->release_time && elapsed >= v->release_time;
        }
    } else
        car->damage &= (uint8_t)~2;
    recovery_warning(v, elapsed, warning);
}

/* $2a9a0. Other drivers are judged by alignment with the line. */
void check_recovery(SessionCar *v, const Opponent *a, const RoadUnit *r) {
    RaceCar *car = &v->car;
    if ((car->engine & 64) || (a->start_state & 128))
        return;
    int heading = circuit_word(r->heading) + circuit_word(r->line_angle);
    /* $2a9b0 uses NEG.W followed by a signed branch. An exact
       half-turn remains -32768 after negation. */
    int16_t deviation = (int16_t)abs((int16_t)(car->heading - heading));
    /* $2a9ba, $2a9d4. Both branches clear the player's timeout bit. */
    car->damage &= (uint8_t)~2;
    bool warning = !(car->engine & ENGINE_ON) || (car->speed < 939 && deviation >= 0x2aaa);
    recovery_warning(v, a->elapsed, warning);
}

/* The routines that $3694e update_car_physics reaches through the
   caller's hooks for a computer car (the player's step is
   drive_with_sound). */
typedef struct ComputerStep {
    SessionCar *v;
    Opponent *a;
    const Circuit *c;
    const DriveTables *tables;
    const RoadUnit *r;
    const CarSetup *setup;
    const uint8_t *p;
    const OpponentEffects *effects;
    Driving *drive;
    bool rejoin; /* $3a8da */
} ComputerStep;

static void step_computer_controls(void *context) {
    ComputerStep *k = context;
    k->rejoin = computer_controls(k->v, k->a, k->r, k->setup, k->p);
}

static void step_tyre_surface(void *context) {
    ComputerStep *k = context;
    tyre_surface_on_track(k->v, k->r, k->tables, &k->drive->frame, k->p, k->c->options);
}

/* $3550a. Steering reads the route byte (+18), not the persistent hazard
   flags (+5e). Main-road cars start with +18 zero. */
static void step_choose_steering(void *context) {
    ComputerStep *k = context;
    SessionCar *v = k->v;
    uint8_t flags = v->flags;
    v->flags = k->a->flags;
    steer_on_road(v, &k->drive->frame, &k->drive->steering, k->c, k->tables, k->p);
    k->a->flags = v->flags;
    v->flags = flags;
}

/* $370f8. A full-physics opponent can skid on the same step
   that returns control to the racing line at $2aee6. */
static void step_skid(void *context) {
    ComputerStep *k = context;
    play_skid(k->effects ? k->effects->sound : NULL, &k->v->car, k->drive);
}

/* $2adca..$2adce, the call to $3694e for a computer car. Returns the
   rejoin flag from $35bf8 ($3a8da). */
static bool computer_car_physics(SessionCar *v, Opponent *a, const Circuit *c,
                                 const DriveTables *tables, Event *e, const uint8_t *p,
                                 const OpponentEffects *effects) {
    RaceCar *car = &v->car;
    const RoadUnit *r = (v->pit_lane ? c->pits : c->road) + v->unit;
    Driving drive = {0};
    DriveFrame *f = &drive.frame;
    CarSetup setup;
    memcpy(&setup, c->car_setup, sizeof setup);
    if (v->driver & 128)
        setup = e->setup[(v->driver & 63) - 1];
    memcpy(f->random, e->random, 5);
    f->power_scale = (int16_t)c->tuning[4];
    f->drag_scale = (int16_t)c->tuning[5];
    f->conditions = a->qualifying ? 0 : (int16_t)e->weather[e->track];
    f->alternate_curve = a->qualifying; /* $74066 bit 6, including recovery */
    init_axles(f, &drive.rear, &drive.front);
    drive.steering.mode = a->mode;
    drive.steering.blend = a->steering_blend;
    ComputerStep step = {v, a, c, tables, r, &setup, p, effects, &drive, false};
    PhysicsCalls calls = {.context = &step,
                          .computer_controls = step_computer_controls,
                          .tyre_surface = step_tyre_surface,
                          .choose_steering = step_choose_steering,
                          .skid = step_skid,
                          .road_heading = (int16_t)circuit_word(r->heading)};
    update_car_physics(car, &setup, f, &drive.rear, &drive.front, tables, &calls);
    a->steering_blend = drive.steering.blend;
    memcpy(e->random, f->random, 5);
    return step.rejoin;
}

/* $26422 update_car_road_pointer. Location reads the route byte (+18). */
static void update_car_road_pointer(SessionCar *v, Opponent *a, const Circuit *c,
                                    const DriveTables *tables) {
    uint8_t flags = v->flags;
    v->flags = a->flags;
    locate_car(v, c, tables);
    a->flags = v->flags;
    v->flags = flags;
}

/* $288e4 apply_pit_guide_offset. Shift the line reference in A1 by the
   team's pit box offset ($26f9e, from $28896). */
static const RoadUnit *apply_pit_guide_offset(const SessionCar *v, const Circuit *c,
                                              const RoadUnit *r, int shift) {
    if (shift && v->pit_lane && v->unit + shift >= 0 && v->unit + shift < c->pit_count - 1)
        return r + shift;
    return r;
}

/* $2ba98 interpolate_selected_line_offset. As $2ba6e, but along the
   line reference in A1. */
static void interpolate_selected_line_offset(SessionCar *v, const Opponent *a,
                                             const RoadUnit *path) {
    int line = circuit_word(path->line_offset);
    int delta = (int16_t)(circuit_word(path[1].line_offset) - line);
    v->line_offset = (a->flags & 16) ? 0 : (int16_t)(line + scale(delta, v->fraction));
}

/* $2a7aa evaluate_car_driving_state. $2a934 handles the car at $3a74c,
   $2a9a0 every other driver. */
static void evaluate_car_driving_state(SessionCar *v, const Opponent *a, const RoadUnit *r,
                                       const uint8_t *p, const OpponentEffects *effects) {
    if (effects && effects->active_driver) {
        if (!(v->car.engine & 64) && !(a->start_state & 128))
            active_driver_recovery(v, !a->practice, a->elapsed, p);
    } else
        check_recovery(v, a, r);
}

/* $2607c leave_world_coordinates */
static void leave_world_coordinates(SessionCar *v) {
    v->car.transmission &= (uint8_t)~1;
    v->car.direction &= (uint8_t)~64;
    v->flags &= (uint8_t)~32;
    if (!(v->flags & 1))
        v->flags &= (uint8_t)~16;
}

/* $2adca..$2aeec, the full-physics branch of 2ac40. Computer drivers
   use a single full step. */
static int recover_car(SessionCar *v, Opponent *a, const Circuit *c, const DriveTables *tables,
                       Event *e, const uint8_t *p, const RoadUnit *path,
                       const OpponentEffects *effects) {
    RaceCar *car = &v->car;
    int shift = (int)(path - ((v->pit_lane ? c->pits : c->road) + v->unit));
    bool rejoin = computer_car_physics(v, a, c, tables, e, p, effects);
    /* $26426 also runs $2b986 road_position. */
    update_car_road_pointer(v, a, c, tables);
    /* 2add6. Apply the team's shift to the line reference after
       locating the car. Its physical section stays unchanged. */
    const RoadUnit *r = (v->pit_lane ? c->pits : c->road) + v->unit;
    path = r;
    if (a->flags & 128)
        path = apply_pit_guide_offset(v, c, r, shift);
    /* Without a shift this repeats the interpolation by $2b986. */
    interpolate_selected_line_offset(v, a, path);
    int curve = circuit_word(r->curvature) * v->lateral;
    a->advance = v->distance;
    a->span = (int16_t)maximum(16, 1024 - (curve >> 14));
    v->distance -= (int16_t)(curve >> 15);
    int crash = track_wall_contact(v, c, tables, p);
    /* $33696 sets the pit request before $2ae1a tests it. Damage
       on the approach can change the target speed on this very step. */
    if (crash && effects && effects->wall_impact)
        effects->wall_impact(effects->context, v, p, crash, e);
    update_car_elevation_and_pitch(v, r, tables);
    weight_car_line(v);
    int old_speed = car->speed;
    update_car_speed(car);
    a->acceleration = (int16_t)(car->speed - old_speed);
    planned_speed(v, a, c, e, path, NULL);
    if (!rejoin || ((car->direction & 64) && !(car->direction & 32))) {
        evaluate_car_driving_state(v, a, r, p, effects);
        return crash;
    }
    leave_world_coordinates(v);
    car->course = (uint16_t)line_heading(v, r, a->flags & 16 ? NULL : path);
    car->steering_angle = (int16_t)(car->heading - car->course);
    return crash;
}

/* 2af52. Advance on the planned line until a slide requires full physics. */
static void follow_racing_line(SessionCar *v, Opponent *ai, const Circuit *c,
                               const DriveTables *tables, Event *e, const RoadUnit *path) {
    RaceCar *car = &v->car;
    const RoadUnit *r = (v->pit_lane ? c->pits : c->road) + v->unit;
    int old_speed = car->speed;
    int slide_factor = change_line(v, ai);
    int deviation = planned_speed(v, ai, c, e, path, &slide_factor);
    int change = requested_change(ai, car->target_speed - old_speed);
    /* 2b222. Marked corners replace the road edge or bend speed in D3
       with the driver's distance from the racing line. */
    if ((car->transmission & SLIDING) && old_speed >= 2816) {
        /* 2b242 tests the long sign immediately after SWAP, which is
           bit 13 of the original product, before taking the high word. */
        int product = ((r->flags_z & 8) ? deviation : slide_factor) * ai->turn;
        int drag = (int16_t)(product >> 14);
        if (!(product & 8192))
            drag = -drag;
        drag = (drag * 2048) >> 13;
        change = minimum(change, maximum(-768, drag));
    }
    change_speed(v, ai, c, change);
    int turn = circuit_word(r[1].heading) - circuit_word(r->heading);
    if (!(ai->flags & 16))
        turn += circuit_word(r[1].line_angle) - circuit_word(r->line_angle);
    turn = abs((int16_t)turn);
    if (turn >= 4)
        car->speed -= (int16_t)((turn * car->speed) >> 16);
    int travel = (old_speed + car->speed) >> 4;
    ai->travel = (int16_t)travel;
    int angle = circuit_word(path->line_angle);
    if (abs(angle) >= 512)
        travel = scale(travel, tables->cosine[abs(scale(angle, v->line_weight)) >> 3]);
    r = advance_section(v, ai, c, ai->advance + travel, &path);
    steer(v, ai, r, path, tables);
    world_position(v, ai, r, tables);
}

/* $27056 map_pit_progress_to_road. Scale pit sections onto the race
   distance and carry the fraction (D1) into the section (D0). */
static int map_pit_progress_to_road(const SessionCar *v, const Circuit *c, int *fraction) {
    int length = c->count - 1;
    int ratio = ((length - c->pit_entry + c->pit_exit) << 14) / (c->pit_count - 1);
    int distance = v->unit * ratio;
    *fraction += (distance & 16383) >> 8;
    int section = c->pit_entry + (distance >> 14);
    /* $27076 carries a positive overflow only. A negative fraction
       survives when a bend changes the section span at the merge. */
    while (*fraction >= 64) {
        ++section;
        *fraction -= 64;
    }
    return section;
}

/* 2ac6a..2b7fa, the per-car body of 2ac40 after the route set-up. */
static int move_opponent(SessionCar *v, Opponent *ai, const Circuit *c, const DriveTables *tables,
                         Event *e, const uint8_t *program, const RoadUnit *path,
                         const OpponentEffects *effects) {
    RaceCar *car = &v->car;
    int old_heading = car->heading;
    int origin =
        ai->in_traffic ? ai->origin : v->unit + (v->pit_lane ? c->pit_entry : 0) - v->section;
    const RoadUnit *r = (v->pit_lane ? c->pits : c->road) + v->unit;
    if (!ai->span) {
        int bend = circuit_word(r->curvature) * v->lateral;
        ai->span = (int16_t)maximum(16, 1024 - (bend >> 14));
        ai->advance = (int16_t)(v->distance + (bend >> 15));
    }
    /* 2b188 reads the leader's already updated acceleration through +7a. */
    if (ai->in_traffic && ai->index < STARTERS && ai->ahead < STARTERS && (ai->manoeuvre & 9))
        ai->ahead_accel = ai[ai->ahead - ai->index].acceleration;
    v->width = (int16_t)(((circuit_word(r->edge_x) & 63) << 5) - 256);
    int crash = false;
    if (car->transmission & 1)
        crash = recover_car(v, ai, c, tables, e, program, path, effects);
    else
        follow_racing_line(v, ai, c, tables, e, path);

    /* 2b772. Add the car's fractional position in the current section. */
    int length = c->count - 1;
    int section = v->unit, fraction = v->fraction >> 8;
    if (v->pit_lane) {
        section = map_pit_progress_to_road(v, c, &fraction);
        if (section >= length)
            section -= length;
    }
    /* $2b7a0. In practice, the pit origin can lie beyond the finish.
       The original adjusts the signed difference by at most one lap. */
    section -= origin;
    if (section < 0)
        section += length;
    if (section >= length)
        section -= length;
    v->section = (int16_t)section;
    v->progress = (int16_t)(v->section * 64 + fraction);
    unsigned wear = (unsigned)abs((int16_t)(car->heading - old_heading) * car->speed) >> 8;
    ai->wear = wear > INT32_MAX - ai->wear ? INT32_MAX : ai->wear + wear;
    ai->speed_saved = 0;
    ai->manoeuvre = 0;
    ai->mode = 0;
    return crash;
}

/* 2ac7a, 2af92, 28ffa. A released driver follows the line for their
   own box through phase 8, then the common pit lane through phase 9. */
static const RoadUnit *pit_path(SessionCar *v, Opponent *ai, const Circuit *c) {
    const RoadUnit *path = c->pits + v->unit;
    /* $2ac84 precedes $268f0. A full-physics car that just crossed
       into the pits at $265a0 gains bit 5 alone until the next pass. */
    if (!(v->car.transmission & 1))
        v->car.direction |= 160;
    unsigned side = path->flags & 3;
    bool box_path = (ai->flags & 128) != 0;
    ai->flags = side ? 0 : 16;
    if (side && side != 3)
        ai->lane = 24;
    if (v->car.shift_phase == 8 ||
        (v->car.shift_phase >= 1 && v->car.shift_phase <= 7 && box_path)) {
        ai->flags |= 128;
        int number = circuit_word(path->number) & 2047;
        int index = v->unit + pit_line_shift(c, v);
        if (index >= 0 && index < c->pit_count - 1)
            path = c->pits + index;
        if (v->car.shift_phase == 8 && (number < c->box_start || number >= c->box_end)) {
            ai->starting &= (uint8_t)~32;
            v->car.shift_phase = 9;
        }
    }
    return path;
}

int update_opponent_with_effects(SessionCar *v, Opponent *ai, const Circuit *c,
                                 const DriveTables *tables, Event *e, const uint8_t *program,
                                 const OpponentEffects *effects) {
    if (v->unit >= (v->pit_lane ? c->pit_count : c->count) - 1 || (v->car.status & 0xc0))
        return 0;
    const RoadUnit *path;
    if (v->pit_lane)
        path = pit_path(v, ai, c);
    else {
        /* 2af66. Retain the pit request until clear of the marked merge. */
        path = c->road + v->unit;
        if ((v->car.direction & 128) && (v->car.engine & 4) && !(path->markers & 3)) {
            v->car.direction &= (uint8_t)~128;
            v->car.drive_flags &= (uint8_t)~4;
        }
        ai->flags = 0;
    }
    return move_opponent(v, ai, c, tables, e, program, path, effects);
}

int update_opponent_with_sound(SessionCar *v, Opponent *ai, const Circuit *c,
                               const DriveTables *tables, Event *e, const uint8_t *program,
                               RaceSound *sound) {
    OpponentEffects effects = {.sound = sound};
    return update_opponent_with_effects(v, ai, c, tables, e, program, &effects);
}

int update_opponent(SessionCar *v, Opponent *ai, const Circuit *c, const DriveTables *tables,
                    Event *e, const uint8_t *program) {
    return v->pit_lane ? 0 : update_opponent_with_sound(v, ai, c, tables, e, program, NULL);
}

int update_pit_opponent(SessionCar *v, Opponent *ai, const Circuit *c, const DriveTables *tables,
                        Event *e, const uint8_t *program) {
    return v->pit_lane ? update_opponent_with_sound(v, ai, c, tables, e, program, NULL) : 0;
}

/* $290e8 initialise_car_sort. Physical order is independent of the scored position. */
bool sort_traffic(Session *s) {
    bool changed = false;
    for (int i = 1; i < STARTERS; ++i) {
        int j = i;
        uint8_t id = s->car_order[i];
        SessionCar *v = &s->cars[id];
        while (j) {
            SessionCar *prev = &s->cars[s->car_order[j - 1]];
            if (prev->section > v->section ||
                (prev->section == v->section && prev->fraction >= v->fraction))
                break;
            s->car_order[j] = s->car_order[j - 1];
            --j;
        }
        changed |= j != i;
        s->car_order[j] = id;
    }
    return changed;
}

/* $27786 clear_grid_line_flags, the second entry of $2779c. The partner
   comes from $3a758, the +82 pointer saved before the pass at $280bc.
   One car leaving formation can release its grid neighbour too. */
static void clear_grid_line_flags(Session *s, Opponent *ai, int id, int mate) {
    RaceCar *car = &s->cars[id].car;
    car->drive_flags = (uint8_t)((car->drive_flags & ~64) | 8);
    /* $277ac. Without a partner, +82 is left unchanged. */
    if (mate >= STARTERS)
        return;
    ai[id].paired = STARTERS;
    if (ai[mate].lane || ai[mate].paired != id)
        return;
    car = &s->cars[mate].car;
    if (car->drive_flags & 64) {
        car->drive_flags = (uint8_t)((car->drive_flags & ~64) | 8);
        ai[mate].paired = STARTERS;
    }
}

/* $2779c release_car_from_grid_line */
static void release_car_from_grid_line(Session *s, Opponent *ai, int id) {
    clear_grid_line_flags(s, ai, id, ai[id].paired);
}

/* 28202. Convert a gap in 64ths of a section to the permitted
   change of speed. A negative value requests braking. */
static int follow_gap(const SessionCar *v, const SessionCar *ahead, int gap, const Opponent *a,
                      const Opponent *b) {
    int speed = ahead->car.speed;
    int own = v->car.speed;
    /* 2b7cc first stores speed squared after the initial movement.
       Until then +68 is zero even though +10 holds a launch speed. */
    int square = a->in_traffic ? speed_square(v, a) : 0;
    gap -= 112 + ((v->flags & 8) ? 40 : 0);
    int limit;
    if (gap <= 0) {
        speed = (int16_t)(speed + 8 * gap);
        int difference = abs(speed * speed - square) >> 4;
        limit = difference >= 4096 ? 768 : difference >> 3;
    } else {
        int difference = a->in_traffic ? abs((speed_square(ahead, b) - square) >> 4) : 0;
        int quotient = difference / (2 * gap);
        limit = quotient > 32767 ? 768 : minimum(768, quotient >> 3);
    }
    return speed < own ? -limit : limit;
}

static int evaluate_car_ahead(SessionCar *v, Opponent *a, SessionCar *other, Opponent *b,
                       const RoadUnit *road, const Circuit *c);

/* $274ea compare_nearby_traffic. A3 is restored at return but D0 retains the last distance
   examined, even if the lane was clear and the grid forbids moving. */
static bool compare_nearby_traffic(Session *s, Opponent *ai, int index, int lane, const int *lanes,
                       int *last_gap, const RoadUnit *road, const Circuit *c) {
    int id = s->car_order[index];
    SessionCar *v = &s->cars[id];
    if ((v->car.transmission & SLIDING) && abs((int16_t)(v->car.heading - v->car.course)) >= 768)
        return true;
    int other = lanes[lane / 8 + 2];
    int sections = other >= 0 ? s->cars[other].section - v->section : 0;
    bool nearby = other >= 0 && (uint16_t)sections < 25;
    int gap = nearby ? (int16_t)(s->cars[other].progress - v->progress) : sections;
    if (other >= 0 && last_gap)
        *last_gap = gap;
    int blocker = nearby && gap < 80 ? other : -1;
    /* 27554. A car alongside takes priority over braking for a car
       further ahead. Check behind before calculating the speed limit. */
    for (int k = index + 1; blocker < 0 && k < STARTERS; ++k) {
        int behind = s->car_order[k];
        int offset = s->cars[behind].section - v->section;
        bool close = (uint16_t)offset < 25;
        if (close)
            offset = (int16_t)(s->cars[behind].progress - v->progress);
        if (last_gap)
            *last_gap = offset;
        if (!close || offset < -80)
            break;
        if (ai[behind].lane == lane)
            blocker = behind;
    }
    if (blocker < 0 && other >= 0 && other != lanes[ai[id].lane / 8 + 2]) {
        if (last_gap)
            *last_gap = gap;
        if (!nearby)
            return true;
        ai[id].gap = (int16_t)follow_gap(v, &s->cars[other], gap, ai + id, ai + other);
        if (ai[id].gap < -384)
            blocker = other;
    }
    if (blocker >= 0) {
        evaluate_car_ahead(v, ai + id, &s->cars[blocker], ai + blocker, road, c);
        /* 2769c. Pairing can put us in the requested lane already. */
        return ai[id].lane == lane;
    }
    return true;
}

/* 2801c. Compare distance available before the bend with the distance
   needed to draw alongside at the present closing rate. */
static bool can_pass(const SessionCar *v, const SessionCar *other, const Opponent *a,
                     const Opponent *b, const RoadUnit *r, int gap) {
    int speed = v->car.speed, delta = speed - other->car.speed;
    /* $27b86, $27d32. Retain the outer lane beside a nearby
       hazard, even when the normal overtaking test would fail. */
    if ((other->flags & 16) && (gap < 400 || (delta >> 4) >= gap - 64))
        return true;
    if (delta < 0 || (r->flags_z & 4) || (r->number[0] & 16) || (a->manoeuvre & 4))
        return false;
    int distance = (r->flags_x & 127) * 64;
    int square = speed_square(v, a);
    int drag = ((square >> 15) * v->car.draft) >> 16;
    int accel = a->acceleration - b->acceleration - scale(drag, 12288);
    if (accel < 0)
        accel >>= 1;
    int gain = (int16_t)((delta * speed + (uint32_t)(accel * 4 * distance) * 16) >> 16);
    return (gap + 32) * (square >> 16) < gain * distance;
}

/* $2708e calculate_lateral_separation. MOVE.B reads the high byte of the lateral word before NEG.B. */
static int calculate_lateral_separation(const SessionCar *v, const SessionCar *other) {
    return other->width - abs(other->lateral) < 768 ? (int8_t)-(other->lateral >> 8)
                                                    : (v->lateral - other->lateral) >> 8;
}

/* 27116 and 28148. Project our line onto the other car's road section. */
static int projected_line(const SessionCar *v, const SessionCar *other) {
    int line = other->line_offset;
    if (v->car.drive_flags & 64)
        line = (line + (v->car.drive_flags & 16 ? -v->width : v->width)) >> 1;
    int edge = (v->car.direction & 8) ? -other->width : other->width;
    return v->line_weight < 0 ? v->lateral : edge + scale(line - edge, v->line_weight);
}

/* $270c6 adjust_pit_traffic_target. A car entering the pits still
   occupies a lane on the main road. Translate its lateral position back
   to the road before leaving passing room. $27102 leaves this target in
   D0 for the following brake decision at $281ce or $281e6. */
static int adjust_pit_traffic_target(const SessionCar *v, Opponent *a, const SessionCar *other,
                                     const Circuit *c, int gap) {
    if ((v->car.direction & 32) || !(other->car.direction & 32))
        return gap;
    int unit = alternate_road_unit(c, other);
    if (unit < 0 || unit >= c->count - 1)
        return gap;
    int position = other->lateral + pit_lane_lateral_offset(c, c->road + unit);
    a->target = (int16_t)(position + (position < 0 ? 848 : -848));
    a->manoeuvre |= 192;
    a->mode |= 16;
    return a->target;
}

/* $274aa select_passing_side. Without room off track, the car alongside
   or the car being caught at a corner must yield. */
static void select_passing_side(const SessionCar *v, Opponent *a, Opponent *b,
                                const RoadUnit *road, int gap) {
    if (gap >= -12) {
        if (gap < 72)
            a->manoeuvre |= 2;
    } else if ((road->flags_z & 4) && (v->lateral ^ v->line_offset) >= 0)
        b->manoeuvre |= 2;
}

/* $276ec check_passing_clearance. At a corner, pair two cars that are
   neither on the grid nor in another lane. True when they were paired. */
static bool check_passing_clearance(SessionCar *v, Opponent *a, SessionCar *other, Opponent *b,
                                    const RoadUnit *road) {
    if (!(road->flags_z & 4) || ((v->car.drive_flags | other->car.drive_flags) & 64) || b->lane)
        return false;
    v->car.drive_flags |= 72;
    other->car.drive_flags |= 72;
    a->lane = b->lane = 0;
    a->paired = b->index;
    b->paired = a->index;
    if (v->lateral < other->lateral) {
        v->car.drive_flags |= 16;
        other->car.drive_flags &= (uint8_t)~16;
    } else {
        other->car.drive_flags |= 16;
        v->car.drive_flags &= (uint8_t)~16;
    }
    return true;
}

/* $2710e evaluate_car_ahead */
static int evaluate_car_ahead(SessionCar *v, Opponent *a, SessionCar *other, Opponent *b,
                       const RoadUnit *road, const Circuit *c) {
    int other_lane = b->lane;
    int x = projected_line(v, other);
    int gap = (int16_t)(other->progress - v->progress);
    int separation = x - other->lateral;
    bool left = separation < 0;
    int side = a->lane - other_lane;
    if (!side || (v->flags & 32) || (other->flags & 48)) {
        /* $2719a..271c2 */
        if ((v->car.direction ^ other->car.direction) & 32)
            return adjust_pit_traffic_target(v, a, other, c, gap);
        side = calculate_lateral_separation(v, other);
    }
    if (abs(gap) >= 64 && side < 0 && !left) {
        int time = gap < 0 ? gap + 64 : gap - 64;
        if (separation < 128 ||
            (v->car.speed - other->car.speed) * (848 + separation) < 48000 * time)
            left = true;
    } else if (abs(gap) >= 64 && side >= 0 && left)
        left = false;
    int lane_centre = v->line_offset + a->lane * 96;
    /* $2725a, $27366. Once clear of a slow car, or in the pits, do
       not move back towards it to restore the preferred lane offset. */
    if (abs(separation) >= 832 && (left == (separation < 0)) &&
        (abs(separation) <= 960 || abs(other->lateral) >= other->width || (other->flags & 16) ||
         (v->car.direction & 32) || abs(v->lateral) + 256 >= v->width ||
         (left ? lane_centre <= v->lateral : lane_centre >= v->lateral))) {
        if (abs(v->lateral) <= v->width || abs(gap) < 80)
            return gap;
        a->target = (int16_t)(v->lateral < 0 ? -v->width : v->width);
    } else {
        int target = other->lateral + (left ? -848 : 848);
        bool corner = (road->flags_z & 4) != 0;
        /* $272c4 / $273d4 jump directly to $2740c when the requested
           offset runs off track beside a car under full physics. */
        bool outside = left ? target < -other->width : target > other->width;
        bool ask_other = !outside && corner && !other_lane;
        if (outside && !(other->flags & 32)) {
            target = left ? -other->width : other->width;
            ask_other = true;
            select_passing_side(v, a, b, road, gap);
        }
        /* 272d8, 273e6. If we cannot leave enough room by moving
           alone, the other driver must also change line. */
        if (ask_other && gap < 48) {
            if (check_passing_clearance(v, a, other, b, road))
                return gap;
            b->target = (int16_t)(target + (left ? 848 : -848));
            b->mode |= 8;
            b->manoeuvre |= 192;
        }
        target += v->lateral - x;
        if (abs(v->lateral) > v->width && abs(gap) >= 80)
            target = bounded(target, v->width);
        a->target = (int16_t)target;
    }
    a->manoeuvre |= 192;
    a->mode |= 16;
    return gap;
}

/* $27f4c, $28796. The wake extends six sections. Cap at 256
   before scaling by the fixed timestep at $34392. */
static void slipstream(SessionCar *v, const SessionCar *ahead) {
    int gap = (int16_t)(ahead->progress - v->progress);
    int wake = (int16_t)(384 - gap);
    if (abs((int16_t)(v->lateral - ahead->lateral)) < 512 && wake >= 0)
        v->car.draft = (int16_t)(minimum(256, wake) * 4);
}

/* $28718 update_player_slipstream. A physical car can pick up a tow from any car in front.
   The independent closing-speed check releases the steering guide. */
void check_slipstream(Session *s, int index, const Circuit *c) {
    SessionCar *v = &s->cars[index];
    RaceCar *car = &v->car;
    if (!(car->transmission & 1) || (car->status & 192))
        return;
    car->flags_bc &= (uint8_t)~16;
    if (car->transmission & COMPUTER_CONTROL)
        return;
    int speed = maximum(2816, car->speed);
    int width = v->width;
    if (v->unit < (v->pit_lane ? c->pit_count : c->count)) {
        const RoadUnit *road = (v->pit_lane ? c->pits : c->road) + v->unit;
        width = (circuit_word(road->edge_x) & 63) * 32 - 256;
    }
    int i = 0;
    while (i < STARTERS && s->car_order[i] != index)
        ++i;
    while (i > 0) {
        const SessionCar *other = &s->cars[s->car_order[--i]];
        if (other->car.status & 128)
            continue;
        int sections = (int16_t)(other->section - v->section);
        if (sections < 0)
            break;
        if (!car->draft && sections < 7)
            slipstream(v, other);
        if (sections > (speed >> 10))
            break;
        int edge = (other->car.direction & 32) ? 640 : width + 1024;
        int closing = (int16_t)(speed - other->car.speed);
        if (abs(other->lateral) >= edge || closing <= 0 ||
            ((car->direction ^ other->car.direction) & 32))
            continue;
        int gap = (int16_t)(other->progress - v->progress);
        if (gap >= 48 && closing * 512 >= gap * minimum(speed, 8192)) {
            car->flags_bc |= 16;
            break;
        }
    }
}

/* 27f1a, 281ba. Account for slipstream, closing speed and the car
   immediately ahead slowing on the approach to a corner. */
static void follow_car(Session *s, Opponent *ai, int index, int ahead, const RoadUnit *road,
                       const int *lanes, const Circuit *c) {
    int id = s->car_order[index];
    SessionCar *v = &s->cars[id], *other = &s->cars[ahead];
    Opponent *a = ai + id;
    a->ahead = (uint8_t)ahead;
    a->ahead_accel = ai[ahead].acceleration;
    int gap = (int16_t)(other->progress - v->progress);
    int own = v->car.speed, speed = other->car.speed;
    int closing = ((speed_square(v, a) >> 16) - (speed_square(other, ai + ahead) >> 16)) >> 1;
    if ((a->travel >> 4) >= gap - 64 || closing >= gap - 64)
        a->manoeuvre |= 1;
    slipstream(v, other);
    bool brake =
        (road->flags_z & 4) || (road->number[0] & 16) || (a->manoeuvre & 4) || a->lane == 24;
    int approach = (own - speed) >> 4;
    /* 27f8e. A slow or stranded car can be passed even in a braking
       zone. Choose a side by its lateral position, not the next bend. */
    bool hazard = (other->flags & 16) && (gap < 400 || approach >= gap - 64);
    if (hazard)
        brake = false;
    else if (brake || (approach >= gap - 64 && (approach >> 1) >= gap - 64))
        goto braking;
    if (hazard && abs(a->lane) >= 16) {
        a->outer = STARTERS;
        gap = evaluate_car_ahead(v, a, other, ai + ahead, road, c);
    } else if (hazard || (approach >= gap - 64 && abs(a->lane) < 16 &&
                          can_pass(v, other, a, &ai[ahead], road, gap))) {
        bool left = hazard ? calculate_lateral_separation(v, other) < 0 : (road->flags_x & 128) != 0;
        int lane = a->lane ? a->lane * 2 : left ? -8 : 8;
        bool grid = (v->car.drive_flags & 64) != 0;
        int mate = a->paired;
        if (a->lane)
            a->outer = (uint8_t)ahead;
        else
            a->paired = (uint8_t)ahead;
        if (!compare_nearby_traffic(s, ai, index, lane, lanes, &gap, road, c)) {
            if (other->flags & 16) {
                gap = evaluate_car_ahead(v, a, other, ai + ahead, road, c);
            }
        } else if (!grid || (left == ((v->car.drive_flags & 16) != 0))) {
            if (grid) {
                clear_grid_line_flags(s, ai, id, mate);
                if (mate < STARTERS)
                    other = &s->cars[mate];
            }
            a->lane = (int16_t)lane;
            /* 2710e reloads D0 from the two cars on a successful pass. */
            gap = evaluate_car_ahead(v, a, other, ai + (other - s->cars), road, c);
        }
    }
    /* 2813e. Once clear laterally, or below the crawl speed, allow
       the car to pull away instead of queuing behind the obstruction. */
    if ((other->flags & 16) && (abs(projected_line(v, other) - other->lateral) >= 832 || own < 939))
        return;
    if (road->flags_z & 8)
        brake = true;
    if (!brake) {
        if (v->flags & 8) {
            if (gap >= 144) {
                v->flags &= 247;
                return;
            }
        } else {
            if (gap >= 104 || ai[other - s->cars].acceleration >= a->acceleration)
                return;
            v->flags |= 8;
        }
    }
braking:
    a->manoeuvre |= 8;
    /* 28208 reloads the distance to the original car ahead for braking. */
    gap = (int16_t)(other->progress - v->progress);
    a->gap = (int16_t)follow_gap(v, other, gap, a, ai + (other - s->cars));
}

/* 282ce, 2834e. Follow the pit approach or return to the driver's
   preferred offset from the racing line. */
static void guide_car(SessionCar *v, Opponent *ai, const Circuit *c) {
    if (ai->manoeuvre & 128)
        return;
    bool check_lane = true;
    if (v->car.direction & 128) {
        unsigned markers = c->road[v->unit].markers;
        bool entry = (markers & 1) != 0;
        /* $282fc branches directly to $2834e at an exit marker
           when this car has yet to enter the pit lane. */
        check_lane = !(markers & 2);
        if (entry || ((markers & 2) && (v->car.engine & 4))) {
            /* $6ac52 retains all the width bits on entry. Only the exit
               at $6ac6a uses the packed six-bit width from the road. */
            if (entry)
                ai->target = c->pit_entry_offset;
            else {
                int offset = (circuit_word(c->road[c->pit_exit].edge_x) & 63) * 32 - 640;
                ai->target = (int16_t)((c->options & 8) ? -offset : offset);
            }
            ai->flags |= 4;
            v->flags |= 32;
            ai->manoeuvre |= 128;
            ai->mode |= 1;
            return;
        }
    }
    /* $2834e..28362 compares a signed word after NEG.W. Opposite
       extremes of the line weight leave -32768 negative. */
    int16_t offset = (int16_t)(v->line_weight - v->consistency);
    if ((check_lane && ai->lane) || (int16_t)abs(offset) <= 768)
        return;
    int line = v->line_offset;
    if (v->car.drive_flags & 64)
        line = (line + (v->car.drive_flags & 16 ? -v->width : v->width)) >> 1;
    int edge = v->car.flags_bc & 2 ? -v->width : v->width;
    ai->target = (int16_t)(edge + scale(line - edge, v->consistency));
    ai->manoeuvre |= 128;
    ai->mode |= 1;
}

/* $28594..$2862e. Compare displacements from the line on the main
   circuit, or from the pit centre where the two streams overlap. */
static bool same_path(const SessionCar *v, const SessionCar *other, const Opponent *a,
                      const Opponent *b, const Circuit *c) {
    int distance;
    if (!v->pit_lane && !other->pit_lane)
        distance = v->lateral - v->line_offset - other->lateral + other->line_offset;
    else if (v->pit_lane && other->pit_lane)
        distance = v->lateral - other->lateral;
    else {
        const SessionCar *road = v->pit_lane ? other : v;
        const SessionCar *pit = v->pit_lane ? v : other;
        if (!((v->pit_lane ? a : b)->flags & 16))
            return false;
        int offset = road->width - 384;
        distance = road->lateral + ((c->options & 2) ? offset : -offset) - pit->lateral;
    }
    return abs((int16_t)distance) <= 768;
}

/* $28566 scan_adjacent_cars. A physical car can be between lanes. Find its nearest
   predecessor, then mark it as a possible leader for each car behind. */
static void scan_adjacent_cars(const Session *s, Opponent *ai, int index, const Circuit *c,
                            int *leaders) {
    int id = s->car_order[index];
    const SessionCar *v = &s->cars[id];
    for (int k = index - 1; k >= 0; --k) {
        int other = s->car_order[k];
        const SessionCar *w = &s->cars[other];
        if (w->car.status & 128)
            continue;
        if (w->section > v->section + 25)
            break;
        if (same_path(v, w, ai + id, ai + other, c)) {
            /* $28632, $28706. The +7a pointer persists when a driver
               queues at a shared stand instead of following a lane. */
            leaders[id] = other;
            ai[id].ahead = (uint8_t)other;
            break;
        }
    }
    for (int k = index + 1; k < STARTERS; ++k) {
        int other = s->car_order[k];
        const SessionCar *w = &s->cars[other];
        if (w->car.status & 128)
            continue;
        if (w->section <= v->section - 25)
            break;
        if (same_path(v, w, ai + id, ai + other, c)) {
            leaders[other] = id;
            ai[other].ahead = (uint8_t)id;
        }
    }
}

/* $39efc choose_marshal_side. Use the narrower verge unless a barrier
   forces the foreground position. Positive displacement denotes the right. */
static void choose_marshal_side(Marshal *post, const RoadUnit *r) {
    bool left = r->margins[0] < r->margins[1];
    int width = r->margins[left ? 0 : 1] * 8;
    if ((r->flags & (left ? 32 : 16)) || width >= 80) {
        width = 48;
        post->position |= 128;
    }
    width += 304;
    if (width < 100)
        width = 100;
    post->offset = (int16_t)(left ? -width : width);
}

/* $39dd0 place_marshal_flag. Walk clear of an occupied object slot. A
   caution can replace a green flag, but the first yellow in each sector
   takes precedence. The road object writes, $3a032 remove_marshal_flag
   and $39f86 update_sector_caution are modelled by the post table here
   and by the flagged road copy in update_flagged_traffic. CELEBRATION
   stands for the $3a75e flag set by $3a244. */
static void place_marshal_flag(MarshalFlags *flags, const SessionCar *v, const Circuit *c, int step,
                               int colour, bool celebration, bool finish) {
    int length = c->count - 1;
    if ((v->car.direction & 32) || v->unit >= length || (c->road[v->unit].number[0] & 32))
        return;
    int unit = ((v->unit + step) % length + length) % length;
    const RoadUnit *r = &c->road[unit];
    /* $39d74 installs object 16 at unit zero. A marshal must walk
       past the chequered flag even if the original road slot was empty. */
    for (int n = 0; (!unit && finish) || ((r->flags & 128) && r->object != 2); ++n) {
        if (n == length)
            return;
        unit = (unit + (step < 0 ? length - 1 : 1)) % length;
        r = &c->road[unit];
    }
    int sector = unit / 32;
    if ((r->number[0] & 32) || sector >= length / 32)
        return;
    Marshal *post = &flags->post[sector];
    if (post->offset && (post->colour == 3 || colour != 3))
        return;
    post->position = (uint8_t)(unit & 31);
    post->colour = (uint8_t)colour;
    choose_marshal_side(post, r);
    if (celebration)
        post->position |= 64;
}

/* $2a9d4. The incident is signalled once when +5e bit 6 is set. The
   pit-lane test is a C guard: the car's unit then indexes the pit road. */
void signal_incident(MarshalFlags *flags, const SessionCar *v, const Circuit *c, bool finish) {
    if (v->pit_lane)
        return;
    place_marshal_flag(flags, v, c, -64, 3, false, finish);
    place_marshal_flag(flags, v, c, -32, 3, false, finish);
    place_marshal_flag(flags, v, c, -10, 3, false, finish);
    place_marshal_flag(flags, v, c, 32, 15, false, finish);
}

/* $2aa96 calculate_race_distance for a car on the road. The pit-lane
   branch at $2aad8 is not reached from $29276, which skips pit cars. */
static int calculate_race_distance(const SessionCar *v, int lap, const Circuit *c) {
    int length = c->count - 1;
    int halfway = circuit_word(c->road[length / 2].number) & 2047;
    int unit = circuit_word(c->road[v->unit].number) & 2047;
    --lap;
    if ((v->car.direction & 2) && unit >= halfway)
        --lap;
    return lap * length + unit;
}

/* $29276 find_furthest_car. Take the last equal distance. Pit-lane cars
   have zero distance in this pass. */
static int find_furthest_car(const Session *s, const Timing *timing, const Circuit *c) {
    int leader = 0, farthest = INT32_MIN, length = c->count - 1;
    for (int i = 0; i < STARTERS; ++i) {
        const SessionCar *v = s->cars + i;
        int distance = 0;
        if (!(v->car.direction & 32) && v->unit < length)
            distance = calculate_race_distance(v, timing->cars[i].lap, c);
        if (distance >= farthest) {
            farthest = distance;
            leader = i;
        }
    }
    return leader;
}

/* $3a244 place_celebration_flag. Wave a random colour ahead of the car. */
static void place_celebration_flag(MarshalFlags *flags, const SessionCar *v, const Circuit *c,
                                   uint8_t *random, const uint8_t *program) {
    int colour = program[0x3a26c + (race_random(random) & 7)];
    place_marshal_flag(flags, v, c, 80, colour, true, true);
}

/* $3a22c check_finish_celebration. */
void celebration_flag(MarshalFlags *flags, const Session *s, const Timing *timing, const Circuit *c,
                      uint8_t *random, const uint8_t *program) {
    if (c->count - 1 <= 0)
        return;
    const SessionCar *v = s->cars + find_furthest_car(s, timing, c);
    if (!(v->car.direction & 32))
        place_celebration_flag(flags, v, c, random, program);
}

/* $3a0ea retire_unused_marshal_flags. Inspect one car for the current post per tick. Keep the
   post if a stranded car is still near it, otherwise resume the scan
   on the next tick until all 26 cars have passed the test. */
void check_marshal_flags(MarshalFlags *flags, const Session *s, int count) {
    if (!count)
        return;
    Marshal *post = &flags->post[flags->sector];
    if (post->offset && !(post->position & 64)) {
        const SessionCar *v = &s->cars[flags->driver];
        int distance = (v->unit / 32 + 1 + count - flags->sector) % count;
        if (!(v->flags & 64) || (v->car.status & 192) || (v->car.direction & 32) || distance > 3) {
            if (++flags->driver < STARTERS)
                return;
            post->offset = 0; /* $3a032 remove_marshal_flag */
        }
    }
    flags->driver = 0;
    for (int i = 0; i < 3; ++i) {
        flags->sector = (uint16_t)((flags->sector + 1) % count);
        if (flags->post[flags->sector].offset)
            break;
    }
}

/* $29022 rotate_car_order. Start the list at the car after the largest
   gap. $29060 also rewrites each driver's +66 index, which the port
   derives from the list position. */
static void rotate_car_order(Session *s, int split) {
    uint8_t order[STARTERS];
    memcpy(order, s->car_order, sizeof order);
    for (int i = 0; i < STARTERS; ++i)
        s->car_order[i] = order[(i + split) % STARTERS];
}

/* $296a0 find_team_mate. The other registered car in our box ($3bc
   table), or -1. A car leaves the table when it becomes inactive. */
static int find_team_mate(const Session *s, int id) {
    for (int k = 0; k < STARTERS; ++k)
        if (k != id && s->cars[k].box == s->cars[id].box && !(s->cars[k].car.status & 128))
            return k;
    return -1;
}

/* $277e2 update_traffic, renamed because the public update_traffic is
   the flag-free entry point. Follow each lane from front to back. Choose
   a new origin inside the largest clear part of the road, then rotate
   the list. */
static void update_traffic_lanes(Session *s, Opponent ai[STARTERS], const Circuit *c,
                                 const Timing *timing, const MarshalFlags *flags) {
    int length = c->count - 1;
    int previous = s->car_order[STARTERS - 1];
    int largest = -1, split = 0;
    int left = -1, right = -1, lanes[7] = {-1, -1, -1, -1, -1, -1, -1};
    int leaders[STARTERS];
    for (int i = 0; i < STARTERS; ++i) {
        ai[i].manoeuvre = 0;
        leaders[i] = -1;
    }
    for (int i = 0; i < STARTERS; ++i) {
        int id = s->car_order[i];
        SessionCar *v = &s->cars[id];
        Opponent *a = ai + id;
        int space = s->cars[previous].section - v->section;
        if (!i && space < 0)
            space += length;
        if (space > largest) {
            largest = space;
            split = i;
            SessionCar *last = &s->cars[previous];
            /* $27854. An inactive slot is still sorted with the field.
               Its stand is on the pit stream but +23 bit 5 is clear. */
            int section =
                last->pit_lane ? circuit_word(c->pits[last->unit].number) & 2047 : last->unit;
            if (last->car.direction & 32) {
                section = pit_section(last, c);
                if (section >= length)
                    section -= length;
            }
            s->origin = (int16_t)(section - 20);
        }
        previous = id;
        if (!a->in_traffic)
            init_traffic_slot(s, a, id);
        if (v->car.status & 128)
            continue;
        v->car.draft = 0;
        if (v->unit >= (v->pit_lane ? c->pit_count : length))
            continue;
        const RoadUnit *road = (v->pit_lane ? c->pits : c->road) + v->unit;
        /* $27904 precedes lane selection. A driver can still have
           the pit lane assigned after a contact on the exit road. */
        RoadUnit flagged;
        /* $39fe6..39ff2. With the pit stream displayed, the duplicate
           exit record overwrites the caution bit at the join. */
        bool join = v->pit_view && v->unit == c->pit_exit;
        if (!v->pit_lane && !join && flags && v->unit / 32 < length / 32) {
            const Marshal *post = &flags->post[v->unit / 32];
            if (post->offset && post->colour == 3 && !(post->position & 64)) {
                flagged = *road;
                flagged.number[0] |= 16;
                road = &flagged;
            }
        }
        if (road->number[0] & 16) {
            int cap = (road->flags_z & 4) ? 0x19aa : 0x2c00;
            if (v->car.speed > minimum(cap, maximum(0xeab, (uint16_t)v->car.target_speed >> 1)))
                a->manoeuvre |= 2;
        }
        bool pit = (v->car.direction & 32) != 0;
        bool keep_lane = !(v->flags & 32) || (v->car.transmission & COMPUTER_CONTROL);
        if (pit || (keep_lane && (a->lane == 24 || a->lane == 32))) {
            /* 27970..27ac4. Cars on the through lane queue separately
               from the drivers entering and leaving their stands. */
            if (v->flags & 32) {
                if (v->car.status & 64)
                    continue;
                if (pit)
                    a->lane = abs(v->lateral) < 1024 ? 24 : 32;
                if (a->lane == 24)
                    scan_adjacent_cars(s, ai, i, c, leaders);
            }
            if (a->lane != 24 && a->lane != 32)
                continue;
            bool stand = a->lane == 32;
            if (!stand && (a->flags & 16)) {
                v->flags |= 32;
                a->flags |= 4;
            } else if (v->line_offset && abs(v->lateral) >= 512 && (a->flags & 128) &&
                       !(v->car.engine & 4))
                stand = true;
            if (!stand) {
                int ahead = lanes[5];
                if (ahead >= 0 && s->cars[ahead].section - v->section >= 25)
                    ahead = -1;
                int projected = leaders[id];
                if (projected >= 0 &&
                    (ahead < 0 || s->cars[projected].section < s->cars[ahead].section))
                    ahead = projected;
                if (ahead >= 0)
                    follow_car(s, ai, i, ahead, road, lanes, c);
            } else if (!(v->car.engine & 64)) {
                /* 27a3a. The other car sharing our stand takes priority. */
                int k = find_team_mate(s, id);
                SessionCar *other = k >= 0 ? &s->cars[k] : NULL;
                int distance = other ? other->section - v->section : -1;
                if (other && ai[k].lane == 32 && distance >= 0 && distance < 25 &&
                    !(other->car.status & 160)) {
                    a->manoeuvre |= 8;
                    a->gap = (int16_t)follow_gap(v, other, (int16_t)(other->progress - v->progress),
                                                 a, ai + k);
                }
            }
            if (!pit)
                guide_car(v, a, c);
            else if (!(a->manoeuvre & 128) && (v->car.direction & 128))
                v->line_weight = 16384;
            if ((v->flags & 32) && ((a->flags & 4) || (v->car.transmission & 1)))
                continue;
            v->flags &= 223;
            lanes[2 + a->lane / 8] = id;
            continue;
        }
        if (v->flags & 32) {
            if (v->car.status & 64)
                continue;
            if (!(v->car.transmission & COMPUTER_CONTROL)) {
                int offset = v->lateral - v->line_offset;
                int lane = abs(offset) < 640 ? 0 : abs(offset) < 1408 ? 8 : 16;
                if (v->car.drive_flags & 64)
                    lane = 0;
                a->lane = (int16_t)(offset < 0 ? -lane : lane);
            }
            scan_adjacent_cars(s, ai, i, c, leaders);
        }
        /* 27ac8, 27c86. Return one lane at a time when clear. */
        bool grid = (v->car.drive_flags & 64) != 0;
        while (a->lane) {
            bool outer = abs(a->lane) == 16;
            int next_lane = outer ? a->lane / 2 : 0;
            int candidate = lanes[2 + next_lane / 8];
            int pair = outer ? a->outer : a->paired;
            int gap = pair < STARTERS ? (int16_t)(s->cars[pair].progress - v->progress) : -73;
            if (gap >= -72 && !(v->flags & 16) &&
                ((s->cars[pair].flags & 16) ||
                 (!(road->number[0] & 16) && (!(road->flags_z & 4) || (gap < 0 && gap >= -48)) &&
                  (gap < 200 || v->car.speed >= s->cars[pair].car.speed)))) {
                evaluate_car_ahead(v, a, &s->cars[pair], ai + pair, road, c);
                break;
            } else if (gap < -72 && ((road->flags_x & 128) != 0) == (a->lane < 0) &&
                       candidate >= 0 && s->cars[candidate].section - v->section < 25 &&
                       can_pass(v, &s->cars[candidate], a, &ai[candidate], road,
                                (int16_t)(s->cars[candidate].progress - v->progress))) {
                if (outer)
                    a->outer = (uint8_t)candidate;
                else
                    a->paired = (uint8_t)candidate;
                break;
            }
            if (!compare_nearby_traffic(s, ai, i, next_lane, lanes, NULL, road, c))
                break;
            a->lane = (int16_t)next_lane;
            grid = (v->car.drive_flags & 64) != 0;
            if (outer)
                a->outer = STARTERS;
            else if (!(v->car.drive_flags & 64))
                a->paired = STARTERS;
        }
        /* 27cfa branches directly to 27eba. A new pair formed by
           evaluate_car_ahead doesn't use the grid's left/right lists yet. */
        if (!a->lane && grid) {
            if (timing->cars[id].lap && v->unit >= c->first_word)
                a->starting = 0;
            if (a->paired >= STARTERS || abs((int16_t)(s->cars[a->paired].progress -
                                                       v->progress)) >= (a->starting ? 192 : 80))
                release_car_from_grid_line(s, ai, id);
        }
        int ahead = lanes[2 + a->lane / 8];
        if (grid && (v->car.drive_flags & 64))
            ahead = (v->car.drive_flags & 16) ? left : right;
        if (ahead >= 0 && s->cars[ahead].section - v->section >= 25)
            ahead = -1;
        int projected = leaders[id];
        if (projected >= 0 && (ahead < 0 || s->cars[projected].section < s->cars[ahead].section))
            ahead = projected;
        if (ahead >= 0)
            follow_car(s, ai, i, ahead, road, lanes, c);
        guide_car(v, a, c);
        if ((v->flags & 32) && ((a->flags & 4) || (v->car.transmission & 1)))
            continue;
        v->flags &= 223;
        int occupied = road->flags_z & 192;
        if ((occupied == 64 && a->lane < 0) || (occupied == 128 && a->lane > 0)) {
            lanes[2 + a->lane / 8] = id;
            continue;
        }
        if ((occupied & 128) || (!occupied && a->lane < 0))
            lanes[0] = lanes[1] = id;
        if ((occupied & 64) || (!occupied && a->lane > 0))
            lanes[3] = lanes[4] = id;
        if (a->lane && !occupied)
            continue;
        lanes[2] = id;
        if (!(v->car.drive_flags & 64))
            left = right = id;
        else if (v->car.drive_flags & 16)
            left = id;
        else
            right = id;
    }
    if (split)
        rotate_car_order(s, split);
}

/* $2a79c sort_and_update_traffic: $290e8 initialise_car_sort, then
   $277e2. The final loop copies session state into each Opponent record,
   which the original reads from globals and the car records. */
bool update_flagged_traffic(Session *s, Opponent ai[STARTERS], const Circuit *c,
                            const Timing *timing, MarshalFlags *flags) {
    bool changed = sort_traffic(s);
    update_traffic_lanes(s, ai, c, timing, flags);
    /* $29060 rewrites the order and each driver's +66 index.
       $359ec then reads the following slot and subtracts the sections
       as signed words, including across the old origin. */
    for (int i = 0; i < STARTERS; ++i) {
        ai[i].in_traffic = 1;
        ai[i].origin = s->origin;
        int id = s->car_order[i];
        ai[id].start_state = s->start_state;
        ai[id].practice = (uint8_t)(s->phase != 3);
        ai[id].qualifying = s->phase == 1;
        ai[id].elapsed = s->elapsed;
        ai[id].close_behind =
            (uint8_t)(i + 1 < STARTERS &&
                      (int16_t)(s->cars[id].section - s->cars[s->car_order[i + 1]].section) < 4);
    }
    return changed;
}

void update_traffic(Session *s, Opponent ai[STARTERS], const Circuit *c, const Timing *timing) {
    update_flagged_traffic(s, ai, c, timing, NULL);
}
