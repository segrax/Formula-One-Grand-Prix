#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <windowsx.h>
#include <commdlg.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>
#include "launcher.h"
#include "patches.h"
#include "frontend/celebration.h"
#include "windows_internal.h"

GrandPrix gp;
Celebration *presentation;
static WINDOWPLACEMENT saved = {sizeof saved};
bool full, testing, paused, race_muted;
const char title[] = "Formula One Grand Prix | Amiga C port";
LARGE_INTEGER clock_rate, epoch;
long long frames;
unsigned panel_frame;
MenuResult grid_action;
bool stick_panel, mouse_panel;
UINT_PTR panel_timer = MENU_STICK_TIMER;
bool live_test, request_open;
static UINT joystick;
StickReadings pot;
bool setup_brake, name_key;
unsigned arrows, letters;

/* JOY_RETURNX/Y uses the Windows calibration. $34d50 expects the
   potentiometer range of one Amiga sample before accumulation. */
bool read_joystick(JOYINFOEX *sample) {
    sample->dwSize = sizeof *sample;
    sample->dwFlags = JOY_RETURNX | JOY_RETURNY | JOY_RETURNBUTTONS;
    return joyGetPosEx(joystick, sample) == JOYERR_NOERROR;
}

static bool find_joystick(void) {
    JOYINFOEX sample = {0};
    UINT count = joyGetNumDevs();
    for (joystick = 0; joystick < count; ++joystick)
        if (read_joystick(&sample))
            return true;
    return false;
}

/* $67302. WinMM reports calibrated axes in the range 0..65535.
   Convert the outer quarters to the four digital switch positions. */
unsigned digital_input(const JOYINFOEX *sample) {
    unsigned keys = (sample->dwButtons & JOY_BUTTON1) ? SHIFT : 0;
    if (sample->dwXpos < 16384)
        keys |= TURN_LEFT;
    if (sample->dwXpos >= 49152)
        keys |= TURN_RIGHT;
    if (sample->dwYpos < 16384)
        keys |= ACCELERATE;
    if (sample->dwYpos >= 49152)
        keys |= BRAKE;
    return keys;
}

static bool using_stick(void) {
    return gp.driving.frame.analogue || gp.digital_joystick;
}

void apply_joystick_sample(const JOYINFOEX *sample) {
    if (sample)
        sample_stick(&pot, (uint8_t)(sample->dwXpos >> 8), (uint8_t)(sample->dwYpos >> 8));
    else
        pot.count = 0;
    if (!gp.monitor_fast && gp.ticks_left != 1)
        return;
    size_t size;
    const uint8_t *program = menu_program(gp.menus, &size);
    unsigned keys = gp.controls;
    if (sample && pot.count < 6 && !(keys & 31)) {
        gp.controls = keys | gp.session.cars[gp.session.player].car.controls;
        return;
    }
    int x = pot.count == 6 ? pot.x : circuit_word(program + 0x73f64);
    int y = pot.count == 6 ? pot.y : circuit_word(program + 0x73f6a);
    pot.count = 0;
    bool fire = sample && (sample->dwButtons & JOY_BUTTON1);
    if (keys & (TURN_LEFT | TURN_RIGHT))
        x = circuit_word(program + ((keys & TURN_LEFT) ? 0x73f66 : 0x73f68));
    if (keys & (ACCELERATE | BRAKE))
        y = circuit_word(program + ((keys & BRAKE) ? 0x73f6e : 0x73f6c));
    gp.controls =
        (keys & ~31u) | joystick_input(&gp.session, x, y, fire || (keys & SHIFT), program);
}

static void poll_joystick(HWND w) {
    if (!using_stick() || gp.session.player < 0 || gp.replay.playing || gp.accelerating) {
        pot.count = 0;
        return;
    }
    JOYINFOEX sample = {0};
    bool connected = GetForegroundWindow() == w && read_joystick(&sample);
    if (gp.driving.frame.analogue)
        apply_joystick_sample(connected ? &sample : NULL);
    else if (connected)
        gp.controls = (gp.controls & ~31u) | digital_input(&sample);
}

RECT viewport(HWND w) {
    RECT r;
    GetClientRect(w, &r);
    int width = r.right, height = r.bottom;
    if (width * 3 > height * 4)
        width = height * 4 / 3;
    else
        height = width * 3 / 4;
    r.left = (r.right - width) / 2;
    r.top = (r.bottom - height) / 2;
    r.right = r.left + width;
    r.bottom = r.top + height;
    return r;
}
/* Keep the letterbox bars and image in one surface. A resize creates
   a new surface, while ordinary paints only replace its game area. */
Display display;

static void release_display(void) {
    if (display.previous)
        SelectObject(display.dc, display.previous);
    if (display.bitmap)
        DeleteObject(display.bitmap);
    if (display.dc)
        DeleteDC(display.dc);
    memset(&display, 0, sizeof display);
}

static bool size_display(HDC dc, int width, int height) {
    if (display.dc && display.width == width && display.height == height)
        return true;
    release_display();
    display.dc = CreateCompatibleDC(dc);
    display.bitmap = CreateCompatibleBitmap(dc, width, height);
    if (display.dc && display.bitmap)
        display.previous = SelectObject(display.dc, display.bitmap);
    if (!display.previous || !PatBlt(display.dc, 0, 0, width, height, BLACKNESS)) {
        release_display();
        return false;
    }
    display.width = width;
    display.height = height;
    return true;
}

/* $3c904, $2cc64, $6749c. Equal component levels move together.
   Keep the unmodified frame for replay and repaints between fields. */
Fade fade;

void enter_picture(void) {
    memset(&fade, 0, sizeof fade);
    gp.stand_advance = false;
    fade.pending = !gp.accelerating && (!testing || live_test);
    fade.deadline = gp.session.elapsed + 1;
}

void darken_picture(bool leaving) {
    if (!fade.active && !fade.pending && !fade.switching)
        for (unsigned i = 0; i <= 7; ++i)
            fade.level[i] = i;
    fade.pending = false;
    fade.active = true;
    fade.darkening = true;
    fade.leaving = leaving;
    fade.switching = !leaving;
}

/* $3bf2c. A watched car has finished its run. Keep the field moving
   as the picture goes black, then change subject before fading in. */
void stand_camera(int slot) {
    if (fade.switching) {
        if (!fade.active) {
            gp.stand_advance = true;
            fade.darkening = fade.switching = false;
            fade.stand_car = 0;
            fade.pending = true;
            fade.deadline = gp.session.elapsed;
        }
    } else if (fade.stand_car == slot + 1) {
        uint32_t due = gp.session.cars[slot].release_time;
        if ((int32_t)(due - gp.session.elapsed) < 4000) {
            darken_picture(false);
            /* $3bf82. The picture must also recover when the stand
               selection is cancelled by $3c4d6. */
            fade.pending = true;
            fade.deadline = gp.session.elapsed + 2000;
        }
    } else
        fade.stand_car = 0;
}

/* $3ada4 and $3afba. The driver changes at 500 ms, while the
   previous picture is black. A direct Q change skips this sequence. */
void handover_picture(unsigned phase, uint32_t elapsed) {
    unsigned outgoing = gp.session.phase == 3 ? 4 : 1;
    if (phase == outgoing && gp.turns.phase == outgoing + 1) {
        darken_picture(false);
        fade.switching = false;
        fade.pending = true;
        fade.deadline = elapsed + 1000;
    }
    if (gp.broadcast.fixed) {
        fade.stand_car = 0;
        fade.switching = false;
    }
}

bool palette_field(void) {
    if (fade.pending && gp.ticks_left == 1 && gp.session.elapsed >= fade.deadline) {
        fade.pending = fade.darkening = false;
        fade.active = true;
        fade.deadline = gp.session.elapsed + ((8192u * 2000) >> 16);
    }
    if (!fade.active || (fade.fields++ & 1) ||
        (!fade.darkening && gp.session.elapsed < fade.deadline))
        return false;
    fade.active = false;
    for (unsigned i = 1; i <= 7; ++i) {
        unsigned target = fade.darkening ? 0 : i;
        if (fade.level[i] < target)
            ++fade.level[i];
        else if (fade.level[i] > target)
            --fade.level[i];
        else
            continue;
        fade.active = true;
    }
    return true;
}

/* $3b720 and $3b8f6. The copper continues while the simulation
   waits for a key. Reverse a fade to black without losing the pending
   stand camera change at $3bf90 or restarting the field counter. */
void pause_picture(void) {
    if (fade.pending || fade.active || fade.switching) {
        fade.pending = fade.darkening = false;
        fade.active = true;
        fade.deadline = 0;
    }
}

const uint32_t *display_picture(void) {
    static uint32_t picture[320 * 200];
    if (!gp.in_session || (!fade.pending && !fade.active && !fade.switching))
        return gp.pixels;
    unsigned channel[8];
    for (int i = 0; i < 8; ++i)
        channel[i] = fade.level[i] ? (2 * fade.level[i] + 1) * 17 : 0;
    for (int i = 0; i < 320 * 200; ++i) {
        uint32_t rgb = gp.pixels[i];
        picture[i] = channel[(rgb >> 21) & 7] << 16 |
                     channel[(rgb >> 13) & 7] << 8 | channel[(rgb >> 5) & 7];
    }
    return picture;
}

Picture window_picture(void) {
    const uint32_t *title_pixels = frontend_title(gp.intro);
    if (title_pixels)
        return (Picture){title_pixels, TITLE_WIDTH, TITLE_HEIGHT};
    return (Picture){display_picture(), 320, 200};
}

static bool stretch_picture(HDC dc, RECT r, Picture source) {
    if (IsRectEmpty(&r))
        return true;
    BITMAPINFO info = {0};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = source.width;
    info.bmiHeader.biHeight = -source.height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    SetStretchBltMode(dc, COLORONCOLOR);
    int rows = StretchDIBits(dc, r.left, r.top, r.right - r.left, r.bottom - r.top,
                             0, 0, source.width, source.height, source.pixels, &info,
                             DIB_RGB_COLORS, SRCCOPY);
    return rows != 0 && rows != (int)GDI_ERROR;
}

static void present(HWND w, HDC dc, bool window) {
    RECT client;
    GetClientRect(w, &client);
    if (IsRectEmpty(&client))
        return;
    RECT r = viewport(w);
    Picture source = window_picture();
    /* WM_PRINTCLIENT supplies its own DC. Its bitmap can be monochrome
       or belong to a different device. Only cache a window surface. */
    if (window && size_display(dc, client.right, client.bottom)) {
        if (stretch_picture(display.dc, r, source) &&
            BitBlt(dc, 0, 0, client.right, client.bottom, display.dc, 0, 0, SRCCOPY))
            return;
        release_display();
    }
    /* Print or recover from a failed blit directly from the RGB frame.
       Restrict the black fill to the margins and preserve the caller's DC. */
    int saved_dc = SaveDC(dc);
    if (saved_dc) {
        stretch_picture(dc, r, source);
        ExcludeClipRect(dc, r.left, r.top, r.right, r.bottom);
        FillRect(dc, &client, (HBRUSH)GetStockObject(BLACK_BRUSH));
        RestoreDC(dc, saved_dc);
    }
}
static void paint(HWND w) {
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(w, &ps);
    present(w, dc, true);
    EndPaint(w, &ps);
}
static void fit_monitor(HWND w) {
    MONITORINFO monitor = {sizeof monitor};
    if (!GetMonitorInfo(MonitorFromWindow(w, MONITOR_DEFAULTTONEAREST), &monitor))
        return;
    RECT r = monitor.rcMonitor;
    SetWindowPos(w, NULL, r.left, r.top, r.right - r.left, r.bottom - r.top,
                 SWP_NOACTIVATE | SWP_NOZORDER | SWP_FRAMECHANGED);
}

static void fullscreen(HWND w) {
    static LONG_PTR window_style;
    if (!full) {
        if (!GetWindowPlacement(w, &saved))
            return;
        window_style = GetWindowLongPtr(w, GWL_STYLE);
        full = true;
        SetWindowLongPtr(w, GWL_STYLE, WS_POPUP | WS_VISIBLE);
        fit_monitor(w);
    } else {
        full = false;
        SetWindowLongPtr(w, GWL_STYLE, window_style);
        SetWindowPlacement(w, &saved);
        SetWindowPos(w, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE |
                     SWP_NOZORDER | SWP_FRAMECHANGED);
    }
}

void show_session_menu(HWND w);

void set_menu_poll(HWND w, bool editing);

void intro(HWND w, bool skip) {
    if (!run_frontend(&gp, skip)) {
        if (!testing)
            MessageBoxA(w, gp.error, title, MB_ICONERROR);
        DestroyWindow(w);
        return;
    }
    if (!gp.intro) {
        KillTimer(w, 1);
        set_menu_poll(w, false);
        stop_sound();
        show_session_menu(w);
        return;
    } else
        play_sound(gp.intro);
    InvalidateRect(w, NULL, FALSE);
}
static void release_mouse(HWND w) {
    if (mouse_panel) {
        mouse_panel = false;
        if (GetCapture() == w)
            ReleaseCapture();
    }
}

void stop_panel(HWND w) {
    if (mouse_panel)
        release_mouse(w);
    if (panel_frame) {
        KillTimer(w, panel_timer);
        panel_frame = 0;
        stick_panel = false;
    }
}

MenuClock panel_clock, poll_clock;
static unsigned poll_interval;

LONGLONG field_ticks(LONGLONG fields, unsigned hz) {
    return (fields * clock_rate.QuadPart + hz - 1) / hz;
}

/* KillTimer does not withdraw a tick already posted for an old page. */
void next_panel_timer(void) {
    panel_clock.due = 0;
    if (++panel_timer <= MENU_STICK_TIMER)
        panel_timer = MENU_STICK_TIMER + 1;
}

/* $7fcba counts vertical blanks, including 60 Hz fields that do not
   span a whole number of milliseconds. Round only the fallback timer.
   After a stall, give the new picture its full time on screen. */
unsigned menu_wait(MenuClock *timer, LONGLONG now, unsigned fields, unsigned hz) {
    if (!timer->due || now < timer->due || now - timer->due >= field_ticks(fields, hz)) {
        timer->start = now;
        timer->fields = 0;
    }
    timer->fields += fields;
    timer->due = timer->start + field_ticks(timer->fields, hz);
    return (unsigned)(((timer->due - now) * 1000 + clock_rate.QuadPart - 1) / clock_rate.QuadPart);
}

/* $7ac8c, $80d2e. Controls and the cursor share a field clock. */
static void advance_menu_poll(HWND w) {
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    unsigned wait = menu_wait(&poll_clock, now.QuadPart, poll_interval, menu_rate(gp.menus));
    SetTimer(w, MENU_STICK_TIMER, wait, NULL);
}

void set_menu_poll(HWND w, bool editing) {
    poll_interval = editing ? 2 : 5;
    poll_clock.due = 0;
    advance_menu_poll(w);
}

bool arm_panel(HWND w, unsigned fields) {
    if (testing && !live_test)
        return true;
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    unsigned wait = menu_wait(&panel_clock, now.QuadPart, fields, menu_rate(gp.menus));
    return SetTimer(w, panel_timer, wait, NULL) != 0;
}

static bool schedule_panel(HWND w) {
    return arm_panel(w, menu_panel_fields(gp.menus, panel_frame));
}

void refresh(HWND w) {
    static bool editor_timer;
    stop_panel(w);
    draw_menu(gp.menus, gp.pixels);
    /* $80d2e polls every two fields. Key repeats and cursor moves
       repaint the name without restarting the eight-poll blink. */
    bool editing = menu_editing(gp.menus);
    if ((!testing || live_test) && editing != editor_timer) {
        editor_timer = editing;
        set_menu_poll(w, editing);
    }
    InvalidateRect(w, NULL, FALSE);
}

bool resume_after_setup;
static void resume_drive(HWND w, MenuResult result, bool from_setup);

/* $3ca04..$3ca80. The brake at the stand and Escape both leave
   through the same copper fade. Freeze the race on the visible frame. */
static void leave_cockpit(HWND w) {
    KillTimer(w, 2);
    suspend_race_sound(&gp.sound);
    stop_sound();
    paused = false;
    if (!gp.accelerating && (!testing || live_test) && SetTimer(w, 2, 10, NULL)) {
        darken_picture(true);
        frames = 0;
        QueryPerformanceCounter(&epoch);
        return;
    }
    gp.in_session = false;
    show_session_menu(w);
}

/* $3b98c checks the brake bit after either control device has been
   sampled. The stand belongs to the active driver's own cockpit. */
static bool stand_setup(HWND w) {
    int player = gp.session.player;
    if (paused || gp.accelerating || gp.monitor_fast || gp.replay.playing ||
        gp.session.phase == 3 || player < 0 || gp.broadcast.mode != COCKPIT_VIEW ||
        viewed_driver(&gp) != player)
        return false;
    SessionCar *v = &gp.session.cars[player];
    if (!(v->car.engine & 64) || v->car.shift_phase != 3 ||
        !open_setup(gp.menus, v->driver & 63))
        return false;
    gp.controls = 0;
    leave_cockpit(w);
    return true;
}

bool brake_at_stand(HWND w) {
    if (!(gp.controls & BRAKE)) {
        setup_brake = false;
        return false;
    }
    if (setup_brake || !stand_setup(w))
        return false;
    setup_brake = true;
    return true;
}
static bool start_presentation(HWND w);

/* $79114, $7922c and $787fa expand the next panel only after the
   outgoing race or celebration has left the screen. */
void show_session_menu(HWND w) {
    if (menu_open_session(gp.menus, gp.pixels)) {
        panel_frame = 1;
        next_panel_timer();
        if (schedule_panel(w)) {
            InvalidateRect(w, NULL, FALSE);
            return;
        }
    }
    refresh(w);
}

/* The presentation uses the menu field rate. The next page is
   already loaded behind the scene. */
void show_presentation(HWND w, bool skip) {
    if (!celebration_tick(presentation, skip, gp.pixels)) {
        celebration_close(presentation);
        presentation = NULL;
        KillTimer(w, 3);
        stop_sound();
        if (resume_after_setup) {
            resume_after_setup = false;
            resume_drive(w, RESUME_SESSION, true);
        } else if (!start_presentation(w))
            show_session_menu(w);
        return;
    }
    int16_t block[SAMPLES * 2];
    if (celebration_audio(presentation, block))
        queue_audio(block, 44100 / celebration_rate(presentation));
    InvalidateRect(w, NULL, FALSE);
}

static bool start_presentation(HWND w) {
    unsigned scene = take_celebration(gp.menus);
    if (!scene)
        return false;
    size_t size;
    presentation = celebration_open("data", menu_program(gp.menus, &size), scene);
    if (!presentation)
        return start_presentation(w);
    frames = 0;
    if (!testing)
        start_sound();
    if (!testing || live_test)
        SetTimer(w, 3, 10, NULL);
    QueryPerformanceCounter(&epoch);
    show_presentation(w, false);
    return true;
}

const char *transfer_path(const wchar_t *path);
const char *native_request(HWND w) {
    static const wchar_t *titles[] = {NULL,         L"Lap Records", L"Names",       L"Car Setups",
                                      L"Car Setup", L"Saved Game",  L"Save Session"};
    FileGroup group = file_group(gp.menus);
    if (group == NO_GROUP)
        return "Saving is unavailable in this session.";
    wchar_t path[MAX_PATH] = {0};
    OPENFILENAMEW choose = {sizeof choose};
    choose.hwndOwner = w;
    choose.lpstrFile = path;
    choose.nMaxFile = MAX_PATH;
    choose.lpstrTitle = titles[group];
    choose.Flags = OFN_NOCHANGEDIR | OFN_PATHMUSTEXIST | OFN_OVERWRITEPROMPT;
    bool save = saving_file(gp.menus);
    if (!save)
        choose.Flags |= OFN_FILEMUSTEXIST;
    if (!(save ? GetSaveFileNameW(&choose) : GetOpenFileNameW(&choose)))
        return NULL;
    return transfer_path(path);
}

const char *transfer_path(const wchar_t *path) {
    FileGroup group = file_group(gp.menus);
    bool save = saving_file(gp.menus);
    /* Write beside the destination so a short write or a failed pack
       leaves the previous game intact. */
    wchar_t temporary[MAX_PATH];
    if (save) {
        wchar_t directory[MAX_PATH];
        wcscpy(directory, path);
        wchar_t *end = wcsrchr(directory, L'\\');
        if (!end)
            return "Could not locate the save directory.";
        end[1] = 0;
        if (!GetTempFileNameW(directory, L"F1G", 0, temporary))
            return "Could not create a file in the save directory.";
    }
    FILE *file = _wfopen(save ? temporary : path, save ? L"wb" : L"rb");
    if (!file && save)
        DeleteFileW(temporary);
    if (!file)
        return "Could not open this file.";
    /* Loading a live save can replace gp, including its frame buffer.
       Keep the requester visible until $7ab7a restores its backdrop. */
    static uint32_t before_load[320 * 200];
    if (!save && request_open)
        memcpy(before_load, gp.pixels, sizeof before_load);
    bool ok = group == LIVE_GAME || (group == SEASON_GAME && !save) ? transfer_game(&gp, file, save)
                                                                    : menu_transfer(gp.menus, file);
    if (!save && request_open)
        memcpy(gp.pixels, before_load, sizeof before_load);
    if (fclose(file))
        ok = false;
    if (save && (!ok || !MoveFileExW(temporary, path,
                                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))) {
        DeleteFileW(temporary);
        return "Could not save the file. The previous file has been kept.";
    }
    if (!ok)
        return "Invalid or incomplete Amiga data file.";
    return NULL;
}
/* $80f86. The same control codes edit names, filenames and paths. */
unsigned editor_key(WPARAM key) {
    return key == VK_HOME || key == VK_UP    ? 1
         : key == VK_END || key == VK_DOWN ? 2
         : key == VK_RIGHT                 ? 3
         : key == VK_LEFT                  ? 4
         : key == VK_DELETE                ? 127 : 0;
}


/* Win32 keeps one displayed frame. Save the area covered by panel 1
   so resuming cannot advance the camera or scenery animation. */
static void pause_panel(bool show) {
    static uint32_t under_pause[252 * 8];
    static bool monitor;
    if (show)
        monitor = gp.broadcast.mode == COCKPIT_VIEW &&
                  view_monitor_visible(&gp.session, viewed_driver(&gp));
    unsigned x = monitor ? 35 : 128, y = monitor ? 8 : 52;
    unsigned width = monitor ? 252 : 64, height = monitor ? 8 : 20;
    for (unsigned i = 0; i < height; ++i) {
        uint32_t *row = gp.pixels + (y + i) * 320 + x;
        if (show)
            memcpy(under_pause + i * width, row, width * sizeof *row);
        else
            memcpy(row, under_pause + i * width, width * sizeof *row);
    }
    if (show)
        draw_pause(&gp.cockpit, gp.pixels, monitor);
}
void pause_drive(HWND w, bool pause) {
    /* Session changes and replay checkpoints can restore another DMA state. */
    /* $3cb96 has no engine restart. Keep the gate closed until
       returning to real time, without changing the player's preference. */
    bool silent = gp.accelerating || race_muted;
    if (gp.sound.muted != silent)
        mute_session(&gp, silent);
    if (pause || paused)
        pause_session_sound(&gp, pause);
    if (paused != pause)
        pause_panel(pause);
    /* $3b7f6 queues the live camera after the first car pass. $3b97c
       resumes replay without changing its camera. Keep the raw keys
       independent of the inputs supplied by the recording. */
    if (paused && !pause) {
        resume_paused_view(&gp);
        if (!gp.replay.playing)
            gp.controls = (gp.controls & PIT_REQUEST) | arrows | letters;
    }
    paused = pause;
    gp.camera_keys = 0;
    pot.count = 0;
    if (paused) {
        pause_picture();
        stop_sound();
        /* $3b720. DMA is silent but $2ccd8 still runs at vertical blank. */
        frames = 0;
        QueryPerformanceCounter(&epoch);
        if (!testing || live_test)
            SetTimer(w, 2, 10, NULL);
    } else {
        frames = 0;
        if (!testing) {
            if (!gp.accelerating && !race_muted)
                start_sound();
            SetTimer(w, 2, 10, NULL);
        }
        QueryPerformanceCounter(&epoch);
    }
    InvalidateRect(w, NULL, FALSE);
}

static void resume_drive(HWND w, MenuResult result, bool from_setup) {
    if (gp.digital_joystick && !testing && !find_joystick())
        gp.digital_joystick = false;
    gp.accelerating = result == ACCELERATED_TIME;
    gp.monitor_fast = false;
    gp.in_session = true;
    arrows = letters = gp.controls = 0;
    name_key = false;
    if (gp.accelerating) {
        /* $3c8e4 clears inputs once when entering fast time. */
        player_input(&gp.session, 0);
        if (gp.session.player >= 0) {
            RaceCar *car = &gp.session.cars[gp.session.player].car;
            car->stick_x = car->stick_y = 0;
        }
        size_t length;
        init_replay(&gp.replay, menu_program(gp.menus, &length));
        draw_positions(gp.menus, &gp.session, &gp.timing, &gp.practice, gp.pixels);
    } else if (from_setup)
        draw_session(&gp); /* $3c6b8 repaints the stand without advancing it. */
    else if (result == RESUME_SESSION)
        resume_camera(&gp); /* $3c678 also advances the suspension. */
    enter_picture();
    pause_drive(w, false);
}

/* $78992..$7899e. The grid stays on screen until the last colour
   reaches black. Command 14 returns to $4e8 after qualifying and
   continues to the starting lights only when entering the race. */
static void finish_grid(HWND w) {
    MenuResult action = grid_action;
    grid_action = MENU_ACTIVE;
    stop_panel(w);
    if (action == LEAVE_GRID) {
        if (close_qualifying_grid(gp.menus))
            show_session_menu(w);
        else {
            refresh(w);
            if (!testing)
                MessageBoxA(w, "Could not open the Grand Prix menu.", title, MB_ICONINFORMATION);
        }
        return;
    }
    if (begin_session(&gp))
        resume_drive(w, BEGIN_SESSION, false);
    else {
        refresh(w);
        if (!testing)
            MessageBoxA(w, "Could not initialise the Amiga session.", title, MB_ICONINFORMATION);
    }
}

void input(HWND w, MenuInput key) {
    if (gp.intro) {
        intro(w, true);
        return;
    }
    if (!gp.menus)
        return;
    /* A second action skips the interrupted animation. Painting the
       completed intermediate page here flashes it behind the next mask. */
    bool interrupted = panel_frame != 0;
    stop_panel(w);
    /* A key during the trophy backdrop finishes the fade. The
       champion's name and settings still need a separate dismissal. */
    if (interrupted && menu_champion(gp.menus)) {
        refresh(w);
        return;
    }
    bool was_setup = setup_active(gp.menus);
    MenuResult result = menu_input(gp.menus, key);
    if (result == CONFIGURE) {
        bool found = find_joystick() && SetTimer(w, 4, 20, NULL);
        result = configure_joystick(gp.menus, found);
        if (found && result == MENU_ERROR)
            KillTimer(w, 4);
    }
    if (was_setup && result == RESUME_SESSION) {
        size_t size;
        const uint8_t *program = menu_program(gp.menus, &size);
        SessionCar *v = &gp.session.cars[gp.session.player];
        apply_wings(v, &menu_event(gp.menus)->setup[(v->driver & 63) - 1], &gp.circuit, program);
        init_replay(&gp.replay, program);
        /* $7853a finishes the setup presentation before returning to
           the pit stand. No driving ticks run during the scene. */
        gp.cockpit.redraw = 0xc0; /* $3c6b8, both cockpit buffers */
        resume_after_setup = true;
        if (start_presentation(w))
            return;
        resume_after_setup = false;
    }
    if (result == PRACTICE || result == SINGLE_RACE || result == SEASON || result == QUICK_RACE) {
        result = load_selected_track(&gp) ? circuit_ready(gp.menus, gp.circuit.laps)
                                          : circuit_error(gp.menus);
    }
    const char *message = NULL;
    switch (result) {
    case QUIT_GAME:
        DestroyWindow(w);
        return;
    case MENU_ACTIVE:
        break;
    case FILE_ACTION: {
        const char *warning = track_save_warning(gp.menus);
        if (warning && !testing &&
            MessageBoxA(w, warning, title, MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) {
            menu_file_closed(gp.menus);
            refresh(w);
            return;
        }
        open_requester(w, interrupted);
        return;
    }
    case LEAVE_GRID:
    case BEGIN_SESSION:
        grid_action = result;
        if (!interrupted && menu_grid_exit(gp.menus, gp.pixels, 0)) {
            panel_frame = 1;
            next_panel_timer();
            if (schedule_panel(w)) {
                InvalidateRect(w, NULL, FALSE);
                return;
            }
        }
        finish_grid(w);
        return;
    case RESUME_SESSION:
    case ACCELERATED_TIME:
        resume_drive(w, result, was_setup);
        return;
    case MENU_ERROR:
        message = "Cannot read the selected menu or background.";
        break;
    default:
        message = "This part of the Amiga game has not yet been translated.";
        break;
    }
    if (!message && start_presentation(w))
        return;
    if (message && !testing) {
        if (interrupted)
            refresh(w);
        MessageBoxA(w, message, title, MB_ICONINFORMATION);
    }
    if (!interrupted && !message && result == MENU_ACTIVE &&
        menu_transition(gp.menus, gp.pixels, 0)) {
        panel_frame = 1;
        next_panel_timer();
        if (schedule_panel(w)) {
            InvalidateRect(w, NULL, FALSE);
            return;
        }
    }
    refresh(w);
}
void menu_sample(HWND w, const JOYINFOEX *sample) {
    MenuInput key;
    if (menu_joystick(gp.menus, sample ? digital_input(sample) : 0, &key)) {
        input(w, key);
        stick_panel = key == FIRE && panel_frame == 1;
    }
}

/* $7ac68, $7ad80. A held scroll button is pressed again on the
   very next flip. Let the panel clock poll it before drawing a release. */
bool repeat_panel(HWND w, const JOYINFOEX *sample) {
    MenuInput key;
    stick_panel = false;
    unsigned fire = sample ? digital_input(sample) & SHIFT : 0;
    if (!menu_joystick(gp.menus, fire, &key) || key != FIRE)
        return false;
    stop_panel(w);
    input(w, FIRE);
    stick_panel = panel_frame == 1;
    return true;
}

static unsigned driving_key(WPARAM key) {
    switch (key) {
    case VK_UP:
    case 'A': return ACCELERATE;
    case VK_DOWN:
    case 'Z': return BRAKE;
    case VK_LEFT:
    case VK_OEM_COMMA: return TURN_LEFT;
    case VK_RIGHT:
    case VK_OEM_PERIOD: return TURN_RIGHT;
    case 'Q': return CHANGE_DRIVER;
    case VK_SPACE: return gp.digital_joystick ? 0 : SHIFT;
    default: return 0;
    }
}

static LRESULT CALLBACK window_proc(HWND w, UINT msg, WPARAM key, LPARAM arg) {
    /* During a modal move or resize Windows dispatches timers outside
       next_message. Finish any pending paint before a tick can overwrite
       the shared picture, including requester and panel animations. */
    if (msg == WM_TIMER && IsWindowVisible(w) && !IsIconic(w))
        UpdateWindow(w);
    if (msg == WM_TIMER && key == MENU_STICK_TIMER && gp.menus && poll_interval &&
        !gp.in_session && !presentation && !panel_frame && !request_step)
        advance_menu_poll(w);
    if (grid_action != MENU_ACTIVE && ((msg == WM_KEYDOWN && key != VK_F11) || msg == WM_LBUTTONDOWN))
        return 0;
    if (request_step && request_transition_message(w, msg, key))
        return 0;
    if (request_open && requester_message(w, msg, key, arg))
        return 0;
    switch (msg) {
    case WM_PAINT:
        paint(w);
        return 0;
    case WM_PRINTCLIENT:
        present(w, (HDC)key, false);
        return 0;
    case WM_DPICHANGED: {
        RECT bounds = *(const RECT *)arg;
        if (full) {
            MONITORINFO monitor = {sizeof monitor};
            if (GetMonitorInfo(MonitorFromRect(&bounds, MONITOR_DEFAULTTONEAREST), &monitor))
                bounds = monitor.rcMonitor;
        }
        SetWindowPos(w, NULL, bounds.left, bounds.top, bounds.right - bounds.left,
                     bounds.bottom - bounds.top, SWP_NOACTIVATE | SWP_NOZORDER);
        return 0;
    }
    case WM_DISPLAYCHANGE:
        release_display();
        if (full)
            fit_monitor(w);
        /* The compositor can sample the replacement surface before
           the next timer tick, even with no change in client size. */
        if (IsWindowVisible(w) && !IsIconic(w))
            RedrawWindow(w, NULL, NULL, RDW_INVALIDATE | RDW_UPDATENOW | RDW_NOERASE);
        else
            InvalidateRect(w, NULL, FALSE);
        return 0;
    case WM_WINDOWPOSCHANGED: {
        const WINDOWPOS *pos = (const WINDOWPOS *)arg;
        bool expose = (pos->flags & SWP_SHOWWINDOW) || !(pos->flags & SWP_NOMOVE);
        LRESULT result = DefWindowProc(w, msg, key, arg);
        /* Moving without resizing can leave a new frame queued without
           a WM_SIZE. Finish it before Windows presents the moved window. */
        if (expose && IsWindowVisible(w) && !IsIconic(w))
            UpdateWindow(w);
        return result;
    }
    case WM_WINDOWPOSCHANGING:
        if (!(((WINDOWPOS *)arg)->flags & SWP_NOSIZE))
            ((WINDOWPOS *)arg)->flags |= SWP_NOCOPYBITS;
        break;
    case WM_SIZE:
        /* SWP_NOCOPYBITS discards the old image. Complete the new blit
           before returning to the sizing loop, including its black bars. */
        if (key != SIZE_MINIMIZED && IsWindowVisible(w))
            RedrawWindow(w, NULL, NULL, RDW_INVALIDATE | RDW_UPDATENOW | RDW_NOERASE);
        else
            InvalidateRect(w, NULL, FALSE);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_TIMER: {
        /* KillTimer leaves any posted ticks in the queue. A tick from
           the previous screen must not advance the new screen's clock. */
        if ((key == 1 && !gp.intro) || (key == 2 && !gp.in_session) ||
            (key == 3 && !presentation))
            return 0;
        if (key == MENU_STICK_TIMER) {
            static unsigned retry;
            if (!gp.in_session && gp.menus && !presentation && !panel_frame &&
                menu_editing(gp.menus) && menu_cursor_poll(gp.menus)) {
                draw_menu(gp.menus, gp.pixels);
                InvalidateRect(w, NULL, FALSE);
            }
            if (!gp.in_session && gp.menus && !presentation && !gp.intro && !panel_frame &&
                !calibrating(gp.menus) && GetForegroundWindow() == w) {
                JOYINFOEX sample = {0};
                if (retry)
                    --retry;
                else if (read_joystick(&sample) || (find_joystick() && read_joystick(&sample)))
                    menu_sample(w, &sample);
                else {
                    menu_sample(w, NULL);
                    retry = 9;
                }
            }
            return 0;
        }
        if (key > MENU_STICK_TIMER) {
            if (panel_frame && key == panel_timer) {
                if (grid_action != MENU_ACTIVE) {
                    if (menu_grid_exit(gp.menus, gp.pixels, panel_frame)) {
                        ++panel_frame;
                        if (schedule_panel(w)) {
                            InvalidateRect(w, NULL, FALSE);
                            return 0;
                        }
                    }
                    finish_grid(w);
                    return 0;
                }
                /* $7ae5c. Repeat on the panel clock before the release
                   is drawn. Keep capture through the next press. */
                if (mouse_panel) {
                    mouse_panel = false;
                    stop_panel(w);
                    input(w, FIRE);
                    mouse_panel = panel_frame == 1;
                    if (!mouse_panel && GetCapture() == w)
                        ReleaseCapture();
                    return 0;
                }
                if (stick_panel) {
                    JOYINFOEX sample = {0};
                    bool connected = GetForegroundWindow() == w && read_joystick(&sample);
                    if (repeat_panel(w, connected ? &sample : NULL))
                        return 0;
                }
                if (menu_transition(gp.menus, gp.pixels, panel_frame)) {
                    ++panel_frame;
                    if (schedule_panel(w)) {
                        InvalidateRect(w, NULL, FALSE);
                        return 0;
                    }
                }
                refresh(w);
            }
            return 0;
        }
        if (key == 4) {
            if (!gp.menus || !calibrating(gp.menus)) {
                KillTimer(w, 4);
                return 0;
            }
            if (GetForegroundWindow() != w)
                return 0;
            JOYINFOEX sample = {0};
            if (!read_joystick(&sample)) {
                configure_joystick(gp.menus, false);
                refresh(w);
            } else if (calibration_sample(gp.menus, (uint8_t)(sample.dwXpos >> 8),
                                          (uint8_t)(sample.dwYpos >> 8),
                                          (sample.dwButtons & JOY_BUTTON1) != 0))
                refresh(w);
            return 0;
        }
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        if (!presentation && !gp.in_session && !gp.intro)
            return 0;
        unsigned rate = presentation ? celebration_rate(presentation)
                                     : gp.in_session ? gp.refresh_rate : 50;
        long long target = (now.QuadPart - epoch.QuadPart) * rate / clock_rate.QuadPart;
        if (frames >= target)
            return 0;
        /* Only one field can own the display buffer at a time. A late
           alarm leaves the next deadline due, so next_message can paint
           this picture before servicing the next field. Limit recovery
           to five fields after a long stall, as for audio playback. */
        if (target - frames > 5)
            frames = target - 5;
        ++frames;
        if (presentation) {
            show_presentation(w, false);
            return 0;
        }
        if (gp.intro) {
            intro(w, false);
            return 0;
        }
        if (palette_field())
            InvalidateRect(w, NULL, FALSE);
        if (paused) {
            int16_t silent;
            race_audio(&gp.sound, &silent, 0);
            return 0;
        }
        if (fade.leaving) {
            if (fade.active)
                return 0;
            KillTimer(w, 2);
            gp.in_session = fade.leaving = false;
            if (fade.completed) {
                fade.completed = false;
                finish_session(&gp);
                if (!start_presentation(w))
                    show_session_menu(w);
            } else
                show_session_menu(w);
            return 0;
        }
        bool replaying = gp.replay.playing;
        unsigned keyboard = gp.controls & 31;
        poll_joystick(w);
        /* $3c97c samples both devices before $3b98c. The brake
           can already be held when the jack reaches phase three. */
        if (gp.ticks_left == 1 && !replaying && brake_at_stand(w))
            return 0;
        /* $3be4e refreshes the caption deadline while N is held. */
        if (name_key && gp.ticks_left == 1)
            gp.turns.view_until = gp.session.elapsed + 2000;
        int raised = -1;
        if (gp.session.phase != 3 && gp.ticks_left == 1 && !gp.accelerating &&
            !gp.monitor_fast && !replaying) {
            stand_camera(viewed_driver(&gp));
            int slot = viewed_driver(&gp);
            if (gp.session.cars[slot].car.shift_phase == 2)
                raised = slot;
        }
        unsigned phase = gp.turns.phase;
        uint32_t elapsed = gp.session.elapsed;
        bool displayed = !gp.accelerating && !gp.monitor_fast && !replaying;
        bool completed;
        if (session_field(&gp, &completed)) {
            /* $3ca04 takes the same fade on time expiry as on
               Escape. Leave the final frame intact until black. */
            if (completed) {
                suspend_race_sound(&gp.sound);
                stop_sound();
                darken_picture(true);
                fade.completed = true;
                InvalidateRect(w, NULL, FALSE);
                return 0;
            }
            if (displayed && gp.in_session)
                handover_picture(phase, elapsed);
            /* $28960 arms the change only on the jack's rising edge. */
            if (raised >= 0 && gp.in_session && !gp.broadcast.fixed && raised == viewed_driver(&gp)) {
                const RaceCar *car = &gp.session.cars[raised].car;
                if (car->shift_phase == 3 && (car->flags_bc & 96) == 96)
                    fade.stand_car = raised + 1;
            }
            InvalidateRect(w, NULL, FALSE);
        }
        if (using_stick() && !replaying)
            gp.controls = (gp.controls & ~31u) | keyboard;
        if (replaying && !gp.replay.playing) {
            pause_drive(w, true);
            return 0;
        }
        if (gp.in_session && !gp.accelerating && !gp.monitor_fast && !race_muted)
            play_race_sound(&gp);
        if (!gp.in_session && !gp.intro) {
            KillTimer(w, 2);
            stop_sound();
            if (!start_presentation(w))
                show_session_menu(w);
        }
        return 0;
    }
    case WM_CHAR:
        if (gp.menus && menu_editing(gp.menus) && (key == VK_BACK || key >= 32)) {
            menu_character(gp.menus, (unsigned)key);
            refresh(w);
        }
        return 0;
    case WM_CAPTURECHANGED:
        mouse_panel = false;
        return 0;
    case WM_LBUTTONUP:
        release_mouse(w);
        return 0;
    case WM_CANCELMODE:
        release_mouse(w);
        break;
    case WM_KILLFOCUS:
        release_mouse(w);
        gp.camera_keys = 0;
        pot.count = 0;
        arrows = letters = 0;
        name_key = false;
        if (!gp.replay.playing)
            gp.controls = 0;
        return 0;
    case WM_SYSKEYDOWN:
    case WM_SYSKEYUP:
        /* $3be38, $3b592. Left Alt and D cycle full, medium and low detail. */
        if (key == 'D' && gp.in_session && !gp.accelerating && !paused && !fade.leaving) {
            if (msg == WM_SYSKEYDOWN && (arg & (1L << 29)) && !(arg & (1L << 30)))
                gp.scenery.less_detail = (uint8_t)((gp.scenery.less_detail + 1) % 3);
            return 0;
        }
        /* F10 arrives as a menu key. A key pressed before Alt+D can
           also arrive here on release while Alt is still down. */
        if (!gp.in_session ||
            (key != VK_F10 && !(msg == WM_SYSKEYUP && (key == 'N' || driving_key(key)))))
            return DefWindowProc(w, msg, key, arg);
        msg = msg == WM_SYSKEYDOWN ? WM_KEYDOWN : WM_KEYUP;
        /* fall through */
    case WM_KEYUP:
    case WM_KEYDOWN:
        if (fade.leaving)
            return 0;
        if (gp.in_session && gp.digital_joystick) {
            /* $3c006..$3c1b0. With a digital stick the original
               cursor keys are free for the four camera commands. */
            if (key == VK_UP)
                key = VK_F7;
            else if (key == VK_DOWN)
                key = VK_F8;
            else if (key == VK_LEFT)
                key = VK_F9;
            else if (key == VK_RIGHT)
                key = VK_F10;
        }
        if (gp.in_session && key == 'N' && !gp.accelerating) {
            name_key = msg == WM_KEYDOWN;
            return 0;
        }
        if (gp.in_session && !gp.accelerating) {
            /* $90 samples the raw keys listed at $4a. Keep the Windows
               arrows independent so releasing an alias cannot cancel
               another key still held for the same direction. */
            unsigned control = driving_key(key);
            unsigned *held = key >= VK_LEFT && key <= VK_DOWN ? &arrows : &letters;
            if (msg == WM_KEYUP)
                *held &= ~control;
            else
                *held |= control;
            if (!paused && !gp.replay.playing)
                gp.controls = (gp.controls & ~control) | ((arrows | letters) & control);
        }
        if (msg == WM_KEYUP)
            return 0;
        if (!gp.in_session && gp.menus && menu_editing(gp.menus)) {
            /* $80cac. The editor uses control codes for cursor motion. */
            unsigned edit = editor_key(key);
            if (edit) {
                menu_character(gp.menus, edit);
                refresh(w);
                return 0;
            }
        }
        if (arg & (1L << 30))
            return 0;
        if (key == VK_F11) {
            fullscreen(w);
            return 0;
        }
        if (presentation) {
            if (key == VK_ESCAPE || key == VK_RETURN || key == VK_SPACE)
                show_presentation(w, true);
            return 0;
        }
        if (gp.in_session) {
            /* $3befa. Amiga raw $0c and $0b enable and disable race audio. */
            if (key == VK_OEM_PLUS || key == VK_ADD || key == VK_OEM_MINUS || key == VK_SUBTRACT) {
                if (paused)
                    return 0;
                race_muted = key == VK_OEM_MINUS || key == VK_SUBTRACT;
                mute_session(&gp, race_muted);
                if (race_muted)
                    stop_sound();
                else if (!output && !testing && !paused && !gp.accelerating)
                    start_sound();
                return 0;
            }
            if (!gp.accelerating && !gp.monitor_fast &&
                ((key >= VK_F7 && key <= VK_F10) || key == VK_HOME || key == VK_DELETE ||
                 key == VK_END)) {
                /* $3bfc2. Drawing here would advance the follow camera
                   and crew a second time without moving the field. */
                if (!paused)
                    gp.camera_keys |= key == VK_F7     ? 0x80
                                    : key == VK_F8     ? 0x40
                                    : key == VK_F9     ? 0x20
                                    : key == VK_F10    ? 0x10
                                    : key == VK_HOME   ? 0x08
                                    : key == VK_DELETE ? 0x02 : 0x04;
                return 0;
            }
            /* $3be6e toggles bit 5 on the down edge of K. $3b5b0
               assigns Space to pause when fire supplies the shift. */
            if (key == 'K' && !gp.accelerating && !paused && !gp.replay.playing &&
                !gp.driving.frame.analogue && (gp.digital_joystick || testing || find_joystick())) {
                gp.digital_joystick = !gp.digital_joystick;
                gp.controls &= ~(arrows | SHIFT);
                arrows = 0;
                letters &= ~SHIFT;
                gp.controls |= letters;
                return 0;
            }
            if (!gp.accelerating && (key == 'P' || (key == VK_SPACE && gp.digital_joystick))) {
                pause_drive(w, !paused);
                return 0;
            }
            if (gp.replay.playing) {
                if (key == 'R' || key == VK_ESCAPE) {
                    cancel_replay(&gp, menu_event(gp.menus));
                    sync_racing_line(&gp);
                    if (paused)
                        pause_panel(true);
                    pause_drive(w, true);
                }
                return 0;
            }
            if (!paused && !gp.accelerating && key == VK_RETURN) {
                gp.controls |= PIT_REQUEST;
                return 0;
            }
            if ((key == VK_DOWN || key == 'Z') && stand_setup(w))
                return 0;
            if (!gp.accelerating && !gp.monitor_fast && (key == 'R' || key == VK_NUMPAD0)) {
                Event *event = menu_event(gp.menus);
                /* Keep the pause lettering out of the live picture. */
                if (paused)
                    pause_panel(false);
                if (key == 'R' ? begin_replay(&gp, event)
                               : paused && replay_retirement(&gp, event)) {
                    stop_sound();
                    /* The checkpoint predates the live fade deadline. */
                    memset(&fade, 0, sizeof fade);
                    paused = false;
                    pause_drive(w, false);
                } else if (paused)
                    pause_panel(true);
                return 0;
            }
            if (!paused && !gp.accelerating && key >= VK_F1 && key <= VK_F6) {
                gp.session.assists = (uint8_t)(toggle_aid(gp.menus, (unsigned)(key - VK_F1)) &
                                               gp.cockpit.available_assists);
                gp.cockpit.assists = gp.driving.frame.assists = gp.session.assists;
                return 0;
            }
            if (key == VK_ESCAPE) {
                if (!freeze_session(gp.menus))
                    return 0;
                leave_cockpit(w);
            }
            return 0;
        }
        if (gp.menus && menu_editing(gp.menus) && key != VK_ESCAPE && key != VK_RETURN)
            return 0;
        switch (key) {
        case VK_RETURN:
        case VK_SPACE:
            input(w, FIRE);
            break;
        case VK_ESCAPE:
            input(w, BACK);
            break;
        case 'A':
        case VK_UP:
            input(w, UP);
            break;
        case 'Z':
        case VK_DOWN:
            input(w, DOWN);
            break;
        case VK_OEM_COMMA:
        case VK_LEFT:
            input(w, LEFT);
            break;
        case VK_OEM_PERIOD:
        case VK_RIGHT:
            input(w, RIGHT);
            break;
        }
        return 0;
    case WM_MOUSEMOVE:
    case WM_LBUTTONDOWN: {
        if (gp.in_session)
            return 0;
        /* $7ae6c. Pointer motion alone never changes keyboard focus. */
        if (msg == WM_MOUSEMOVE && !mouse_panel)
            return 0;
        if (msg == WM_LBUTTONDOWN)
            release_mouse(w);
        if (presentation) {
            if (msg == WM_LBUTTONDOWN)
                show_presentation(w, true);
            return 0;
        }
        if (gp.intro) {
            if (msg == WM_LBUTTONDOWN)
                intro(w, true);
            return 0;
        }
        RECT r = viewport(w);
        POINT p = {GET_X_LPARAM(arg), GET_Y_LPARAM(arg)};
        if (msg == WM_MOUSEMOVE && (!(key & MK_LBUTTON) || !PtInRect(&r, p))) {
            release_mouse(w);
            return 0;
        }
        if (gp.menus && PtInRect(&r, p)) {
            int x = (p.x - r.left) * 320 / (r.right - r.left),
                y = (p.y - r.top) * 200 / (r.bottom - r.top);
            if (mouse_panel) {
                if (!menu_mouse_repeat(gp.menus, x, y))
                    release_mouse(w);
            } else if (panel_frame && menu_champion(gp.menus) && msg == WM_LBUTTONDOWN)
                input(w, FIRE);
            else if (menu_editing(gp.menus)) {
                if (msg == WM_LBUTTONDOWN) {
                    if (menu_edit_point(gp.menus, x, y))
                        input(w, FIRE);
                    else
                        refresh(w);
                }
            } else if (msg == WM_LBUTTONDOWN && setup_slider(gp.menus, x, y)) {
                /* $7aecc calls $7af14 once, on the button-down event. */
                refresh(w);
            } else if (msg == WM_LBUTTONDOWN && menu_point(gp.menus, x, y)) {
                bool repeat = menu_mouse_repeat(gp.menus, x, y);
                input(w, FIRE);
                if (repeat && panel_frame == 1 && menu_mouse_repeat(gp.menus, x, y)) {
                    SetCapture(w);
                    mouse_panel = GetCapture() == w;
                }
            }
        }
        return 0;
    }
    case WM_DESTROY:
        release_display();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcA(w, msg, key, arg);
}

/* A WM_TIMER tick alone can be a system tick late. Wait for the next
   Amiga field or for input, whichever arrives first. The window timers
   still service modal moves and resizes, and older systems. */
static HANDLE field_alarm;

LONGLONG field_deadline(LONGLONG completed, unsigned rate) {
    return epoch.QuadPart + field_ticks(completed + 1, rate);
}

static UINT_PTR next_field(LONGLONG *deadline) {
    if (panel_frame || request_step) {
        *deadline = panel_clock.due;
        return panel_timer;
    }
    if (presentation) {
        *deadline = field_deadline(frames, celebration_rate(presentation));
        return 3;
    }
    if (gp.in_session || gp.intro) {
        *deadline = field_deadline(frames, gp.in_session ? gp.refresh_rate : 50);
        return gp.in_session ? 2 : 1;
    }
    if (gp.menus && poll_clock.due) {
        *deadline = poll_clock.due;
        return MENU_STICK_TIMER;
    }
    return 0;
}

bool next_message(HWND w, MSG *msg, DWORD timeout) {
    /* Posted input takes priority over WM_PAINT and WM_TIMER. After
       servicing input, present a pending picture before its deadline
       is consumed by another field, even if more input is queued. */
    static bool serviced_input;
    if (serviced_input) {
        serviced_input = false;
        LONGLONG due = 0;
        UINT_PTR id = next_field(&due);
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        if (id && now.QuadPart >= due) {
            UpdateWindow(w);
            *msg = (MSG){.hwnd = w, .message = WM_TIMER, .wParam = id};
            return true;
        }
    }
    if (PeekMessageA(msg, NULL, 0, 0, PM_REMOVE)) {
        serviced_input = msg->message != WM_TIMER && msg->message != WM_PAINT;
        /* A window timer and the alarm may have become ready together.
           Once the field or panel advances, ignore the old tick. */
        if (msg->hwnd == w && msg->message == WM_TIMER) {
            LONGLONG due = 0;
            if (msg->wParam == next_field(&due)) {
                LARGE_INTEGER now;
                QueryPerformanceCounter(&now);
                if (now.QuadPart < due)
                    return false;
            }
        }
        return true;
    }
    LONGLONG deadline = 0;
    UINT_PTR timer = field_alarm ? next_field(&deadline) : 0;
    if (timer) {
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        LONGLONG ticks = deadline - now.QuadPart;
        if (ticks > 0) {
            LARGE_INTEGER due;
            due.QuadPart = -((ticks * 10000000 + clock_rate.QuadPart - 1) / clock_rate.QuadPart);
            if (!SetWaitableTimer(field_alarm, &due, 0, NULL, NULL, FALSE))
                timer = 0;
            else if (MsgWaitForMultipleObjectsEx(1, &field_alarm, timeout, QS_ALLINPUT,
                                                 MWMO_INPUTAVAILABLE) != WAIT_OBJECT_0)
                return false;
        }
        if (timer) {
            *msg = (MSG){.hwnd = w, .message = WM_TIMER, .wParam = timer};
            return true;
        }
    }
    MsgWaitForMultipleObjectsEx(0, NULL, timeout, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
    return false;
}


/* Open centred on the monitor at half its working height, in the 4:3
   shape of the picture. The frame is measured at the window's own DPI. */
static void place_window(HWND w) {
    MONITORINFO m = {sizeof m};
    if (!GetMonitorInfoW(MonitorFromWindow(w, MONITOR_DEFAULTTOPRIMARY), &m))
        return;
    RECT outer, client;
    GetWindowRect(w, &outer);
    GetClientRect(w, &client);
    int frame_x = outer.right - outer.left - client.right;
    int frame_y = outer.bottom - outer.top - client.bottom;
    int work_x = m.rcWork.right - m.rcWork.left, work_y = m.rcWork.bottom - m.rcWork.top;
    int height = work_y / 2, width = height * 4 / 3;
    if (width + frame_x > work_x) {
        width = work_x - frame_x;
        height = width * 3 / 4;
    }
    if (width < 320 || height < 200)
        return;
    SetWindowPos(w, NULL, m.rcWork.left + (work_x - width - frame_x) / 2,
                 m.rcWork.top + (work_y - height - frame_y) / 2, width + frame_x, height + frame_y,
                 SWP_NOZORDER | SWP_NOACTIVATE);
}

int WINAPI WinMain(HINSTANCE app, HINSTANCE prev, LPSTR cmd, int show) {
    (void)prev;
    if (!strcmp(cmd, "--test-audio"))
        return test_audio();
    live_test = !strcmp(cmd, "--test-display");
    /* --test may be followed by the patch flags, to check they load. */
    testing = live_test || !strcmp(cmd, "--test") || !strncmp(cmd, "--test ", 7);
    const char *problem = NULL;
    if (!live_test && !patches_parse(testing ? cmd + 6 : cmd, &problem)) {
        if (!testing)
            MessageBoxA(NULL, problem, title, MB_ICONERROR);
        return 4;
    }
    wchar_t path[MAX_PATH];
    DWORD n = GetModuleFileNameW(NULL, path, MAX_PATH);
    if (!n || n >= MAX_PATH || !wcsrchr(path, L'\\'))
        return 1;
    *wcsrchr(path, L'\\') = 0;
    if (!SetCurrentDirectoryW(path))
        return 2;
    /* The game files are in data, or on the floppy images in Orig. */
    if (GetFileAttributesW(L"data") == INVALID_FILE_ATTRIBUTES &&
        GetFileAttributesW(L"Orig") == INVALID_FILE_ATTRIBUTES &&
        (GetFileAttributesW(L"..\\data") != INVALID_FILE_ATTRIBUTES ||
         GetFileAttributesW(L"..\\Orig") != INVALID_FILE_ATTRIBUTES))
        SetCurrentDirectoryW(L"..");
    if (!launch(&gp)) {
        if (!testing)
            MessageBoxA(NULL, gp.error, title, MB_ICONERROR);
        return 3;
    }
    /* Let the client bitmap follow the monitor's physical pixels.
       Older versions of Windows only support a system-wide scale. */
    typedef BOOL (WINAPI *SetAwareness)(DPI_AWARENESS_CONTEXT);
    FARPROC proc = GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetProcessDpiAwarenessContext");
    SetAwareness set_awareness;
    memcpy(&set_awareness, &proc, sizeof set_awareness);
    if (!set_awareness || !set_awareness(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2))
        SetProcessDPIAware();
    WNDCLASSA wc = {0};
    wc.hInstance = app;
    wc.lpfnWndProc = window_proc;
    wc.lpszClassName = "F1GP";
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    if (!RegisterClassA(&wc))
        return 4;
    RECT r = {0, 0, 960, 720};
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    HWND w = CreateWindowA("F1GP", title, WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                           r.right - r.left, r.bottom - r.top, NULL, NULL, app, NULL);
    if (!w)
        return 5;
    QueryPerformanceFrequency(&clock_rate);
    field_alarm = CreateWaitableTimerExW(NULL, NULL, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                         SYNCHRONIZE | TIMER_MODIFY_STATE);
    int status = 0;
    if (live_test) {
        status = test_presentation(w);
        DestroyWindow(w);
    } else if (testing)
        status = window_test(w);
    else {
        place_window(w);
        start_sound();
        QueryPerformanceCounter(&epoch);
        /* The first WM_PAINT can precede the first timer message. */
        frames = 0;
        intro(w, false);
        ShowWindow(w, show);
        SetTimer(w, 1, 10, NULL);
        MSG msg;
        for (;;) {
            if (!next_message(w, &msg, INFINITE))
                continue;
            if (msg.message == WM_QUIT)
                break;
            /* Space also activates a button. Only translate it to text
               if the editor already had focus when the key arrived. */
            if (msg.message != WM_KEYDOWN || msg.wParam != VK_SPACE ||
                (request_open && request.editing) || (gp.menus && menu_editing(gp.menus)))
                TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }
        if (gp.error)
            status = 6;
    }
    if (field_alarm)
        CloseHandle(field_alarm);
    stop_sound();
    release_display();
    if (presentation)
        celebration_close(presentation);
    unload_game(&gp);
    return status;
}
