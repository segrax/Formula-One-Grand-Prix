#include "pit.h"
#include "driving.h"
#include <stdlib.h>

/* $26586 and $265fe. At the join, rebase the lateral position on
   the other road before computing the weight of its racing line. */
static void change_route(SessionCar *v, Opponent *ai, const Circuit *c, bool pit, int index) {
    const RoadUnit *r = (pit ? c->pits : c->road) + index;
    int width = (circuit_word(r->edge_x) & 63) * 32 - 256;
    int offset = pit ? 384 - v->width : width - 384;
    v->lateral += (int16_t)((c->options & 2) ? -offset : offset);
    v->width = (int16_t)width;
    v->unit = (uint16_t)index;
    v->pit_lane = (uint8_t)pit;
    v->car.shift_phase = 0;
    ai->flags &= (uint8_t)~16;
    if (pit) {
        ai->lane = 24;
        v->car.direction |= 32;
        if (!(r->flags & 3))
            ai->flags |= 16;
    } else {
        ai->lane = 0;
        v->car.direction &= (uint8_t)~32;
    }

    int line = circuit_word(r->line_offset);
    line += ((int16_t)(circuit_word(r[1].line_offset) - line) * v->fraction) >> 14;
    if (ai->flags & 16)
        line = 0;
    v->line_offset = (int16_t)line;
    /* $34f84. Keep the starting lane adjustment on a standing start. */
    if (v->car.drive_flags & 64)
        line = (line + (v->car.drive_flags & 16 ? -width : width)) >> 1;
    int edge = abs(line) + 512;
    if (edge < width)
        edge = width;
    weight_line(v, line, edge);
}

/* $26652. The racing-line driver switches streams at the marked unit. */
void enter_pit_lane(SessionCar *v, Opponent *ai, const Circuit *c) {
    if (c->pit_count >= 2)
        change_route(v, ai, c, true, 0);
}

/* $26352, $26a1e. Start at the corresponding section of the alternate
   road. The finish line lies at different offsets on the two streams. */
int alternate_road_unit(const Circuit *c, const SessionCar *v) {
    int unit = v->unit;
    int length = c->count - 1, last = c->pit_count - 1;
    if (v->pit_lane) {
        if (unit < last - c->pit_exit)
            return (unit + c->pit_entry) % length;
        return (unit + c->pit_exit - last + length) % length;
    }
    if (unit >= c->pit_entry)
        return unit - c->pit_entry;
    if (unit < c->pit_exit)
        return unit + last - c->pit_exit;
    return -1;
}

/* $268f0..$26a1c. Full-physics cars must cross the correct edge of
   the main road and lie within 720 units of the pit lane centre. */
static void check_merge(SessionCar *v, Opponent *ai, const Circuit *c, const DriveTables *tables) {
    bool pit = !v->pit_lane;
    const RoadUnit *r = (pit ? c->road : c->pits) + v->unit;
    int merge = r->flags & 3;
    if (pit) {
        bool left = (c->options & (merge & 1 ? 2 : 8)) != 0;
        if (!merge || (v->lateral < 0) != left || abs(v->lateral) < v->width)
            return;
    } else if (merge)
        return;
    int unit = alternate_road_unit(c, v);
    if (unit < 0 || unit >= (pit ? c->pit_count : c->count) - 1)
        return;
    SessionCar candidate = *v;
    candidate.unit = (uint16_t)unit;
    candidate.pit_lane = (uint8_t)pit;
    candidate.flags = 0;
    locate_car(&candidate, c, tables);
    if (candidate.pit_lane != pit)
        return;
    /* $26508 follows the start of the pit stream back to the main road.
       The alternate road test at $26a38 rejects that result. */
    if (pit && !candidate.unit && plane_distance(&v->car, c->pits) < 0)
        return;
    if (pit) {
        if (abs(candidate.lateral) > 720)
            return;
        /* $269e4. The paved overlap starts before the route switch. */
        v->pit_surface = true;
        if (!(c->pits[candidate.unit].flags & 3))
            return;
    }

    change_route(v, ai, c, pit, candidate.unit);
    v->lateral = candidate.lateral;
    v->distance = candidate.distance;
    v->fraction = candidate.fraction;
    v->line_offset = candidate.line_offset;
    ai->advance = candidate.distance;
    r = (pit ? c->pits : c->road) + candidate.unit;
    int span = 1024 - ((v->lateral * circuit_word(r->curvature)) >> 14);
    ai->span = (int16_t)(span < 16 ? 16 : span);
}

/* $28d3c..$28e56. Phase zero is the common approach. Phase one uses
   the offset racing line for this team's box, selected by $28896. */
static bool approach_box(SessionCar *v, Opponent *ai, const Circuit *c, uint32_t elapsed) {
    RaceCar *car = &v->car;
    int number = circuit_word(c->pits[v->unit].number) & 2047;
    /* $28ffa. Clear the missed-stand flag when leaving the box area.
       Movement still needs the phase-eight line for this frame. */
    if (car->shift_phase == 8 && (number < c->box_start || number >= c->box_end))
        ai->starting &= (uint8_t)~32;
    if (car->shift_phase == 0) {
        if (number >= c->box_start) {
            if (number >= c->box_end)
                ai->starting |= 32;
            car->shift_phase = 1;
        }
        return false;
    }
    if (car->shift_phase != 1)
        return false;
    /* $28882 runs on the frame after phase zero selects the approach. */
    ai->flags |= 128;
    if (abs(v->lateral) < 1024)
        return false;
    ai->lane = 32;
    int stand = c->pit_boxes + 3 * v->box + 1;
    if (v->unit < stand || ai->advance < 480)
        return false;
    if (ai->starting & 32) {
        car->shift_phase = 8;
        return false;
    }
    car->speed = car->vx = car->vz = car->yaw_rate = 0;
    car->vx_frac = car->vz_frac = car->yaw_frac = 0;
    car->engine |= 64;
    car->drive_flags &= (uint8_t)~32;
    /* $28a48. In timed sessions stop the engine. In a race start
       the pit-stop clock while retaining the running engine. */
    if (ai->practice) {
        if (!(v->driver & 128))
            car->flags_bc |= 32;
        car->engine &= (uint8_t)~ENGINE_ON;
    } else
        car->engine |= 8;
    v->release_time = elapsed + 400;
    car->shift_phase = 2;
    return true;
}

/* $2ac7a and $2af52. Both routes use the same stand arrival test. */
bool pit_route(SessionCar *v, Opponent *ai, const Circuit *c, const DriveTables *tables,
               uint32_t elapsed) {
    /* $2acb8 clears the pit bit after the traffic pass sees a merge. */
    if (!v->pit_lane)
        v->car.direction &= (uint8_t)~32;
    v->pit_surface = v->pit_lane != 0;
    if ((v->car.status & 0xc0) || c->pit_count < 2 || c->count < 2 ||
        v->unit + 1 >= (v->pit_lane ? c->pit_count : c->count))
        return false;
    if (v->pit_lane) {
        v->car.direction |= 160;
        if ((c->pits[v->unit].flags & 3) == 0)
            ai->flags |= 16;
    }
    if (v->car.transmission & 1) {
        check_merge(v, ai, c, tables);
        /* $2acfa..2ad5a. Full-physics cars release the stand request
           as soon as they reach the main road. Keep the merge guidance
           active until the last pit marker is behind them. */
        if (!v->pit_lane && (v->car.engine & 4)) {
            v->car.drive_flags &= (uint8_t)~4;
            if (!(c->road[v->unit].markers & 3))
                v->car.direction &= (uint8_t)~128;
        }
    }
    if (!v->pit_lane || !(v->car.direction & 128))
        return false;
    return approach_box(v, ai, c, elapsed);
}
