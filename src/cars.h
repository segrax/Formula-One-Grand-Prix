#ifndef F1GP_CARS_H
#define F1GP_CARS_H

#include "circuits/view.h"
#include "race/session.h"
#include "race/debris.h"

void object_sprite(const uint8_t *program, unsigned number, const uint8_t *colours, int x, int y,
                   int depth, bool mirror, uint8_t pixels[164][320]);
void stand_sprite(const uint8_t *program, unsigned number, int x, int y, int depth,
                  uint8_t pixels[164][320]);
void draw_cars(const Session *s, const Circuit *circuit, const Camera *camera,
               const DriveTables *tables, const uint8_t *program, uint8_t pixels[164][320]);
void draw_car_at(const SessionCar *eye, const SessionCar *entry, const Camera *camera,
                 const DriveTables *tables, const uint8_t *program, uint8_t pixels[164][320],
                 bool external);
void draw_car_with_debris(const SessionCar *eye, const SessionCar *entry, const Camera *camera,
                          const DriveTables *tables, const uint8_t *program,
                          uint8_t pixels[164][320], bool external, const Debris *debris);
void car_sprite(const uint8_t *program, int team, int x, int y, int depth, int16_t aspect,
                uint8_t pixels[164][320]);

#endif
