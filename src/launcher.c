#include "launcher.h"
#include "cars.h"
#include "data_file.h"
#include "patches.h"
#include "race/contact.h"
#include "race/pit.h"
#include "circuits/scenery.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Disk 1 launcher, $12a..$1a6. The Amiga keeps the screen open while
   unloading frontend and loading f1gp. Win32 owns the display and calls
   these routines at the two segment boundaries. See tests/reference/ for Exec,
   Intuition and DOS calls which have no corresponding game state here. */
bool launch(GrandPrix *gp) {
    gp->error = season_check();      // a bad --season file would fail f1gp
    if (gp->error)
        return false;
    gp->intro = frontend_open("data");
    if (!gp->intro)
        gp->error = frontend_error(NULL);
    return gp->intro != NULL;
}

bool run_frontend(GrandPrix *gp, bool click) {
    if (frontend_tick(gp->intro, click, gp->pixels))
        return true;
    gp->error = frontend_error(gp->intro);
    frontend_close(gp->intro);
    gp->intro = NULL;
    if (gp->error)
        return false;
    /* $8f0 requests service 31 before the initial player is selected. */
    gp->menus = open_language_menu("data");
    if (!gp->menus) {
        gp->error = "Cannot read f1gp or the menu assets. Put the four ADF files in data.";
        return false;
    }
    draw_menu(gp->menus, gp->pixels);
    return true;
}

bool load_selected_track(GrandPrix *gp) {
    char path[64];
    snprintf(path, sizeof path, "data/TRACK%d.TRK", selected_circuit(gp->menus));
    if (!circuit_load(&gp->circuit, "data/f1gp", path,
                      (unsigned)menu_options(gp->menus).distance_percent))
        return false;
    /* $69794 resets detail when the circuit is loaded, before the
       $46a loop through practice, qualifying, warm-up and race. */
    gp->scenery.less_detail = 0;
    menu_track_options(gp->menus, gp->circuit.options);
    return true;
}

void unload_game(GrandPrix *gp) {
    frontend_close(gp->intro);
    close_menus(gp->menus);
    gp->intro = NULL;
    gp->menus = NULL;
}

/* $36272, $37102, $4a200 compare the whole camera byte to $c0.
   Between stands the trackside camera is still in mode $80. */
static bool trackside_audio(const GrandPrix *gp) {
    return gp->broadcast.mode == TRACKSIDE_VIEW && gp->broadcast.placed;
}

void mute_session(GrandPrix *gp, bool muted) {
    const RaceCar *source =
        trackside_audio(gp) ? NULL : &gp->session.cars[viewed_driver(gp)].car;
    set_race_mute(&gp->sound, muted, source);
}

void pause_session_sound(GrandPrix *gp, bool paused) {
    const RaceCar *source =
        paused || trackside_audio(gp) ? NULL : &gp->session.cars[viewed_driver(gp)].car;
    set_race_pause(&gp->sound, paused, source);
}

/* $3b650 and $3b7f6. P queues the saved live camera, including after
   replay. The first movement still sees the old placement. $3bfd2
   then reapplies the view before checking the keyboard. Pausing the
   replay itself or the fast monitor returns through $3b83a instead. */
void resume_paused_view(GrandPrix *gp) {
    if (gp->replay.playing || gp->monitor_fast)
        return;
    gp->broadcast.queued_car = (uint8_t)(viewed_driver(gp) + 1);
    gp->broadcast.queued_mode = (uint8_t)gp->broadcast.mode;
}

/* $3c65c..$3c672. Loading a file prepares the cockpit, but leaves
   the suspension and stand at the saved position while in the menu. */
void restore_camera(GrandPrix *gp) {
    Broadcast *b = &gp->broadcast;
    if (!b->fixed) {
        b->mode = COCKPIT_VIEW;
        b->placed = false;
    }
    update_camera_target(gp, gp->session.elapsed);
    int subject = viewed_driver(gp);
    const RaceCar *car = b->mode == COCKPIT_VIEW ? &gp->session.cars[subject].car : NULL;
    bool selecting = (gp->opponents[subject].starting & 64) != 0;
    gp->cockpit.redraw = 0xc0;
    refresh_view(&gp->cockpit, car, selecting);
    if (car)
        update_instruments(&gp->cockpit, car, selecting);
}

/* $34054, $71a02. A frame can be displayed without moving the cars,
   both on return from the menu and after loading a frozen session. */
static void display_frame(GrandPrix *gp, const uint8_t *program) {
    Session *s = &gp->session;
    int viewed = viewed_driver(gp);
    /* $34072 calls $36796 for external cameras too. */
    view_suspension(&gp->eye, gp->driving.frame.feedback, gp->driving.frame.timestep);
    /* $73a50 changes the sign height after the road camera has been
       projected. Only the next frame sees that shake in the road. */
    int32_t motion = gp->eye.motion;
    if (gp->broadcast.mode == COCKPIT_VIEW) {
        advance_pit_monitor(s, viewed, program);
        if (s->phase == 3)
            pit_gun_shake(&gp->sound, &s->cars[viewed], &motion);
        advance_pit_signs(&gp->signs, &s->cars[viewed].car, program, motion);
    }
    draw_session(gp);
    gp->eye.motion = motion;
}

/* $129e. The four-entry PAL/NTSC schedule belongs to the screen
   swap, independent of the simulation and replay clocks. */
static void schedule_picture(GrandPrix *gp, const uint8_t *program) {
    unsigned table = gp->refresh_rate == 60 ? 0x1296 : 0x128e;
    gp->frame_index = (gp->frame_index + 1) & 3;
    gp->ticks_left = circuit_word(program + table + 2 * gp->frame_index);
}

/* $3c678..$3c68a. Unfreezing paints one frame before the next
   movement pass. Neither the lap clock nor the messages advance. */
void resume_camera(GrandPrix *gp) {
    size_t size;
    const uint8_t *program = menu_program(gp->menus, &size);
    restore_camera(gp);
    display_frame(gp, program);
    schedule_picture(gp, program);
}

/* The racing line changes the circuit records. A replay can toggle
   it without changing which aids the live driver has selected. */
void sync_racing_line(GrandPrix *gp) {
    bool enabled = (gp->session.assists & 16) != 0;
    if (gp->racing_line != enabled) {
        size_t size;
        view_racing_line(&gp->circuit, enabled, menu_program(gp->menus, &size));
        gp->racing_line = enabled;
    }
}

void draw_session(GrandPrix *gp) {
    Session display;
    project_field(&display, &gp->session, gp->opponents, &gp->circuit, &gp->tables);
    Session *s = &display;
    int watch = viewed_driver(gp);
    const SessionCar *target = &s->cars[watch];
    gp->cockpit.watching_other = s->player != watch;
    gp->cockpit.number = target->driver & 63;
    size_t size;
    const uint8_t *program = menu_program(gp->menus, &size);
    gp->cockpit.assists = s->assists;
    sync_racing_line(gp);
    if (s->phase == 3) {
        const Lap *lap = &gp->timing.cars[watch];
        gp->cockpit.position = target->place / 2 + 1;
        gp->cockpit.lap = (uint8_t)(lap->finished ? gp->cockpit.laps : lap->lap);
        gp->cockpit.runners = (uint8_t)s->remaining;
    } else if (gp->cockpit.number && gp->cockpit.number <= 40) {
        const Lap *lap = &gp->timing.cars[watch];
        unsigned driver = gp->cockpit.number - 1;
        gp->cockpit.lap_ms =
            lap->lap && lap->start != 0xc0000000u ? s->elapsed - lap->start : UINT32_MAX;
        gp->cockpit.best_ms = gp->practice.best[driver];
        gp->cockpit.position = 1;
        for (unsigned k = 0; k < s->count; ++k)
            if ((gp->practice.order[k] & 63u) == driver + 1) {
                gp->cockpit.position = (uint8_t)(k + 1);
                break;
            }
    }
    bool outside = external_camera(gp, target, program);
    s->player = watch;
    const SessionCar *v = outside ? &gp->broadcast.eye : target;
    ViewPosition fixed = {
        .fixed = true, .eye_height = circuit_word(program + 0x3a936), .pitch_bias = -1024};
    ViewPosition *p = outside ? &fixed : &gp->eye;
    p->lateral = v->lateral;
    /* $33ed2. The racing-line car keeps +1c separately from its
       curve-adjusted +0c. Full physics uses the absolute coordinates. */
    const Opponent *ai = &gp->opponents[watch];
    const RoadUnit *road = v->pit_lane ? gp->circuit.pits : gp->circuit.road;
    p->along = v->distance;
    if (!outside && !(v->car.transmission & 1)) {
        /* Before the first movement the projected distance has not been cached. */
        int curve = circuit_word(road[v->unit].curvature) * v->lateral;
        p->along = ai->span ? ai->advance : (int16_t)(v->distance + (curve >> 15));
    }
    p->fraction = v->fraction;
    p->pitch = v->pitch;
    p->y = v->elevation;
    view_camera(&gp->camera, &gp->tables, road + v->unit, &v->car, p);
    if (!v->pit_lane)
        view_road(&gp->circuit, &gp->camera, v->unit, &gp->road);
    else
        view_pits_from(&gp->circuit, &gp->camera, v->unit, &gp->road, gp->pit_view);
    /* $33de8, $6af04. A car can be in the pit lane while its camera
       still sees the main road. Fast time keeps the last displayed join. */
    gp->pit_view = gp->road.swapped;
    draw_backdrop(&gp->cockpit, gp->camera.horizon, v->car.heading, (road[v->unit].flags & 8) != 0,
                  (gp->circuit.options & 0x8000) != 0, gp->pixels);
    {
        uint8_t picture[164][320];
        int step = circuit_word(program + 0x34392);
        view_car_turns(&gp->scenery, gp->opponents, step > 0 ? 0x4000000 / step : 0);
        if (outside)
            draw_external_world(s, &gp->circuit, &gp->camera, &gp->road, &gp->tables, program,
                                picture, &gp->scenery, v, gp->broadcast.mode == TRACKSIDE_VIEW);
        else
            draw_world(s, &gp->circuit, &gp->camera, &gp->road, &gp->tables, program, picture,
                       &gp->scenery);
        int x_monitor, depth;
        /* $71952 skips the entire stand pass for an external view. */
        const PitSigns *signs = &gp->signs;
        if (!outside && (target->car.engine & 64)) {
            if (signs->first && (target->car.engine & 8))
                stand_sprite(program, 0xaa, signs->x, signs->y, signs->depth, picture);
            if (signs->second && (target->car.engine & 16))
                stand_sprite(program, 0xa9, signs->second_x, 50, 60, picture);
        }
        if (!outside && pit_monitor_position(s, program, &x_monitor, &depth))
            stand_sprite(program, 0xae, x_monitor, 27, depth, picture);
        for (int y = 0; y < 164; ++y)
            for (int x = 0; x < 320; ++x) {
                unsigned ink = picture[y][x];
                if (ink < 16)
                    gp->pixels[y * 320 + x] = gp->cockpit.colour[ink];
            }
    }
    /* $7192c. Only the cockpit and the forward-facing chase camera
       carry the starting panel. The countdown runs in every view. */
    if (s->start_state &&
        (gp->broadcast.mode == COCKPIT_VIEW || gp->broadcast.mode == CHASE_VIEW))
        draw_start_lights(&gp->cockpit, s->start_frames, s->start_state, gp->pixels);
    if (outside) {
        draw_external_display(&gp->cockpit, s, gp->pixels);
        if (gp->replay.playing)
            draw_replay_symbol(&gp->cockpit, gp->pixels);
        draw_external_messages(&gp->cockpit, s, &gp->turns, gp->pixels);
    } else {
        draw_cockpit(&gp->cockpit, &v->car, gp->pixels);
        draw_scenery_setting(&gp->cockpit, gp->scenery.less_detail, gp->pixels);
        draw_suggested_gear(&gp->cockpit, v, &gp->circuit, menu_event(gp->menus),
                            gp->opponents[watch].bend, gp->pixels);
        gp->cockpit.monitor_fast = gp->monitor_fast;
        draw_pit_monitor(&gp->cockpit, s, &gp->practice, gp->pixels);
        draw_pit_display(&gp->cockpit, s, &gp->service[s->player < 0 ? 0 : s->player], gp->pixels);
        if (gp->replay.playing)
            draw_replay_symbol(&gp->cockpit, gp->pixels);
        draw_messages(&gp->cockpit, s, &gp->turns, gp->pixels);
        draw_mirrors(gp, s, program);
    }
    draw_lap_messages(&gp->cockpit, s, &gp->turns, gp->pixels, outside);
    if (gp->finish_deadline)
        draw_session_end(&gp->cockpit, s, gp->pixels);
}

/* The car records and performance tables are already loaded. */
void init_field(GrandPrix *gp, const Event *e, const uint8_t *program) {
    Session *s = &gp->session;
    memset(gp->opponents, 0, sizeof gp->opponents);
    for (int i = 0; i < STARTERS; ++i)
        init_traffic_slot(s, gp->opponents + i, i);
    memset(gp->service, 0, sizeof gp->service);
    gp->wear_cursor = 0;
    gp->tyre_keys = 0;
    gp->turns = (DriverTurns){0};
    init_timing(&gp->timing);
    if (s->phase != 3) {
        /* $2a084 writes only the high byte. The low byte survives
           qualifying, warm-up and later rounds. The original odd seed
           stays odd under the multiply by five at $2a096. */
        uint8_t low = gp->practice.sequence ? (uint8_t)gp->practice.sequence : program[0x3a7e3];
        gp->practice = (Practice){0};
        gp->practice.sequence = (uint16_t)(((e->random[4] | 1) << 8) | low);
        gp->practice.runs[(s->cars[0].driver & 63) - 1] = 128;
        for (int i = 0; i < 40; ++i)
            gp->practice.best[i] = 0x20000000;
        order_practice(&gp->practice, s);
    }
    gp->controls = 0;
    gp->driving = (Driving){0};
    DriveFrame *frame = &gp->driving.frame;
    init_axles(frame, &gp->driving.rear, &gp->driving.front);
    frame->active = 1;
    frame->analogue = !!(program[0x73f62] & 128);
    if (frame->analogue)
        gp->digital_joystick = false;
    frame->power_scale = (int16_t)gp->circuit.tuning[4];
    frame->drag_scale = (int16_t)gp->circuit.tuning[5];
    frame->conditions = s->phase >= 2 ? (int16_t)e->weather[e->track] : 0;
    frame->alternate_curve = s->phase == 1;
    frame->assists = s->assists;
}

/* 3c510, 3c5f2. Native buffers replace the Amiga bitplane pointers. */
bool begin_session(GrandPrix *gp) {
    size_t size;
    const uint8_t *program = menu_program(gp->menus, &size);
    Event *e = menu_event(gp->menus);
    Session *s = &gp->session;
    Cockpit *c = &gp->cockpit;
    char path[64];
    snprintf(path, sizeof path, "data/TRACK%d.TRK", selected_circuit(gp->menus));
    if (!init_race_sound(&gp->sound, program, size) || !load_cockpit(c, program, size) ||
        !load_horizon(c, path) || !load_drive_tables(&gp->tables, program, (uint32_t)size) ||
        !init_session(s, e, &gp->circuit, program, menu_phase(gp->menus), gp->sound.effects))
        return false;
    const SessionCar *v = &s->cars[s->player < 0 ? 0 : s->player];
    memcpy(c->names, menu_drivers(gp->menus)->name, sizeof c->names);
    c->level = program[0x7404d];
    c->available_assists = program[0x3a960 + c->level];
    c->assists = s->assists;
    gp->racing_line = !!(s->assists & 16);
    view_racing_line(&gp->circuit, gp->racing_line, program);
    /* $3a6b2, $3bbd6, $67462. The wet sky uses the saved grey ink. */
    if (s->phase >= 2 && e->weather[e->track] == 96)
        c->colour[6] = c->colour[13];
    c->kilometres = menu_options(gp->menus).kilometres;
    c->race = s->phase == 3;
    c->lap_display = (LapDisplay){0};
    c->lap_ms = c->best_ms = UINT32_MAX;
    c->number = v->driver & 63;
    c->position = v->place / 2 + 1;
    c->laps = (uint8_t)e->laps;
    c->runners = (uint8_t)s->remaining;
    init_field(gp, e, program);
    gp->eye = (ViewPosition){0};
    gp->broadcast = (Broadcast){.range = circuit_word(program + 0x3a92a)};
    gp->scenery = (SceneryState){.less_detail = gp->scenery.less_detail};
    /* $3c7f6 and $3c8a2 install the starting road before the first
       camera projection, independent of the previous session. */
    gp->pit_view = s->phase != 3;
    gp->signs = (PitSigns){.angle = INT16_MIN, .travel = INT16_MIN};
    gp->eye.eye_height = circuit_word(program + 0x3a822);
    gp->refresh_rate = circuit_word(program + 0x73f5c) == 60 ? 60 : 50;
    /* $3c7a2 does not reset $128c or swap buffers. */
    if (!gp->ticks_left)
        gp->ticks_left = circuit_word(program + 0x1286);
    gp->stand_advance = false;
    gp->camera_keys = 0;
    init_replay(&gp->replay, program);
    gp->accelerating = gp->monitor_fast = false;
    gp->finish_deadline = gp->finish_poll = 0;
    update_race_sound(&gp->sound, s, NULL, gp->ticks_left);
    update_instruments(c, &v->car, false);
    c->redraw = 0xc0; /* $3c7a2 */
    gp->in_session = true;
    draw_session(gp);
    return true;
}

static void wall_impact(void *context, SessionCar *v, const uint8_t *program, int magnitude,
                        Event *event) {
    GrandPrix *gp = context;
    ContactEffects fx = {&gp->scenery.debris, gp->sound.effects, viewed_driver(gp), false};
    if (!gp->accelerating && v == gp->session.cars + fx.viewed)
        play_collision(&gp->sound);
    damage_effects(&fx, &gp->session, v, magnitude, program);
    request_repairs(v, &gp->session, gp->timing.leader_lap, event->laps);
}

/* $37102. All drivers, including those retiring, use the same skid gate. */
static RaceSound *skid_sound(GrandPrix *gp, const SessionCar *v) {
    if (gp->accelerating || trackside_audio(gp))
        return NULL;
    return v == gp->session.cars + viewed_driver(gp) ? &gp->sound : NULL;
}

static void move_player(GrandPrix *gp, SessionCar *v, Opponent *ai, const uint8_t *program,
                        Event *event, unsigned pit_phase) {
    const Circuit *c = &gp->circuit;
    ai->flags = v->pit_lane && !(c->pits[v->unit].flags & 3) ? 16 : 0;
    int shift = 0;
    if (v->pit_lane && (pit_phase >= 1 && pit_phase <= 8)) {
        ai->flags |= 128;
        shift = pit_line_shift(c, v);
    }
    int speed = v->car.speed;
    int impact = drive_with_sound(v, &gp->driving, c, &gp->tables, program, event,
                                  skid_sound(gp, v), pit_phase);
    if (impact)
        wall_impact(gp, v, program, impact, event);
    update_player_motion(v, ai, c, event, speed, shift);
    bool stopped = (v->flags & 64) != 0;
    player_recovery(&gp->session, c, program);
    if (!stopped && (v->flags & 64))
        signal_incident(&gp->scenery.marshals, v, c, gp->scenery.finish_flag != 0);
    contact_progress(v, &gp->session, c);
}

static void move_opponent(GrandPrix *gp, int index, const uint8_t *program, Event *event) {
    SessionCar *v = &gp->session.cars[index];
    Opponent *ai = &gp->opponents[index];
    ai->elapsed = gp->session.elapsed;
    ai->origin = gp->session.origin;
    bool stopped = (v->flags & 64) != 0;
    OpponentEffects effects = {skid_sound(gp, v), gp, wall_impact, index == gp->session.player};
    update_opponent_with_effects(v, ai, &gp->circuit, &gp->tables, event, program, &effects);
    if (!stopped && (v->flags & 64) && v->release_time == gp->session.elapsed + 15000)
        signal_incident(&gp->scenery.marshals, v, &gp->circuit, gp->scenery.finish_flag != 0);
}

/* $2ad64, $2af92. Service precedes movement even on the jack.
   Both player and computer cars still run their movement pass. */
static void move_at_stand(GrandPrix *gp, int index, const uint8_t *program, Event *event) {
    if (index != gp->session.player ||
        (gp->session.cars[index].car.transmission & COMPUTER_CONTROL)) {
        gp->opponents[index].flags |= 128;
        move_opponent(gp, index, program, event);
    } else {
        SessionCar *v = &gp->session.cars[index];
        move_player(gp, v, gp->opponents + index, program, event, v->car.shift_phase);
    }
}

/* $2b962. Both timed sessions and races check contacts after timing. */
static void check_contacts(GrandPrix *gp, const uint8_t *program, uint16_t previous[STARTERS],
                           bool allow_stop) {
    Session *s = &gp->session;
    ContactEffects fx = {&gp->scenery.debris, gp->sound.effects, viewed_driver(gp), false};
    car_contacts(s, gp->opponents, &gp->circuit, &gp->tables, program, previous, allow_stop, &fx);
    advance_debris(fx.debris, s, program);
    if (fx.crash && !gp->accelerating)
        play_collision(&gp->sound);
    start_engine(s);
}

/* $2ac60. Run one driver through retirement, pit service or driving. */
static void move_race_car(GrandPrix *gp, int index, const uint8_t *program, Event *event) {
    Session *s = &gp->session;
    SessionCar *v = &s->cars[index];
    /* $2acee checks closing speed even when $36ae8 will retire the car. */
    check_slipstream(s, index, &gp->circuit);
    if (retire_car(s, index, &gp->timing, &gp->circuit, &gp->tables, program, event, &gp->driving,
                   gp->opponents + index, skid_sound(gp, v)))
        return;
    Opponent *ai = &gp->opponents[index];
    unsigned pit_phase = v->car.shift_phase;
    PitService *service = &gp->service[index];
    /* $28a66 and $28eea compare against $234, the camera record.
       In an external view it is separate from the watched car. */
    int cockpit = gp->broadcast.mode == COCKPIT_VIEW ? viewed_driver(gp) : -1;
    if (pit_route(v, ai, &gp->circuit, &gp->tables, s->elapsed)) {
        unsigned tick = ((uint16_t)circuit_word(program + 0x34394) * 1000u) >> 16;
        if (index == cockpit)
            gp->signs.angle = circuit_word(program + 0x739ea);
        service->stop_time = index == cockpit ? tick : 0; /* $28a70 */
        move_at_stand(gp, index, program, event);
        return;
    }
    bool guns = index == cockpit && v->pit_lane && v->car.shift_phase == 3;
    if (guns)
        memcpy(service->sound_random, gp->sound.effects, 5);
    bool parked =
        race_service(s, index, ai, service, &gp->circuit, event, program, &gp->timing, cockpit);
    if (index == cockpit && (pit_phase == 3 || pit_phase == 4) && v->car.shift_phase == 5)
        reset_instruments(&gp->cockpit, &v->car, false); /* $28b9c */
    if (index == cockpit && pit_phase == 2 && v->car.shift_phase == 3)
        gp->signs.travel = circuit_word(program + 0x739f2);
    if (guns)
        memcpy(gp->sound.effects, service->sound_random, 5);
    if (parked) {
        if (service->gun_sound && !gp->accelerating)
            play_wheel_gun(&gp->sound, service->gun_sound);
        move_at_stand(gp, index, program, event);
        return;
    }
    if (index == s->player && !(v->car.transmission & COMPUTER_CONTROL)) {
        move_player(gp, v, ai, program, event, pit_phase);
    } else {
        move_opponent(gp, index, program, event);
    }
}

/* $3b3a8 calls $26b84 before $2ac40 moves the cars. A finisher on
   the polling frame is therefore counted at the next poll. */
static bool field_finished(GrandPrix *gp) {
    if (gp->finish_deadline)
        return false;
    gp->finish_poll = (gp->finish_poll + 1) & 15;
    if (gp->finish_poll)
        return false;
    for (unsigned i = 0; i < STARTERS; ++i)
        if (!gp->timing.cars[i].finished && !(gp->session.cars[i].car.status & 32))
            return false;
    return true;
}

/* 2ac40. The same vehicle pass runs with and without a displayed frame. */
void race_step(GrandPrix *gp, const uint8_t *program, Event *event) {
    Session *s = &gp->session;
    uint16_t previous[STARTERS];
    for (int i = 0; i < STARTERS; ++i)
        previous[i] = s->cars[i].car.heading;
    unsigned phase = gp->turns.phase;
    int subject = viewed_driver(gp);
    update_turns(&gp->turns, s, gp->opponents, &gp->timing, &gp->circuit, event, &gp->tables,
                 program, gp->accelerating ? 0 : gp->controls, &gp->practice);
    /* $3b192 queues the incoming cockpit. Keep the old $238 through
       the vehicle pass, including tyre sounds and $2b97e. */
    if (!gp->accelerating && phase == 5 && gp->turns.phase == 6)
        gp->broadcast.watch = subject + 1;
    /* $3b1be invokes $29472 before movement. A camera selection during
       the countdown keeps its mode but follows the incoming driver. */
    if (phase == 7 && gp->turns.phase != 7)
        gp->broadcast.watch = 0;
    update_start(s, event);
    bool finished = field_finished(gp);
    /* $3b3ae. Refresh the standings on byte carry, before movement.
       Traffic order is calculated separately on every frame. */
    gp->timing.position_tick += 2;
    if (gp->timing.position_tick < 2)
        race_positions(&gp->timing, s, &gp->circuit, event->laps);
    /* $3b372 scans existing posts before $3b3be installs a new one. */
    check_marshal_flags(&gp->scenery.marshals, s, (gp->circuit.count - 1) / 32);
    /* $3b3be. Raise a coloured flag ahead of the leader on byte carry. */
    if (gp->scenery.finish_flag) {
        gp->scenery.flag_tick += 32;
        if (gp->scenery.flag_tick < 32)
            celebration_flag(&gp->scenery.marshals, s, &gp->timing, &gp->circuit, gp->sound.effects,
                             program);
    }
    for (int i = 0; i < STARTERS; ++i)
        s->cars[i].pit_view = gp->pit_view;
    /* $29162 also refreshes the standings whenever two cars swap. */
    if (update_flagged_traffic(s, gp->opponents, &gp->circuit, &gp->timing, &gp->scenery.marshals))
        race_positions(&gp->timing, s, &gp->circuit, event->laps);
    Timing before = gp->timing;
    for (int i = 0; i < STARTERS; i++) {
        int index = s->car_order[i];
        move_race_car(gp, index, program, event);
        /* $2b800. Score each car before moving the next one. A retirement
           later in this pass can recalculate positions using its new lap. */
        const SessionCar *v = &s->cars[index];
        if (!gp->scenery.finish_flag && !(v->flags & 1) && !(v->car.status & 0xc0) &&
            gp->timing.cars[index].lap == event->laps) {
            const RoadUnit *r = (v->pit_lane ? gp->circuit.pits : gp->circuit.road) + v->unit;
            if ((r->flags_z & 3) == 2)
                gp->scenery.finish_flag = 128;
        }
        update_car_time(&gp->timing, s, &gp->circuit, event->laps, gp->opponents, index);
    }
    update_lap_display(&gp->cockpit, s, &before, &gp->timing, viewed_driver(gp),
                       gp->broadcast.mode != 0);
    update_wear(s, gp->opponents, &gp->timing, &gp->circuit, event, program, &gp->wear_cursor,
                previous);
    check_contacts(gp, program, previous, gp->timing.leader_lap + 1 < event->laps);
    advance_clock(s);
    /* $25990. The delay starts on the advanced clock. */
    if (finished) {
        bool short_delay = s->player >= 0 && (s->cars[s->player].car.engine & 32);
        gp->finish_deadline = s->elapsed + (short_delay ? 1000 : 6000);
    }
}

static bool race_complete(const GrandPrix *gp) {
    return gp->finish_deadline && gp->session.elapsed >= gp->finish_deadline;
}

static bool finish_race(GrandPrix *gp) {
    gp->in_session = gp->accelerating = false;
    /* $29c62 refreshes road order before the stable finish-time sort. */
    race_positions(&gp->timing, &gp->session, &gp->circuit, menu_event(gp->menus)->laps);
    classify_race(&gp->timing, &gp->session);
    if (!show_results(gp->menus, &gp->session, &gp->timing))
        gp->error = "Cannot load the results screen.";
    draw_menu(gp->menus, gp->pixels);
    return true;
}

/* $3b98c and $3ba80. Fire brings the stand deadline forward. A
   pending driver handover takes precedence over the departure. */
static void release_from_stand(GrandPrix *gp) {
    Session *s = &gp->session;
    if (s->player < 0 || gp->accelerating || gp->monitor_fast ||
        gp->broadcast.mode != COCKPIT_VIEW || viewed_driver(gp) != s->player)
        return;
    SessionCar *v = &s->cars[s->player];
    if (!(v->car.engine & 64) || v->car.shift_phase != 3 || !(v->car.controls & SHIFT))
        return;
    if ((v->car.engine & 32) && !pit_monitor_visible(s))
        return;
    if (!gp->turns.phase && (!s->change_time || s->change_time > s->elapsed))
        v->release_time = s->elapsed;
}

bool practice_step(GrandPrix *gp, const uint8_t *program, Event *event) {
    Session *s = &gp->session;
    Practice *practice = &gp->practice;
    uint16_t previous[STARTERS];
    unsigned turns = gp->turns.qualifying_turns;
    release_from_stand(gp);
    update_turns(&gp->turns, s, gp->opponents, &gp->timing, &gp->circuit, event, &gp->tables,
                 program, gp->accelerating || gp->monitor_fast ? 0 : gp->controls, practice);
    if (turns != gp->turns.qualifying_turns) {
        /* $3b04e changes the subject immediately. The cockpit request
           at $3b05a waits until the next displayed vehicle pass. */
        gp->broadcast.watch = 0;
        gp->broadcast.queued_car = (uint8_t)(viewed_driver(gp) + 1);
        gp->broadcast.queued_mode = COCKPIT_VIEW;
    }
    int slot = practice_entry(s, event, practice, &gp->circuit, program, &gp->tables);
    if (slot >= 0) {
        gp->opponents[slot] = (Opponent){.advance = s->cars[slot].distance};
        /* $2a316 restores the driver's previous best on a new outing. */
        int32_t best = practice->best[(s->cars[slot].driver & 63) - 1];
        gp->timing.cars[slot] = (Lap){.best = best < 0x20000000 ? best : INT32_MAX};
    }
    check_marshal_flags(&gp->scenery.marshals, s, (gp->circuit.count - 1) / 32);
    for (int i = 0; i < STARTERS; ++i)
        s->cars[i].pit_view = gp->pit_view;
    update_flagged_traffic(s, gp->opponents, &gp->circuit, &gp->timing, &gp->scenery.marshals);
    Timing before = gp->timing;
    for (int order = 0; order < STARTERS; ++order) {
        int i = s->car_order[order];
        SessionCar *v = &s->cars[i];
        previous[i] = v->car.heading;
        if (v->car.status & 128) {
            /* $2ac76 precedes the inactive-slot branch at $2acda. */
            if (v->pit_lane)
                v->car.direction |= 160;
            contact_progress(v, s, &gp->circuit);
            continue;
        }
        check_slipstream(s, i, &gp->circuit);
        if (retire_car(s, i, NULL, &gp->circuit, &gp->tables, program, event, &gp->driving,
                       gp->opponents + i, skid_sound(gp, v))) {
            /* $29710. A removed driver can draw another qualifying run. */
            if (v->car.status & 0xc0)
                practice->runs[(v->driver & 63) - 1] &= 127;
            continue;
        }
        Opponent *ai = &gp->opponents[i];
        unsigned pit_phase = v->car.shift_phase;
        ai->practice = 1;
        if (v->pit_lane && v->car.shift_phase >= 2 && v->car.shift_phase < 8) {
            int cockpit = gp->broadcast.mode == COCKPIT_VIEW ? viewed_driver(gp) : -1;
            practice_service(s, i, ai, practice, &gp->circuit, event, program, cockpit);
            if (i == cockpit && (pit_phase == 3 || pit_phase == 4) && v->car.shift_phase == 5)
                reset_instruments(&gp->cockpit, &v->car, false);
            move_at_stand(gp, i, program, event);
        } else if (pit_route(v, ai, &gp->circuit, &gp->tables, s->elapsed)) {
            move_at_stand(gp, i, program, event);
            if (s->human_count >= 2 && i == s->player)
                s->change_time = s->elapsed;
        } else if (i == s->player) {
            move_player(gp, v, ai, program, event, pit_phase);
        } else {
            ai->index = (uint8_t)i;
            ai->practice = ai->in_traffic = 1;
            move_opponent(gp, i, program, event);
        }
        /* $2b87e..2b896. Draw the pit return before another car
           can use the same random stream, including on the out lap. */
        update_car_time(&gp->timing, s, &gp->circuit, 0, gp->opponents, i);
        const Lap *lap = &gp->timing.cars[i];
        unsigned driver = (v->driver & 63) - 1;
        /* --fix-bugs: $26ce6 tests the lap counter at +22, which only
           $2a11c resets when a car is placed at its stand. A player who
           drives in is serviced in place, so the counter keeps growing and
           the light comes on at the end of the next out lap. The pit
           crossing at $2b8a2 marks that lap with $c0000000; skip it. */
        bool out_lap = patches.fix_bugs && (v->driver & 128) && before.cars[i].start == 0xc0000000u;
        if (!v->pit_lane && lap->start != before.cars[i].start && !out_lap)
            practice_return(s, v, event, lap->lap);
        if (lap->best < practice->best[driver]) {
            practice->best[driver] = lap->best;
            order_practice(practice, s);
        }
    }
    update_lap_display(&gp->cockpit, s, &before, &gp->timing, viewed_driver(gp),
                       gp->broadcast.mode != 0);
    update_wear(s, gp->opponents, &gp->timing, &gp->circuit, event, program, &gp->wear_cursor,
                previous);
    check_contacts(gp, program, previous, true);
    advance_clock(s);
    /* $26bfc, $2597c. The complete minutes readout reaches zero
       during the final minute. The eligibility flag stays set. */
    unsigned taken = gp->turns.qualifying_turns;
    if (gp->finish_poll < 16 && ++gp->finish_poll == 16 && s->phase == 1 && s->human_count >= 2 &&
        !gp->accelerating && taken < 4u * s->human_count && (!taken || taken % s->human_count))
        gp->finish_poll = 0;
    if (gp->finish_poll < 16 || s->minutes_bcd)
        return false;
    if (!gp->finish_deadline) {
        bool short_delay = s->player >= 0 && (s->cars[s->player].car.engine & 32);
        gp->finish_deadline = s->elapsed + (short_delay ? 1000 : 6000);
    }
    return !gp->replay.playing && s->elapsed >= gp->finish_deadline;
}

/* $3ca24. The visible session retains its final frame until the
   palette interrupt has finished. Fast time goes straight to results. */
bool finish_session(GrandPrix *gp) {
    if (gp->session.phase == 3)
        return finish_race(gp);
    gp->in_session = gp->accelerating = gp->monitor_fast = false;
    if (gp->session.phase == 1)
        finish_qualifying(gp->menus, &gp->practice);
    if (!leave_session(gp->menus))
        gp->error = "Cannot return to the Grand Prix menu.";
    draw_menu(gp->menus, gp->pixels);
    return true;
}

/* 129e, 3c8fe. Count vertical blanks and use the four-entry PAL/NTSC schedule. */
bool session_field(GrandPrix *gp, bool *completed) {
    *completed = false;
    if (!gp->in_session || (!gp->accelerating && !gp->monitor_fast && --gp->ticks_left))
        return false;
    size_t size;
    const uint8_t *program = menu_program(gp->menus, &size);
    Event *event = menu_event(gp->menus);
    if (gp->replay.playing && !replay_frame(gp, event)) {
        /* cancel_replay returned the live picture. Rendering twice
           would advance the follow camera and move the pit crew. */
        sync_racing_line(gp);
        return true;
    }
    if (!gp->monitor_fast)
        record_frame(gp, event);
    Session *s = &gp->session;
    if (gp->accelerating) {
        /* 3cb96. A batch ends early once the field has finished. */
        for (unsigned frame = 0; frame < 50; ++frame) {
            if (s->phase == 3) {
                race_step(gp, program, event);
                if (race_complete(gp))
                    return finish_race(gp);
            } else if (practice_step(gp, program, event))
                return finish_session(gp);
        }
        draw_positions(gp->menus, s, &gp->timing, &gp->practice, gp->pixels);
        return true;
    }
    /* $3ca86. Fast time on the qualifying monitor still polls the
       accelerator. Release it and press again to return to the stand. */
    if (gp->monitor_fast) {
        for (unsigned i = 0; i < 50; ++i) {
            /* $3caa2 reads only A in keyboard mode. */
            unsigned keys = gp->digital_joystick || gp->driving.frame.analogue
                                ? gp->controls : gp->controls & ACCELERATE;
            player_input(s, keys);
            if (practice_step(gp, program, event))
                return finish_session(gp);
            /* $3cb58 compares the camera car pointer with the player's.
               A qualifying handover can reuse the very same car slot. */
            bool active = s->player >= 0 && gp->broadcast.mode == COCKPIT_VIEW &&
                          viewed_driver(gp) == s->player;
            bool throttle = active && (s->cars[s->player].car.controls & ACCELERATE);
            if (!active || (throttle && !(gp->tyre_keys & 128))) {
                gp->monitor_fast = false;
                gp->tyre_keys |= 128;
                init_replay(&gp->replay, program);
                break;
            }
            if (!throttle)
                gp->tyre_keys &= 127;
        }
        /* $3cb2c. Only the monitor changes while time runs fast.
           Keep the surrounding cockpit, mirrors and scenery untouched. */
        if (gp->monitor_fast) {
            draw_pit_monitor(&gp->cockpit, s, &gp->practice, gp->pixels);
            return true;
        }
        /* $3cb8e returns to $3ba56. The last fast sample still selects
           tyres and can release the car before the displayed pass at
           $3c9b4. Keep $7f, including the keyboard's A-only filter. */
    } else
        player_input(s, gp->controls);
    /* $3b98c only accepts tyre and monitor keys in the player's cockpit. */
    if (s->player >= 0 && gp->broadcast.mode == COCKPIT_VIEW && viewed_driver(gp) == s->player) {
        SessionCar *v = &s->cars[s->player];
        if ((v->car.engine & 64) && v->car.shift_phase == 3) {
            if (s->phase != 3 && !gp->replay.playing &&
                monitor_request(v, &gp->tyre_keys, pit_monitor_visible(s), gp->cockpit.redraw)) {
                gp->monitor_fast = gp->cockpit.monitor_fast = true;
                gp->ticks_left = 1;
                draw_pit_monitor(&gp->cockpit, s, &gp->practice, gp->pixels);
                return true;
            }
            select_tyres(v, &gp->tyre_keys, s->phase == 1,
                         gp->practice.runs[(v->driver & 63) - 1] & 127);
        }
    }
    /* 3beb4, 2d6e2. Return toggles a request on the down edge only. */
    if (gp->controls & PIT_REQUEST) {
        gp->controls &= ~PIT_REQUEST;
        request_pit_stop(s);
    }
    /* $3c438 timestamps camera changes before $258ce advances the clock. */
    uint32_t view_time = s->elapsed;
    bool handover = false, retirement = false;
    if (s->phase == 3) {
        bool retired_view = !gp->turns.spectator && (s->cars[viewed_driver(gp)].car.status & 32);
        unsigned phase = gp->turns.phase;
        race_step(gp, program, event);
        *completed = race_complete(gp) && !gp->replay.playing;
        /* $3b078 queues the leader's trackside camera when the last
           player retires. $3bfd2 applies it after the vehicle pass.
           A spectator already watching a running car keeps that view. */
        retirement = retired_view && gp->turns.spectator;
        handover = phase == 5 && gp->turns.phase == 6;
        int player = s->player;
        if (!*completed && player >= 0 && gp->timing.cars[player].finished) {
            /* Hand control back to the computer (3b15c) for the run down.
               Preserve the reduced post-finish engine power from 26b3e. */
            s->cars[player].car.transmission |= COMPUTER_CONTROL;
            gp->accelerating = !gp->replay.playing;
            /* Keep the countdown visible for the next driver. */
            for (int i = 0; i < STARTERS; ++i) {
                const SessionCar *v = &s->cars[i];
                if ((v->driver & 128) && !(v->car.status & 32) && !gp->timing.cars[i].finished) {
                    gp->accelerating = false;
                    break;
                }
            }
        }
    } else
        *completed = practice_step(gp, program, event);
    /* $3c9fe and $3cd32. Neither the $3ca86 monitor loop nor the
       $3cb96 accelerated batches swap the two screen buffers. */
    schedule_picture(gp, program);
    /* $2b97e precedes the automatic change of subject at $3c1c0. */
    int driving = s->player;
    s->player = viewed_driver(gp);
    update_view_sound(&gp->sound, s, NULL, gp->ticks_left, &gp->circuit, event, trackside_audio(gp));
    s->player = driving;
    dispatch_views(gp, view_time, handover, retirement);
    /* $3c9ec, $3c9f8. The message scan uses the advanced clock and
       the new subject, and never runs during a fast-time batch. */
    int viewed = viewed_driver(gp);
    bool selecting = (gp->opponents[viewed].starting & 64) != 0;
    const RaceCar *cockpit_car = gp->broadcast.mode == COCKPIT_VIEW ? &s->cars[viewed].car : NULL;
    refresh_view(&gp->cockpit, cockpit_car, selecting);
    if (cockpit_car && s->phase == 3 && !(cockpit_car->engine & 32))
        advance_stopwatch(&gp->service[viewed], program);
    static const PitService no_clock = {0};
    update_messages(s, &gp->turns, cockpit_car ? &gp->service[viewed] : &no_clock, viewed,
                    &gp->cockpit.lap_display);
    if (cockpit_car)
        update_instruments(&gp->cockpit, cockpit_car, selecting);
    display_frame(gp, program);
    if (gp->broadcast.mode == TRACKSIDE_VIEW && !gp->broadcast.fixed)
        trackside_sound(&gp->sound, &gp->broadcast.pass, s, gp->broadcast.eye.section,
                        gp->broadcast.placed);
    return true;
}

/* Non-window callers have no vertical blank interrupt to wait for. */
bool session_tick(GrandPrix *gp) {
    bool completed;
    bool changed = session_field(gp, &completed);
    return completed ? finish_session(gp) : changed;
}
