/* The game's window (Windows): the renderer's surface (gpu/render/, WebGPU). The native NVN layer (nvn_native.c)
   presents the game's window textures into it (rx_nvn_present). The title bar carries live numbers.
   TOTKPort's hos/display.c, without its emulated-GPU fallback (the window buffer read from guest memory): MKW has
   no emulated GPU, so the renderer is the only way to a picture.
   HOS_HEADLESS=1: no window (scripted runs; the renderer draws offscreen). Closing the window ends the run.
   HOS_WINDOW_NOACTIVATE=1: the window opens behind the one in front (test runs do not take the keyboard).
   HOS_WINDOW_SIZE=<w>x<h>: the client area (at 96 dpi; default: the Output resolution's picture, fitted to the screen:
   window_fit_output). F10 or Alt+Enter: fullscreen (F11 is off).
   Mouse: a click in the window captures the mouse (hidden, kept in the window), Esc or leaving the window releases
   it (nn_hid.c reads its motion). While the Insert menu is open the mouse is free (the cursor shown, for the menu's
   clicks: hos_mouse_pointer) and the game gets none of it; the capture it had comes back when the menu closes. The same
   while one of the game's own menus is open (host/oot_menu.c: hos_mouse_game_menu each frame it runs), its clicks and
   wheel for that menu (hos_mouse_game_pointer). */
#include "hos.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "../gpu/render/rx.h"
void rx_close_asked(void);   /* host/rx_backend.c */
#include "../gpu/vk/vk_api.h"
#include "hos_screens.h"   /* ((Triforce) the connected screens, for the Output resolution) */
#include "fullscreen_style.h"   /* ((Triforce) HOS_FULLSCREEN_FRAMED: the fullscreen window's style */

void hos_relaunch_ask(void);        /* (host/hos_relaunch.c) */
void hos_bug_capture_key(void);     /* (host/bug_capture.c) */
void hos_window_closed_exit(void);
void hos_input_clear_toggles(void);   /* ((Triforce) 11-24: host/nn_hid.c, hold-to-toggle's latches) */
#ifndef WM_DPICHANGED
#define WM_DPICHANGED 0x02E0
#endif

volatile LONG64 hos_present_count;   /* (nvn_native.c: the game's presents) */
static HWND hwnd;
static int renderer;   /* the renderer presents into the window */

/* mouse capture: raw motion accumulated here, taken by nn_hid.c */
static volatile LONG mouse_dx, mouse_dy;
static volatile LONG mouse_captured;
static int cursor_hidden;

/* ((Triforce) nn_hid.c, the item carousel's steps: captured at this moment (mouse_stick's capture is its last tick's: Esc lets
   the mouse go between two) */
int hos_mouse_captured_now(void) { return mouse_captured != 0; }
void hos_mouse_free_for(int64_t ns) { (void)ns; }   /* (free in the game's menus here already: menus_mouse) */
int hos_mouse_take(int32_t *dx, int32_t *dy) {
    *dx = InterlockedExchange(&mouse_dx, 0);
    *dy = InterlockedExchange(&mouse_dy, 0);
    return mouse_captured;
}

/* (mouse_native.c) motion taken and not used, put back for the next taker (the player camera's) */
void hos_mouse_give_back(int32_t dx, int32_t dy) {
    InterlockedExchangeAdd(&mouse_dx, dx);
    InterlockedExchangeAdd(&mouse_dy, dy);
}

/* the free mouse, for the Insert menu (gpu/vk/vk_api.h MkwVkPointer): set on the window's thread, read on the renderer's */
static volatile LONG ptr_x, ptr_y, ptr_w, ptr_h, ptr_in, ptr_pressed, ptr_wheel;   /* (client pixels; wheel in WHEEL_DELTA units) */
static int menu_open, captured_before_menu;
/* Esc let the captured mouse go just before it opened the Insert menu (WM_KEYDOWN; Menu shortcut "Insert, F1 or Esc",
   gpu/vk/vk_menu.cpp): the capture that comes back when the menu closes. Spent by the next capture or menu */
static int esc_had_capture;
/* the game's own menus: open while one of their screens runs with the mouse (stamped each frame on the
   game's thread), their clicks */
static int game_menu_open;
/* (one of them has the mouse, the Insert menu closed: read on the game's thread, where the mouse's side buttons, which no
   menu takes, stay their controls'. host/nn_hid.c mouse_buttons_arm) */
static volatile LONG game_menu_mouse;
int hos_mouse_in_game_menu(void) { return (int)game_menu_mouse; }
static volatile LONG64 game_menu_seen_ns;
static volatile LONG gm_pressed, gm_wheel;
/* The cursor over the game's menus is hidden until the mouse is used (moved or a button pressed) and again once the
   pads or the keys are (nn_hid.c: hos_player_input_ns): a player on a controller never sees it, and a mouse at rest
   takes no part (no pointing or clicks while hidden). The wheel works hidden too, and does not show it: a button held
   (R, for the item choice) counts as the pad in use, and hid the cursor again at each notch.
   ((Triforce) 11-24) In play too, with the mouse not captured (the options' own cursor is theirs): the cursor over the
   game's window is shown until the pads or the keys are used and again once the mouse is, so a player on a controller
   sees it only until the first input. gm_mx, gm_my: the last point a move counted at, in screen coordinates.
   ((Triforce) 12-05) It hides after the mouse has been still for the idle delay while the window is in front, too (a cursor
   left over the picture stayed there until the mouse moved), unless the Insert menu or a game menu has the pointer (their
   clicks need it shown); coming back to the window starts that delay again */
int64_t hos_player_input_ns(void);
static volatile LONG gm_shown = 1, gm_mx = -1, gm_my = -1;
static volatile LONG64 gm_mouse_ns;
/* (the idle delay: 2.5 s, long enough to find the pointer again after reading a screen and short enough that it is gone
   before it is in the way. The window's timer asks every 250 ms, so the hide lands within it) */
#define GM_IDLE_HIDE_NS 2500000000LL
static void gm_mouse_used(void) { InterlockedExchange64(&gm_mouse_ns, (LONG64)hos_now_ns()); InterlockedExchange(&gm_shown, 1); }
static int gm_cursor_shown(void) {
    if (gm_shown && hos_player_input_ns() > InterlockedCompareExchange64(&gm_mouse_ns, 0, 0)) InterlockedExchange(&gm_shown, 0);
    return (int)gm_shown;
}
/* The idle delay, asked by the window's timer and WM_SETCURSOR: the window thread only, where the mouse's use is stamped
   and the menus' state is current (gm_cursor_shown is asked on the game's thread too). Coming back in front starts the
   delay again, and shows a cursor only the delay had hidden: not one the pads or keys hid, nor a game menu's (hidden till
   the mouse is used there). The free cursor only: the capture's own hide, and its camera motion, are no idle use */
static int gm_focused;
static void gm_focus_changed(int focused) {
    if (focused && !gm_focused && !game_menu_open && hos_player_input_ns() <= InterlockedCompareExchange64(&gm_mouse_ns, 0, 0))
        gm_mouse_used();
    gm_focused = focused;
}
static void gm_idle_tick(HWND w) {
    const int focused = GetForegroundWindow() == w;
    gm_focus_changed(focused);
    if (focused && gm_shown && !menu_open && !game_menu_open && !mouse_captured &&
        (LONG64)hos_now_ns() - InterlockedCompareExchange64(&gm_mouse_ns, 0, 0) >= GM_IDLE_HIDE_NS)
        InterlockedExchange(&gm_shown, 0);
}
/* Whether a move to (x, y) is the mouse used, from the last point one counted at (ax, ay). While the cursor is shown any
   other point is. While it is hidden only one more than slack pixels away: a bumped desk or a sensor's noise does not
   bring it back in a cutscene. In screen coordinates, so the WM_MOUSEMOVE Windows sends when the window moves or
   resizes under a cursor at rest (F10, a DPI change: its client point changes, its screen point does not) is no move */
static int gm_move_counts(int shown, LONG x, LONG y, LONG ax, LONG ay, LONG slack) {
    const LONG dx = x > ax ? x - ax : ax - x, dy = y > ay ? y - ay : ay - y;
    return shown ? dx || dy : dx > slack || dy > slack;
}

int hos_mouse_pointer(MkwVkPointer *out) {
    memset(out, 0, sizeof *out);
    if (!hwnd || mouse_captured) return 0;
    out->x = ptr_x, out->y = ptr_y, out->width = ptr_w, out->height = ptr_h;
    out->held = ((GetAsyncKeyState(VK_LBUTTON) & 0x8000) ? HOS_MOUSE_LEFT : 0) |
                ((GetAsyncKeyState(VK_RBUTTON) & 0x8000) ? HOS_MOUSE_RIGHT : 0) |
                ((GetAsyncKeyState(VK_MBUTTON) & 0x8000) ? HOS_MOUSE_MIDDLE : 0);
    out->pressed = (uint32_t)InterlockedExchange(&ptr_pressed, 0);
    const LONG wheel = InterlockedExchange(&ptr_wheel, 0);
    out->wheel = wheel / WHEEL_DELTA;
    if (wheel % WHEEL_DELTA) InterlockedExchangeAdd(&ptr_wheel, wheel % WHEEL_DELTA);   /* (a part of a notch: kept) */
    return ptr_in && GetForegroundWindow() == hwnd && out->width > 0 && out->height > 0;
}

static HANDLE renderer_up;
static int fullscreen;
static WINDOWPLACEMENT windowed_place;

/* ((Triforce) 11-24) The Display tab's Fullscreen screen (HOS_OPT_FULLSCREEN_SCREEN): 0, the default, the screen the window
   is on, as before; n the n-th of the connected screens in hos_screens' order (EnumDisplayMonitors', the list the menu was
   given at the start). A screen no longer there: the window's */
int rx_option(int id, int otherwise);
static void mouse_capture(HWND w, int on);
struct nth_screen { int left; HMONITOR found; };
static BOOL CALLBACK nth_screen_each(HMONITOR m, HDC dc, LPRECT rect, LPARAM param) {
    struct nth_screen *n = (struct nth_screen *)param;
    (void)dc, (void)rect;
    if (n->left-- == 0) { n->found = m; return FALSE; }
    return TRUE;
}
static HMONITOR fullscreen_screen(HWND w) {
    const int k = rx_option(HOS_OPT_FULLSCREEN_SCREEN, 0);
    struct nth_screen n = {k - 1, NULL};
    if (k > 0) EnumDisplayMonitors(NULL, NULL, nth_screen_each, (LPARAM)&n);
    return n.found ? n.found : MonitorFromWindow(w, MONITOR_DEFAULTTONEAREST);
}

/* ((Triforce) Whether the fullscreen window is the framed one now (HOS_FULLSCREEN_FRAMED, and its mark was taken): what the
   window procedure goes by, not the switch, which the plain fallback window also runs under. The window thread's alone */
static int framed_fullscreen;
/* HOS_FULLSCREEN_FRAMED=1 (host/fullscreen_style.h; off by default: plain, as before): read once, said once when on */
static int fullscreen_framed(void) {
    static int mode = -1;
    if (mode < 0) {
        const char *e = getenv("HOS_FULLSCREEN_FRAMED");
        mode = e && *e && atoi(e) != 0;
        if (mode) hos_log("display: framed fullscreen: the fullscreen window keeps its caption's style, with no frame area (HOS_FULLSCREEN_FRAMED)");
    }
    return mode;
}
/* The framed fullscreen window drawn by the desktop (another window over it, Alt+Tab): square corners and no border line,
   as the plain one; back to Windows' own when it is a window again. Where dwmapi has no such attribute nothing happens */
static void fullscreen_frame_plain(HWND w, int on) {
    static HRESULT (WINAPI *set_attribute)(HWND, DWORD, LPCVOID, DWORD);
    static int looked;
    if (!looked) {
        looked = 1;
        const HMODULE dwm = LoadLibraryExA("dwmapi.dll", NULL, 0x00000800);   /* (LOAD_LIBRARY_SEARCH_SYSTEM32: Windows' own only) */
        if (dwm) set_attribute = (HRESULT (WINAPI *)(HWND, DWORD, LPCVOID, DWORD))(void *)GetProcAddress(dwm, "DwmSetWindowAttribute");
    }
    if (!set_attribute) return;
    const DWORD corner = on ? 1 : 0;                       /* DWMWCP_DONOTROUND : DWMWCP_DEFAULT */
    const DWORD border = on ? 0xFFFFFFFEu : 0xFFFFFFFFu;   /* DWMWA_COLOR_NONE : DWMWA_COLOR_DEFAULT */
    set_attribute(w, 33, &corner, sizeof corner);          /* DWMWA_WINDOW_CORNER_PREFERENCE */
    set_attribute(w, 34, &border, sizeof border);          /* DWMWA_BORDER_COLOR */
}

static void set_fullscreen(HWND w, int on) {
    if (!on && !fullscreen) return;
    const LONG style = GetWindowLongA(w, GWL_STYLE);
    if (on && fullscreen) {   /* ((Triforce) the Fullscreen screen changed while fullscreen: to the screen now chosen) */
        MONITORINFO mi;
        RECT now;
        mi.cbSize = sizeof mi;
        if (!GetMonitorInfoA(fullscreen_screen(w), &mi) || (GetWindowRect(w, &now) && EqualRect(&now, &mi.rcMonitor))) return;
        SetWindowPos(w, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left,
                     mi.rcMonitor.bottom - mi.rcMonitor.top, SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
        if (mouse_captured) mouse_capture(w, 0), mouse_capture(w, 1);   /* (the cursor's clip to the window where it is now) */
        hos_log("display: fullscreen on another screen");
        return;
    }
    if (on) {
        MONITORINFO mi;
        mi.cbSize = sizeof mi;
        windowed_place.length = sizeof windowed_place;
        if (!GetWindowPlacement(w, &windowed_place) || !GetMonitorInfoA(fullscreen_screen(w), &mi))
            return;
        fullscreen = 1;
        const int framed = fullscreen_framed();
        framed_fullscreen = framed;   /* (before the move: its WM_NCCALCSIZE is the framed window's already) */
        SetWindowLongA(w, GWL_STYLE, (LONG)hos_fullscreen_style(style, WS_OVERLAPPEDWINDOW, framed));
        SetWindowPos(w, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left,
                     mi.rcMonitor.bottom - mi.rcMonitor.top, SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
        if (framed && !SetPropA(w, HOS_FS_FRAMED_PROP, (HANDLE)1)) {
            /* (unmarked, the Insert menu's row would read its caption as a window: the plain fullscreen window instead) */
            hos_log("display: the framed fullscreen window could not be marked (%lu): the plain one", (unsigned long)GetLastError());
            framed_fullscreen = 0;
            SetWindowLongA(w, GWL_STYLE, style & ~WS_OVERLAPPEDWINDOW);
            SetWindowPos(w, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
        } else if (framed) fullscreen_frame_plain(w, 1);
    } else {
        fullscreen = 0;
        SetWindowLongA(w, GWL_STYLE, style | WS_OVERLAPPEDWINDOW);
        SetWindowPlacement(w, &windowed_place);
        SetWindowPos(w, NULL, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
        /* (the mark goes last: until here the Insert menu's row still reads fullscreen) */
        RemovePropA(w, HOS_FS_FRAMED_PROP);
        if (framed_fullscreen) fullscreen_frame_plain(w, 0);
        framed_fullscreen = 0;
    }
    hos_log("display: %s", on ? "fullscreen" : "windowed");
}

/* (Triforce) The monitor the game's window opens on, asked before there is a window (the game takes its output size
   first). The window is made at CW_USEDEFAULT: Windows puts it on the monitor the shell started the game from when it names
   one (a taskbar or a shortcut on another monitor: STARTUPINFO's hStdOutput is that monitor's handle unless it is a
   standard handle), else on the main monitor: NULL here. */
static HMONITOR shell_monitor(void) {
    STARTUPINFOW si;
    MONITORINFO mi;
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    GetStartupInfoW(&si);
    mi.cbSize = sizeof mi;
    if (!(si.dwFlags & STARTF_USESTDHANDLES) && si.hStdOutput && GetMonitorInfoA((HMONITOR)si.hStdOutput, &mi))
        return (HMONITOR)si.hStdOutput;
    return NULL;
}
/* Its size in pixels (the process is DPI aware by then, host/hos_main.c), 0 x 0 when the system does not say. A window moved
   to another monitor later keeps the picture it started with: the game makes its render targets once, and the present fits
   the picture into whatever the window is (gpu/vk/vk_present_rect.h). */
void hos_screen_size(int *w, int *h) {
    const HMONITOR shell = shell_monitor();
    MONITORINFO mi;
    mi.cbSize = sizeof mi;
    if (shell && GetMonitorInfoA(shell, &mi)) {
        *w = (int)(mi.rcMonitor.right - mi.rcMonitor.left), *h = (int)(mi.rcMonitor.bottom - mi.rcMonitor.top);
        return;
    }
    *w = GetSystemMetrics(SM_CXSCREEN), *h = GetSystemMetrics(SM_CYSCREEN);
}
/* A monitor's own name ("LG ULTRAGEAR": its EDID's, through the display configuration) by its GDI device ("\\.\DISPLAY1"),
   UTF-8; "" where there is none (a laptop's panel, a remote session) */
static void screen_name(const char *device, char *out, int cap) {
    UINT32 np = 0, nm = 0;
    out[0] = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &np, &nm) != ERROR_SUCCESS || !np) return;
    DISPLAYCONFIG_PATH_INFO *paths = (DISPLAYCONFIG_PATH_INFO *)calloc(np, sizeof *paths);
    DISPLAYCONFIG_MODE_INFO *modes = (DISPLAYCONFIG_MODE_INFO *)calloc(nm ? nm : 1, sizeof *modes);
    if (paths && modes && QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &np, paths, &nm, modes, NULL) == ERROR_SUCCESS) {
        for (UINT32 i = 0; i < np && !out[0]; i++) {
            DISPLAYCONFIG_SOURCE_DEVICE_NAME src;
            DISPLAYCONFIG_TARGET_DEVICE_NAME tgt;
            char gdi[64];
            memset(&src, 0, sizeof src);
            src.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME, src.header.size = sizeof src;
            src.header.adapterId = paths[i].sourceInfo.adapterId, src.header.id = paths[i].sourceInfo.id;
            if (DisplayConfigGetDeviceInfo(&src.header) != ERROR_SUCCESS) continue;
            if (!WideCharToMultiByte(CP_UTF8, 0, src.viewGdiDeviceName, -1, gdi, sizeof gdi, NULL, NULL) || strcmp(gdi, device)) continue;
            memset(&tgt, 0, sizeof tgt);
            tgt.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME, tgt.header.size = sizeof tgt;
            tgt.header.adapterId = paths[i].targetInfo.adapterId, tgt.header.id = paths[i].targetInfo.id;
            if (DisplayConfigGetDeviceInfo(&tgt.header) != ERROR_SUCCESS || !tgt.flags.friendlyNameFromEdid) break;
            if (!WideCharToMultiByte(CP_UTF8, 0, tgt.monitorFriendlyDeviceName, -1, out, cap, NULL, NULL)) out[0] = 0;
        }
    }
    free(paths), free(modes);
}
struct screen_list {
    HosScreen *out;
    int cap, n;
    HMONITOR shell;
};
static BOOL CALLBACK screen_each(HMONITOR m, HDC dc, LPRECT rect, LPARAM param) {
    struct screen_list *l = (struct screen_list *)param;
    MONITORINFOEXA mi;
    (void)dc, (void)rect;
    mi.cbSize = sizeof mi;
    if (l->n >= l->cap || !GetMonitorInfoA(m, (MONITORINFO *)&mi)) return TRUE;
    HosScreen *s = &l->out[l->n++];
    memset(s, 0, sizeof *s);
    s->w = (int)(mi.rcMonitor.right - mi.rcMonitor.left), s->h = (int)(mi.rcMonitor.bottom - mi.rcMonitor.top);
    s->opens = l->shell ? m == l->shell : (mi.dwFlags & MONITORINFOF_PRIMARY) != 0;
    screen_name(mi.szDevice, s->name, (int)sizeof s->name);
    return TRUE;
}
/* (host/hos_screens.h) Every connected monitor: its size in pixels, its name, and which one the window opens on */
int hos_screens(HosScreen *out, int cap) {
    struct screen_list l = {out, cap, 0, shell_monitor()};
    EnumDisplayMonitors(NULL, NULL, screen_each, (LPARAM)&l);
    return l.n;
}

static void dpi_aware_thread(void) {
    if (getenv("HOS_DPI_UNAWARE")) return;
    typedef void *(WINAPI * SetCtx)(void *);
    SetCtx set = (SetCtx)(void *)GetProcAddress(GetModuleHandleA("user32.dll"), "SetThreadDpiAwarenessContext");
    if (set) set((void *)(intptr_t)-4);
}

static UINT window_dpi(HWND w) {
    typedef UINT(WINAPI * GetDpi)(HWND);
    GetDpi get = (GetDpi)(void *)GetProcAddress(GetModuleHandleA("user32.dll"), "GetDpiForWindow");
    const UINT dpi = get ? get(w) : 96;
    return dpi ? dpi : 96;
}

/* WM_MOUSEMOVE with the mouse free, also under the options: a click that closes them leaves the cursor shown. 4 pixels of
   slack at 96 dpi */
static void gm_mouse_moved(HWND w) {
    const DWORD at = GetMessagePos();
    const LONG x = (short)LOWORD(at), y = (short)HIWORD(at);
    if (!gm_move_counts(gm_cursor_shown(), x, y, gm_mx, gm_my, MulDiv(4, (int)window_dpi(w), 96))) return;
    gm_mx = x, gm_my = y;
    gm_mouse_used();
}

static void mouse_capture(HWND w, int on) {
    int rx_option(int id, int otherwise);
    if (on && rx_option(6, 0) == 2) return;   /* ((Triforce) Mouse camera Off: the mouse plays no part, a click does not capture it) */
    if (on == (int)mouse_captured) return;
    mouse_captured = on;
    InterlockedExchange(&mouse_dx, 0);
    InterlockedExchange(&mouse_dy, 0);
    if (on) esc_had_capture = 0;   /* (captured again: Esc's note is spent) */
    if (on) {
        RECT rc;
        GetClientRect(w, &rc);
        MapWindowPoints(w, NULL, (POINT *)&rc, 2);
        ClipCursor(&rc);
        if (!cursor_hidden) { ShowCursor(FALSE); cursor_hidden = 1; }
    } else {
        ClipCursor(NULL);
        if (cursor_hidden) { ShowCursor(TRUE); cursor_hidden = 0; }
        /* ((Triforce) the free cursor's idle delay starts now: after the pads' rule is asked, so a pad used while captured
           still hides it) */
        if (gm_cursor_shown()) InterlockedExchange64(&gm_mouse_ns, (LONG64)hos_now_ns());
    }
}

/* the cursor hidden now while it is over the window (not at the next move's WM_SETCURSOR) */
static void gm_cursor_off(HWND w) {
    POINT p;
    RECT rc;
    if (GetCursorPos(&p) && ScreenToClient(w, &p) && GetClientRect(w, &rc) && PtInRect(&rc, p)) SetCursor(NULL);
}
/* a menu opened (the Insert menu or the game's): the mouse let go (its capture kept for later); both closed: the capture
   back, if the window still has the focus */
static void menus_mouse(HWND w, int insert_open, int game_open) {
    const int was = menu_open || game_menu_open, now = insert_open || game_open, game_was = game_menu_open;
    /* ((Triforce) 11-24: a menu opened, the Insert menu or one of the game's: hold-to-toggle's latches go, host/nn_hid.c) */
    if ((insert_open && !menu_open) || (game_open && !game_was)) hos_input_clear_toggles();
    menu_open = insert_open, game_menu_open = game_open;
    InterlockedExchange(&game_menu_mouse, game_open && !insert_open);
    /* (hidden till used; a menu back within a second, a moment between its screens, keeps the cursor as it was) */
    static int64_t game_closed_ns;
    if (!game_open && game_was) game_closed_ns = hos_now_ns();
    if (game_open && !game_was && (!game_closed_ns || hos_now_ns() - game_closed_ns > 1000000000LL)) {
        POINT at = {0};
        GetCursorPos(&at);   /* (the screen's point, as gm_mouse_moved counts moves from) */
        InterlockedExchange(&gm_shown, 0), gm_mx = at.x, gm_my = at.y;
    }
    if (now && !was) {
        captured_before_menu = (int)mouse_captured || (insert_open && esc_had_capture);   /* (opened by Esc, which let it go) */
        esc_had_capture = 0;
        mouse_capture(w, 0);
    } else if (!now && was) {
        if (captured_before_menu && GetForegroundWindow() == w) mouse_capture(w, 1);
        captured_before_menu = 0;
    }
    /* (a game menu opened: its cursor hidden till the mouse is used, at once; the release above showed it) */
    if (game_open && !game_was && !insert_open) gm_cursor_off(w);
    InterlockedExchange(&ptr_pressed, 0), InterlockedExchange(&ptr_wheel, 0);
    InterlockedExchange(&gm_pressed, 0), InterlockedExchange(&gm_wheel, 0);
}
static void menu_mouse(HWND w, int open) {
    if (open != menu_open) menus_mouse(w, open, game_menu_open);
}

/* (host/oot_menu.c, the game's thread) one of the game's menus ran this frame */
void hos_mouse_game_menu(void) {
    const LONG64 before = InterlockedExchange64(&game_menu_seen_ns, (LONG64)hos_now_ns());
    if (!before && hwnd) PostMessageA(hwnd, WM_APP + 10, 1, 0);
}
/* (host/oot_menu.c, the game's thread) frames go on with none of the game's menus holding the mouse: closed now */
void hos_mouse_game_menu_gone(void) {
    const LONG64 seen = InterlockedCompareExchange64(&game_menu_seen_ns, 0, 0);
    if (seen && hwnd && InterlockedCompareExchange64(&game_menu_seen_ns, 0, seen) == seen) PostMessageA(hwnd, WM_APP + 11, 0, 0);
}
/* (host/oot_menu.c, the game's thread) the wheel's notches since the last call, for a screen that takes only the wheel
   and leaves the mouse as it is (the R button's item choice, in play: the mouse the camera's). Notches count only while
   such a screen reads them (a call in the last 200 ms): a wheel turned in play does not wait for the next one */
static volatile LONG play_wheel;
static volatile LONG64 play_wheel_ns;
int hos_mouse_wheel_take(void) {
    InterlockedExchange64(&play_wheel_ns, (LONG64)hos_now_ns());
    const LONG wl = InterlockedExchange(&play_wheel, 0);
    if (!hwnd || menu_open || GetForegroundWindow() != hwnd) return 0;
    if (wl % WHEEL_DELTA) InterlockedExchangeAdd(&play_wheel, wl % WHEEL_DELTA);
    return wl / WHEEL_DELTA;
}
/* the free mouse over the game's menus: its position (client pixels) and the window's size, the buttons pressed
   (HOS_MOUSE_*) and the wheel's notches since the last call. 0 when the Insert menu has it or it is outside the window;
   2 while the cursor is hidden: the wheel only (no presses; the position is not one to point with) */
int hos_mouse_game_pointer(int *x, int *y, int *w, int *h, uint32_t *pressed, int *wheel) {
    *pressed = 0, *wheel = 0;
    if (!hwnd || !game_menu_open || menu_open || mouse_captured) return 0;
    const int shown = gm_cursor_shown();
    *x = ptr_x, *y = ptr_y, *w = ptr_w, *h = ptr_h;
    const LONG got = InterlockedExchange(&gm_pressed, 0);   /* (hidden: what the buttons did meanwhile is not the menu's) */
    if (shown) *pressed = (uint32_t)got;
    const LONG wl = InterlockedExchange(&gm_wheel, 0);
    *wheel = wl / WHEEL_DELTA;
    if (wl % WHEEL_DELTA) InterlockedExchangeAdd(&gm_wheel, wl % WHEEL_DELTA);
    if (!(ptr_in && GetForegroundWindow() == hwnd && *w > 0 && *h > 0)) return 0;
    return shown ? 1 : 2;
}
int hos_oot_options_front(void);   /* (host/oot_menu.c) */
int hos_oot_title_tabs(void);
static void game_menu_press(LPARAM lp, LONG bit) {
    ptr_x = (short)LOWORD(lp), ptr_y = (short)HIWORD(lp), ptr_in = 1;
    gm_mouse_used();
    InterlockedOr(&gm_pressed, bit);
    /* ((Triforce) the game's Options screen: the options' tabs over its header (gpu/vk/vk_menu.cpp draw_game_tab) take their
       clicks through hos_mouse_pointer as the open menu does; host/oot_menu.c leaves the header to them, the rest is the game's) */
    if (bit == HOS_MOUSE_LEFT && hos_oot_options_front()) InterlockedOr(&ptr_pressed, bit);
    /* ((Triforce) and on the title, whose Mods and Save Select tabs at the top left are the renderer's own (draw_title_tabs):
       it looks at each click there, and takes the one on a tab; host/oot_menu.c has no button under those) */
    else if (bit == HOS_MOUSE_LEFT && hos_oot_title_tabs()) InterlockedOr(&ptr_pressed, bit);
}
static void menu_press(HWND w, LPARAM lp, LONG bit) {   /* (a click while the menu is open: the menu's) */
    gm_mouse_used();   /* ((Triforce) the mouse used, as on Linux: a click that closes the menu leaves the cursor shown, its idle delay anew) */
    ptr_x = (short)LOWORD(lp), ptr_y = (short)HIWORD(lp), ptr_in = 1;
    InterlockedOr(&ptr_pressed, bit);
    SetCapture(w);   /* (a drag past the window's edge still reaches it) */
}

/* ((Triforce) 11-17) Text typed while the menu wants it (the Mods screen's search: rx_option HOS_OPT_TEXT_WANTED), to the menu
   as code points (HOS_OPT_TEXT_CHAR): the characters, 8 Backspace, 127 Ctrl+Backspace; Ctrl+V the clipboard's text. Enter, Esc
   and Tab stay the menu's keys. The window is an ANSI one: a character's byte is in the code page of the keyboard's layout */
int rx_option(int id, int otherwise);
void rx_option_set(int id, int value);
static void typed_text_paste(HWND w) {
    if (!IsClipboardFormatAvailable(CF_UNICODETEXT) || !OpenClipboard(w)) return;
    HANDLE h = GetClipboardData(CF_UNICODETEXT);
    const wchar_t *t = h ? (const wchar_t *)GlobalLock(h) : NULL;
    for (int i = 0, n = 0; t && t[i] && n < 100; i++, n++) {
        unsigned cp = t[i];
        if (cp >= 0xD800 && cp < 0xDC00 && t[i + 1] >= 0xDC00 && t[i + 1] < 0xE000) cp = 0x10000 + ((cp - 0xD800) << 10) + (t[++i] - 0xDC00);
        else if (cp >= 0xD800 && cp < 0xE000) continue;   /* (half of a pair alone: no character) */
        if (cp < 0x20 || cp == 0x7f) cp = ' ';   /* (a line's end, a tab, a DEL: a space, never the menu's own codes) */
        rx_option_set(HOS_OPT_TEXT_CHAR, (int)cp);
    }
    if (h) GlobalUnlock(h);
    CloseClipboard();
}
static void typed_text(HWND w, WPARAM wp) {
    if (!(menu_open || game_menu_open) || !rx_option(HOS_OPT_TEXT_WANTED, 0)) return;   /* (the Insert menu's, or our tabs in the game's Options) */
    if (wp == 0x16) { typed_text_paste(w); return; }   /* (Ctrl+V) */
    if (wp == 8 || wp == 127) { rx_option_set(HOS_OPT_TEXT_CHAR, (int)wp); return; }
    if (wp < 0x20) return;   /* (Enter, Esc, Tab and the other control keys) */
    wchar_t u = (wchar_t)wp;
    if (wp >= 0x80) {
        char cp[8] = "", b = (char)wp;
        const LCID layout = (LCID)(LOWORD((uintptr_t)GetKeyboardLayout(0)));
        /* (no layout's code page: the byte left out, never read in the system's own: tests/test_utf8_paths.py) */
        const UINT page = GetLocaleInfoA(layout, LOCALE_IDEFAULTANSICODEPAGE, cp, sizeof cp) > 0 ? (UINT)atoi(cp) : 0;
        if (!page || MultiByteToWideChar(page, 0, &b, 1, &u, 1) != 1) return;
    }
    rx_option_set(HOS_OPT_TEXT_CHAR, (int)u);
}

/* (Triforce, 11-22, after Casual Gamer's fix) A lone Alt: DefWindowProc enters the menu loop (WM_SYSCOMMAND with SC_KEYMENU)
   on the window's thread, which during the start-up screen is the one waiting for the shaders, and the screen froze until a key
   was pressed. The window has no menu bar: nothing to enter. Alt+Space (the system menu, lp ' ') still goes on to Windows;
   Alt+Enter, F10 and Alt+F4 are WM_SYSKEYDOWN's and WM_SYSKEYUP's, below. HOS_ALT_MENU=1: as before */
static int keymenu_dropped(WPARAM wp, LPARAM lp) {
    static int before = -1;
    if (before < 0) before = getenv("HOS_ALT_MENU") && atoi(getenv("HOS_ALT_MENU")) != 0;
    return !before && (wp & 0xFFF0) == SC_KEYMENU && lp != ' ';
}

static LRESULT CALLBACK wndproc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_MOUSEMOVE:
        ptr_x = (short)LOWORD(lp), ptr_y = (short)HIWORD(lp);
        if (!mouse_captured) gm_mouse_moved(w);   /* (a move: not a repeat at rest. The captured mouse's are the camera's) */
        if (!ptr_in) {
            TRACKMOUSEEVENT t = {sizeof t, TME_LEAVE, w, 0};
            TrackMouseEvent(&t);
            ptr_in = 1;
        }
        return 0;
    case WM_MOUSELEAVE:
        ptr_in = 0;
        return 0;
    case WM_MOUSEWHEEL:
        if (menu_open) InterlockedExchangeAdd(&ptr_wheel, GET_WHEEL_DELTA_WPARAM(wp));
        else if (game_menu_open) InterlockedExchangeAdd(&gm_wheel, GET_WHEEL_DELTA_WPARAM(wp));   /* (hidden or not) */
        else if ((LONG64)hos_now_ns() - InterlockedCompareExchange64(&play_wheel_ns, 0, 0) < 200000000LL)
            InterlockedExchangeAdd(&play_wheel, GET_WHEEL_DELTA_WPARAM(wp));   /* (a screen that takes the wheel only) */
        return 0;
    case WM_RBUTTONDOWN:
        if (menu_open) menu_press(w, lp, HOS_MOUSE_RIGHT);
        else if (game_menu_open) game_menu_press(lp, HOS_MOUSE_RIGHT);
        return 0;
    case WM_MBUTTONDOWN:
        if (menu_open) menu_press(w, lp, HOS_MOUSE_MIDDLE);
        else if (game_menu_open) game_menu_press(lp, HOS_MOUSE_MIDDLE);
        return 0;
    case WM_LBUTTONUP:
    case WM_RBUTTONUP:
    case WM_MBUTTONUP:
        if (GetCapture() == w && !(wp & (MK_LBUTTON | MK_RBUTTON | MK_MBUTTON))) ReleaseCapture();
        return 0;
    case WM_APP + 8:   /* (the Insert menu opened or closed: gpu/vk/vk_menu.cpp) */
        menu_mouse(w, (int)wp);
        return 0;
    case WM_APP + 10:   /* (a game menu opened: hos_mouse_game_menu) */
        if (!game_menu_open) menus_mouse(w, menu_open, 1);
        return 0;
    case WM_APP + 11:   /* (the game's menus closed: hos_mouse_game_menu_gone) */
        if (game_menu_open) menus_mouse(w, menu_open, 0);
        return 0;
    case WM_TIMER: {
        /* (hookshot, #1532) a controller is not input to Windows: playing with one, the display went off at the power
           plan's timeout. While the game's window is in front and not minimized, the display's idle timer is reset every
           30 s (ES_DISPLAY_REQUIRED without ES_CONTINUOUS: nothing is held when the game is left or closed).
           HOS_KEEP_DISPLAY=0: Windows' timeout as before */
        static ULONGLONG last_awake;
        static int keep = -1;
        if (keep < 0) keep = !getenv("HOS_KEEP_DISPLAY") || atoi(getenv("HOS_KEEP_DISPLAY")) != 0;
        const ULONGLONG now = GetTickCount64();
        if (keep && renderer && now - last_awake >= 30000 && GetForegroundWindow() == w && !IsIconic(w)) {
            last_awake = now;
            SetThreadExecutionState(ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED);
        }
        /* (the game's menus closed: no frame of one for 300 ms) */
        const LONG64 seen = InterlockedCompareExchange64(&game_menu_seen_ns, 0, 0);
        if (game_menu_open && seen && (LONG64)hos_now_ns() - seen > 300000000LL &&
            InterlockedCompareExchange64(&game_menu_seen_ns, 0, seen) == seen)
            menus_mouse(w, menu_open, 0);
        /* (hidden by the pads or keys, or ((Triforce) 12-05) by the idle delay: at once, not at the next move's WM_SETCURSOR;
           (Triforce) in play as in the game's menus) */
        gm_idle_tick(w);
        if (!menu_open && !gm_cursor_shown() && GetForegroundWindow() == w) gm_cursor_off(w);
        return 0;
    }
    case WM_SYSCOMMAND:
        if (keymenu_dropped(wp, lp)) return 0;   /* (a lone Alt: no menu loop, keymenu_dropped) */
        /* ((Triforce) asked only of the framed fullscreen window: its Move, Size, Maximize and Restore are refused) */
        if (fullscreen && framed_fullscreen && hos_fullscreen_refuses_command(1, 1, IsIconic(w), (unsigned long)wp)) return 0;
        if ((wp & 0xFFF0) == SC_SCREENSAVE && !(wp & SCF_ISSECURE) &&
            renderer && GetForegroundWindow() == w && !IsIconic(w)) {
            BOOL secure = TRUE;   /* unknown or protected policy keeps Windows' normal handling */
            if (SystemParametersInfoA(SPI_GETSCREENSAVESECURE, 0, &secure, 0) && !secure) return 0;
        }
        break;
    case WM_INPUT: {
        RAWINPUT ri;
        UINT size = sizeof ri;
        if (mouse_captured && GetRawInputData((HRAWINPUT)lp, RID_INPUT, &ri, &size, sizeof(RAWINPUTHEADER)) != (UINT)-1 &&
            ri.header.dwType == RIM_TYPEMOUSE && !(ri.data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE)) {
            InterlockedExchangeAdd(&mouse_dx, ri.data.mouse.lLastX);
            InterlockedExchangeAdd(&mouse_dy, ri.data.mouse.lLastY);
        }
        return DefWindowProcA(w, msg, wp, lp);
    }
    case WM_LBUTTONDOWN:
        if (menu_open) menu_press(w, lp, HOS_MOUSE_LEFT);
        else if (game_menu_open) game_menu_press(lp, HOS_MOUSE_LEFT);
        else if (renderer && !mouse_captured) mouse_capture(w, 1);
        return 0;
    case WM_KEYDOWN: {
        extern void hos_vk_note_key_press(unsigned key);
        if (!(lp & (1 << 30))) hos_vk_note_key_press((unsigned)wp);
        if (wp == VK_ESCAPE) {   /* (it may open the Insert menu too: a capture let go here comes back) */
            if (!menu_open && !game_menu_open && mouse_captured) esc_had_capture = 1;
            mouse_capture(w, 0);
        }
        /* (Triforce, after NX2navi's F8) a bug capture: only noted here, written on a thread of its own (host/bug_capture.c) */
        if (wp == VK_F8 && !(lp & (1 << 30))) hos_bug_capture_key();
        /* (Triforce: F11 does nothing; F10 and Alt+Enter switch fullscreen, below: F10 comes as a system key) */
        return 0;
    }
    case WM_SYSKEYDOWN:   /* Alt+Enter and F10, as on Linux (display_sdl.c); other Alt keys (Alt+F4) go on to Windows */
        if ((wp == VK_RETURN && (lp & (1 << 29))) || wp == VK_F10) {
            if (!(lp & (1 << 30))) set_fullscreen(w, !fullscreen);
            return 0;
        }
        break;
    case WM_SYSKEYUP:   /* (the release of F10: left to Windows it enters the menu loop, and the game seems to freeze until a key) */
        if (wp == VK_F10) return 0;
        break;
    case WM_SYSCHAR:
        /* (an Alt character: Windows beeps at one with no menu to open. (Triforce) Every one is taken now, Alt+W, Alt+1 and
           the rest as Alt+Enter's was (they rang Windows' "ding"), but space: Alt+Space is the window's system menu. Alt+Enter,
           F10 and Alt+F4 are WM_SYSKEYDOWN's, above; a lone Alt's menu loop is keymenu_dropped's) */
        if (wp == ' ') break;
        return 0;
    case WM_CHAR:   /* ((Triforce) a character typed: the menu's when it takes text) */
        typed_text(w, wp);
        return 0;
    case WM_APP + 7:   /* (the Insert menu's row) */
        set_fullscreen(w, (int)wp);
        return 0;
    case WM_DPICHANGED:
        if (!fullscreen) {
            const RECT *s = (const RECT *)lp;
            SetWindowPos(w, NULL, s->left, s->top, s->right - s->left, s->bottom - s->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
        }
        return 0;
    case WM_SETFOCUS:
        gm_focus_changed(1);   /* ((Triforce) back in front: the cursor's idle delay starts again) */
        break;
    case WM_KILLFOCUS:
        gm_focus_changed(0);
        /* fall through */
    case WM_CANCELMODE:
        mouse_capture(w, 0);
        hos_input_clear_toggles();   /* ((Triforce) 11-24: no button stays latched behind another window) */
        break;
    case WM_SETCURSOR:
        gm_idle_tick(w);
        if ((mouse_captured || (!menu_open && !gm_cursor_shown())) && LOWORD(lp) == HTCLIENT) {
            SetCursor(NULL);
            return TRUE;
        }
        break;
    case WM_MOVE:
        if (mouse_captured) { mouse_capture(w, 0); mouse_capture(w, 1); }   /* (the clip follows the window) */
        break;
    case WM_SIZE:
        ptr_w = LOWORD(lp), ptr_h = HIWORD(lp);
        if (mouse_captured) { mouse_capture(w, 0); mouse_capture(w, 1); }
        if (renderer) rx_resize(LOWORD(lp), HIWORD(lp));
        return 0;
    case WM_PAINT:
        if (renderer) {   /* the renderer's surface: nothing to paint */
            ValidateRect(w, NULL);
            return 0;
        }
        break;
    case WM_NCCALCSIZE:   /* ((Triforce) HOS_FULLSCREEN_FRAMED: the framed fullscreen window's client area is the whole window) */
        if (fullscreen && framed_fullscreen && hos_fullscreen_no_frame_area(1, 1, IsIconic(w))) return 0;
        break;
    case WM_ERASEBKGND:
        return renderer ? 1 : DefWindowProcA(w, msg, wp, lp);
    case WM_APP + 9:   /* (the Insert menu's Restart now: closed as by the player, then started again: host/hos_relaunch.c) */
        hos_relaunch_ask();
        /* fall through */
    case WM_CLOSE:
        rx_close_asked();   /* (a start still preparing the shaders keeps what it made) */
        hos_window_closed_exit();
        return 0;
    }
    return DefWindowProcA(w, msg, wp, lp);
}

/* (Triforce) The title bar in Triforce's colours instead of Windows' white one: black, gold title, a dark gold edge (Windows 11's
   caption colours, DWMWA 34-36), and Windows' dark title bar where those are not there (Windows 10: DWMWA 20, 19 before 2004).
   dwmapi is loaded here, so nothing changes for a Windows without it */
static void theme_caption(HWND w) {
    HMODULE dwm = LoadLibraryA("dwmapi.dll");
    typedef HRESULT (WINAPI *set_fn)(HWND, DWORD, LPCVOID, DWORD);
    set_fn set = dwm ? (set_fn)(void *)GetProcAddress(dwm, "DwmSetWindowAttribute") : NULL;
    if (!set) return;
    const BOOL dark = TRUE;
    if (FAILED(set(w, 20, &dark, sizeof dark))) set(w, 19, &dark, sizeof dark);
    const COLORREF caption = RGB(11, 10, 9), text = RGB(224, 178, 62), border = RGB(110, 84, 30);
    set(w, 35, &caption, sizeof caption);
    set(w, 36, &text, sizeof text);
    set(w, 34, &border, sizeof border);
}

/* ((Triforce, 11-19) benchmark mode's end, host/hos_bench.c: the window closed as by the player, on its own thread, so the game
   quits the way its window's close does; with no window (HOS_HEADLESS) that same exit at once) */
void hos_window_close(void) {
    if (hwnd) PostMessageA(hwnd, WM_CLOSE, 0, 0);
    else hos_window_closed_exit();
}

static void display_start_failed(const char *operation) {
    const DWORD error = GetLastError();
    hos_log("display: %s failed (error %lu)", operation, (unsigned long)error);
    hos_log_flush();
    /* ((Triforce) no unclean-end record: the window after it says the game could not open its window, from this line) */
    { void hos_crash_clean_end(void); hos_crash_clean_end(); }
    ExitProcess(1);
}

/* ((Triforce, 12-08) The window's first size: its client area the Output resolution's picture in the screen's own pixels (the
   game's frame height, at the picture's shape: the Output resolution's own when it is not 16:9, else the Ultrawide row's or
   16:9), made smaller with its shape kept until it and its frame fit the work area of the screen it opens on, and centred
   there. Before, it was 1280 x 720 times the screen's scale whatever the Output resolution: a 1920 x 1080 picture on a
   3440 x 1440 screen at 100 % got a 1280 x 720 window (#bug-tracker "Game window height remains locked around 720p
   regardless of Output Resolution setting"). Fullscreen sizes the window to the screen after this, as before */
uint32_t hos_output_size(int height);   /* (host/nn_applet.c) */
float hos_output_ratio(void);
static void window_fit_output(HWND w) {
    extern float hos_aspect_ratio;
    const uint32_t oh = hos_output_size(1);
    if (!oh) return;
    const float shape = hos_output_ratio() > 0.0f ? hos_output_ratio() : hos_aspect_ratio > 0.0f ? hos_aspect_ratio : 16.0f / 9.0f;
    double cw = (double)oh * shape, ch = (double)oh;
    RECT wr, cr;
    if (!GetWindowRect(w, &wr) || !GetClientRect(w, &cr)) return;
    const int fw = (wr.right - wr.left) - (cr.right - cr.left), fh = (wr.bottom - wr.top) - (cr.bottom - cr.top);
    MONITORINFO mi;
    memset(&mi, 0, sizeof mi);
    mi.cbSize = sizeof mi;
    if (!GetMonitorInfoA(MonitorFromWindow(w, MONITOR_DEFAULTTOPRIMARY), &mi)) return;
    const double aw = (double)(mi.rcWork.right - mi.rcWork.left - fw), ah = (double)(mi.rcWork.bottom - mi.rcWork.top - fh);
    if (aw < 64 || ah < 64) return;
    double k = 1.0;
    if (cw > aw) k = aw / cw;
    if (ch * k > ah) k = ah / ch;
    const int iw = (int)(cw * k + 0.5), ih = (int)(ch * k + 0.5);
    const int x = mi.rcWork.left + ((mi.rcWork.right - mi.rcWork.left) - (iw + fw)) / 2;
    const int y = mi.rcWork.top + ((mi.rcWork.bottom - mi.rcWork.top) - (ih + fh)) / 2;
    SetWindowPos(w, NULL, x, y, iw + fw, ih + fh, SWP_NOZORDER | SWP_NOACTIVATE);
    hos_log("display: the window %dx%d (the Output resolution's %ux%u%s; HOS_WINDOW_SIZE=<w>x<h>: another)", iw, ih,
            (unsigned)(cw + 0.5), oh, k < 1.0 ? ", made smaller to fit the screen" : "");
}

/* ((Triforce, 12-08) host/startup_guard.c: the window closed for a restart, as the Insert menu's Restart now does */
void hos_display_restart(void) {
    if (hwnd) PostMessageA(hwnd, WM_APP + 9, 0, 0);
}

static DWORD WINAPI display_main(void *p) {
    (void)p;
    {   /* (nothing is typed here. Windows' text services, set up under DefWindowProc as the window was sized, ended the process: a
           fail-fast in CoreMessaging, called from textinputframework) */
        HMODULE imm = LoadLibraryExA("imm32.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);   /* (hookshot: System32's only) */
        BOOL (WINAPI *ime_off)(DWORD) = imm ? (BOOL (WINAPI *)(DWORD))GetProcAddress(imm, "ImmDisableIME") : NULL;
        if (ime_off) ime_off((DWORD)-1);
    }
    WNDCLASSA wc;
    memset(&wc, 0, sizeof wc);
    wc.lpfnWndProc = wndproc;
    wc.hInstance = GetModuleHandleA(NULL);
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hIcon = LoadIconA(wc.hInstance, MAKEINTRESOURCEA(1));   /* (nx2/make_icon.py; none in a build without the picture) */
    wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
    wc.lpszClassName = "Triforce";
    RegisterClassA(&wc);
    dpi_aware_thread();
    extern float hos_aspect_ratio;
    /* (the picture's shape when it is not 16:9, the Output resolution's own or the Ultrawide row's: 960 x 720 for 4:3, 1728 x 720 for 3840 x 1600) */
    int win_w = hos_aspect_ratio > 0.0f ? (int)(720 * hos_aspect_ratio + 0.5f) : 1280, win_h = 720;
    int sized = 0;   /* ((Triforce, 12-08) HOS_WINDOW_SIZE given: that size, times the screen's scale, as before */
    if (getenv("HOS_WINDOW_SIZE")) {
        int w = 0, h = 0;
        /* ((Triforce) at most 16384 a side: the window's rectangle with its frame, and the size times the screen's dpi
           below, are ints, and wrapped for a huge one) */
        if (sscanf(getenv("HOS_WINDOW_SIZE"), "%dx%d", &w, &h) == 2 && w >= 64 && h >= 64 && w <= 16384 && h <= 16384)
            win_w = w, win_h = h, sized = 1;
    }
    RECT r = {0, 0, win_w, win_h};
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    const int noactivate = getenv("HOS_WINDOW_NOACTIVATE") != NULL;
    hwnd = CreateWindowA("Triforce", HOS_GAME_TITLE, WS_OVERLAPPEDWINDOW, CW_USEDEFAULT,
                         CW_USEDEFAULT, r.right - r.left, r.bottom - r.top, NULL, NULL, wc.hInstance, NULL);
    if (!hwnd) display_start_failed("CreateWindowA");
    theme_caption(hwnd);
    if (!sized) {
        window_fit_output(hwnd);
    } else if (window_dpi(hwnd) != 96) {
        const UINT dpi = window_dpi(hwnd);
        RECT s = {0, 0, (LONG)((int64_t)win_w * dpi / 96), (LONG)((int64_t)win_h * dpi / 96)};
        AdjustWindowRect(&s, WS_OVERLAPPEDWINDOW, FALSE);
        SetWindowPos(hwnd, NULL, 0, 0, s.right - s.left, s.bottom - s.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    /* (no activate: shown at the bottom of the z-order, so a game in front keeps its focus) */
    if (noactivate)
        SetWindowPos(hwnd, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    else {
        ShowWindow(hwnd, SW_SHOW);
        /* ((Triforce, 11-18) brought to the front: after the Insert menu's Restart now the new window opened behind
           another one (the run that started it had exited meanwhile, and the window it handed the front to kept it), and
           the controllers, which count only while the game is in front (nn_hid.c), did nothing until the game was quit
           and started by hand (#bug-tracker "Controller fails to work upon restart"). The run before allows it
           (hos_relaunch.c AllowSetForegroundWindow); a start from Setup or an icon is in front already) */
        SetForegroundWindow(hwnd);
        if (GetForegroundWindow() != hwnd)
            hos_log("display: the window did not come to the front at its start (controllers count once it is in front)");
    }
    if (getenv("HOS_FULLSCREEN") && atoi(getenv("HOS_FULLSCREEN"))) set_fullscreen(hwnd, 1);
    RAWINPUTDEVICE rid = {1, 2, 0, hwnd};   /* generic desktop mouse: WM_INPUT while the window is in front */
    RegisterRawInputDevices(&rid, 1, sizeof rid);
    renderer = rx_start(hwnd);
    if (!renderer) {
        /* (Triforce) No renderer started (Vulkan lists no graphics card it can use, or triforce_vk.dll is not there): the
           game ends at once and says why. Behind a black window it played on, sound and all, until the player closed it,
           and nothing on screen said what was wrong. The renderer's own lines are in the log ("vk: no Vulkan 1.3 GPU",
           "rx: ... did not load"). A test's window that takes no focus (HOS_WINDOW_NOACTIVATE) has nobody to read a
           message: it only ends */
        hos_log("display: the renderer did not start: the game ends");
        hos_log_flush();
        { void hos_fs_save_finish(void); hos_fs_save_finish(); }   /* (host/nn_fs.c: as every other end of the game) */
        if (!noactivate)
            MessageBoxA(hwnd, "Triforce could not start its renderer, so the game cannot show a picture and ends here.\n\n"
                        "It needs a graphics card with Vulkan 1.3 and a current driver: update your graphics driver and start "
                        "the game again. If triforce_vk.dll is missing from the game folder (an antivirus program may have "
                        "taken it), run Triforce Setup again.\n\ntriforce_log.txt in the game folder says what was found.",
                        "Triforce", MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
        /* ((Triforce) said already: no unclean-end record, and no second window after it (host/hos_crash_dialog.h) */
        { void hos_crash_clean_end(void); hos_crash_clean_end(); }
        ExitProcess(1);
    }
    SetEvent(renderer_up);
    SetTimer(hwnd, 1, 250, NULL);
    MSG m;
    while (GetMessageA(&m, NULL, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessageA(&m);
    }
    return 0;
}

/* (hookshot) The game's first work for the GPU waits for the renderer. It ran beside the renderer's start, and what it submitted while the
   shaders were being prepared (80 s on a first start) was lost: that run had no ambient light, black foliage and dark characters. The
   game itself goes on starting as it did: held at the start instead, it left holes in the ground */
void hos_renderer_wait(void) {
    { const char *e = getenv("HOS_NO_RENDERER_WAIT"); if (e && atoi(e) != 0) return; }   /* (=0: the wait, as without it) */   /* (a test: the game's first GPU work no longer waits for the renderer, as before lighting-fix) */
    if (renderer_up) WaitForSingleObject(renderer_up, INFINITE);
}

void hos_display_start(void) {
    if (getenv("HOS_HEADLESS")) {   /* no window: the renderer still draws, offscreen (screenshots, frame dumps) */
        rx_start(NULL);
        return;
    }
    renderer_up = CreateEventA(NULL, TRUE, FALSE, NULL);
    if (!renderer_up) display_start_failed("CreateEventA");
    HANDLE thread = CreateThread(NULL, 0, display_main, NULL, 0, NULL);
    if (!thread) display_start_failed("CreateThread");
    CloseHandle(thread);
}
