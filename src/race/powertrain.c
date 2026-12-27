/* Disk 2, f1gp. Offsets below are hexadecimal file offsets.
   Keep truncations between operations. The 68000 used MULS, ASL, SWAP,
   then the low 16 bits, including for negative products.

   Each routine of the original is one function here, named from the IDA
   database. Where an IDA name is already taken by the public interface,
   the comment gives the original name. */
#include "powertrain.h"
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

static int16_t product(int16_t x, int16_t y, unsigned bits) {
    return (int16_t)((uint32_t)((int32_t)x * y) >> bits);
}

static int16_t fixed(int16_t x, int16_t y) {
    return product(x, y, 14);
}

/* $25758 race_random. $2578a sound_random runs the same steps on its own
   five-byte state, which sound.c passes here. */
uint8_t race_random(uint8_t state[5]) {
    unsigned a = 256u * state[0] + state[1];
    unsigned b = 256u * state[2] + state[3];
    uint8_t value = (uint8_t)((b >> 4) ^ (a >> 1));
    memmove(state, state + 1, 4);
    return state[4] = value;
}

/* $3604c read_controls. $3694e clears brake and steering before polling. */
void read_controls(RaceCar *car, DriveFrame *f) {
    if (f->analogue) {
        int16_t x = (int16_t)(128 * car->stick_x);
        int y = 128 * car->stick_y;
        int pedal = abs(y) - 0x1000;
        if (pedal < 0)
            pedal = 0;
        f->steering = fixed(x, x);
        if (x < 0)
            f->steering = (int16_t)-f->steering;
        car->throttle = y >= 0 ? fixed((int16_t)pedal, 0x5556) : 0;
        f->brake = y < 0 ? fixed((int16_t)pedal, 0x5556) : 0;
    } else {
        if (car->controls & TURN_LEFT)
            f->steering = -0x4000;
        if (car->controls & TURN_RIGHT)
            f->steering = 0x4000;
        if (car->controls & BRAKE) {
            f->brake = 0x4000;
            car->throttle = 0;
        }
    }
}

/* $3477c get_gear_setting. The setup is the one +ac selects: $6947a, or
   $740a8 + 10 * (driver - 1). The caller makes that choice. */
static unsigned get_gear_setting(const CarSetup *setup, int gear) {
    if (gear == 0)
        return 0;
    return setup->gears[abs(gear) - 1];
}

/* $347cc gear_ratio. $34758 init_gear_scale computes the dividend at
   $3a802, GEAR_SCALE in powertrain.h. */
static int16_t gear_setting_ratio(unsigned setting) {
    setting &= 127;
    if (setting == 0)
        return 0;
    if (setting > 80)
        setting = 80;
    if (setting < 16)
        setting = 16;
    return (int16_t)((GEAR_SCALE << 6) / setting);
}

/* The $3477c, $347cc pair that each caller of the ratio makes. */
int16_t gear_ratio(const CarSetup *setup, int gear) {
    return gear_setting_ratio(get_gear_setting(setup, gear));
}

/* 34372..34383. */
static const int16_t change_up = 12500;
static const int16_t change_down[] = {0, 0, 9000, 10400, 10600, 10650, 11000};

/* $3630c sound_car_rpm */
static void sound_car_rpm(RaceCar *car, const CarSetup *setup) {
    if (car->gear < 1)
        car->gear = 1;
    car->rpm =
        product(car->speed, gear_setting_ratio(get_gear_setting(setup, car->gear)), 13);
}

/* $36340 sound_car_gears */
static void sound_car_gears(RaceCar *car) {
    if (car->rpm >= change_up) {
        if (car->gear < 6)
            ++car->gear;
    } else if (car->rpm < change_down[car->gear]) {
        if (car->rpm >= 8500 && ((car->gear & 1) == ((car->flags_bc >> 3) & 1)))
            return;
        if (car->gear > 1)
            --car->gear;
    }
}

/* $3628e..$36294 of $36272 update_engine_sound, run only for the car driving
   the sound channel when bit 0 at +7e is clear. This is distinct from the
   driving aid. */
void update_sound_car(RaceCar *car, const CarSetup *setup) {
    sound_car_rpm(car, setup);
    sound_car_gears(car);
}

/* $2c56c check_downshift_rpm. Nonzero blocks the change down. */
static uint8_t check_downshift_rpm(const RaceCar *car, const CarSetup *setup, DriveFrame *f) {
    f->shift_blocked = 0x80;
    if (car->gear >= 2 &&
        product(gear_setting_ratio(get_gear_setting(setup, car->gear - 1)), car->speed, 13) <
            12300)
        f->shift_blocked = 0;
    return f->shift_blocked;
}

/* $2c5ac check_upshift_rpm. Nonzero blocks the change up. */
static uint8_t check_upshift_rpm(const RaceCar *car, const CarSetup *setup, DriveFrame *f) {
    int16_t ratio = gear_setting_ratio(get_gear_setting(setup, car->gear));
    f->shift_blocked = product(ratio, car->speed, 13) < change_up ? 0x80 : 0;
    return f->shift_blocked;
}

/* $2c372 choose_test_gear. With $2c370 set the gear changes at once and
   a low engine speed is reset, instead of requesting a shift. */
static void choose_test_gear(RaceCar *car, const CarSetup *setup, DriveFrame *f) {
    car->controls &= (uint8_t)~SHIFT;
    if (car->transmission & SHIFT_HELD)
        return;
    if (car->controls & ACCELERATE) {
        if (car->gear < 1) {
            car->controls |= SHIFT;
            return;
        }
        if (car->rpm >= change_up) {
            if ((car->transmission & SLIDING) &&
                (!f->setup_test || check_upshift_rpm(car, setup, f)))
                return;
            if ((int16_t)abs(car->speed) < 0x1500 || car->gear == 6)
                return;
            if (f->setup_test)
                ++car->gear;
            else
                car->controls |= SHIFT;
        } else if (car->rpm < 8000) {
            if (f->setup_test) {
                car->rpm = 10000;
                car->flags_bc |= COUPLING;
            } else
                car->controls |= SHIFT;
        }
    } else if (car->rpm < change_down[abs(car->gear)]) {
        if (!(car->controls & BRAKE) && (car->transmission & SLIDING))
            return;
        if (car->gear <= 1 || check_downshift_rpm(car, setup, f))
            return;
        if (f->setup_test)
            --car->gear;
        else
            car->controls |= SHIFT;
    }
}

/* $2c492 auto_gears */
static void auto_gears(RaceCar *car, const CarSetup *setup, DriveFrame *f) {
    if (car->transmission & SHIFT_HELD)
        return;
    if (car->gear == 0) {
        if ((car->controls & ACCELERATE) && !(car->engine & 0x20))
            car->controls |= SHIFT;
        return;
    }
    if (car->rpm >= change_up) {
        if ((car->transmission & SLIDING) && check_upshift_rpm(car, setup, f))
            return;
        if ((int16_t)abs(car->speed) < 0x1500 || car->gear == 6)
            return;
        car->controls |= SHIFT;
        f->shift_direction = 0x40;
    } else if (car->rpm < change_down[abs(car->gear)]) {
        if (!(car->controls & BRAKE) && (car->transmission & SLIDING))
            return;
        if (car->gear == 1 || check_downshift_rpm(car, setup, f))
            return;
        car->controls |= SHIFT;
        f->shift_direction = -128;
    }
}

/* $363b8 throttle */
static void throttle(RaceCar *car, const DriveFrame *f) {
    int value = car->throttle;
    int computer = car->transmission & COMPUTER_CONTROL;
    if (!f->analogue) {
        int step = (uint16_t)f->timestep >> 1;
        if (!(car->controls & ACCELERATE))
            value = 0;
        else if (f->setup_test || (car->transmission & NEUTRAL_LATCH))
            value = 0x4000;
        else if (car->speed < 1877)
            value = (computer && (car->engine & 0x40)) ? 0 : 0x4000;
        else if ((computer || (f->assists & AUTO_BRAKES)) && (car->transmission & SLIDING))
            value = 32;
        else if ((car->transmission & WHEELSPIN) && f->surface[0] != 3 && f->surface[1] != 3) {
            value = (int16_t)(value - step);
            if (value < 0x1000)
                value = 0x1000;
        } else {
            value = (int16_t)(value + step);
            if (value > 0x4000)
                value = 0x4000;
        }
    }
    if (!computer && !f->setup_test && (f->assists & AUTO_BRAKES) && value > f->throttle_limit)
        value = f->throttle_limit;
    car->throttle = (int16_t)value;
}

/* $364c4 change_gear. First-to-neutral uses a two-press latch. */
static void change_gear(RaceCar *car, const DriveFrame *f) {
    if (car->transmission & SHIFT_HELD)
        return;
    if (car->shift_phase >= 3 && car->shift_phase <= 7) {
        car->transmission |= SHIFT_HELD;
        return;
    }
    int computer = car->transmission & COMPUTER_CONTROL;
    int up = f->shift_direction > 0;
    if (f->shift_direction == 0) {
        up = (car->controls & ACCELERATE) ||
             (!computer && (f->assists & AUTO_BRAKES) && f->throttle_limit < 0);
    }
    if (!up && !car->gear && !computer && !(car->flags_bc & 1))
        up = 1;
    if (up) {
        if (car->gear == 1 && (car->transmission & NEUTRAL_LATCH))
            car->transmission &= (uint8_t)~NEUTRAL_LATCH;
        else {
            if (car->gear >= 1 && (f->coupled_rpm < 9000 || car->gear == 6))
                return;
            ++car->gear;
        }
    } else if (car->gear == 1) {
        if ((!computer && (f->assists & 4)) || (car->transmission & NEUTRAL_LATCH)) {
            car->transmission &= (uint8_t)~NEUTRAL_LATCH;
            --car->gear;
        } else
            car->transmission |= NEUTRAL_LATCH;
    } else if (car->gear >= 0)
        --car->gear;
    car->transmission |= SHIFT_HELD;
}

/* Q14 rotations retain the original multiply/accumulate order. */
static void rotate(int16_t x, int16_t z, int16_t c, int16_t s, int16_t *rx, int16_t *rz) {
    *rx = (int16_t)(((uint32_t)(x * c) - (uint32_t)(z * s)) >> 14);
    *rz = (int16_t)(((uint32_t)(x * s) + (uint32_t)(z * c)) >> 14);
}

/* $36114 axle_speeds */
static void axle_speeds(RaceCar *car, DriveFrame *f, Axle *rear, Axle *front) {
    rear->yaw_speed = (int16_t)-product(car->yaw_rate, rear->arm, 16);
    front->yaw_speed = product(car->yaw_rate, front->arm, 16);
    rotate(car->vx, car->vz, f->cosine, f->sine, &f->lateral, &f->longitudinal);
    car->direction &= 0xfb;
    if (f->longitudinal < -469)
        car->direction |= 4;
    if (f->longitudinal >= 1877)
        car->flags_bc |= 1;
    rear->lateral = (int16_t)(f->lateral + rear->yaw_speed);
    rear->longitudinal = f->longitudinal;
    rotate((int16_t)(f->lateral + front->yaw_speed), f->longitudinal, f->steer_cos, f->steer_sin,
           &front->lateral, &front->longitudinal);
}

/* $361d4 aero_forces */
static void aero_forces(DriveFrame *f, Axle *rear, Axle *front) {
    int16_t x = (int16_t)abs(f->lateral);
    int16_t z = (int16_t)abs(f->longitudinal);
    f->max_speed = x > z ? x : z;
    int16_t dynamic = (int16_t)(((uint32_t)(uint16_t)z * (uint16_t)f->max_speed) >> 15);
    int16_t side = (int16_t)(((uint32_t)(uint16_t)x * (uint16_t)f->max_speed) >> 15);
    f->air_drag = fixed(dynamic, f->drag);
    if (f->longitudinal >= 0)
        f->air_drag = (int16_t)-f->air_drag;
    f->base_drag = f->air_drag;
    f->side_drag = fixed(fixed(side, 6594), f->drag_scale);
    if (f->lateral >= 0)
        f->side_drag = (int16_t)-f->side_drag;
    rear->downforce = fixed(rear->lift_factor, dynamic);
    front->downforce = fixed(front->lift_factor, dynamic);
}

/* 343da and 3441c. Values at 512 RPM intervals, including the endpoint. */
static const int16_t torque[2][33] = {
    {2600,  2640, 2680, 2700, 2780,  2880,  3200,  3840,  4480,  5120,  5760,
     6400,  7360, 8320, 9280, 10240, 10240, 10240, 10304, 10304, 10240, 10240,
     10080, 9920, 9600, 9120, 8640,  8000,  7360,  6720,  3080,  0,     0},
    {2600,  2640,  2680, 2700, 2780,  2880,  3200,  3840,  4480,  5120,  5760,
     6400,  7360,  8320, 9280, 10240, 10240, 10240, 10304, 10304, 10240, 10240,
     10240, 10080, 9920, 9280, 8800,  8000,  7360,  6720,  3080,  0,     0}};

/* $25674 interpolate_angle */
static int16_t interpolate_angle(const DriveTables *tables, int16_t angle) {
    unsigned magnitude = (unsigned)abs(angle);
    unsigned i = magnitude >> 3;
    int c = tables->cosine[i];
    int delta = tables->cosine[i + 1] - c;
    return (int16_t)(c + ((delta * (int)(magnitude & 7)) >> 3));
}

/* $349ea car_direction_cosines */
void car_direction(const RaceCar *car, DriveFrame *f, const DriveTables *tables) {
    f->cosine = interpolate_angle(tables, (int16_t)car->heading);
    f->sine = interpolate_angle(tables, (int16_t)(0x4000 - car->heading));
}

/* $256e2 velocity_angle */
uint16_t velocity_angle(const DriveTables *tables, int16_t vx, int16_t vz) {
    int x = abs(vx), z = abs(vz);
    if (!x && !z)
        return 0;
    int angle = x >= z ? 0x4000 - tables->arctan[(z << 11) / x] : tables->arctan[(x << 11) / z];
    if ((vx < 0) != (vz < 0))
        angle = -angle;
    if (vz < 0)
        angle += 0x8000;
    return (uint16_t)angle;
}

/* $366ae recompute_rear_force. Re-solve the rear axle after the front
   axle saturated. */
static void recompute_rear_force(Axle *rear, const Axle *front) {
    rear->demand_x =
        (int16_t)(fixed(rear->slip, rear->reduced) + fixed(front->force_x, front->cross_factor));
}

/* $366ce recompute_front_force */
static void recompute_front_force(Axle *front, const Axle *rear) {
    front->demand_x =
        (int16_t)(fixed(front->slip, front->reduced) + fixed(rear->force_x, rear->cross_factor));
}

/* $366f4 limit_rear_grip. The six-byte entry $366ee limit_front_grip
   selects the steered axle and joins it at $366f6. Resolve the friction
   circle and set the axle's slip bit. */
static void limit_grip(RaceCar *car, Axle *axle) {
    int x = axle->demand_x, z = axle->demand_z;
    axle->demand = (int16_t)fixed_square_root((uint32_t)(x * x) + (uint32_t)(z * z));
    uint8_t slip = (uint8_t)(1u << axle->slip_bit);
    if (axle->limit < axle->demand) {
        car->transmission |= (uint8_t)(slip | SLIDING);
        uint32_t numerator = (uint32_t)(axle->limit * 16384);
        uint32_t factor = numerator / (uint16_t)axle->demand;
        /* A DIVU overflow leaves D0 unchanged. */
        if (factor > 65535)
            factor = numerator;
        axle->force_x = fixed((int16_t)factor, axle->demand_x);
        axle->force_z = fixed((int16_t)factor, axle->demand_z);
    } else {
        car->transmission &= (uint8_t)~slip;
        if (!(car->transmission & 0x60))
            car->transmission &= (uint8_t)~SLIDING;
        axle->force_x = axle->demand_x;
        axle->force_z = axle->demand_z;
    }
}

/* $37282..$372bc. Repeated inline for each axle. */
static int16_t load_penalty(int16_t load) {
    uint32_t numerator = (uint32_t)(load * 4096);
    uint32_t divisor = numerator / 3000;
    int16_t penalty = (int16_t)(divisor > 65535 ? numerator : divisor);
    return penalty > 0x1333 ? 0x1333 : penalty;
}

/* $374e6..$37528. Repeated inline for each axis. DIVS leaves the dividend
   in the register on overflow. */
static int16_t acceleration(int32_t net, int16_t mass) {
    int32_t dividend = net >> 3;
    int32_t result = dividend / mass;
    if (result < INT16_MIN || result > INT16_MAX)
        return (int16_t)dividend;
    return (int16_t)result;
}

/* $37154 solve_tyre_forces. Axle records are reused for scratch values on
   the Amiga. */
void solve_tyre_forces(RaceCar *car, DriveFrame *f, Axle *rear, Axle *front) {
    /* $37154..$371d6. Share one exponent between the axles. */
    int shift = 6;
    uint32_t r = (uint32_t)((int16_t)abs(rear->lateral) * f->inverse_step);
    uint32_t t = (uint32_t)((int16_t)abs(front->lateral) * f->inverse_step);
    if ((int32_t)r < 0x1000000 && (int32_t)t < 0x1000000) {
        r <<= 6;
        t <<= 6;
        shift = 0;
    }
    while (shift && (int32_t)r < 0x20000000 && (int32_t)t < 0x20000000) {
        r <<= 1;
        t <<= 1;
        --shift;
    }
    rear->slip = (int16_t)((rear->lateral < 0 ? 1 : -1) * (int32_t)(r >> 16));
    front->slip = (int16_t)((front->lateral < 0 ? 1 : -1) * (int32_t)(t >> 16));
    f->force_shift = shift;
    front->demand_x = (int16_t)(fixed(front->slip, front->self_factor) +
                                fixed(fixed(rear->slip, f->coupling), f->steer_cos));
    rear->demand_x = (int16_t)(fixed(rear->slip, rear->self_factor) +
                               fixed(fixed(front->slip, f->coupling), f->steer_cos));
    rear->demand_z = (int16_t)((int16_t)(f->drive + rear->brake_force) >> shift);
    front->demand_z = (int16_t)(front->brake_force >> shift);

    /* $3724c..$37350. Grip limits from the axle loads. */
    int16_t transfer = fixed((int16_t)(rear->demand_z + front->demand_z), 365);
    int16_t rear_load = (int16_t)(fixed(rear->weight, car->mass) + rear->downforce + transfer);
    int16_t front_load = (int16_t)(fixed(front->weight, car->mass) + front->downforce - transfer);
    int16_t rear_grip = (int16_t)(car->grip - load_penalty(rear_load));
    int16_t front_grip = (int16_t)(car->grip - load_penalty(front_load));
    if (f->surface[0] == 3)
        rear_grip = f->conditions ? 8192 : 10240;
    rear->limit = (int16_t)(product(rear_load, rear_grip, 13) >> f->force_shift);
    front->limit = (int16_t)(product(front_load, front_grip, 13) >> f->force_shift);
    int16_t clearance = (int16_t)(car->height - f->road_height);
    if (clearance && f->surface[0] != 1 && f->surface[1] != 1) {
        if (f->surface[0] != 3)
            rear->limit = front->limit = 0;
        else if (clearance >= 32) {
            if (car->pitch < 0)
                rear->limit = 0;
            else
                front->limit = 0;
        }
    }

    /* $37352..$373bc. Bit 6 at +7e is the rear slip, bit 5 the front. */
    limit_grip(car, rear);  /* $366f4 */
    limit_grip(car, front); /* $366ee */
    if (!(car->transmission & 0x40)) {
        if (car->transmission & 0x20) {
            recompute_rear_force(rear, front);
            limit_grip(car, rear);
        }
    } else if (!(car->transmission & 0x20)) {
        recompute_front_force(front, rear);
        limit_grip(car, front);
    } else {
        recompute_rear_force(rear, front);
        limit_grip(car, rear);
        if (car->transmission & 0x40) {
            recompute_front_force(front, rear);
            limit_grip(car, front);
        }
    }

    int scale = 1 << shift;
    rear->force_x = (int16_t)(rear->force_x * scale);
    rear->force_z = (int16_t)(rear->force_z * scale);
    rotate((int16_t)(front->force_x * scale), (int16_t)(front->force_z * scale), f->steer_cos,
           (int16_t)-f->steer_sin, &front->force_x, &front->force_z);

    f->side_drag = (int16_t)(f->side_drag + rear->force_x + front->force_x);
    int16_t traction = (int16_t)(rear->force_z + front->force_z);
    if (f->active)
        f->feedback = (car->status & 16) ? 0 : traction;
    int drag_factor = (f->surface[0] == 3 || f->surface[1] == 3) ? 2 : 1;
    f->air_drag =
        (int16_t)(f->air_drag + traction - product(f->longitudinal, 113, 16) * drag_factor);
    int16_t resistance = product((int16_t)(47 * car->rear_wing + 0x91c), car->mass, 16);
    if (f->longitudinal < 0)
        resistance = (int16_t)-resistance;
    int16_t net = (int16_t)(f->air_drag - resistance * drag_factor);
    f->air_drag = (net < 0) != (f->air_drag < 0) ? 0 : net;
    int16_t c = f->cosine, s = (int16_t)-f->sine;
    f->ax = acceleration(f->side_drag * c - f->air_drag * s, car->mass);
    f->az = acceleration(f->side_drag * s + f->air_drag * c, car->mass);
}

/* $36778 yaw_acceleration */
static void yaw_acceleration(DriveFrame *f, const Axle *rear, const Axle *front) {
    f->yaw_accel =
        (int16_t)((front->yaw_factor * front->force_x - rear->yaw_factor * rear->force_x) >> 10);
}

/* $3752a..$3759c. Repeated inline for each axis. Preserve both the 16.16
   velocity and the separately truncated half-step correction used to
   update position. */
static void integrate_axis(int16_t *speed, uint16_t *fraction, int32_t *position, int16_t accel,
                           int16_t dt) {
    uint32_t velocity = (uint32_t)(uint16_t)*speed << 16 | *fraction;
    uint32_t delta = (uint32_t)(accel * dt);
    velocity += delta;
    *speed = (int16_t)(velocity >> 16);
    *fraction = (uint16_t)velocity;
    int16_t midpoint = (int16_t)(*speed + ((int32_t)(0u - delta) >> 17));
    *position = (int32_t)((uint32_t)*position + (uint32_t)((midpoint * dt) >> 8));
}

/* $3752a integrate_motion */
static void integrate_car_motion(RaceCar *car, const DriveFrame *f) {
    int16_t dt = f->timestep;
    integrate_axis(&car->vx, &car->vx_frac, &car->x, f->ax, dt);
    integrate_axis(&car->vz, &car->vz_frac, &car->z, f->az, dt);
    uint32_t yaw = (uint32_t)(uint16_t)car->yaw_rate << 16 | car->yaw_frac;
    yaw += (uint32_t)(f->yaw_accel * dt) << 3;
    car->yaw_rate = (int16_t)(yaw >> 16);
    car->yaw_frac = (uint16_t)yaw;
    car->heading = (uint16_t)(car->heading + product(car->yaw_rate, dt, 13));
}

/* The $36778, $3752a pair at $37142. $3694e skips both when $2c370 is set. */
void integrate_motion(RaceCar *car, DriveFrame *f, const Axle *rear, const Axle *front) {
    yaw_acceleration(f, rear, front);
    integrate_car_motion(car, f);
}

/* $367d0 latched_steering. Selected by bit 4 at car +7e. */
void latched_steering(RaceCar *car, const DriveFrame *f, int16_t road_angle) {
    if (car->controls & ACCELERATE)
        car->throttle = 16384;
    int16_t delta = (int16_t)(car->heading - road_angle);
    int error = abs((int16_t)(abs(delta) * 2)) >> 1;
    int16_t angle = 5224;
    if (error < 4096) {
        angle = (int16_t)abs((int16_t)(car->yaw_rate * 2));
        if (angle < 640)
            angle = 640;
        if (angle > 5224)
            angle = 5224;
    }
    car->steering_angle = f->steering < 0 ? (int16_t)-angle : f->steering ? angle : 0;
}

/* Points within $3694e. The comparison suites run the windows between
   them through the exports below. */
enum {
    UPDATE_CAR_PHYSICS = 0x3694e,
    TEST_GEAR = 0x36aba,       /* after the frame reset */
    STEER_DIRECTION = 0x36b66, /* the steering joins here */
    POWERTRAIN = 0x36baa,
    TYRE_FORCES = 0x370f2, /* jsr $37154 */
    PHYSICS_DONE = 0x37152
};

/* $3694e update_car_physics. Native arguments replace the three saved
   pointers. The two axle records persist between calls. The run starts
   at entry and returns on reaching stop. */
static void car_physics(RaceCar *car, const CarSetup *setup, DriveFrame *f, Axle *rear,
                        Axle *front, const DriveTables *tables, const PhysicsCalls *calls,
                        unsigned entry, unsigned stop) {
    int computer;
    if (entry == STEER_DIRECTION)
        goto steer_direction;
    if (entry == POWERTRAIN)
        goto powertrain;

    /* $3696e. Time step, cleared frame values and the aerodynamic factors. */
    computer = car->transmission & COMPUTER_CONTROL;
    f->timestep = computer ? 8192 : 4096;
    f->field_da = f->lateral = f->longitudinal = 0;
    f->ax = f->az = f->yaw_accel = f->max_speed = 0;
    f->feedback = f->field_90e = 0;
    f->surface[0] = f->surface[1] = 0;
    f->road_height = f->brake = f->steering = 0;
    f->shift_direction = 0;
    f->coupled_rpm = 0;
    f->inverse_step = (int16_t)((car->mass * 32768) / f->timestep);
    {
        int16_t r = car->rear_lift;
        int16_t t = (int16_t)(car->total_lift - r);
        if (car->damage & 128) {
            if (computer) {
                int hits = !!(car->damage & 32) + !!(car->damage & 64);
                r = (int16_t)(r - hits * (r >> 2));
                t = (int16_t)(t - hits * (t >> 2));
            } else {
                if (car->damage & 32)
                    r >>= 1;
                if (car->damage & 64)
                    t >>= 1;
            }
        }
        rear->lift_factor = r;
        front->lift_factor = t;
        int16_t drag = (int16_t)(fixed(car->drag, car->draft_scale) - car->draft);
        int32_t dividend = (int32_t)((uint32_t)(drag * car->mass) << 3);
        int32_t quotient = dividend / 8192;
        f->drag = (int16_t)((quotient < INT16_MIN || quotient > INT16_MAX) ? dividend : quotient);
    }
    car->course =
        (int16_t)abs(car->speed) < 939 ? car->heading : velocity_angle(tables, car->vx, car->vz);
    f->slip_angle = (int16_t)(car->course - car->heading);
    if (stop == TEST_GEAR)
        return;

    if (f->setup_test) {
        /* $36ac4..$36ae4 */
        choose_test_gear(car, setup, f);
        car_direction(car, f, tables);
        read_controls(car, f);
        f->steering = 0;
        car->steering_angle = 0;
        car->yaw_rate = 0;
        car->yaw_frac = 0;
    } else {
        /* $36ae8..$36b60 */
        if (calls && calls->release)
            calls->release(calls->context);
        if (car->status & 32) {
            if (calls && calls->stopped_controls)
                calls->stopped_controls(calls->context);
        } else if (car->transmission & COMPUTER_CONTROL) {
            if (calls && calls->computer_controls)
                calls->computer_controls(calls->context);
        }
        if (calls && calls->tyre_surface)
            calls->tyre_surface(calls->context);
        car_direction(car, f, tables);
        read_controls(car, f);
        /* $36b4c. The latch bypasses $3550a entirely, preserving the
           previous pit guidance bit. */
        if (car->transmission & NEUTRAL_LATCH)
            latched_steering(car, f, calls ? calls->road_heading : 0);
        else if (calls && calls->choose_steering)
            calls->choose_steering(calls->context);
    }

steer_direction:
    /* $36b66..$36ba8 */
    f->steer_cos = interpolate_angle(tables, car->steering_angle);
    f->steer_sin = interpolate_angle(tables, (int16_t)(0x4000 - car->steering_angle));
    if (stop == POWERTRAIN)
        return;

powertrain:
    /* $36baa..$370f0. Front-end steering is complete. The caller passes
       the setup that +ac selects. */
    computer = car->transmission & COMPUTER_CONTROL;
    axle_speeds(car, f, rear, front);
    aero_forces(f, rear, front);
    {
        /* $36bb6..$36bf6 */
        f->ratio = gear_setting_ratio(get_gear_setting(setup, car->gear));
        uint32_t revs = (uint32_t)abs(f->longitudinal) * (uint16_t)f->ratio;
        if (revs > 0x0c000000)
            revs = 0x0c000000;
        f->coupled_rpm = (int16_t)(revs >> 13);
    }
    if (!computer && !f->setup_test) {
        if (f->assists & AUTO_BRAKES) {
            /* $36c18..$36c7a */
            int16_t limit = car->target_speed;
            if (limit < 0x6000)
                limit = fixed(limit, 0x3800);
            int16_t margin = (int16_t)(limit - car->speed);
            f->throttle_limit = 0x4000;
            if (margin < 0) {
                if (car->controls & ACCELERATE)
                    f->throttle_limit = INT16_MIN;
                car->controls &= (uint8_t)~ACCELERATE;
                car->throttle = 0;
                car->controls |= BRAKE;
                f->brake = 0x4000;
            } else if (margin < 0x800)
                f->throttle_limit = (int16_t)(margin * 8);
        }
        if (f->assists & AUTO_GEARS)
            auto_gears(car, setup, f);
    }
    throttle(car, f);
    if (car->controls & SHIFT) {
        change_gear(car, f);
        /* $36cae..$36cee */
        f->ratio = gear_setting_ratio(get_gear_setting(setup, car->gear));
        uint32_t revs = (uint32_t)abs(f->longitudinal) * (uint16_t)f->ratio;
        if (revs > 0x0c000000)
            revs = 0x0c000000;
        f->coupled_rpm = (int16_t)(revs >> 13);
    } else
        car->transmission &= (uint8_t)~SHIFT_HELD;

    {
        /* $36cf0..$36ebc. SHIFT can leave the previous RPM untouched. */
        int16_t rpm = f->coupled_rpm;
        int accel = car->controls & ACCELERATE;
        bool free_running = false;
        if (!car->gear)
            free_running = true;
        else if (car->controls & SHIFT) {
            if (accel) {
                if (rpm >= (car->gear < 2 ? 9000 : 8000))
                    goto drive_force;
                car->flags_bc |= COUPLING;
            }
            free_running = true;
        } else if (accel && car->rpm >= rpm && (car->flags_bc & COUPLING)) {
            int16_t excess = (int16_t)(car->rpm - rpm);
            if (excess > 2048)
                excess = 2048;
            rpm = (int16_t)(car->rpm - product(fixed(excess, 4096), f->timestep, 16));
            if (rpm < 3000)
                rpm = 3000;
            if (rpm > 12976)
                rpm = 12976;
        } else {
            car->flags_bc &= (uint8_t)~COUPLING;
            if (rpm < 3000 && !accel)
                free_running = true;
            else if (rpm < 3000 || (car->transmission & WHEELSPIN)) {
                if (accel) {
                    int16_t ceiling = (int16_t)(rpm + 2000);
                    rpm = (int16_t)(car->rpm + product(2048, f->timestep, 16) +
                                    2 * race_random(f->random));
                    if (rpm > ceiling)
                        rpm = ceiling;
                }
                if (rpm > 12976)
                    rpm = 12976;
            }
        }
        if (free_running) {
            /* $36dc6..$36e36. Three branches share the free revving. */
            int16_t target = car->throttle < 0x1000 ? car->throttle : 0x1000;
            target = (int16_t)(target * 4);
            int16_t rate = target < car->rpm ? INT16_MIN : 0x6000;
            rpm = (int16_t)(car->rpm + product(rate, f->timestep, 16));
            if (rpm < 3000)
                rpm = (int16_t)(3000 + 4 * (int8_t)race_random(f->random));
            if (rpm >= 12976)
                rpm = (int16_t)(12976 + 4 * race_random(f->random));
        }
        if (rpm < 200)
            rpm = 200;
        if (rpm > 16383)
            rpm = 16383;
        car->rpm = (car->engine & ENGINE_ON) ? rpm : 0;
    }

drive_force:
    /* $36ebe..$36fe0 */
    f->opposite_drive = 0;
    f->drive = 0;
    if (car->status & 0x20) {
        if (car->controls & ACCELERATE)
            f->drive = (int16_t)(((car->direction & 16) ? -1000 : 1000) - f->longitudinal);
    } else if ((car->drive_flags & 32) && car->gear && !(car->controls & SHIFT)) {
        const int16_t *curve = torque[f->alternate_curve != 0];
        unsigned i = (unsigned)(uint16_t)car->rpm >> 9;
        if (i > 31)
            i = 31;
        int a = curve[i], b = curve[i + 1];
        int16_t value = (int16_t)((a * 512 + (b - a) * (car->rpm & 511)) >> 8);
        value = product(value, f->ratio, 15);
        value = fixed(value, 0x16c9);
        value = fixed(value, f->power_scale);
        value = fixed(value, car->power);
        if (car->throttle < 512) {
            if ((car->gear < 0) != (f->longitudinal < 0))
                f->opposite_drive = 128;
            else {
                value = fixed(value, 2560);
                f->drive = f->longitudinal < 0 ? value : (int16_t)-value;
            }
        } else {
            value = fixed(value, car->throttle);
            f->drive = car->gear < 0 ? (int16_t)-value : value;
        }
    }

    {
        /* $36fe2..$3707e. The brake balance is +09 of the selected setup. */
        int16_t balance = (int16_t)(64 * setup->brake_balance);
        rear->brake = front->brake = 0;
        if (car->status & 32) {
            if (car->controls & BRAKE)
                rear->brake = front->brake = 1000;
        } else if (f->brake) {
            int16_t amount = product(f->brake, f->timestep, 16);
            rear->brake = fixed((int16_t)(2560 - balance), amount);
            front->brake = fixed((int16_t)(3584 + balance), amount);
        }
        if (f->opposite_drive)
            rear->brake = product((int16_t)(2560 - balance), f->timestep, 16);
    }
    {
        /* $37082..$370f0. The +02 field now holds the signed speed removed. */
        int16_t amount = (int16_t)abs(rear->longitudinal);
        if (amount > rear->brake)
            amount = rear->brake;
        rear->longitudinal = rear->longitudinal < 0 ? (int16_t)-amount : amount;
        amount = (int16_t)abs(front->longitudinal);
        if (amount > front->brake)
            amount = front->brake;
        front->longitudinal = front->longitudinal < 0 ? (int16_t)-amount : amount;
        rear->brake_force = (int16_t)-product(rear->longitudinal, f->inverse_step, 10);
        front->brake_force = (int16_t)-product(front->longitudinal, f->inverse_step, 10);
    }
    if (stop == TYRE_FORCES)
        return;

    solve_tyre_forces(car, f, rear, front);
    /* $370f8. Each skid on the sound channel's car calls $67136. */
    if (calls && calls->skid)
        calls->skid(calls->context);
    if (!f->setup_test) {
        yaw_acceleration(f, rear, front);
        integrate_car_motion(car, f);
    }
}

void update_car_physics(RaceCar *car, const CarSetup *setup, DriveFrame *f, Axle *rear,
                        Axle *front, const DriveTables *tables, const PhysicsCalls *calls) {
    car_physics(car, setup, f, rear, front, tables, calls, UPDATE_CAR_PHYSICS, PHYSICS_DONE);
}

/* $3696e..$36ab8 of $3694e */
void reset_drive_frame(RaceCar *car, DriveFrame *f, Axle *rear, Axle *front,
                       const DriveTables *tables) {
    car_physics(car, NULL, f, rear, front, tables, NULL, UPDATE_CAR_PHYSICS, TEST_GEAR);
}

/* $36b66..$36ba8 of $3694e. The window only reads the car. */
void steer_direction(const RaceCar *car, DriveFrame *f, const DriveTables *tables) {
    car_physics((RaceCar *)car, NULL, f, NULL, NULL, tables, NULL, STEER_DIRECTION, POWERTRAIN);
}

/* $36baa..$370f0 of $3694e. The remaining tyre solver is outside this
   window. The caller passes the selected driver setup. */
void update_powertrain(RaceCar *car, const CarSetup *setup, DriveFrame *f, Axle *rear,
                       Axle *front) {
    car_physics(car, setup, f, rear, front, NULL, NULL, POWERTRAIN, TYRE_FORCES);
}

/* $34614 axle_moment_arms */
static void axle_moment_arms(Axle *axle, const DriveFrame *f, int length) {
    axle->arm = (int16_t)((3217 * length) >> 6);
    axle->yaw_factor = (int16_t)((5215 * length * 16) / f->inertia);
}

/* 341e0, 341e2 and 34310. Axle distances from the centre of mass and the
   radius of gyration. */
enum { REAR_LENGTH = 263, FRONT_LENGTH = 395, GYRATION = 247 };

/* $3462c static_weight_distribution */
static void static_weight_distribution(DriveFrame *f, Axle *rear, Axle *front) {
    const int a = REAR_LENGTH, b = FRONT_LENGTH;
    f->inertia = (int16_t)((((GYRATION * GYRATION) >> 4) * (1254 + 453)) >> 8);
    f->wheelbase = (int16_t)(a + b);
    rear->weight = (int16_t)((b * 16384) / (a + b));
    front->weight = (int16_t)((a * 16384) / (a + b));
}

/* $34684 axle_coupling */
static void axle_coupling(DriveFrame *f, Axle *rear, Axle *front) {
    const int a = REAR_LENGTH, b = FRONT_LENGTH, radius2 = GYRATION * GYRATION;
    const int base2 = ((a + b) * (a + b)) >> 4;
    front->self_factor = (int16_t)(((a * a + radius2) * 1024) / base2);
    rear->self_factor = (int16_t)(((b * b + radius2) * 1024) / base2);
    f->coupling = (int16_t)(((a * b - radius2) * 1024) / base2);
    front->cross_factor = (int16_t)(f->coupling * 16384 / front->self_factor);
    rear->cross_factor = (int16_t)(f->coupling * 16384 / rear->self_factor);
    rear->reduced = (int16_t)(rear->self_factor - fixed(front->cross_factor, f->coupling));
    front->reduced = (int16_t)(front->self_factor - fixed(rear->cross_factor, f->coupling));
}

/* $34722 init_axles. The slip bit numbers are set by the caller
   $349ba init_car_physics at $349dc. They are included here for every
   C caller. */
void init_axles(DriveFrame *f, Axle *rear, Axle *front) {
    static_weight_distribution(f, rear, front);
    axle_coupling(f, rear, front);
    axle_moment_arms(rear, f, REAR_LENGTH);
    axle_moment_arms(front, f, FRONT_LENGTH);
    rear->slip_bit = 6;
    front->slip_bit = 5;
}

/* $255a0. Three iterations. The two halves truncate separately. */
uint16_t fixed_square_root(uint32_t value) {
    unsigned shift = 0;
    if (!value)
        return 0;
    while (value < 0x40000000u) {
        value <<= 2;
        ++shift;
    }
    uint16_t root = (uint16_t)(0x8000u + (value >> 17));
    for (int i = 0; i < 3; ++i)
        root = (uint16_t)((root >> 1) + (value >> 1) / root);
    return (uint16_t)(root >> shift);
}

/* Read the precalculated values, including both cosine endpoint words.
   No host libm rounding enters the driving model. */
int load_drive_tables(DriveTables *tables, const uint8_t *f1gp, uint32_t length) {
    if (!tables || !f1gp || length < 0x25322)
        return 0;
    for (unsigned i = 0; i < 4098; ++i) {
        const uint8_t *p = f1gp + 0x2231c + 2 * i;
        tables->cosine[i] = (int16_t)((p[0] << 8) | p[1]);
    }
    for (unsigned i = 0; i < 2049; ++i) {
        const uint8_t *p = f1gp + 0x24320 + 2 * i;
        tables->arctan[i] = (int16_t)((p[0] << 8) | p[1]);
    }
    return tables->cosine[0] == 16384 && tables->cosine[4096] == -16384 && tables->arctan[0] == 0;
}

/* $3486a wing_value. Both wing settings are in the range 0..64. */
static int16_t wing_value(const int16_t table[9], unsigned setting, int16_t scale) {
    if (setting >= 64)
        return fixed(table[8], scale);
    unsigned i = setting / 8;
    int delta = (table[i + 1] - table[i]) * (int)(setting & 7);
    return fixed((int16_t)(table[i] + (delta >> 3)), scale);
}

/* $2c72c read_default_wings. +9e takes the front wing, which RaceCar does
   not hold. $34800 reads it from the setup instead. */
static void read_default_wings(RaceCar *car, const CarSetup *setup) {
    car->rear_wing = setup->rear_wing;
}

/* $34800 set_wing_coefficients. The drag word at $3a8fa is replaced
   by $3694e before it is read. */
static void set_wing_coefficients(RaceCar *car, const CarSetup *setup, DriveFrame *f) {
    static const int16_t lift[] = {3392, 3648, 3968, 4144, 4336, 4544, 4800, 5056, 5312};
    static const int16_t drag[] = {1300, 1350, 1400, 1444, 1488, 1584, 1792, 2176, 2912};
    car->rear_lift = wing_value(lift, car->rear_wing, f->drag_scale);
    car->total_lift =
        (int16_t)(car->rear_lift + fixed(wing_value(lift, setup->front_wing, f->drag_scale), 7680));
    f->drag = wing_value(drag, car->rear_wing, f->drag_scale);
    car->drag = product((int16_t)(f->drag * 8192 / car->mass), 8192, 16);
}

/* $2c956 init_tyre_grip. The test car takes tyre 2 and $3a804 is clear,
   selecting 15424 from the table at $34114. */
static void init_tyre_grip(RaceCar *car, int16_t grip_scale) {
    car->grip = fixed(15424, grip_scale);
}

/* $2c7e2 setup_test_car. Only fields read by the setup run are
   materialised. */
static void setup_test_car(RaceCar *car, const CarSetup *setup, DriveFrame *f,
                           int16_t grip_scale) {
    car->mass = 1254;
    car->draft_scale = 0x4000;
    read_default_wings(car, setup);
    set_wing_coefficients(car, setup, f);
    init_tyre_grip(car, grip_scale);
    car->power = 0x4000;
}

/* The setup car always faces heading zero with zero steering and its
   velocity on the positive Z axis. $3694e reads only cosine[0], cosine[2048]
   and arctan[0]. */
static const DriveTables straight = {.cosine = {[0] = 16384}};

/* $370f8..$37132 during the setup run. Each skid advances the effects
   generator three times in $67136. */
typedef struct TestSkid {
    const RaceCar *car;
    uint8_t *effects;
} TestSkid;

static void test_skid(void *context) {
    TestSkid *skid = context;
    if (skid->effects && skid->car->speed >= 469 && (skid->car->transmission & SLIDING))
        for (int i = 0; i < 3; i++)
            race_random(skid->effects);
}

/* $2c5e8 setup_performance. Test acceleration upwards and braking
   downwards, preserving the gearbox, tyre state and rolling random seed. */
void setup_performance(const uint8_t raw[10], const uint16_t tuning[9], int alternate_curve,
                       uint8_t random[5], Performance *result, uint8_t effects[5]) {
    CarSetup setup;
    RaceCar car = {0};
    Axle rear = {0}, front = {0};
    DriveFrame f = {0};
    TestSkid skid = {&car, effects};
    PhysicsCalls calls = {.context = &skid, .skid = test_skid};
    memcpy(&setup, raw, sizeof setup);
    memcpy(f.random, random, 5);
    f.alternate_curve = (uint8_t)(alternate_curve != 0);
    f.power_scale = (int16_t)tuning[4];
    f.drag_scale = (int16_t)tuning[5];
    init_axles(&f, &rear, &front); /* $349ba init_car_physics */
    setup_test_car(&car, &setup, &f, (int16_t)tuning[0]);
    f.setup_test = 128;
    car.controls = ACCELERATE;
    car.gear = 1;
    car.rpm = 10000;
    car.engine = ENGINE_ON;
    car.drive_flags = 32;
    for (int i = 0; i < 360; ++i) {
        int16_t speed = (int16_t)(i * 64);
        car.vz = speed;
        car.vz_frac = 0;
        update_car_physics(&car, &setup, &f, &rear, &front, &straight, &calls);
        update_car_speed(&car);
        int16_t net = (int16_t)(f.air_drag - f.base_drag);
        int16_t a = product((int16_t)(net * 2048 / car.mass), 8192, 16);
        if (a < 40 && speed < 2816)
            a = 40;
        if (result)
            result->acceleration[i] = (uint16_t)(a | ((car.gear & 1) << 15));
    }
    car.controls = BRAKE;
    car.gear = 6;
    car.rpm = 10000;
    for (int i = 359; i >= 0; --i) {
        car.vz = (int16_t)((i + 1) * 64);
        car.vz_frac = 0;
        update_car_physics(&car, &setup, &f, &rear, &front, &straight, &calls);
        update_car_speed(&car);
        if (result)
            result->braking[i] = product(f.az, 8192, 16);
    }
    if (result) {
        result->grip = car.grip;
        result->total_lift = car.total_lift;
        result->drag = car.drag;
        result->flags_bc = car.flags_bc;
    }
    memcpy(random, f.random, 5);
}

/* $2c9ee remaining_lift. The steering model applies a separate wing
   damage penalty. */
static int16_t remaining_lift(const RaceCar *car) {
    if (!(car->damage & 128))
        return car->total_lift;
    int shift = (car->transmission & 1) ? 1 : 2;
    int16_t rear = car->rear_lift;
    int16_t front = (int16_t)(car->total_lift - rear);
    if (car->damage & 32)
        rear >>= shift;
    if (car->damage & 64)
        front >>= shift;
    return (int16_t)(rear + front);
}

/* $2ca3e steering_grip. Grip at the given speed, kept at $2704c. */
static void steering_grip(const RaceCar *car, SteeringState *s, int16_t speed) {
    int16_t square = product(speed, speed, 15);
    int16_t load = (int16_t)(car->mass + fixed(remaining_lift(car), square));
    uint32_t dividend = (uint32_t)(load * 8192);
    uint32_t penalty = dividend / 0x297f;
    int16_t loss = (int16_t)(penalty > 65535 ? dividend : penalty);
    if (loss > 0x1333)
        loss = 0x1333;
    s->grip = fixed((int16_t)(car->grip - loss), s->grip_scale);
}

/* $2cbd2 steering_limit. Recalculate grip at the current speed. */
static int16_t steering_limit(const RaceCar *car, SteeringState *s) {
    int16_t speed = (int16_t)abs(car->speed);
    if (speed < 2048)
        speed = 2048;
    steering_grip(car, s, speed);
    int16_t square = product(speed, speed, 15);
    int16_t lift = remaining_lift(car);
    int16_t maximum = (int16_t)((0x100000 / square) + (uint16_t)lift * 64u / (uint16_t)car->mass);
    maximum = fixed(maximum, s->grip_scale);
    maximum = product(maximum, s->grip, 13);
    return product(maximum, 0x345d, 15);
}

static int16_t limit_angle(int16_t value, int16_t limit) {
    if (value > limit)
        return limit;
    if (value < -limit && value != INT16_MIN)
        return (int16_t)-limit;
    return value;
}

/* $3534c..$354a2, the end of $35264 far_road_probe. The road probes leave
   the two points in scratch cars at BSS 1a16 and 1956. These trig lookups
   deliberately do not interpolate. */
int16_t projected_steering(const RaceCar *car, const DriveFrame *f, const SteeringState *s,
                           const DriveTables *tables) {
    int16_t dx = (int16_t)(((uint32_t)s->far_x - (uint32_t)s->near_x) >> 8);
    int16_t dz = (int16_t)(((uint32_t)s->far_z - (uint32_t)s->near_z) >> 8);
    int16_t turn = (int16_t)(velocity_angle(tables, dx, dz) - car->heading);
    if (car->direction & 4)
        turn = (int16_t)(0x8000 - turn);
    else
        turn = (int16_t)(turn - limit_angle(f->slip_angle, 768));
    turn = limit_angle(turn, 0x1b02);
    /* $353fa. NEG.W leaves -32768 unchanged. Doubling it overflows
       the word and selects the negative steering limit at $35454. */
    if (turn == INT16_MIN)
        return -6372;
    int16_t angle = (int16_t)(turn * 2);
    int16_t sine = tables->cosine[abs((int16_t)(0x4000 - angle)) >> 3];
    int16_t cosine = tables->cosine[abs(angle) >> 3];
    int16_t distance = fixed((int16_t)abs(s->lookahead), cosine);
    if (!distance)
        return turn < 0 ? -6372 : 6372;
    int32_t angle_ratio = sine * f->wheelbase / distance;
    if (angle_ratio < INT16_MIN || angle_ratio > INT16_MAX)
        return turn < 0 ? -6372 : 6372;
    return limit_angle(fixed((int16_t)angle_ratio, 9856), 6372);
}

/* $35034 bend_correction */
static int16_t bend_correction(const SteeringState *s, int16_t guide) {
    int bend = s->next_angle - s->road_angle;
    if (!(s->route_flags & 16))
        bend *= 2;
    return (int16_t)(bend + fixed(guide, s->line_weight));
}

/* $354a4 driver_steering */
static int16_t driver_steering(const RaceCar *car, DriveFrame *f, SteeringState *s) {
    f->field_90e = steering_limit(car, s);
    int16_t guide = fixed(s->guide_angle, s->guide_weight);
    int16_t input = fixed(fixed(f->field_90e, f->steering), 15360);
    if ((input < 0) != (guide < 0))
        return input;
    int16_t excess = (int16_t)(abs(input) - abs(guide));
    if (excess < 0)
        return 0;
    return input < 0 ? (int16_t)-excess : excess;
}

/* $356a0..$359ea, the end of $3550a choose_steering. The guide is D0 on
   return from $35264. */
void blend_steering(RaceCar *car, DriveFrame *f, SteeringState *s, int16_t guide) {
    int16_t angle;
    s->guide_angle = guide;
    s->bend = bend_correction(s, guide);
    int16_t magnitude = (int16_t)abs(s->bend);
    if (magnitude > 256)
        magnitude = 256;
    s->guide_weight = (int16_t)(9728 + 26 * magnitude);

    if (!(car->transmission & WHEELSPIN))
        car->transmission &= 0xf7;
    else if ((int16_t)abs(f->slip_angle) >= 896)
        car->transmission |= 8;
    if ((car->transmission & 8) && f->steering && (f->steering < 0) == (f->slip_angle < 0)) {
        angle = f->slip_angle;
        if ((car->yaw_rate < 0) == (angle < 0)) {
            int32_t yaw = car->yaw_rate * 12288;
            if (yaw > 0x3000000)
                yaw = 0x3000000;
            if (yaw < -0x3000000)
                yaw = -0x3000000;
            angle = (int16_t)(angle - (yaw >> 12));
        }
    } else if (f->analogue || f->steering) {
        /* $35796..$35924. The three multipliers at 344bc, 344c0 and
           344c2 all contain 8192 in the supplied image. Preserve the
           bypass conditions. */
        int override = car->flags_bc & 16;
        int16_t input;
        s->centring = 0x4000;
        if (override) {
            s->guide_weight = 0;
            input = driver_steering(car, f, s);
        } else {
            int check_edge = (car->direction & 64) != 0;
            if (!check_edge && !s->pit_side) {
                check_edge =
                    ((car->transmission & COMPUTER_CONTROL) && f->steering && (s->mode & 1)) ||
                    (s->crossing && (s->lateral < 0) == (s->line_offset < 0) &&
                     (s->lateral < 0) == (f->steering < 0)) ||
                    (s->road_detail & 127) < 10;
            }
            int blocked =
                check_edge &&
                ((car->direction & 32) || (s->bend && (s->bend < 0) == (f->steering < 0))) &&
                (s->line_weight >= 15360 || ((f->steering < 0) == !!(car->direction & 8)));
            input = blocked ? 0 : fixed(driver_steering(car, f, s), 8192);
            if (!s->pit_side && s->adjusted)
                input = 0;
        }
        uint16_t blend = (uint16_t)(s->blend + product(8192, f->timestep, 13));
        s->blend = (int16_t)(override || blend >= 0x4000 ? 0x4000 : blend);
        angle = (int16_t)(fixed(input, s->blend) + fixed(s->guide_angle, s->guide_weight));
    } else {
        s->blend = 0;
        angle = guide;
        if (!(s->route_flags & 128)) {
            angle = fixed(angle, s->guide_weight);
            if (!(car->transmission & COMPUTER_CONTROL)) {
                s->bend = bend_correction(s, angle);
                angle = fixed(angle, s->centring);
                int16_t decay = (int16_t)(16384 - 4 * abs(s->bend));
                s->centring = fixed(decay, s->centring);
                if (s->centring < 2048)
                    s->centring = 2048;
            }
        }
    }
    if (f->steering && (f->steering < 0) != (angle < 0) &&
        !(car->transmission & COMPUTER_CONTROL) && !(s->route_flags & 128))
        angle = 0;
    car->steering_angle = limit_angle(angle, 6372);
}

/* $25f7a update_car_speed */
void update_car_speed(RaceCar *car) {
    car->speed =
        (int16_t)fixed_square_root((uint32_t)(car->vx * car->vx) + (uint32_t)(car->vz * car->vz));
}
