#ifndef F1GP_DRIVING_H
#define F1GP_DRIVING_H
#include "session.h"

void steer_on_road(SessionCar *v, DriveFrame *f, SteeringState *s, const Circuit *c,
                   const DriveTables *tables, const uint8_t *program);
/* Return half the absolute normal speed for damaging impacts, zero otherwise. */
int track_wall_contact(SessionCar *v, const Circuit *c, const DriveTables *tables,
                       const uint8_t *program);
bool wall_contact(SessionCar *v, const RoadUnit *r, const DriveTables *tables,
                  const uint8_t *program);
int plane_distance(const RaceCar *car, const RoadUnit *r);
void locate_car(SessionCar *v, const Circuit *track, const DriveTables *tables);
void update_car_elevation_and_pitch(SessionCar *v, const RoadUnit *r, const DriveTables *tables);
int weight_line(SessionCar *v, int line, int edge);
void road_position(SessionCar *driver, const RoadUnit *unit, const DriveTables *tables);
void tyre_surface_on_track(SessionCar *driver, const RoadUnit *r, const DriveTables *tables,
                           DriveFrame *f, const uint8_t *program, unsigned options);
void tyre_surface(SessionCar *driver, const RoadUnit *unit, const DriveTables *tables,
                  DriveFrame *frame, const uint8_t *program);
typedef struct {
    DriveFrame frame;
    Axle rear, front;
    SteeringState steering;
} Driving;
struct RaceSound;
int drive_with_sound(SessionCar *v, Driving *drive, const Circuit *c, const DriveTables *tables,
                     const uint8_t *program, Event *event, struct RaceSound *sound,
                     unsigned pit_phase);
int drive_on_road(SessionCar *v, Driving *drive, const Circuit *c, const DriveTables *tables,
                  const uint8_t *program, Event *event);
#endif
