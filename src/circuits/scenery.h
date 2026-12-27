#ifndef F1GP_SCENERY_H
#define F1GP_SCENERY_H

#include "view.h"
#include "../race/debris.h"
#include "../race/session.h"
#include "../race/opponents.h"

/* $72280 stores replacement dimensions in shared model data on the Amiga.
   Keep those writes private to a session. Zero this on circuit load. */
typedef struct {
    uint16_t dimensions[256][15], changed[256];
    uint8_t sprite[17];
    uint16_t crew_offset;
    int16_t turn[STARTERS];
    uint8_t less_detail; /* 2 minus $3a93c, zero for full scenery */
    bool road_mask; /* $6798e refreshed the cockpit edge during the road pass */
    int16_t left_verge_y; /* $6cb62, retained across frames */
    Debris debris;
    MarshalFlags marshals;
    uint8_t finish_flag, flag_tick; /* $3a76e and $3a7d2 */
    uint8_t mirror_count, mirror_slot[STARTERS];
    int16_t right_verge_y; /* $6cb6c */
} SceneryState;

void view_car_turns(SceneryState *state, const Opponent opponents[STARTERS], int scale);
void draw_scenery(const Circuit *circuit, const Camera *camera, unsigned unit, bool pit_lane,
                  const DriveTables *tables, const uint8_t *program, uint8_t pixels[164][320]);
void draw_world(const Session *session, const Circuit *circuit, const Camera *camera,
                const RoadView *view, const DriveTables *tables, const uint8_t *program,
                uint8_t pixels[164][320], SceneryState *state);
void draw_external_world(const Session *session, const Circuit *circuit, const Camera *camera,
                         const RoadView *view, const DriveTables *tables, const uint8_t *program,
                         uint8_t pixels[164][320], SceneryState *state, const SessionCar *eye,
                         bool trackside);

#endif
