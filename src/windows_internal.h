/* Windows host state shared by windows.c, file_window.c and
   window_checks.c. None of this has an Amiga counterpart. */
#ifndef WINDOWS_INTERNAL_H
#define WINDOWS_INTERNAL_H

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <windowsx.h>
#include <commdlg.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>
#include "launcher.h"
#include "frontend/celebration.h"
#include "wave.h"

/* windows.c */
enum { MENU_STICK_TIMER = 6 };
typedef struct {
    const uint32_t *pixels;
    int width, height;
} Picture;
typedef struct {
    LONGLONG start, due;
    unsigned fields;
} MenuClock;
extern GrandPrix gp;
extern Celebration *presentation;
extern bool full, testing, paused, race_muted;
extern const char title[];
extern LARGE_INTEGER clock_rate, epoch;
extern long long frames;
extern unsigned panel_frame;
extern MenuResult grid_action;
extern bool stick_panel, mouse_panel;
extern UINT_PTR panel_timer;
extern bool live_test, request_open;
extern StickReadings pot;
extern bool setup_brake, name_key;
extern unsigned arrows, letters;
bool read_joystick(JOYINFOEX *sample);
unsigned digital_input(const JOYINFOEX *sample);
void apply_joystick_sample(const JOYINFOEX *sample);
RECT viewport(HWND w);
typedef struct {
    HDC dc;
    HBITMAP bitmap;
    HGDIOBJ previous;
    int width, height;
} Display;
extern Display display;
typedef struct {
    unsigned level[8], fields;
    uint32_t deadline;
    bool pending, active, darkening, leaving, switching, completed;
    int stand_car; /* slot + 1 at $3a6e0 */
} Fade;
extern Fade fade;
void enter_picture(void);
void darken_picture(bool leaving);
void stand_camera(int slot);
void handover_picture(unsigned phase, uint32_t elapsed);
bool palette_field(void);
void pause_picture(void);
const uint32_t *display_picture(void);
Picture window_picture(void);
void intro(HWND w, bool skip);
void stop_panel(HWND w);
extern MenuClock panel_clock, poll_clock;
LONGLONG field_ticks(LONGLONG fields, unsigned hz);
void next_panel_timer(void);
unsigned menu_wait(MenuClock *timer, LONGLONG now, unsigned fields, unsigned hz);
void set_menu_poll(HWND w, bool editing);
bool arm_panel(HWND w, unsigned fields);
void refresh(HWND w);
extern bool resume_after_setup;
bool brake_at_stand(HWND w);
void show_session_menu(HWND w);
void show_presentation(HWND w, bool skip);
const char *native_request(HWND w);
const char *transfer_path(const wchar_t *path);
unsigned editor_key(WPARAM key);
void pause_drive(HWND w, bool pause);
void input(HWND w, MenuInput key);
void menu_sample(HWND w, const JOYINFOEX *sample);
bool repeat_panel(HWND w, const JOYINFOEX *sample);
LONGLONG field_deadline(LONGLONG completed, unsigned rate);
bool next_message(HWND w, MSG *msg, DWORD timeout);

/* file_window.c */
extern FileRequester request;
extern uint32_t request_background[320 * 200];
extern unsigned request_step;
extern bool request_caller_panel;
extern bool request_held;
extern bool request_edited;
void finish_request_transition(HWND w);
bool request_transition_message(HWND w, UINT msg, WPARAM key);
bool request_directory(HWND w, const char *name);
void open_requester(HWND w, bool interrupted);
void close_requester(HWND w);
bool requester_message(HWND w, UINT message, WPARAM key, LPARAM arg);

/* window_checks.c */
int test_presentation(HWND w);
int window_test(HWND w);
int test_audio(void);

#endif
