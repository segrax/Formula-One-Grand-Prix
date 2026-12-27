#ifndef F1GP_VIEW_H
#define F1GP_VIEW_H

#include "circuit.h"

typedef struct {
    int16_t lateral, along, fraction; /* car +0a, +1c, +1e */
    int16_t pitch, y;                 /* car +04, +08 for absolute coordinates */
    int16_t eye_height, pitch_bias;   /* $3a930, $6cae4 */
    int32_t motion, rate;             /* $3a84c, $3a850 */
    bool fixed;                       /* hunk 1 +23c */
} ViewPosition;

typedef struct {
    int16_t x, y, z, pitch, horizon;
    int16_t cosine, sine;
    uint16_t road_angle;
    bool reversed;
    int16_t lateral;
    uint16_t heading;
} Camera;

typedef struct {
    int16_t lateral, vertical, depth;
    int16_t x, y;
    uint16_t clip;
} ViewPoint;

enum {
    VIEW_BOTTOM = 1,
    VIEW_TOP = 2,
    VIEW_RIGHT = 4,
    VIEW_LEFT = 8,
    VIEW_NEAR = 16,
    VIEW_ROWS = 49
};

typedef struct {
    uint16_t unit, mask, active, detail;
    uint32_t valid; /* Bit i set if point[i] was projected. */
    /* 0..3 verges and edges, 8..11 walls, 12..15 kerbs */
    ViewPoint point[18];
} RoadRow;

typedef struct {
    unsigned count;
    RoadRow row[VIEW_ROWS];
    struct {
        uint8_t verge, kerb, wall, marking;
    } colour[VIEW_ROWS];
    int16_t horizon;
    bool reversed;
    uint8_t near_row;
    bool polygon_road;
    uint8_t wall_row; /* $6ca48, first descriptor in the wall visibility range. */
    uint16_t main_count; /* Rows following the primary sweep are pit overlays. */
    bool hide_grass; /* $6caae bits 2 and 3 suppress both grass edges. */
    bool swapped;    /* $693c6 selects the pit stream through the finish line. */
    uint8_t rear_limit; /* Exclusive end of the rear object scan. */
    uint8_t distant_after; /* Last road section using the nearer object flags. */
} RoadView;

void view_suspension(ViewPosition *position, int16_t feedback, int16_t timestep);
void view_trackside_wall(const Circuit *c, unsigned unit, unsigned right, int16_t *x, int16_t *z);
void view_racing_line(Circuit *c, bool enabled, const uint8_t *program);
int straight_wall_distance(const Circuit *c, bool pit, unsigned unit, unsigned right,
                           const RaceCar *car, const DriveTables *tables);
/* unit must have a successor, which may be the closing record. */
void view_camera(Camera *camera, const DriveTables *tables, const RoadUnit *unit,
                 const RaceCar *car, const ViewPosition *position);
void view_project(const Camera *camera, int16_t x, int16_t y, int16_t z, uint16_t flags,
                  ViewPoint *point);
void view_model_vertex(ViewPoint *v, int horizon, bool fine, bool upright, const ViewPoint *pair);
/* Split near-plane edges and close a visible model face. Reserve two
   output points and one intersection per input vertex. */
int view_clip_face(const ViewPoint *input[], int count, int horizon,
                   const ViewPoint *output[], ViewPoint intersections[]);
void view_road(const Circuit *circuit, const Camera *camera, unsigned unit, RoadView *view);
void view_pits(const Circuit *circuit, const Camera *camera, unsigned unit, RoadView *view);
void view_pits_from(const Circuit *circuit, const Camera *camera, unsigned unit,
                    RoadView *view, bool prior_swapped);
void view_surface(uint8_t pixels[164][320], const ViewPoint *point[], int count, int horizon,
                  unsigned colour);
void view_model_surface(uint8_t pixels[164][320], const ViewPoint *point[],
                        const ViewPoint *end[], int count, int horizon, unsigned colour);
void view_draw(const RoadView *view, uint8_t pixels[164][320]);
void view_close_crests(const Circuit *track, const Camera *camera, RoadView *view,
                       int16_t verge_y[2]);
/* $6fe80 and $71092. Draw queued objects before the indicated road row. */
typedef void (*ViewObjects)(void *context, bool foreground, unsigned before);
int view_pit_link(const Circuit *track, const Camera *camera, int unit, unsigned pair,
                  unsigned used, RoadView *lane);
void view_draw_pit_link(const RoadView *lane, uint8_t pixels[164][320], ViewObjects objects,
                        void *context);
bool view_draw_layers(const RoadView *view, uint8_t pixels[164][320], unsigned ground,
                      ViewObjects objects, void *context, int16_t verge_y[2]);

#endif
