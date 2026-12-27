#include "windows_internal.h"

/* Windows directory and input side of $7bfc0. Leave the calling menu
   and its focused transfer action intact until the requester closes. */
FileRequester request;
uint32_t request_background[320 * 200];
unsigned request_step;
bool request_caller_panel;
bool request_held;
bool request_edited;

static void release_request_button(HWND w) {
    if (request_held) {
        request_held = false;
        if (GetCapture() == w)
            ReleaseCapture();
    }
}
static char old_text[256];
static size_t file_cursor[2] = {SIZE_MAX, SIZE_MAX}; /* $7c70c, filename and path */

static void request_paint(HWND w) {
    draw_requester(gp.menus, &request, gp.pixels);
    InvalidateRect(w, NULL, FALSE);
}

/* $7a9fc closes the caller before $7c12a opens the requester.
   The two panels share the bare scene, never each other's controls. */
void finish_request_transition(HWND w) {
    KillTimer(w, panel_timer);
    request_step = 0;
    if (request_open)
        request_paint(w);
    else
        refresh(w);
}

static void advance_request_transition(HWND w) {
    for (;;) {
        unsigned frame = request_step, fields;
        bool drawn;
        if (request_caller_panel) {
            drawn = requester_caller(gp.menus, gp.pixels, request_open, frame);
            fields = requester_caller_fields(gp.menus, request_open, frame);
        } else {
            /* $7c172 holds OK or Cancel before the first mask. */
            drawn = (!request_open && !frame) ||
                    requester_transition(gp.menus, gp.pixels, request_background,
                                         !request_open, request_open ? frame : frame - 1);
            fields = requester_fields(gp.menus, !request_open, request_edited, frame);
        }
        if (drawn) {
            ++request_step;
            InvalidateRect(w, NULL, FALSE);
            if (!arm_panel(w, fields))
                finish_request_transition(w);
            return;
        }
        if (request_caller_panel != request_open) {
            finish_request_transition(w);
            return;
        }
        /* Swap panels at the same deadline, without an extra field. */
        request_caller_panel = !request_caller_panel;
        request_step = 0;
    }
}

static void start_request_transition(HWND w) {
    next_panel_timer();
    advance_request_transition(w);
}

bool request_transition_message(HWND w, UINT msg, WPARAM key) {
    if (msg == WM_TIMER) {
        if (key == panel_timer)
            advance_request_transition(w);
        return true;
    }
    /* Finish the current panel before applying a second action. Paint
       only the result of the action, never a separate intermediate page. */
    if (msg == WM_LBUTTONDOWN || (msg == WM_KEYDOWN && key != VK_F11))
        finish_request_transition(w);
    return false;
}

static bool ascii_path(const wchar_t *path) {
    for (; *path; ++path)
        if (*path < 32 || *path > 126)
            return false;
    return true;
}

static void request_error(HWND w, const char *message) {
    if (!testing)
        MessageBoxA(w, message, title, MB_ICONINFORMATION);
}

static bool directory_path(const char *name, wchar_t *path) {
    wchar_t wide[MAX_PATH];
    if (!*name || !MultiByteToWideChar(CP_ACP, 0, name, -1, wide, MAX_PATH))
        return false;
    DWORD length = GetFullPathNameW(wide, MAX_PATH, path, NULL);
    return length && length < MAX_PATH - 3;
}

bool request_directory(HWND w, const char *name) {
    wchar_t pattern[MAX_PATH];
    if (strlen(name) >= sizeof request.path || !directory_path(name, pattern))
        return false;
    DWORD attr = GetFileAttributesW(pattern);
    bool first = attr == INVALID_FILE_ATTRIBUTES && !_stricmp(name, "saves");
    if (!first && (attr == INVALID_FILE_ATTRIBUTES || !(attr & FILE_ATTRIBUTE_DIRECTORY))) {
        request_error(w, "Cannot open that folder. Press F2 for the Windows file picker.");
        return false;
    }
    wcscat(pattern, L"\\*");
    WIN32_FIND_DATAW info;
    HANDLE find = FindFirstFileW(pattern, &info);
    if (find == INVALID_HANDLE_VALUE && !first && GetLastError() != ERROR_FILE_NOT_FOUND) {
        request_error(w, "Cannot read this directory.");
        return false;
    }
    if (name != request.path)
        strcpy(request.path, name);
    request.count = 0;
    if (find != INVALID_HANDLE_VALUE) {
        do {
            if ((info.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) ||
                !wcscmp(info.cFileName, L".") || !wcscmp(info.cFileName, L"..") ||
                !ascii_path(info.cFileName))
                continue;
            char item[109];
            if (!WideCharToMultiByte(CP_ACP, 0, info.cFileName, -1, item, sizeof item, NULL, NULL))
                continue;
            list_file(&request, file_group(gp.menus), item,
                      (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0,
                      info.nFileSizeHigh ? UINT32_MAX : info.nFileSizeLow);
        } while (request.count < 64 && FindNextFileW(find, &info));
        FindClose(find);
    }
    sort_files(&request);
    return true;
}

void open_requester(HWND w, bool interrupted) {
    requester_background(gp.menus, request_background);
    request_caller_panel = !interrupted;
    request_open = true;
    request_edited = false;
    request.scanned = request.count = request.page = 0;
    request.editing = false;
    request.focus = 16;
    /* $7c12a retains the name at $afc even after Cancel. */
    strcpy(request.drives[0], "Saves");
    strcpy(request.drives[1], "F2 Browse");
    DWORD drives = GetLogicalDrives();
    int n = 2;
    for (int i = 0; i < 26 && n < 4; ++i)
        if (drives & (1u << i))
            snprintf(request.drives[n++], sizeof request.drives[0], "%c:\\", 'A' + i);
    while (n < 4)
        strcpy(request.drives[n++], "Browse");
    if (!request.path[0] || !request_directory(w, request.path))
        request_directory(w, "saves");
    start_request_transition(w);
}

void close_requester(HWND w) {
    release_request_button(w);
    request.pressed = false;
    request_open = false;
    request_caller_panel = false;
    request.editing = false;
    set_menu_poll(w, false);
    menu_file_closed(gp.menus);
    start_request_transition(w);
}

static void enter_file(HWND w) {
    wchar_t path[MAX_PATH], file[109];
    const char *name = request.name;
    if (!*name) { /* $7c1fc takes the Cancel exit on an empty name. */
        close_requester(w);
        return;
    }
    if (strpbrk(name, "\\/:*?\"<>|") || strchr(". ", name[strlen(name) - 1]) ||
        !directory_path(request.path, path) ||
        !MultiByteToWideChar(CP_ACP, 0, name, -1, file, 109) ||
        wcslen(path) + wcslen(file) + 2 > MAX_PATH) {
        request_error(w, "Enter a filename, or press F2 for the Windows file picker.");
        return;
    }
    bool save = saving_file(gp.menus);
    if (save && !_stricmp(request.path, "saves") && !CreateDirectoryW(path, NULL) &&
        GetLastError() != ERROR_ALREADY_EXISTS) {
        request_error(w, "Cannot create the Saves folder. Press F2 to save elsewhere.");
        return;
    }
    if (path[wcslen(path) - 1] != L'\\')
        wcscat(path, L"\\");
    wcscat(path, file);
    if (save && GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES) {
        wchar_t question[MAX_PATH + 48];
        swprintf(question, MAX_PATH + 48, L"Replace the existing file?\n%ls", path);
        if (testing || MessageBoxW(w, question, L"Formula One Grand Prix",
                                  MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES)
            return;
    }
    const char *error = transfer_path(path);
    if (error)
        request_error(w, error);
    else
        close_requester(w);
}

static char *request_field(void) {
    return request.focus == 14 ? request.name : request.path;
}

static bool finish_field(HWND w, bool cancel) {
    char *field = request_field();
    file_cursor[request.focus == 18] = request.cursor;
    bool accepted = !cancel && (request.focus != 18 || request_directory(w, field));
    if (!accepted)
        strcpy(field, old_text);
    request.editing = false;
    set_menu_poll(w, false);
    return accepted;
}

static void request_activate(HWND w) {
    int id = request.focus;
    /* $7c172 shows the terminating button before closing the panel.
       Loading a game can replace both the page and its palette. */
    if (id == 15 || id == 16) {
        request.pressed = true;
        request_paint(w);
        request.pressed = false;
    }
    if (id < 12) {
        unsigned index = request.page * 12 + id;
        if (index < request.count) {
            FileEntry *entry = &request.entries[index];
            if (entry->kind)
                strcpy(request.name, entry->name);
            else {
                char child[368];
                snprintf(child, sizeof child, "%s\\%s", request.path, entry->name);
                request_directory(w, child);
            }
        }
    } else if (id == 12 || id == 13) {
        requester_page(&request);
    } else if (id == 14 || id == 18) {
        strcpy(old_text, request_field());
        request.cursor = file_cursor[id == 18];
        if (request.cursor > strlen(old_text))
            request.cursor = strlen(old_text);
        request.editing = true;
        request_edited = true;
        set_menu_poll(w, true);
    } else if (id == 15)
        enter_file(w);
    else if (id == 16)
        close_requester(w);
    else if (id == 20 || id == 21) {
        wchar_t absolute[MAX_PATH];
        char path[MAX_PATH];
        if (directory_path(request.path, absolute) && ascii_path(absolute) &&
            WideCharToMultiByte(CP_ACP, 0, absolute, -1, path, MAX_PATH, NULL, NULL) &&
            path[1] == ':') {
            /* $7c4ee strips the final component. An entered Windows
               path may already end in a separator. */
            size_t length = strlen(path);
            while (length > 3 && path[length - 1] == '\\')
                path[--length] = 0;
            char *last = strrchr(path, '\\');
            if (id == 21 || !last || last == path + 2)
                path[3] = 0;
            else
                *last = 0;
            /* Parent at the volume root has no destination. */
            if (id == 21 || length > 3)
                request.pressed = request_directory(w, path);
        }
    } else if (id >= 22 && id <= 25) {
        const char *drive = request.drives[id - 22];
        if (strstr(drive, "Browse")) {
            const char *error = native_request(w);
            close_requester(w);
            if (error)
                request_error(w, error);
        } else
            request_directory(w, id == 22 ? "saves" : drive);
    } else if (id >= 26) {
        requester_filter(&request, id == 26);
    }
    if (request_open)
        request_paint(w);
}

bool requester_message(HWND w, UINT message, WPARAM key, LPARAM arg) {
    if (message == WM_TIMER) {
        if (key == MENU_STICK_TIMER) {
            if (request.editing && menu_cursor_poll(gp.menus))
                request_paint(w);
            /* $7ad50 and $7ae5c poll before $7ac06 releases the control.
               A held stick or mouse can advance on consecutive ticks. */
            if (request_held && GetCapture() == w) {
                request_activate(w);
                if (!request.pressed)
                    release_request_button(w);
                return true;
            }
            if (GetForegroundWindow() == w) {
                JOYINFOEX sample = {0};
                MenuInput action;
                unsigned keys = read_joystick(&sample) ? digital_input(&sample) : 0;
                if (requester_joystick(gp.menus, &request, keys, &action)) {
                    static const unsigned codes[] = {VK_LEFT, VK_RIGHT, VK_UP, VK_DOWN, VK_RETURN};
                    if (action <= FIRE)
                        SendMessage(w, WM_KEYDOWN, codes[action], 0);
                    return true;
                }
            }
            if (request.pressed) {
                request.pressed = false;
                request_paint(w);
            }
        }
        return true;
    }
    if (message == WM_CHAR) {
        if (request.editing) {
            requester_character(gp.menus, &request, (unsigned)key);
            request_paint(w);
        }
        return true;
    }
    if (message == WM_LBUTTONUP || message == WM_CAPTURECHANGED ||
        message == WM_KILLFOCUS || message == WM_CANCELMODE)
        release_request_button(w);
    /* $7c16e calls $7ae6c. Moving off a held button cancels the repeat. */
    if (message == WM_MOUSEMOVE || message == WM_LBUTTONDOWN) {
        RECT r = viewport(w);
        POINT p = {GET_X_LPARAM(arg), GET_Y_LPARAM(arg)};
        if (!PtInRect(&r, p)) {
            release_request_button(w);
            return true;
        }
        int x = (p.x - r.left) * 320 / (r.right - r.left);
        int y = (p.y - r.top) * 200 / (r.bottom - r.top);
        int id = requester_button(gp.menus, x, y);
        if (message == WM_MOUSEMOVE) {
            if (!(key & MK_LBUTTON) || id != request.focus)
                release_request_button(w);
            return true;
        }
        release_request_button(w);
        request.pressed = false;
        if (id >= 0) {
            if (request.editing && id == request.focus) {
                requester_edit_point(gp.menus, &request, x);
                request_paint(w);
                return true;
            }
            if (request.editing && !finish_field(w, false)) {
                request_paint(w);
                return true;
            }
            if (id == 17) {
                requester_scroll(gp.menus, &request, y);
                request_paint(w);
            } else {
                request.focus = id;
                request_activate(w);
                if (request.pressed) {
                    SetCapture(w);
                    request_held = GetCapture() == w;
                }
            }
        }
        return true;
    }
    if (message == WM_KEYUP)
        return true;
    if (message != WM_KEYDOWN || key == VK_F11)
        return false;
    release_request_button(w);
    request.pressed = false;
    if (request.editing) {
        if (key == VK_RETURN || key == VK_ESCAPE)
            finish_field(w, key == VK_ESCAPE);
        else {
            unsigned edit = editor_key(key);
            if (edit)
                requester_character(gp.menus, &request, edit);
        }
    } else if (key == VK_ESCAPE)
        close_requester(w);
    else if (key == VK_RETURN || key == VK_SPACE || key == VK_F2) {
        if (key == VK_F2)
            request.focus = 23;
        if (!(arg & (1L << 30)))
            request_activate(w);
        return true;
    } else if (key == VK_PRIOR || key == VK_NEXT) {
        request.focus = key == VK_PRIOR ? 12 : 13;
        request_activate(w);
        return true;
    } else if (key >= VK_LEFT && key <= VK_DOWN) {
        MenuInput move = key == VK_LEFT ? LEFT : key == VK_RIGHT ? RIGHT : key == VK_UP ? UP : DOWN;
        requester_move(gp.menus, &request, move);
    }
    if (request_open)
        request_paint(w);
    return true;
}
