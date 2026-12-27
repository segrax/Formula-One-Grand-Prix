#ifndef F1GP_POWERTRAIN_H
#define F1GP_POWERTRAIN_H

#include <stdint.h>

/* Deduced names. Each comment gives the source record offset or the file
   offset of the variable in the supplied data/f1gp before relocation. */
enum {
    ACCELERATE = 1,
    BRAKE = 2,
    TURN_LEFT = 4,
    TURN_RIGHT = 8,
    SHIFT = 16,
    AUTO_BRAKES = 1,
    AUTO_GEARS = 2,
    SHIFT_HELD = 2,
    COMPUTER_CONTROL = 4,
    NEUTRAL_LATCH = 16,
    WHEELSPIN = 64,
    SLIDING = 128,
    ENGINE_ON = 2,
    COUPLING = 128
};

/* 6947a or 740a8 + 10 * (driver - 1) */
typedef struct CarSetup {
    uint8_t front_wing, rear_wing, gears[6], tyres;
    int8_t brake_balance;
} CarSetup;
/* $34758 computes $3a802 from the three words at $34312. */
enum { GEAR_SCALE = (1485u * 0x3c00u * 8u) / ((304u * 871u) >> 3) };
int16_t gear_ratio(const CarSetup *setup, int gear);

typedef struct RaceCar {
    int16_t speed;                       /* 10 */
    uint8_t direction;                   /* 23 */
    int8_t gear;                         /* 24. R = -1, neutral = 0 */
    int16_t vx, vz, yaw_rate;            /* 30, 34, 38. High words */
    int16_t rpm;                         /* 62 */
    int8_t shift_phase;                  /* 67 */
    int16_t target_speed;                /* 70 */
    uint8_t transmission, controls;      /* 7e, 7f */
    uint8_t status, engine;              /* 96, 97 */
    int16_t throttle;                    /* 98 */
    int8_t stick_x, stick_y;             /* 9a, 9b */
    int16_t power;                       /* a8 */
    uint8_t drive_flags, flags_bc;       /* b3, bc */
    uint16_t heading;                    /* 1a */
    int32_t x, z;                        /* 28, 2c */
    uint16_t vx_frac, vz_frac, yaw_frac; /* 32, 36, 3a */
    int16_t mass, grip, height;          /* 44, 46, 8c */
    uint8_t rear_wing;                   /* 9f */
    int16_t pitch;                       /* b6 */
    uint16_t course;                     /* 00 */
    uint8_t damage;                      /* 19 */
    int16_t steering_angle;              /* 48 */
    int16_t rear_lift, total_lift;       /* 4c, 4e */
    int16_t drag, draft_scale, draft;    /* 58, 6e, 78 */
} RaceCar;

/* A4 points at the rear axle. A5 points at the steered axle. */
typedef struct Axle {
    int16_t lateral, longitudinal, yaw_speed; /* 00, 02, 04 */
    int16_t brake, downforce;                 /* 0e, 10 */
    int16_t lift_factor, arm;                 /* 14, 1a */
    int16_t brake_force;                      /* 2a */
    int16_t limit, demand_x, demand_z;        /* 06, 08, 0a */
    int16_t demand, self_factor;              /* 12, 16 */
    int16_t yaw_factor;                       /* 1c */
    uint8_t slip_bit;                         /* 1e */
    int16_t weight, cross_factor, reduced;    /* 20, 22, 26 */
    int16_t slip, force_x, force_z;           /* 28, 2c, 2e */
} Axle;

typedef struct DriveFrame {
    uint8_t random[5];                       /* 3a7dc. Shared per race */
    uint8_t assists;                         /* 3a7d6 */
    uint8_t alternate_curve;                 /* 74066 bit 6 */
    uint8_t setup_test;                      /* 2c370 */
    uint8_t analogue;                        /* 73f62 bit 7 AND A0 == [3a74c] */
    int16_t power_scale, drag_scale;         /* 6948c, 6948e */
    int16_t max_speed;                       /* 3a860 */
    int16_t lateral, longitudinal;           /* 3a8c4, 3a8c6 */
    int16_t side_drag, air_drag, base_drag;  /* 3a8c8, 3a8ca, 3a8cc */
    int16_t timestep;                        /* 3a8d0 */
    int16_t steering, drive, brake, ratio;   /* 3a8dc, 3a8de, 3a8e0, 3a8e2 */
    uint8_t surface[2];                      /* 3a8e8, 3a8e9 */
    int16_t cosine, sine;                    /* 3a8ee, 3a8f0 */
    int16_t steer_cos, steer_sin;            /* 3a8f2, 3a8f4 */
    int16_t inverse_step, drag;              /* 3a8f6, 3a8fa */
    int16_t throttle_limit;                  /* 3a8fc */
    uint8_t opposite_drive;                  /* 3a8fe */
    int8_t shift_direction;                  /* 3a900 */
    int16_t coupled_rpm;                     /* 3a902 */
    uint8_t shift_blocked;                   /* 6caf6 */
    int16_t coupling, wheelbase, inertia;    /* 3a8c2, 3a8ce, 3a8f8 */
    int16_t road_height, conditions;         /* 3a8ea, 3a804 */
    int16_t ax, az, yaw_accel;               /* 3a85a, 3a85c, 3a85e */
    int32_t force_shift;                     /* 3a8d6 */
    int16_t feedback;                        /* 3a8e6 */
    uint8_t active;                          /* A0 == [hunk 1 + 238] */
    int16_t field_da, slip_angle, field_90e; /* 3a8da, 3a90c, 3a90e */
} DriveFrame;

typedef struct DriveTables {
    int16_t cosine[4098]; /* 2231c */
    int16_t arctan[2049]; /* 24320 */
} DriveTables;
uint16_t velocity_angle(const DriveTables *tables, int16_t vx, int16_t vz);

uint8_t race_random(uint8_t state[5]);
uint16_t fixed_square_root(uint32_t value);
void update_car_speed(RaceCar *car);
void read_controls(RaceCar *car, DriveFrame *f);
void update_powertrain(RaceCar *car, const CarSetup *setup, DriveFrame *f, Axle *rear, Axle *front);
void update_sound_car(RaceCar *car, const CarSetup *setup);
int load_drive_tables(DriveTables *tables, const uint8_t *f1gp, uint32_t length);
void reset_drive_frame(RaceCar *car, DriveFrame *f, Axle *rear, Axle *front,
                       const DriveTables *tables);
void car_direction(const RaceCar *car, DriveFrame *f, const DriveTables *tables);
void steer_direction(const RaceCar *car, DriveFrame *f, const DriveTables *tables);
void init_axles(DriveFrame *f, Axle *rear, Axle *front);
void solve_tyre_forces(RaceCar *car, DriveFrame *f, Axle *rear, Axle *front);
void integrate_motion(RaceCar *car, DriveFrame *f, const Axle *rear, const Axle *front);

/* $3694e update_car_physics reaches these routines outside the car model
   through the caller. A null hook omits that call. */
typedef struct PhysicsCalls {
    void *context;
    void (*release)(void *context);           /* $36ae8..$36b10, $2cc38, $29db2 */
    void (*stopped_controls)(void *context);  /* $35eaa */
    void (*computer_controls)(void *context); /* $35bf8 */
    void (*tyre_surface)(void *context);      /* $34a30 */
    void (*choose_steering)(void *context);   /* $3550a */
    void (*skid)(void *context);              /* $370f8..$37132, $67136 */
    int16_t road_heading;                     /* road +00, read by $367d0 */
} PhysicsCalls;
void update_car_physics(RaceCar *car, const CarSetup *setup, DriveFrame *f, Axle *rear,
                        Axle *front, const DriveTables *tables, const PhysicsCalls *calls);
typedef struct Performance {
    uint16_t acceleration[360];
    int16_t braking[360];
    /* Fields retained on the setup car by the Amiga speed planner. */
    int16_t grip, total_lift, drag;
    uint8_t flags_bc;
} Performance;
void setup_performance(const uint8_t setup[10], const uint16_t tuning[9], int alternate_curve,
                       uint8_t random[5], Performance *result, uint8_t effects[5]);

/* The projected points are the output of the two road probes at 35230
   and 35264. Coordinates use the same precision as RaceCar.x and z. */
typedef struct SteeringState {
    int32_t near_x, near_z, far_x, far_z;
    int16_t lookahead;                    /* 3a914 */
    int16_t lateral, line_offset;         /* car +0a, +0e */
    int16_t line_weight;                  /* car +20 */
    uint8_t route_flags, mode;            /* car +18, +64 */
    int16_t blend, centring, grip_scale;  /* car +8e, +9c, +be */
    int16_t road_angle, next_angle;       /* road +00, +2e */
    uint8_t road_detail;                  /* road +10 */
    uint8_t adjusted, crossing, pit_side; /* 3a91c, 3a91e, 3a920 */
    int16_t grip, bend, guide_weight;     /* 2704c, 3a908, 3a912 */
    int16_t guide_angle;                  /* 3a91a */
    int16_t projection_sign;              /* 3a916 */
} SteeringState;
int16_t projected_steering(const RaceCar *car, const DriveFrame *f, const SteeringState *s,
                           const DriveTables *tables);
void blend_steering(RaceCar *car, DriveFrame *f, SteeringState *s, int16_t guide);
void latched_steering(RaceCar *car, const DriveFrame *f, int16_t road_angle);
#endif
