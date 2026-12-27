#include "windows_internal.h"

/* Windows host checks, included by windows.c. */
static void mouse_at(HWND w, UINT msg, int x, int y) {
    RECT r = viewport(w);
    x = r.left + MulDiv(x, r.right - r.left, 320);
    y = r.top + MulDiv(y, r.bottom - r.top, 200);
    SendMessage(w, msg, msg == WM_LBUTTONUP ? 0 : MK_LBUTTON, MAKELPARAM(x, y));
}

static void click_menu(HWND w, int x, int y) {
    mouse_at(w, WM_LBUTTONDOWN, x, y);
    mouse_at(w, WM_LBUTTONUP, x, y);
}

static bool painted(HWND w);
static bool pump_frames(HWND w, UINT_PTR timer, unsigned count);

/* Exercise the same edits, directory scan and transfer as the live window.
   Keep the test file out of the player's save directory. */
static bool test_requester(HWND w) {
    Menus *original = gp.menus;
    gp.menus = open_menus("data");
    if (!gp.menus) {
        gp.menus = original;
        return false;
    }
    char folder[100], path[128];
    snprintf(folder, sizeof folder, "request-test-%lu-%llu", GetCurrentProcessId(), GetTickCount64());
    snprintf(path, sizeof path, "%s\\Drivers", folder);
    bool created = CreateDirectoryA(folder, NULL) != 0;
    bool ok = created;
    if (ok) {
        strcpy(request.path, folder);
        refresh(w);
        click_menu(w, 200, 108);
        click_menu(w, 150, 126);
        click_menu(w, 100, 58);
        refresh(w);
        click_menu(w, 100, 115);
        ok = request_open && saving_file(gp.menus) && file_group(gp.menus) == NAMES && painted(w);
        mouse_at(w, WM_MOUSEMOVE, 210, 120);
        ok = ok && request.focus == 16 && request_step == 1 && request_caller_panel &&
             pump_frames(w, panel_timer, 8) && request_step == 9 &&
             !memcmp(gp.pixels, request_background, sizeof gp.pixels) &&
             pump_frames(w, panel_timer, 11) && !request_step;
        mouse_at(w, WM_MOUSEMOVE, 210, 120);
        ok = ok && request.focus == 16 && painted(w);
    }
    if (ok) {
        /* $7c1fc. OK with an empty name returns without writing. */
        click_menu(w, 190, 140);
        ok = !request_open && request_step && GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES;
        click_menu(w, 100, 115);
        ok = ok && request_open && !request.name[0];
        finish_request_transition(w);
    }
    if (ok) {
        /* $7c4ee. Parent is held for a poll. A directory added after
           the scan appears only when navigating, not when filtering. */
        char child[128];
        snprintf(child, sizeof child, "%s\\Child", folder);
        bool made = CreateDirectoryA(child, NULL) != 0;
        if (made) {
            click_menu(w, 265, 160);
            ok = request.filter && !request.count;
            click_menu(w, 265, 176);
            ok = ok && !request.filter && !request.count;
            strcat(child, "\\");
            ok = ok && request_directory(w, child);
            click_menu(w, 200, 55);
            ok = ok && request.pressed && request.count == 1 &&
                 !strcmp(request.entries[0].name, "Child") && painted(w);
            SendMessage(w, WM_TIMER, MENU_STICK_TIMER, 0);
            ok = ok && !request.pressed && painted(w);
            child[strlen(child) - 1] = 0;
            if (!RemoveDirectoryA(child))
                ok = false;
        } else
            ok = false;
        ok = ok && request_directory(w, folder);
    }
    if (ok) {
        /* $7ae5c, $7c3d8. Hold Next for two pages, leave its box,
           then return without pressing it again. */
        request.count = 37;
        mouse_at(w, WM_LBUTTONDOWN, 190, 175);
        ok = request_held && request.pressed && request.page == 1 && painted(w);
        SendMessage(w, WM_TIMER, MENU_STICK_TIMER, 0);
        ok = ok && request.page == 2 && request.pressed && painted(w);
        mouse_at(w, WM_MOUSEMOVE, 190, 160);
        mouse_at(w, WM_MOUSEMOVE, 190, 175);
        SendMessage(w, WM_TIMER, MENU_STICK_TIMER, 0);
        ok = ok && request.page == 2 && !request_held && !request.pressed && painted(w);
        mouse_at(w, WM_LBUTTONUP, 190, 175);
        mouse_at(w, WM_LBUTTONDOWN, 190, 160);
        SendMessage(w, WM_TIMER, MENU_STICK_TIMER, 0);
        SendMessage(w, WM_TIMER, MENU_STICK_TIMER, 0);
        ok = ok && !request.page && !request.pressed && !request_held;
        mouse_at(w, WM_LBUTTONUP, 190, 160);
        request.count = 0;
    }
    if (ok) {
        click_menu(w, 210, 120);
        for (const char *c = "Drvers"; *c; ++c)
            SendMessage(w, WM_CHAR, *c, 0);
        click_menu(w, 192, 120);
        ok = ok && request.cursor == 2 && request.editing;
        static uint32_t before[320 * 200];
        memcpy(before, gp.pixels, sizeof before);
        for (int i = 1; i <= 16 && ok; ++i) {
            SendMessage(w, WM_TIMER, MENU_STICK_TIMER, 0);
            bool changed = memcmp(before, gp.pixels, sizeof before) != 0;
            ok = changed == (i >= 8 && i < 16) && painted(w);
        }
        SendMessage(w, WM_CHAR, 'i', 0);
        SendMessage(w, WM_KEYDOWN, VK_RETURN, 0);
        ok = ok && !request.editing && !strcmp(request.name, "Drivers") && painted(w);
        click_menu(w, 210, 120);
        ok = ok && request.cursor == 3;
        SendMessage(w, WM_KEYDOWN, VK_UP, 0);
        SendMessage(w, WM_KEYDOWN, VK_DELETE, 0);
        SendMessage(w, WM_KEYDOWN, VK_DOWN, 0);
        ok = ok && request.cursor == 6 && !strcmp(request.name, "rivers");
        SendMessage(w, WM_KEYDOWN, VK_ESCAPE, 0);
        ok = ok && !request.editing && !strcmp(request.name, "Drivers");
    }
    if (ok) {
        /* $7c172 paints OK before the first wait and $80d2e leaves the
           interval at two blanks for the close after a filename edit. */
        uint32_t released = gp.pixels[133 * 320 + 170];
        click_menu(w, 190, 140);
        WIN32_FILE_ATTRIBUTE_DATA first, after;
        ok = !request_open && request_edited && request_step == 1 &&
             gp.pixels[133 * 320 + 170] != released &&
             GetFileAttributesExA(path, GetFileExInfoStandard, &first) &&
             first.nFileSizeLow == 0x5cc;
        if (ok) {
            UINT_PTR stale = panel_timer;
            click_menu(w, 100, 115);
            SendMessage(w, WM_TIMER, stale, 0);
            ok = request_open && !request_edited && request_step == 1 &&
                 !strcmp(request.name, "Drivers") && panel_timer != stale && painted(w);
            click_menu(w, 40, 68);
            click_menu(w, 190, 140); /* --test-display declines replacement. */
            ok = ok && request_open && !request_step && GetFileAttributesExA(path, GetFileExInfoStandard, &after) &&
                 CompareFileTime(&first.ftLastWriteTime, &after.ftLastWriteTime) == 0;
            SendMessage(w, WM_KEYDOWN, VK_ESCAPE, 0);
            ok = ok && !request_open;
        }
    }
    if (ok) {
        click_menu(w, 100, 95);
        ok = request_open && !strcmp(request.name, "Drivers");
        click_menu(w, 265, 160);
        ok = ok && request.filter && request.count == 1 && painted(w);
        click_menu(w, 40, 68);
        ok = ok && !strcmp(request.name, "Drivers");
        click_menu(w, 190, 140);
        ok = ok && !request_open && request_step == 1 && painted(w) &&
             pump_frames(w, panel_timer, 9) && request_step == 10 &&
             !memcmp(gp.pixels, request_background, sizeof gp.pixels) &&
             pump_frames(w, panel_timer, 8) && !request_step;
    }
    if (ok) {
        /* $80890 draws one full panel with Fast Windows. $7c1f8
           still holds the pressed button and the restored page. */
        input(w, BACK);
        click_menu(w, 100, 156);
        click_menu(w, 100, 120);
        click_menu(w, 210, 136);
        input(w, BACK);
        input(w, BACK);
        click_menu(w, 100, 58);
        refresh(w);
        click_menu(w, 100, 115);
        ok = menu_options(gp.menus).fast_windows && request_open && request_step == 1 &&
             request_caller_panel && panel_clock.fields == 11 && painted(w) &&
             pump_frames(w, panel_timer, 1) && request_step == 2 &&
             !memcmp(request_background, gp.pixels, sizeof gp.pixels) &&
             pump_frames(w, panel_timer, 2) && !request_step;
        if (ok) {
            click_menu(w, 210, 120);
            SendMessage(w, WM_KEYDOWN, VK_RETURN, 0);
            click_menu(w, 270, 140);
            ok = request_edited && !request_open && request_step == 1 &&
                 panel_clock.fields == 11 && painted(w);
            SendMessage(w, WM_TIMER, panel_timer, 0);
            ok = ok && request_step == 2 && panel_clock.fields == 11 &&
                 !memcmp(request_background, gp.pixels, sizeof gp.pixels) && painted(w) &&
                 pump_frames(w, panel_timer, 2) && !request_step;
        }
    }
    if (request_open)
        close_requester(w);
    if (request_step)
        finish_request_transition(w);
    if (created) {
        DeleteFileA(path);
        RemoveDirectoryA(folder);
    }
    memset(&request, 0, sizeof request);
    close_menus(gp.menus);
    gp.menus = original;
    refresh(w);
    return ok;
}

/* Repaint at the editor's joystick rate. A refresh which resets
   the blink timer would leave the cursor stuck at its first ink. */
static bool editor_blinks(HWND w) {
    static uint32_t before[320 * 200];
    memcpy(before, gp.pixels, sizeof before);
    if (!live_test) {
        for (int i = 0; i < 8; ++i)
            SendMessage(w, WM_TIMER, MENU_STICK_TIMER, 0);
        return memcmp(before, gp.pixels, sizeof before) != 0;
    }
    unsigned blinks = 0, polls = 0;
    ULONGLONG limit = GetTickCount64() + 3000;
    while (blinks < 2 && GetTickCount64() < limit) {
        MSG msg;
        if (!next_message(w, &msg, 50))
            continue;
        DispatchMessage(&msg);
        if (msg.message != WM_TIMER)
            continue;
        if (msg.wParam == MENU_STICK_TIMER) {
            ++polls;
            refresh(w);
            blinks = polls / 8;
            bool changed = memcmp(before, gp.pixels, sizeof before) != 0;
            if (changed != (blinks == 1))
                return false;
        }
        if (!painted(w))
            return false;
    }
    return blinks == 2 && polls == 16;
}

static bool test_editor(HWND w) {
    Menus *original = gp.menus;
    gp.menus = open_menus("data");
    if (!gp.menus) {
        gp.menus = original;
        return false;
    }
    SendMessage(w, WM_KEYDOWN, VK_RIGHT, 0);
    SendMessage(w, WM_KEYDOWN, VK_RETURN, 0);
    for (int i = 0; i < 24 && panel_frame; ++i)
        SendMessage(w, WM_TIMER, panel_timer, 0);
    SendMessage(w, WM_KEYDOWN, VK_DOWN, 0);
    SendMessage(w, WM_KEYDOWN, VK_RETURN, 0);
    click_menu(w, 100, 36);
    click_menu(w, 25, 40);
    click_menu(w, 70, 60);
    bool ok = menu_editing(gp.menus);
    if (ok) {
        ok = editor_blinks(w);
        SendMessage(w, WM_KEYDOWN, VK_HOME, 0);
        JOYINFOEX sample = {0};
        sample.dwXpos = 65535;
        sample.dwYpos = 32768;
        menu_sample(w, &sample);
        menu_sample(w, &sample);
        sample.dwXpos = 0;
        menu_sample(w, &sample);
        SendMessage(w, WM_KEYDOWN, VK_DELETE, 0);
        SendMessage(w, WM_CHAR, 'X', 0);
        sample.dwXpos = 32768;
        sample.dwButtons = JOY_BUTTON1;
        menu_sample(w, &sample);
        menu_sample(w, &sample);
        menu_sample(w, NULL);
        const Drivers *drivers = menu_drivers(gp.menus);
        ok = ok && !menu_editing(gp.menus) && !strcmp((const char *)drivers->name[0], "CXrlos Sanchez");
    }
    close_menus(gp.menus);
    gp.menus = original;
    refresh(w);
    return ok;
}

/* Exercise the same GDI draw path as WM_PAINT on a hidden window.
   Check every source pixel at its scaled centre and every margin pixel. */
static bool check_display(HWND w, int width, int height, bool live) {
    RECT client;
    GetClientRect(w, &client);
    if (client.right != width || client.bottom != height)
        return false;
    RECT r = viewport(w);
    BITMAPINFO info = {0};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    uint32_t *capture = NULL;
    HDC dc = CreateCompatibleDC(NULL);
    HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, (void **)&capture, NULL, 0);
    HGDIOBJ old = dc && bitmap ? SelectObject(dc, bitmap) : NULL;
    bool ok = old != NULL;
    if (ok) {
        memset(capture, 0xff, (size_t)width * height * sizeof *capture);
        if (live) {
            HDC client_dc = GetDC(w);
            ok = client_dc && BitBlt(dc, 0, 0, width, height, client_dc, 0, 0, SRCCOPY);
            if (client_dc)
                ReleaseDC(w, client_dc);
        } else
            SendMessage(w, WM_PRINTCLIENT, (WPARAM)dc, PRF_CLIENT);
        GdiFlush();
        for (int y = 0; y < height && ok; ++y)
            for (int x = 0; x < width; ++x)
                if ((x < r.left || x >= r.right || y < r.top || y >= r.bottom) &&
                    (capture[y * width + x] & 0xffffff))
                    ok = false;
        Picture expected = window_picture();
        for (int y = 0; y < expected.height && ok; ++y) {
            int row = r.top + (2 * y + 1) * (r.bottom - r.top) / (2 * expected.height);
            for (int x = 0; x < expected.width; ++x) {
                int col = r.left + (2 * x + 1) * (r.right - r.left) / (2 * expected.width);
                if ((capture[row * width + col] ^ expected.pixels[y * expected.width + x]) & 0xffffff)
                    ok = false;
            }
        }
        SelectObject(dc, old);
    }
    if (bitmap)
        DeleteObject(bitmap);
    if (dc)
        DeleteDC(dc);
    return ok;
}

static bool test_display(HWND w, int width, int height) {
    RECT size = {0, 0, width, height};
    AdjustWindowRect(&size, WS_OVERLAPPEDWINDOW, FALSE);
    return MoveWindow(w, 0, 0, size.right - size.left, size.bottom - size.top, FALSE) &&
           check_display(w, width, height, false);
}

/* Check the actual redirected client surface after WM_PAINT, without
   taking focus or reading the desktop. Requires a composited session. */
static bool painted(HWND w) {
    RECT client;
    GetClientRect(w, &client);
    return UpdateWindow(w) && check_display(w, client.right, client.bottom, true);
}

static bool pump_frames(HWND w, UINT_PTR timer, unsigned count) {
    /* Panel tests use the actual timer installed by schedule_panel. */
    if (timer == 2 && !SetTimer(w, timer, 10, NULL))
        return false;
    bool exiting = timer == 2 && fade.leaving;
    bool brightening = timer == 2 && paused && fade.active;
    ULONGLONG limit = GetTickCount64() + 10000;
    while (count && GetTickCount64() < limit) {
        MSG msg;
        if (!next_message(w, &msg, 50))
            continue;
        DispatchMessage(&msg);
        if (msg.message == WM_TIMER && msg.wParam == timer) {
            if (!painted(w))
                break;
            if ((exiting && !gp.in_session) || (brightening && !fade.active))
                count = 0;
            else
                --count;
        }
    }
    KillTimer(w, timer);
    return count == 0;
}

/* $7ac68 releases a momentary button on the next display pass.
   Hold button one across two presses, with no intervening neutral. */
static bool test_option_paints(HWND w) {
    Menus *original = gp.menus;
    gp.menus = open_menus("data");
    if (!gp.menus) {
        gp.menus = original;
        return false;
    }
    refresh(w);
    const MenuInput keys[] = {RIGHT, FIRE, DOWN, FIRE};
    for (unsigned i = 0; i < sizeof keys / sizeof *keys; ++i)
        input(w, keys[i]);
    refresh(w);
    click_menu(w, 100, 156);
    refresh(w);
    click_menu(w, 100, 101);
    refresh(w);
    bool ok = menu_options(gp.menus).practice_minutes == 5 && menu_point(gp.menus, 295, 36);
    JOYINFOEX sample = {0};
    sample.dwXpos = sample.dwYpos = 32768;
    sample.dwButtons = JOY_BUTTON1;
    static uint32_t pressed[320 * 200];
    menu_sample(w, &sample);
    ok = ok && menu_options(gp.menus).practice_minutes == 6 && stick_panel && painted(w);
    UINT_PTR previous = panel_timer;
    ok = ok && repeat_panel(w, &sample) && panel_timer != previous && stick_panel;
    SendMessage(w, WM_TIMER, previous, 0);
    memcpy(pressed, gp.pixels, sizeof pressed);
    ok = ok && menu_options(gp.menus).practice_minutes == 7 && panel_frame == 1 &&
         painted(w) && pump_frames(w, panel_timer, 1) && !panel_frame &&
         memcmp(pressed, gp.pixels, sizeof pressed) != 0;
    menu_sample(w, NULL);

    /* $7ae6c. Move within the same button, then off it and back again.
       Neither crossing a slider nor losing capture should reactivate it. */
    mouse_at(w, WM_LBUTTONDOWN, 295, 36);
    ok = ok && mouse_panel && painted(w) && menu_options(gp.menus).practice_minutes == 8;
    mouse_at(w, WM_MOUSEMOVE, 299, 36);
    previous = panel_timer;
    SendMessage(w, WM_TIMER, previous, 0);
    ok = ok && mouse_panel && panel_timer != previous && painted(w) &&
         menu_options(gp.menus).practice_minutes == 9;
    memcpy(pressed, gp.pixels, sizeof pressed);
    mouse_at(w, WM_MOUSEMOVE, 248, 36);
    mouse_at(w, WM_MOUSEMOVE, 295, 36);
    SendMessage(w, WM_TIMER, panel_timer, 0);
    ok = ok && !mouse_panel && !panel_frame && painted(w) &&
         menu_options(gp.menus).practice_minutes == 9 && memcmp(pressed, gp.pixels, sizeof pressed);
    mouse_at(w, WM_LBUTTONUP, 295, 36);
    click_menu(w, 200, 36);
    SendMessage(w, WM_TIMER, panel_timer, 0);
    ok = ok && !mouse_panel && !panel_frame && menu_options(gp.menus).practice_minutes == 8;
    mouse_at(w, WM_LBUTTONDOWN, 200, 36);
    SendMessage(w, WM_CANCELMODE, 0, 0);
    SendMessage(w, WM_TIMER, panel_timer, 0);
    ok = ok && !mouse_panel && !panel_frame && menu_options(gp.menus).practice_minutes == 7;
    /* $7ae6c. After a slider click, motion cannot write to the same
       slider or cross into another setting with the button held. */
    mouse_at(w, WM_LBUTTONDOWN, 248, 36);
    ok = ok && menu_options(gp.menus).practice_minutes == 60 && painted(w);
    memcpy(pressed, gp.pixels, sizeof pressed);
    mouse_at(w, WM_MOUSEMOVE, 210, 36);
    mouse_at(w, WM_MOUSEMOVE, 248, 56);
    mouse_at(w, WM_MOUSEMOVE, 248, 76);
    mouse_at(w, WM_LBUTTONUP, 248, 76);
    ok = ok && !memcmp(pressed, gp.pixels, sizeof pressed) && painted(w) &&
         menu_options(gp.menus).practice_minutes == 60 &&
         menu_options(gp.menus).qualifying_minutes == 15 &&
         menu_options(gp.menus).distance_percent == 10;
    close_menus(gp.menus);
    gp.menus = original;
    refresh(w);
    return ok;
}

static bool test_map_paints(HWND w) {
    Menus *original = gp.menus;
    gp.menus = open_menus("data");
    if (!gp.menus) {
        gp.menus = original;
        return false;
    }
    refresh(w);
    click_menu(w, 200, 108);
    click_menu(w, 150, 126);
    click_menu(w, 110, 116);
    refresh(w);
    click_menu(w, 80, 48);
    /* Interrupt the first opening. A stale tick from Phoenix must not
       advance the next animation or redraw the old circuit. */
    bool ok = panel_frame != 0;
    UINT_PTR stale = panel_timer;
    click_menu(w, 124, 166);
    ok = ok && selected_circuit(gp.menus) == 2 && !panel_frame && painted(w);
    click_menu(w, 30, 166);
    SendMessage(w, WM_TIMER, stale, 0);
    /* Close both panels, fade out and in, then expand the Phoenix
       title and controls. Read all 18 + 32 + 8 frames. */
    ok = ok && selected_circuit(gp.menus) == 1 && panel_frame == 1 && painted(w) &&
         pump_frames(w, panel_timer, 58) && !panel_frame;
    if (ok) {
        click_menu(w, 80, 150);
        ok = panel_frame == 1 && painted(w) && pump_frames(w, panel_timer, 9) && !panel_frame;
        SendMessage(w, WM_KEYDOWN, VK_ESCAPE, 0);
        ok = ok && panel_frame == 1 && painted(w) && pump_frames(w, panel_timer, 9) && !panel_frame;
    }
    close_menus(gp.menus);
    gp.menus = original;
    refresh(w);
    return ok && painted(w);
}

/* Hash the same 16 colours at each of the 16 steps sampled from
   $4992e by tests/amiga/instruments.py. Called after the last paint. */
static bool check_palette(void) {
    gp.in_session = true;
    memcpy(gp.pixels, gp.cockpit.colour, 16 * sizeof gp.pixels[0]);
    memset(&fade, 0, sizeof fade);
    fade.active = true;
    uint32_t checksum = 2166136261u;
    for (int i = 0; i < 16; ++i) {
        if (i == 8) {
            darken_picture(false);
            fade.fields = 0;
        }
        if (!palette_field() || fade.active != ((i & 7) != 7) || palette_field())
            return false;
        const uint32_t *picture = display_picture();
        for (int j = 0; j < 16; ++j)
            checksum = (checksum ^ picture[j]) * 16777619u;
    }
    gp.in_session = false;
    return checksum == 0x57066f58 && !memcmp(gp.pixels, gp.cockpit.colour, 16 * sizeof gp.pixels[0]);
}

/* $3b720 and $3b8f6 use the same palette logic. Compare all 16
   colours on each field, including the ones which don't advance. */
static bool check_paused_palette(void) {
    uint32_t checksum = 2166136261u;
    gp.in_session = true;
    memcpy(gp.pixels, gp.cockpit.colour, 16 * sizeof gp.pixels[0]);
    for (int pass = 0; pass < 4; ++pass) {
        bool darkening = (pass & 1) != 0;
        memset(&fade, 0, sizeof fade);
        fade.active = true;
        for (int i = 0; i < (darkening ? 15 : 5); ++i)
            palette_field();
        if (darkening) {
            darken_picture(false);
            for (int i = 0; i < 6; ++i)
                palette_field();
        }
        pause_picture();
        for (int i = 0; i < 12; ++i) {
            palette_field();
            const uint32_t *picture = display_picture();
            for (int j = 0; j < 16; ++j)
                checksum = (checksum ^ picture[j]) * 16777619u;
        }
        if (fade.active || fade.switching != darkening || fade.level[7] != 7)
            return false;
    }
    gp.in_session = false;
    return checksum == 0x3ecc9595;
}

/* $3bf2c. Exercise the strict four-second boundary and the field
   between completing the fade and the next camera selection. */
static bool check_stand_change(void) {
    int slot = viewed_driver(&gp);
    SessionCar *v = &gp.session.cars[slot];
    int next = (slot + STARTERS - 1) % STARTERS;
    for (int i = 0; i < STARTERS; ++i)
        gp.session.car_order[i] = (uint8_t)i;
    gp.session.cars[next].car.status = 0;
    gp.session.cars[next].car.flags_bc = 0;
    gp.session.cars[next].car.engine = 0;
    gp.in_session = true;
    gp.pixels[0] = 0xffffff;
    memset(&fade, 0, sizeof fade);
    fade.stand_car = slot + 1;
    v->release_time = gp.session.elapsed + 4000;
    stand_camera(slot);
    if (fade.switching)
        return false;
    ++gp.session.elapsed;
    stand_camera(slot);
    if (!fade.switching || !fade.active || fade.leaving)
        return false;
    for (int i = 0; i < 15; ++i)
        palette_field();
    if (fade.active || display_picture()[0] || viewed_driver(&gp) != slot)
        return false;
    stand_camera(slot);
    if (!fade.pending || display_picture()[0] || viewed_driver(&gp) != slot || !gp.stand_advance)
        return false;
    dispatch_views(&gp, gp.session.elapsed, false, false);
    if (gp.stand_advance || viewed_driver(&gp) != next)
        return false;
    gp.ticks_left = 1;
    ++gp.session.elapsed;
    palette_field();
    gp.session.elapsed += 249;
    palette_field();
    if (display_picture()[0])
        return false;
    ++gp.session.elapsed;
    for (int i = 0; i < 16; ++i)
        palette_field();
    gp.in_session = false;
    return !fade.active && !fade.pending && fade.level[7] == 7;
}

/* A background erase can be delivered separately from WM_PAINT.
   Check the exposed part of the previous image before the new paint. */
static bool expose_picture(HWND w, int width, int height) {
    RECT strip = {width / 3, 0, width * 2 / 3, height};
    return RedrawWindow(w, &strip, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_ERASENOW) &&
           check_display(w, width, height, true) && painted(w);
}

/* SetWindowPos can return to the compositor before a queued WM_PAINT.
   Inspect the surface immediately, without UpdateWindow or a message pump. */
static bool resize_picture(HWND w, int x) {
    static const int sizes[][2] = {{641, 599}, {987, 503}, {720, 540}, {800, 480}};
    for (int i = 0; i < 4; ++i) {
        int width = sizes[i][0], height = sizes[i][1];
        if (!SetWindowPos(w, NULL, x, 0, width, height, SWP_NOACTIVATE | SWP_NOZORDER) ||
            !check_display(w, width, height, true) || !expose_picture(w, width, height))
            return false;
    }
    return true;
}

/* Windows need not send WM_SIZE when the dimensions are unchanged.
   Move, hide and reshow with a new picture waiting for its first paint. */
static int check_window_change(HWND w, int x) {
    gp.pixels[0] ^= 0xffffff;
    InvalidateRect(w, NULL, FALSE);
    if (!SetWindowPos(w, NULL, x + 8, 0, 800, 480, SWP_NOACTIVATE | SWP_NOZORDER) ||
        !check_display(w, 800, 480, true))
        return 115;
    ShowWindow(w, SW_HIDE);
    gp.pixels[0] ^= 0xffffff;
    InvalidateRect(w, NULL, FALSE);
    ShowWindow(w, SW_SHOWNOACTIVATE);
    if (!check_display(w, 800, 480, true))
        return 116;
    RECT suggested = {x, 0, x + 1000, 600};
    SendMessage(w, WM_DPICHANGED, MAKELONG(120, 120), (LPARAM)&suggested);
    if (!check_display(w, 1000, 600, true))
        return 117;
    suggested.right = x + 800;
    suggested.bottom = 480;
    SendMessage(w, WM_DPICHANGED, MAKELONG(96, 96), (LPARAM)&suggested);
    return check_display(w, 800, 480, true) ? 0 : 118;
}

/* WM_PRINTCLIENT may arrive with a monochrome destination while a
   resize or a display change invalidates the cached client bitmap. */
static bool check_print_client(HWND w) {
    HDC dc = CreateCompatibleDC(NULL);
    if (!dc)
        return false;
    /* A frame was queued just before Windows replaced the display.
       Read the new surface before dispatching another paint message. */
    RECT client;
    GetClientRect(w, &client);
    gp.pixels[0] ^= 0xffffff;
    InvalidateRect(w, NULL, FALSE);
    SendMessage(w, WM_DISPLAYCHANGE, 32, 0);
    bool current_frame = check_display(w, client.right, client.bottom, true);
    gp.pixels[0] ^= 0xffffff;
    InvalidateRect(w, NULL, FALSE);
    HDC surface = display.dc;
    SetStretchBltMode(dc, BLACKONWHITE);
    SendMessage(w, WM_PRINTCLIENT, (WPARAM)dc, PRF_CLIENT);
    bool ok = current_frame && GetStretchBltMode(dc) == BLACKONWHITE && display.dc == surface;
    DeleteDC(dc);
    return ok && painted(w);
}

/* Check the surface before the first queued paint at each mode change. */
static bool check_fullscreen(HWND w, int x) {
    MONITORINFO monitor = {sizeof monitor};
    if (!GetMonitorInfo(MonitorFromWindow(w, MONITOR_DEFAULTTONEAREST), &monitor))
        return false;
    RECT r = monitor.rcMonitor;
    int width = r.right - r.left, height = r.bottom - r.top;
    LONG_PTR style = GetWindowLongPtr(w, GWL_STYLE);
    SendMessage(w, WM_KEYDOWN, VK_F11, 0);
    SendMessage(w, WM_KEYDOWN, VK_F11, 1L << 30);
    SendMessage(w, WM_KEYUP, VK_F11, 0);
    RECT scaled = {r.left, r.top, r.left + width / 2, r.top + height / 2};
    SendMessage(w, WM_DPICHANGED, MAKELONG(144, 144), (LPARAM)&scaled);
    if (!full || !check_display(w, width, height, true))
        return false;
    if (!SetWindowPos(w, NULL, 0, 0, 641, 599, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE))
        return false;
    SendMessage(w, WM_DISPLAYCHANGE, 32, MAKELPARAM(width, height));
    RECT bounds;
    if (!GetWindowRect(w, &bounds) || !EqualRect(&bounds, &r) ||
        !check_display(w, width, height, true))
        return false;
    SendMessage(w, WM_KEYDOWN, VK_F11, 0);
    SendMessage(w, WM_KEYUP, VK_F11, 0);
    return !full && GetWindowLongPtr(w, GWL_STYLE) == style &&
           check_display(w, 800, 480, true) &&
           SetWindowPos(w, NULL, x, 0, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

/* Load the original short end-of-season format, with player 5 first.
   Dismissing the background hold must still display the winner. */
static bool test_champion(HWND w) {
    Menus *original = gp.menus;
    Menus *m = open_menus("data");
    if (!m)
        return false;
    gp.menus = m;
    const int path[][2] = {{200, 108}, {150, 126}, {100, 58}, {100, 39}};
    bool ok = true;
    for (int i = 0; i < 4 && ok; ++i)
        ok = menu_point(m, path[i][0], path[i][1]) &&
             menu_input(m, FIRE) == (i == 3 ? FILE_ACTION : MENU_ACTIVE);
    size_t size;
    uint8_t data[0xdee];
    memcpy(data, menu_program(m, &size) + 0x74038, sizeof data);
    data[1] = 4;
    data[7] = 16;
    data[0x39] = 1;
    data[0x342 + 4 * 16 + 1] = 1;
    data[0x7fe + 4] = 133;
    FILE *file = tmpfile();
    ok = ok && file && transfer_data(file, true, SEASON_GAME, NULL, data);
    if (ok) {
        /* $e98..$791f2. A short save changes the destination while the
           requester is visible. No frame may reopen the old menu. */
        open_requester(w, true);
        finish_request_transition(w);
        rewind(file);
        ok = menu_transfer(m, file);
        close_requester(w);
        UINT_PTR timer = panel_timer;
        for (int i = 1; ok && i <= 50; ++i) {
            SendMessage(w, WM_TIMER, timer, 0);
            ok = painted(w);
            if (i == 9)
                ok = ok && !memcmp(gp.pixels, request_background, sizeof gp.pixels);
            if (i == 25) {
                ok = ok && request_caller_panel && request_step == 16;
                for (int p = 0; p < 320 * 200 && ok; ++p)
                    ok = gp.pixels[p] == 0;
            }
        }
        ok = ok && !request_step && menu_point(m, 120, 178) &&
             menu_input(m, FIRE) == MENU_ACTIVE && menu_champion(m);
    }
    if (file)
        fclose(file);
    if (ok) {
        take_celebration(m);
        show_session_menu(w);
        UINT_PTR timer = panel_timer;
        for (int i = 1; i < 32; ++i)
            SendMessage(w, WM_TIMER, timer, 0);
        ok = panel_frame == 32 && menu_panel_delay(m, panel_frame) == 5020 && painted(w);
        click_menu(w, 160, 74);
        SendMessage(w, WM_TIMER, timer, 0);
        ok = ok && menu_champion(m) && !panel_frame && painted(w);
        /* $897d6 accepts only the OK rectangle once the text is up. */
        click_menu(w, 160, 74);
        ok = ok && menu_champion(m) && !panel_frame;
        click_menu(w, 160, 192);
        ok = ok && !menu_champion(m) && panel_frame && painted(w);
    }
    stop_panel(w);
    gp.menus = original;
    close_menus(m);
    refresh(w);
    return ok;
}

static bool choose_english(HWND w) {
    SendMessage(w, WM_KEYDOWN, VK_RIGHT, 0);
    SendMessage(w, WM_KEYDOWN, VK_DOWN, 0);
    SendMessage(w, WM_KEYDOWN, VK_RETURN, 0);
    for (int i = 0; i < 64 && panel_frame; ++i) {
        if (live_test && !painted(w))
            return false;
        SendMessage(w, WM_TIMER, panel_timer, 0);
    }
    return !panel_frame && driver_selected(menu_drivers(gp.menus), 2, 0);
}

/* Run both waits in $3c918 across the driver switch. Hold the old
   picture at black until the first eligible field of the new cockpit. */
static bool check_driver_fades(void) {
    gp.in_session = true;
    size_t size;
    const uint8_t *program = menu_program(gp.menus, &size);
    memcpy(gp.pixels, gp.cockpit.colour, 16 * sizeof gp.pixels[0]);
    for (int race = 0; race <= 1; ++race) {
        memset(&fade, 0, sizeof fade);
        /* $2cc62 counts only active interrupts. The initial fade
           completes on field 15, leaving the next update on an even field. */
        fade.active = true;
        for (int field = 0; field < 16; ++field)
            palette_field();
        if (fade.fields != 15)
            return false;
        gp.session.phase = race ? 3 : 1;
        gp.turns.phase = 0;
        gp.session.elapsed = 2000;
        handover_picture(0, gp.session.elapsed);
        if (fade.active || fade.pending)
            return false;
        gp.turns.phase = race ? 5 : 2;
        handover_picture(gp.turns.phase - 1, gp.session.elapsed);
        if (!fade.active || !fade.darkening || !fade.pending || fade.switching)
            return false;
        uint32_t checksum = 2166136261u;
        unsigned schedule = race ? 0x128e : 0x1296;
        for (unsigned frame = 1; frame <= 14; ++frame) {
            gp.session.elapsed = 2000 + frame * 125;
            gp.ticks_left = circuit_word(program + schedule + 2 * ((frame - 1) & 3));
            while (gp.ticks_left) {
                palette_field();
                const uint32_t *picture = display_picture();
                for (int j = 0; j < 16; ++j)
                    checksum = (checksum ^ picture[j]) * 16777619u;
                --gp.ticks_left;
            }
        }
        if (fade.active || fade.pending || checksum != (race ? 0x5ccd2f65u : 0x917201c9u))
            return false;
    }
    gp.in_session = false;
    return true;
}

/* Finish at a Grand Prix start. Real panel ticks must leave the
   camera and race clock alone while the grid fades out. */
static bool check_grid_start(HWND w) {
    Menus *m = open_menus("data");
    if (!m)
        return false;
    close_menus(gp.menus);
    gp.menus = m;
    refresh(w);
    click_menu(w, 200, 108);
    click_menu(w, 150, 126);
    click_menu(w, 110, 116);
    click_menu(w, 80, 48);
    input(w, FIRE);
    /* $598..$5c8. Run qualifying with Accelerated Time. The first
       grid returns to Grand Prix, the second starts the race. */
    input(w, DOWN);
    input(w, FIRE);
    if (!gp.in_session || gp.session.phase != 1)
        return false;
    SendMessage(w, WM_KEYDOWN, VK_ESCAPE, 0);
    if (!fade.leaving || !pump_frames(w, 2, 100) || gp.in_session)
        return false;
    input(w, DOWN);
    input(w, FIRE);
    if (!gp.accelerating || !gp.in_session)
        return false;
    for (int i = 0; i < 400 && gp.in_session; ++i) {
        epoch.QuadPart -= field_ticks(1, gp.refresh_rate);
        SendMessage(w, WM_TIMER, 2, 0);
    }
    if (gp.in_session || gp.accelerating || !panel_frame || !painted(w))
        return false;
    refresh(w);
    unsigned char grid[STARTERS];
    memcpy(grid, menu_event(m)->grid, sizeof grid);
    uint32_t qualifying_time = gp.session.elapsed;
    click_menu(w, 160, 193);
    UINT_PTR qualifying_timer = panel_timer;
    if (grid_action != LEAVE_GRID || !painted(w) ||
        !pump_frames(w, qualifying_timer, 16) || panel_frame != 17)
        return false;
    for (int i = 0; i < 320 * 200; ++i)
        if (gp.pixels[i])
            return false;
    SendMessage(w, WM_TIMER, qualifying_timer, 0);
    SendMessage(w, WM_TIMER, qualifying_timer, 0);
    if (grid_action != MENU_ACTIVE || !panel_frame || !painted(w) || gp.in_session ||
        gp.session.elapsed != qualifying_time || gp.session.phase != 1)
        return false;
    refresh(w);
    click_menu(w, 130, 138);
    if (memcmp(grid, menu_event(m)->grid, sizeof grid))
        return false;
    refresh(w);
    uint32_t before = gp.session.elapsed;
    click_menu(w, 160, 193);
    UINT_PTR timer = panel_timer;
    if (grid_action != BEGIN_SESSION || gp.in_session || panel_frame != 1 || !painted(w))
        return false;
    SendMessage(w, WM_KEYDOWN, VK_RETURN, 0);
    click_menu(w, 160, 193);
    SendMessage(w, WM_TIMER, 2, 0);
    if (panel_frame != 1 || !pump_frames(w, timer, 16) || panel_frame != 17 ||
        gp.in_session || gp.session.elapsed != before)
        return false;
    for (int i = 0; i < 320 * 200; ++i)
        if (gp.pixels[i])
            return false;
    SendMessage(w, WM_TIMER, timer, 0);
    SendMessage(w, WM_TIMER, timer, 0);
    return grid_action == MENU_ACTIVE && !panel_frame && gp.in_session && gp.session.phase == 3 &&
           fade.pending && painted(w) && pump_frames(w, 2, 75) && !fade.pending && !fade.active;
}

/* A full input queue used to delay the preceding paint and the next
   field until every posted message had been drained. Mark one pixel,
   then read it from the actual window before dispatching the new tick. */
static bool check_input_burst(HWND w) {
    MSG msg;
    for (int i = 0; i < 256; ++i)
        if (!PostMessage(w, WM_MOUSEMOVE, 0, MAKELPARAM(30 + i, 20)))
            return false;
    LARGE_INTEGER now, saved_epoch = epoch;
    LONGLONG saved_due = panel_clock.due;
    QueryPerformanceCounter(&now);
    if (gp.in_session)
        epoch.QuadPart = now.QuadPart - field_ticks(frames + 1, gp.refresh_rate);
    else
        panel_clock.due = now.QuadPart;
    gp.pixels[0] ^= 0xffffff;
    InvalidateRect(w, NULL, FALSE);
    bool ready = false;
    for (int i = 0; i < 8 && !ready; ++i) {
        if (!next_message(w, &msg, 0))
            continue;
        if (msg.message == WM_TIMER && msg.wParam == (gp.in_session ? 2 : panel_timer))
            ready = true;
        else
            DispatchMessage(&msg);
    }
    epoch = saved_epoch;
    panel_clock.due = saved_due;
    RECT client;
    GetClientRect(w, &client);
    bool ok = ready && check_display(w, client.right, client.bottom, true);
    while (PeekMessage(&msg, w, WM_MOUSEMOVE, WM_MOUSEMOVE, PM_REMOVE))
        DispatchMessage(&msg);
    gp.pixels[0] ^= 0xffffff;
    InvalidateRect(w, NULL, FALSE);
    return ok && painted(w);
}

/* Modal sizing loops dispatch window timers directly, without
   next_message. A pending picture must reach the window before its
   source buffer is reused by the next animation or driving tick. */
static bool check_modal_tick(HWND w) {
    RECT r = viewport(w);
    uint32_t original = gp.pixels[0];
    gp.pixels[0] = 0x13a74b;
    COLORREF expected = RGB(0x13, 0xa7, 0x4b);
    InvalidateRect(w, NULL, FALSE);
    SendMessage(w, WM_TIMER, gp.in_session ? 2 : panel_timer, 0);
    HDC dc = GetDC(w);
    COLORREF shown = GetPixel(dc, r.left, r.top);
    ReleaseDC(w, dc);
    if (gp.pixels[0] == 0x13a74b)
        gp.pixels[0] = original;
    InvalidateRect(w, NULL, FALSE);
    return shown == expected && painted(w);
}

/* Three fields are due at once. Even in the modal timer path the
   caller must be able to read back each field before the next one. */
static bool check_late_fields(HWND w, UINT_PTR timer, unsigned rate) {
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    epoch.QuadPart = now.QuadPart - field_ticks(frames + 3, rate);
    for (int i = 0; i < 3; ++i) {
        LONGLONG before = frames;
        SendMessage(w, WM_TIMER, timer, 0);
        if (frames != before + 1 || !painted(w))
            return false;
    }
    return true;
}

static bool test_deadlines(void) {
    /* Each deadline must be the earliest counter value for that field.
       In particular NTSC cannot be approximated by repeated 17 ms waits. */
    for (unsigned rate = 50; rate <= 60; rate += 10) {
        for (int i = 0; i < 600; ++i) {
            LONGLONG ticks = field_deadline(i, rate) - epoch.QuadPart;
            if (ticks * rate / clock_rate.QuadPart != i + 1 ||
                (ticks - 1) * rate / clock_rate.QuadPart != i)
                return false;
        }
    }
    return true;
}

int test_presentation(HWND w) {
    if (!test_deadlines())
        return 120;
    for (unsigned rate = 50; rate <= 60; rate += 10) {
        MenuClock timer = {0};
        LONGLONG start = clock_rate.QuadPart;
        LONGLONG now = start;
        unsigned total = 0;
        for (unsigned i = 0; i < 600; ++i) {
            unsigned fields = i % 13 == 0 ? 5 : i % 7 == 0 ? 2 : 1;
            total += fields;
            unsigned wait = menu_wait(&timer, now, fields, rate);
            LONGLONG elapsed = timer.due - start;
            if (elapsed * rate / clock_rate.QuadPart != total ||
                (elapsed - 1) * rate / clock_rate.QuadPart != total - 1 ||
                !wait || wait > 101)
                return 111;
            now = timer.due + (i % 12) * clock_rate.QuadPart / 1000;
        }
        now += clock_rate.QuadPart;
        if (menu_wait(&timer, now, 1, rate) != (1000 + rate - 1) / rate ||
            timer.due != now + field_ticks(1, rate))
            return 111;
    }
    int x = GetSystemMetrics(SM_XVIRTUALSCREEN) + GetSystemMetrics(SM_CXVIRTUALSCREEN) + 64;
    SetWindowLongPtr(w, GWL_EXSTYLE, WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED);
    /* Request a redirected surface even when the window is entirely
       outside the monitor. Zero opacity keeps the test invisible. */
    if (!SetLayeredWindowAttributes(w, 0, 0, LWA_ALPHA))
        return 60;
    SetWindowLongPtr(w, GWL_STYLE, WS_POPUP);
    if (!SetWindowPos(w, NULL, x, 0, 800, 480, SWP_NOACTIVATE | SWP_NOZORDER | SWP_FRAMECHANGED))
        return 61;
    intro(w, false);
    ShowWindow(w, SW_SHOWNOACTIVATE);
    if (!frontend_title(gp.intro) || !painted(w))
        return 121;
    if (!check_late_fields(w, 1, 50))
        return 133;
    intro(w, true);
    if (!gp.menus || !panel_frame || !painted(w) || !check_input_burst(w))
        return 128;
    if (!check_modal_tick(w))
        return 131;
    if (panel_frame != 2 || !pump_frames(w, panel_timer, 23) ||
        panel_frame || !choose_english(w) || !painted(w))
        return 62;
    if (!test_editor(w))
        return 83;
    if (!resize_picture(w, x))
        return 90;
    int change = check_window_change(w, x);
    if (change)
        return change;
    if (!check_print_client(w))
        return 94;
    if (!check_fullscreen(w, x))
        return 106;
    if (!test_requester(w))
        return 92;
    if (!test_option_paints(w))
        return 84;
    if (!test_champion(w))
        return 112;
    if (!test_map_paints(w))
        return 71;
    const int keys[] = {VK_RIGHT, VK_RETURN, VK_DOWN, VK_RETURN, VK_DOWN,
                        VK_DOWN, VK_DOWN, VK_RETURN, VK_RETURN, VK_RETURN};
    for (unsigned i = 0; i < sizeof keys / sizeof *keys; ++i) {
        SendMessage(w, WM_KEYDOWN, keys[i], 0);
        SendMessage(w, WM_KEYUP, keys[i], 0);
        if (!painted(w))
            return 63;
        if (i == 3 && (!panel_frame || !pump_frames(w, panel_timer, 48) || panel_frame))
            return 64;
    }
    if (!gp.in_session || gp.session.player < 0 || !fade.pending)
        return 65;
    SessionCar *car = &gp.session.cars[gp.session.player];
    if (!pump_frames(w, 2, 100) || car->car.shift_phase != 3 || fade.active || fade.pending)
        return 68;
    uint32_t stand_time = gp.session.elapsed;
    play_collision(&gp.sound);
    SendMessage(w, WM_KEYDOWN, VK_DOWN, 0);
    if (!gp.sound.stopped || !gp.sound.muted)
        return 113;
    for (int ch = 0; ch < 4; ++ch)
        if (gp.sound.channel[ch].sample)
            return 114;
    SendMessage(w, WM_KEYUP, VK_DOWN, 0);
    /* $89c08 spans 256 pixels, eight rectangles. */
    if (!fade.leaving || !pump_frames(w, 2, 100) || gp.in_session || !panel_frame ||
        !pump_frames(w, panel_timer, 40) || panel_frame || gp.session.elapsed != stand_time)
        return 108;
    SendMessage(w, WM_KEYDOWN, VK_ESCAPE, 0);
    SendMessage(w, WM_KEYUP, VK_ESCAPE, 0);
    if (!presentation || !painted(w) ||
        !check_late_fields(w, 3, celebration_rate(presentation)) || !pump_frames(w, 3, 9))
        return 109;
    SendMessage(w, WM_KEYDOWN, VK_RETURN, 0);
    SendMessage(w, WM_KEYUP, VK_RETURN, 0);
    if (presentation || !gp.in_session || gp.sound.muted || gp.session.elapsed != stand_time ||
        !painted(w) || !pump_frames(w, 2, 75) || fade.pending || fade.active)
        return 110;
    SendMessage(w, WM_KEYDOWN, VK_SPACE, 0);
    if (!pump_frames(w, 2, 30))
        return 69;
    SendMessage(w, WM_KEYUP, VK_SPACE, 0);
    SendMessage(w, WM_KEYDOWN, VK_UP, 0);
    for (int i = 0; i < 4; ++i) {
        if (!SetWindowPos(w, NULL, x, 0, i & 1 ? 640 : 800, i & 1 ? 600 : 480,
                          SWP_NOACTIVATE | SWP_NOZORDER) ||
            !painted(w) || !pump_frames(w, 2, 100))
            return 66;
    }
    SendMessage(w, WM_KEYUP, VK_UP, 0);
    if (car->car.speed <= 0)
        return 70;
    if (!check_input_burst(w))
        return 129;
    if (!check_modal_tick(w))
        return 132;
    if (!resize_picture(w, x))
        return 91;
    change = check_window_change(w, x);
    if (change)
        return change;
    if (!check_print_client(w))
        return 95;
    if (!check_fullscreen(w, x))
        return 107;
    SendMessage(w, WM_KEYDOWN, 'N', 0);
    if (!pump_frames(w, 2, 25))
        return 82;
    /* The caption deadline is set before $258ce adds the circuit's
       fractional clock step. Only frame_time has a fixed 125 ms step. */
    unsigned step = gp.session.elapsed_step;
    unsigned elapsed = (step + (uint16_t)(gp.session.fraction - step)) >> 16;
    if (gp.turns.view_until != gp.session.elapsed - elapsed + 2000)
        return 82;
    SendMessage(w, WM_KEYUP, 'N', 0);
    uint32_t until = gp.turns.view_until;
    if (!pump_frames(w, 2, 25) || gp.turns.view_until != until)
        return 83;
    /* A replay requested during resume restores an older session clock. */
    enter_picture();
    SendMessage(w, WM_KEYDOWN, 'R', 0);
    if (!gp.replay.playing || fade.pending || fade.active)
        return 87;
    /* Pause both a replay and a live session part way through the fade.
       The redirected window should brighten without consuming any input. */
    for (int replay = 1; replay >= 0; --replay) {
        if (!replay)
            SendMessage(w, WM_KEYDOWN, 'P', 0);
        uint32_t paused_time = gp.session.elapsed;
        unsigned remaining = gp.replay.remaining;
        enter_picture();
        fade.pending = false;
        fade.active = true;
        fade.deadline = 0;
        for (int field = 0; field < 5; ++field)
            palette_field();
        gp.sound.stopped = gp.sound.winding_down = false;
        play_collision(&gp.sound);
        uint8_t pitch_seed[5];
        memcpy(pitch_seed, gp.sound.random, sizeof pitch_seed);
        SendMessage(w, WM_KEYDOWN, 'P', 0);
        for (int ch = 0; ch < 4; ++ch)
            if (gp.sound.channel[ch].sample)
                return 102;
        if (!paused || !fade.active || fade.level[7] != 3 || !painted(w) ||
            !check_late_fields(w, 2, gp.refresh_rate) || fade.level[7] != 4 ||
            !pump_frames(w, 2, 60) || fade.active || fade.level[7] != 7 ||
            !memcmp(pitch_seed, gp.sound.random, sizeof pitch_seed) ||
            gp.session.elapsed != paused_time || gp.replay.remaining != remaining ||
            gp.replay.playing != replay)
            return 93;
        if (replay)
            SendMessage(w, WM_KEYDOWN, 'R', 0);
    }
    if (!paused || gp.replay.playing)
        return 88;
    SendMessage(w, WM_KEYDOWN, VK_ESCAPE, 0);
    uint32_t frozen = gp.session.elapsed;
    if (!fade.leaving || !pump_frames(w, 2, 100) || gp.session.elapsed != frozen)
        return 85;
    if (gp.in_session || !panel_frame || !painted(w) || !pump_frames(w, panel_timer, 39) ||
        panel_frame || gp.session.elapsed != frozen)
        return 67;
    /* Reuse the practice field at the expiry boundary. Unlike Escape,
       the final car pass still draws and advances the clock once. */
    gp.in_session = true;
    gp.session.duration = frozen;
    gp.finish_deadline = frozen;
    gp.finish_poll = 16;
    gp.ticks_left = 1;
    memset(&fade, 0, sizeof fade);
    pause_drive(w, false);
    epoch.QuadPart -= clock_rate.QuadPart / gp.refresh_rate + 1;
    SendMessage(w, WM_TIMER, 2, 0);
    if (!fade.completed || !fade.leaving || !gp.in_session || gp.session.elapsed <= frozen ||
        !painted(w))
        return 98;
    frozen = gp.session.elapsed;
    if (!pump_frames(w, 2, 100) || gp.in_session || fade.completed ||
        gp.session.elapsed != frozen || !panel_frame || !painted(w))
        return 99;
    /* $87216 opens from 32 to 224 pixels over seven flips. */
    if (!pump_frames(w, panel_timer, 39) || panel_frame || !painted(w))
        return 100;
    if (!check_palette() || !check_paused_palette())
        return 86;
    if (!check_stand_change())
        return 89;
    if (!check_driver_fades())
        return 96;
    return check_grid_start(w) ? 0 : 119;
}

/* Feed the same WinMM axis and button fields used by a physical device
   through calibration, the six-sample cycle and the keyboard override. */
static bool test_joystick(void) {
    for (unsigned i = 0; i < 8; ++i) {
        JOYINFOEX state = {.dwXpos = i & 1 ? 65535 : 0, .dwYpos = i & 2 ? 65535 : 0,
                           .dwButtons = i & 4 ? JOY_BUTTON1 : 0};
        unsigned expected = (i & 1 ? TURN_RIGHT : TURN_LEFT) | (i & 2 ? BRAKE : ACCELERATE);
        if (digital_input(&state) != (expected | (i & 4 ? SHIFT : 0)))
            return false;
    }
    JOYINFOEX centre = {.dwXpos = 16384, .dwYpos = 49151};
    if (digital_input(&centre))
        return false;
    Menus *original = gp.menus;
    gp.menus = open_menus("data");
    if (!gp.menus) {
        gp.menus = original;
        return false;
    }
    bool ok = configure_joystick(gp.menus, true) == MENU_ACTIVE;
    const uint8_t values[] = {0, 255, 128, 0, 255, 128};
    for (int i = 0; i < 6; ++i) {
        calibration_sample(gp.menus, 0, 0, false);
        calibration_sample(gp.menus, 0, 0, true);
        for (int j = 0; j < 5; ++j)
            ok &= calibration_sample(gp.menus, values[i], values[i], true) == (j == 4);
    }
    int player = gp.session.player;
    gp.session.player = 0;
    RaceCar *car = &gp.session.cars[0].car;
    RaceCar saved_car = *car;
    unsigned old_ticks = gp.ticks_left, keys = gp.controls;
    gp.controls = PIT_REQUEST;
    JOYINFOEX sample = {.dwXpos = 65535, .dwYpos = 0, .dwButtons = JOY_BUTTON1};
    for (gp.ticks_left = 7; gp.ticks_left > 0; --gp.ticks_left)
        apply_joystick_sample(&sample);
    ok &= gp.controls == ((unsigned)PIT_REQUEST | TURN_RIGHT | ACCELERATE | SHIFT) &&
          car->stick_x == 127 && car->stick_y == 127;
    gp.ticks_left = 1;
    gp.controls = TURN_LEFT | BRAKE;
    apply_joystick_sample(NULL);
    /* $34cb0 truncates the gain before multiplication. */
    ok &= car->stick_x == -127 && car->stick_y == -127 && car->controls == (TURN_LEFT | BRAKE);
    gp.controls = 0;
    apply_joystick_sample(NULL);
    ok &= !car->stick_x && !car->stick_y && !car->controls && !pot.count;
    *car = saved_car;
    gp.controls = keys;
    gp.ticks_left = old_ticks;
    gp.session.player = player;
    close_menus(gp.menus);
    gp.menus = original;
    return ok;
}

int window_test(HWND w) {
    for (int i = 0; i < 100; ++i)
        intro(w, false);
    if (window_picture().width != TITLE_WIDTH || !test_display(w, 960, 720))
        return 122;
    intro(w, false);
    if (window_picture().width != 320 || !test_display(w, 960, 720))
        return 123;
    SendMessage(w, WM_KEYDOWN, VK_RETURN, 0);
    if (!gp.menus || gp.error || !choose_english(w))
        return 11;
    if (!test_display(w, 800, 480) || !test_display(w, 640, 600))
        return 41;
    MoveWindow(w, 0, 0, 950, 450, FALSE);
    RECT view = viewport(w);
    if (abs(3 * (view.right - view.left) - 4 * (view.bottom - view.top)) > 3)
        return 12;
    if (!test_editor(w))
        return 40;
    if (!test_joystick())
        return 43;
    const int press[] = {VK_OEM_PERIOD, VK_RETURN, 'Z', VK_RETURN, VK_DOWN,
                         VK_DOWN,  VK_DOWN,   VK_RETURN, VK_RETURN, VK_RETURN};
    for (int i = 0; i < 10; i++) {
        if (i == 4 || i == 7) {
            JOYINFOEX sample = {0};
            sample.dwXpos = 32768;
            sample.dwYpos = i == 4 ? 65535 : 32768;
            sample.dwButtons = i == 7 ? JOY_BUTTON1 : 0;
            menu_sample(w, &sample);
            menu_sample(w, &sample);
            menu_sample(w, NULL);
        } else
            SendMessage(w, WM_KEYDOWN, press[i], 0);
        if (i == 3) {
            /* $770e4 runs the OPTIONS script between the nine closing
               masks and seven opening rectangles, even on a cache hit. */
            for (unsigned step = 1; step <= 48; ++step) {
                unsigned delay = step == 1 || step == 9 ? 320 : step > 9 ? 20 : 100;
                if (step == 25)
                    delay = 340;
                if (step == 41)
                    delay = 420;
                if (panel_frame != step || menu_panel_delay(gp.menus, step) != delay ||
                    !test_display(w, 800, 480))
                    return 44;
                SendMessage(w, WM_TIMER, panel_timer, 0);
            }
            if (panel_frame || !test_display(w, 800, 480))
                return 45;
        }
    }
    if (selected_circuit(gp.menus) != 8 || !gp.circuit.count || gp.circuit.laps != 59)
        return 13;
    if (!gp.in_session || gp.session.phase != 0)
        return 14;
    SendMessage(w, WM_KEYDOWN, 'A', 0);
    SendMessage(w, WM_KEYDOWN, VK_UP, 0);
    SendMessage(w, WM_KEYUP, VK_UP, 0);
    SendMessage(w, WM_KEYDOWN, VK_OEM_COMMA, 0);
    if (gp.controls != (ACCELERATE | TURN_LEFT))
        return 78;
    SendMessage(w, WM_KEYUP, VK_OEM_COMMA, 0);
    SendMessage(w, WM_KEYUP, 'A', 0);
    SendMessage(w, WM_KEYDOWN, 'Z', 0);
    SendMessage(w, WM_KEYDOWN, VK_OEM_PERIOD, 0);
    if (gp.controls != (BRAKE | TURN_RIGHT))
        return 79;
    SendMessage(w, WM_KEYUP, VK_OEM_PERIOD, 0);
    SendMessage(w, WM_KEYUP, 'Z', 0);
    /* Changing detail with Alt held must still release driving keys. */
    SendMessage(w, WM_KEYDOWN, 'A', 0);
    SendMessage(w, WM_KEYDOWN, VK_UP, 0);
    SendMessage(w, WM_KEYDOWN, VK_LEFT, 0);
    SendMessage(w, WM_KEYDOWN, 'N', 0);
    SendMessage(w, WM_SYSKEYUP, 'A', 1L << 29);
    SendMessage(w, WM_SYSKEYUP, VK_LEFT, 1L << 29);
    SendMessage(w, WM_SYSKEYUP, 'N', 1L << 29);
    if (name_key || gp.controls != ACCELERATE)
        return 96;
    SendMessage(w, WM_SYSKEYUP, VK_UP, 1L << 29);
    if (gp.controls || arrows || letters)
        return 97;
    /* $90, $3c97c. Pause stops the car pass, not raw input. Releasing
       one alias cannot clear a held key and losing focus clears both. */
    SendMessage(w, WM_KEYDOWN, 'A', 0);
    SendMessage(w, WM_KEYDOWN, VK_UP, 0);
    SendMessage(w, WM_KEYDOWN, 'N', 0);
    SendMessage(w, WM_KEYDOWN, 'P', 0);
    SendMessage(w, WM_KEYUP, VK_UP, 0);
    SendMessage(w, WM_SYSKEYUP, 'N', 1L << 29);
    SendMessage(w, WM_KEYDOWN, VK_LEFT, 0);
    SendMessage(w, WM_KEYDOWN, 'P', 0);
    if (paused || name_key || gp.controls != (ACCELERATE | TURN_LEFT) ||
        gp.broadcast.queued_car != viewed_driver(&gp) + 1)
        return 124;
    SendMessage(w, WM_KEYDOWN, 'P', 0);
    SendMessage(w, WM_KILLFOCUS, 0, 0);
    SendMessage(w, WM_KEYDOWN, 'P', 0);
    if (gp.controls || letters || arrows)
        return 125;
    SendMessage(w, WM_KEYDOWN, 'K', 0);
    SendMessage(w, WM_KEYDOWN, 'K', 1L << 30);
    SendMessage(w, WM_KEYDOWN, VK_SPACE, 0);
    if (!gp.digital_joystick || !paused || gp.controls)
        return 80;
    SendMessage(w, WM_KEYDOWN, VK_SPACE, 0);
    SendMessage(w, WM_KEYDOWN, 'K', 0);
    if (gp.digital_joystick || paused || gp.controls)
        return 81;
    for (int i = 0; i < 50; ++i)
        session_tick(&gp);
    if (gp.session.frame_time != 1000)
        return 15;
    if (gp.session.player < 0)
        return 17;
    SessionCar *player = &gp.session.cars[gp.session.player];
    if (player->car.shift_phase != 3)
        return 18;
    gp.broadcast.watch = (gp.session.player + 1) % STARTERS + 1;
    SendMessage(w, WM_KEYDOWN, VK_DOWN, 0);
    SendMessage(w, WM_KEYUP, VK_DOWN, 0);
    if (!gp.in_session || setup_active(gp.menus))
        return 46;
    gp.broadcast.watch = 0;
    SendMessage(w, WM_KEYDOWN, VK_DOWN, 0);
    SendMessage(w, WM_KEYUP, VK_DOWN, 0);
    if (gp.in_session || !setup_active(gp.menus) || !panel_frame)
        return 26;
    uint32_t stand_time = gp.session.elapsed;
    SendMessage(w, WM_KEYDOWN, VK_ESCAPE, 0);
    if (!presentation || !resume_after_setup || gp.in_session)
        return 103;
    /* $7853a. Count the first frame already shown on leaving setup. */
    unsigned duration = celebration_rate(presentation) == 60 ? 293 : 253;
    for (unsigned i = 1; i <= duration; ++i) {
        if (!presentation || gp.in_session)
            return 104;
        show_presentation(w, false);
    }
    if (presentation || resume_after_setup || gp.session.elapsed != stand_time ||
        !gp.in_session || gp.controls || player->car.shift_phase != 3)
        return 27;
    /* $3b98c samples the brake each car pass. Hold it across the
       jack transition without sending any repeated WM_KEYDOWN. */
    player->car.shift_phase = 2;
    SendMessage(w, WM_KEYDOWN, 'Z', 0);
    if (!(gp.controls & BRAKE) || !gp.in_session || fade.leaving || panel_frame || setup_brake)
        return 130;
    player->car.shift_phase = 3;
    gp.ticks_left = 1;
    epoch.QuadPart -= field_ticks(1, gp.refresh_rate);
    SendMessage(w, WM_TIMER, 2, 0);
    SendMessage(w, WM_KEYUP, 'Z', 0);
    if (gp.in_session || !setup_active(gp.menus) || !setup_brake ||
        gp.session.elapsed != stand_time)
        return 47;
    SendMessage(w, WM_KEYDOWN, VK_ESCAPE, 0);
    if (!presentation || !resume_after_setup || gp.in_session)
        return 105;
    SendMessage(w, WM_KEYDOWN, VK_SPACE, 0);
    gp.controls = BRAKE;
    /* A held WinMM brake must not reopen setup until released. */
    if (presentation || resume_after_setup || gp.session.elapsed != stand_time ||
        brake_at_stand(w) || !gp.in_session)
        return 48;
    gp.controls = 0;
    if (brake_at_stand(w) || setup_brake)
        return 49;
    SendMessage(w, WM_KEYDOWN, VK_RIGHT, 0);
    for (int i = 0; i < 25; ++i)
        session_tick(&gp);
    SendMessage(w, WM_KEYUP, VK_RIGHT, 0);
    if (player->tyres != 3)
        return 28;
    SendMessage(w, WM_KEYDOWN, VK_LEFT, 0);
    for (int i = 0; i < 10; ++i)
        session_tick(&gp);
    SendMessage(w, WM_KEYUP, VK_LEFT, 0);
    if (player->tyres != 2)
        return 29;
    unsigned aids = driving_aids(gp.menus);
    for (unsigned key = VK_F1; key <= VK_F6; ++key) {
        SendMessage(w, WM_KEYDOWN, key, 0);
        unsigned changed = aids ^ (1u << (key - VK_F1));
        if (driving_aids(gp.menus) != changed ||
            gp.driving.frame.assists != (changed & gp.cockpit.available_assists))
            return 21;
        SendMessage(w, WM_KEYUP, key, 0);
        SendMessage(w, WM_KEYDOWN, key, 0);
        SendMessage(w, WM_KEYUP, key, 0);
    }
    SendMessage(w, WM_KEYDOWN, VK_SPACE, 0);
    for (int i = 0; i < 10; ++i)
        session_tick(&gp);
    SendMessage(w, WM_KEYUP, VK_SPACE, 0);
    SendMessage(w, WM_KEYDOWN, VK_UP, 0);
    for (int i = 0; i < 250; ++i)
        session_tick(&gp);
    if (player->car.speed <= 0)
        return 19;
    SendMessage(w, WM_KEYUP, VK_UP, 0);
    if (!test_display(w, 640, 600) || !test_display(w, 800, 480))
        return 42;
    SendMessage(w, WM_KEYDOWN, VK_OEM_MINUS, 0);
    if (!race_muted || !gp.sound.muted)
        return 27;
    SendMessage(w, WM_KEYDOWN, VK_OEM_PLUS, 0);
    if (race_muted || gp.sound.muted)
        return 28;
    for (int level = 1; level <= 3; ++level) {
        SendMessage(w, WM_SYSKEYDOWN, 'D', 1L << 29);
        if (gp.scenery.less_detail != level % 3)
            return 30;
    }
    uint32_t live_time = gp.session.elapsed;
    static uint32_t live_picture[320 * 200];
    memcpy(live_picture, gp.pixels, sizeof live_picture);
    SendMessage(w, WM_KEYDOWN, 'P', 0);
    if (!paused)
        return 22;
    SendMessage(w, WM_KEYDOWN, 'R', 0);
    if (paused || !gp.replay.playing)
        return 23;
    session_tick(&gp);
    unsigned remaining = gp.replay.remaining;
    SendMessage(w, WM_KEYDOWN, 'P', 0);
    if (!paused || !gp.replay.playing)
        return 25;
    SendMessage(w, WM_SYSKEYDOWN, VK_F10, 0);
    SendMessage(w, WM_KEYDOWN, 'P', 0);
    if (paused || gp.replay.remaining != remaining || gp.broadcast.mode != COCKPIT_VIEW)
        return 26;
    unsigned recorded_input = gp.controls;
    SendMessage(w, WM_KEYDOWN, 'A', 0);
    SendMessage(w, WM_KEYDOWN, VK_RIGHT, 0);
    if (gp.controls != recorded_input)
        return 126;
    SendMessage(w, WM_KEYDOWN, VK_OEM_MINUS, 0);
    SendMessage(w, WM_KEYDOWN, 'R', 0);
    if (!gp.sound.muted)
        return 29;
    SendMessage(w, WM_KEYDOWN, VK_OEM_PLUS, 0);
    if (!paused || !gp.sound.muted || gp.replay.playing || gp.session.elapsed != live_time)
        return 24;
    SendMessage(w, WM_KEYDOWN, 'P', 0);
    SendMessage(w, WM_KEYDOWN, VK_OEM_PLUS, 0);
    if (memcmp(live_picture, gp.pixels, sizeof live_picture))
        return 72;
    if (gp.controls != (ACCELERATE | TURN_RIGHT))
        return 127;
    SendMessage(w, WM_KEYUP, 'A', 0);
    SendMessage(w, WM_KEYUP, VK_RIGHT, 0);
    /* External cameras are unavailable until the pit exit. A rejected
       request must leave the driver's picture untouched. */
    if (player->car.direction & 0x60) {
        SendMessage(w, WM_KEYDOWN, VK_END, 0);
        if (gp.broadcast.mode != COCKPIT_VIEW ||
            memcmp(live_picture, gp.pixels, sizeof live_picture))
            return 77;
    }
    SendMessage(w, WM_KEYDOWN, VK_UP, 0);
    for (int t = 0; t < 2000 && (player->pit_lane || (player->car.direction & 0x60)); ++t)
        session_tick(&gp);
    SendMessage(w, WM_KEYUP, VK_UP, 0);
    /* $3c006. Collect both keys without drawing. The trackside request
       wins over chase on the last blank, even when pressed first. */
    SendMessage(w, WM_KEYDOWN, 'K', 0);
    memcpy(live_picture, gp.pixels, sizeof live_picture);
    gp.ticks_left = 2;
    uint32_t change_time = gp.session.elapsed;
    SendMessage(w, WM_KEYDOWN, VK_LEFT, 0);
    SendMessage(w, WM_KEYDOWN, VK_END, 0);
    if (gp.camera_keys != 0x24 || gp.controls || session_tick(&gp) ||
        gp.broadcast.mode != COCKPIT_VIEW || memcmp(live_picture, gp.pixels, sizeof live_picture) ||
        !session_tick(&gp) || gp.broadcast.mode != TRACKSIDE_VIEW || gp.camera_keys ||
        gp.turns.view_until != change_time + 3500)
        return 84;
    SendMessage(w, WM_KEYDOWN, VK_RIGHT, 0);
    gp.ticks_left = 1;
    if (!session_tick(&gp) || gp.broadcast.mode != COCKPIT_VIEW || gp.controls)
        return 85;
    SendMessage(w, WM_KEYDOWN, 'K', 0);
    SendMessage(w, WM_KEYDOWN, VK_END, 0);
    gp.ticks_left = 1;
    if (!session_tick(&gp) || gp.broadcast.mode != CHASE_VIEW)
        return 76;
    memcpy(live_picture, gp.pixels, sizeof live_picture);
    Broadcast live_view = gp.broadcast;
    SendMessage(w, WM_KEYDOWN, 'R', 0);
    if (!gp.replay.playing || !session_tick(&gp))
        return 73;
    SendMessage(w, WM_KEYDOWN, 'P', 0);
    Broadcast frozen_view = gp.broadcast;
    SendMessage(w, WM_SYSKEYDOWN, VK_F10, 0);
    SendMessage(w, WM_KEYDOWN, VK_F7, 0);
    if (gp.camera_keys || memcmp(&gp.broadcast, &frozen_view, sizeof frozen_view))
        return 96;
    SendMessage(w, WM_KEYDOWN, VK_ESCAPE, 0);
    if (!paused || gp.replay.playing || gp.broadcast.mode != CHASE_VIEW ||
        gp.broadcast.heading != live_view.heading)
        return 74;
    SendMessage(w, WM_KEYDOWN, 'P', 0);
    if (memcmp(live_picture, gp.pixels, sizeof live_picture))
        return 75;
    SendMessage(w, WM_KEYDOWN, VK_ESCAPE, 0);
    if (gp.in_session)
        return 16;
    /* Unrestricted practice exits directly to the main menu. */
    if (!menu_point(gp.menus, 130, 156))
        return 20;
    DestroyWindow(w);
    return 0;
}

/* Test the Windows audio driver separately so headless machines can
   still run --test. Only silent blocks reach the output device. */
int test_audio(void) {
    int16_t silence[2 * SAMPLES] = {0};
    for (unsigned rate = 50; rate <= 60; rate += 10) {
        start_sound();
        if (!output)
            return 51;
        for (int pass = 0; pass < 2; ++pass) {
            for (int i = 0; i < BUFFERS; ++i)
                if (!queue_audio(silence, 44100 / rate)) {
                    stop_sound();
                    return 52;
                }
            ULONGLONG until = GetTickCount64() + 2000;
            while ((blocks[BUFFERS - 1].dwFlags & WHDR_INQUEUE) && GetTickCount64() < until)
                Sleep(5);
            for (int i = 0; i < BUFFERS; ++i)
                if (!(blocks[i].dwFlags & WHDR_DONE) || (blocks[i].dwFlags & WHDR_INQUEUE)) {
                    stop_sound();
                    return 53;
                }
        }
        stop_sound();
    }
    return 0;
}

