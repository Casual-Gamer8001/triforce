/* (linux) The game's window on SDL (host/hos_sdl.c: SDL3, Wayland when there is one, else X11; or SDL2): what
   host/display.c is on Windows. The window lives on the process's main thread, as SDL wants it (hos_main.c runs the
   game on a thread of its own on Linux); the Vulkan back end makes its surface through SDL (gpu/vk/vk_api.h
   MkwVkWindow), on a thread of its own so the window keeps answering while the shaders are prepared.

   The keyboard's state goes to hos_posix_keys (GetAsyncKeyState, for nn_hid.c and the Insert menu), the window's focus
   and the screen's size to hos_posix_window (GetForegroundWindow, GetSystemMetrics).
   HOS_HEADLESS=1: no window. HOS_WINDOW_SIZE=<w>x<h>: its size (default 1280x720). F10 or Alt+Enter: fullscreen (HOS_FULLSCREEN=1 to
   start so). Mouse: a click in the window captures it (relative motion, for nn_hid.c), Esc or leaving releases it.
   While the Insert menu is open the mouse is free (the cursor shown, for the menu's clicks: hos_mouse_pointer) and
   the game gets none of it; the capture it had comes back when the menu closes. */
#include "../hos.h"
#include "../hos_sdl.h"
#include "../hos_screens.h"   /* ((Triforce) the connected screens, for the Output resolution) */

/* (the window's app id: the applications menu's entry names it as its StartupWMClass, builder/linux/hookshot_builder.py) */
#define HOS_APP_ID "io.github.NotRexed.Hookshot"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "../../gpu/vk/vk_api.h"
#include "../hos_video_order.h"   /* ((Triforce) the driver order a run asks for) */

int rx_start(void *hwnd);
/* ((Triforce) a variable with a value: a wrapper that exports a name and sets it to nothing is a placeholder, not evidence) */
static int hos_env_set(const char *name) {
    const char *v = getenv(name);
    return v && *v;
}
void rx_resize(int width, int height);
void rx_close_asked(void);
void hos_sdl_pads_pump(void);   /* host/pad_sdl.c: controllers, on this thread, as SDL's queue wants */
void hos_relaunch_ask(void);        /* (host/hos_relaunch.c: the Insert menu's Restart now) */
void hos_window_closed_exit(void);

volatile LONG64 hos_present_count;   /* (nvn_native.c: the game's presents) */
__attribute__((visibility("default"))) volatile uint8_t hos_posix_keys[256];
__attribute__((visibility("default"))) volatile int hos_posix_window[4];   /* focused, screen width, screen height, fullscreen */

static volatile LONG mouse_dx, mouse_dy, mouse_captured;
/* ((Triforce) nn_hid.c, the item carousel's steps: captured at this moment (mouse_stick's capture is its last tick's: Esc lets
   the mouse go between two) */
int hos_mouse_captured_now(void) { return mouse_captured != 0; }
/* ((Triforce) the N64 menu's Map page in front, with other players to point at: the mouse let go this long from now, its capture
   back after (free_mouse, on the window's thread)) */
static volatile int64_t free_until;
void hos_mouse_free_for(int64_t ns) { __atomic_store_n(&free_until, hos_now_ns() + ns, __ATOMIC_RELEASE); }
static int free_now(void) { return hos_now_ns() < __atomic_load_n(&free_until, __ATOMIC_ACQUIRE); }
int hos_mouse_take(int32_t *dx, int32_t *dy) {
    *dx = InterlockedExchange(&mouse_dx, 0);
    *dy = InterlockedExchange(&mouse_dy, 0);
    return mouse_captured;
}

/* (nn_hid.c) the game's menus do not take the mouse here: its capture, and with it its buttons, stay the game's */
int hos_mouse_in_game_menu(void) { return 0; }
/* (host/oot_menu.c's first half, built here for the System page's Mods and Quit entries: the game's menus get no free mouse
   on this window, so it finds none (0) and leaves the cursor and the wheel alone; host/display.c has the Windows ones) */
void hos_mouse_game_menu(void) {}
void hos_mouse_game_menu_gone(void) {}
int hos_mouse_wheel_take(void) { return 0; }
int hos_mouse_game_pointer(int *x, int *y, int *w, int *h, uint32_t *pressed, int *wheel) {
    *x = *y = *w = *h = 0, *pressed = 0, *wheel = 0;
    return 0;
}

/* (mouse_native.c) motion taken and not used, put back for the next taker (the player camera's) */
void hos_mouse_give_back(int32_t dx, int32_t dy) {
    InterlockedExchangeAdd(&mouse_dx, dx);
    InterlockedExchangeAdd(&mouse_dy, dy);
}

/* ---- the free mouse, for the Insert menu (gpu/vk/vk_api.h MkwVkPointer): set on the main thread, read on the renderer's ---- */
static volatile LONG ptr_x, ptr_y, ptr_in, ptr_held, ptr_pressed, ptr_wheel;   /* (x, y in window units; wheel in 1/120 notches) */
static volatile int menu_open;   /* (WM_APP + 8: the menu's state, as the window last heard it) */
int rx_option(int id, int otherwise);
void rx_option_set(int id, int value);
static void *window;
int hos_mouse_pointer(MkwVkPointer *out) {
    memset(out, 0, sizeof *out);
    if (!window || mouse_captured) return 0;
    int ww = 0, wh = 0, pw = 0, ph = 0;
    hos_sdl_window_size(window, &ww, &wh);   /* (SDL's position is in the window's units: scaled to its pixels) */
    hos_sdl_pixel_size(window, &pw, &ph);
    if (ww <= 0 || wh <= 0 || pw <= 0 || ph <= 0) return 0;
    out->x = (int32_t)((int64_t)ptr_x * pw / ww), out->y = (int32_t)((int64_t)ptr_y * ph / wh);
    out->width = pw, out->height = ph;
    out->held = (uint32_t)ptr_held;
    out->pressed = (uint32_t)InterlockedExchange(&ptr_pressed, 0);
    const LONG wheel = InterlockedExchange(&ptr_wheel, 0);
    out->wheel = wheel / 120;
    if (wheel % 120) InterlockedExchangeAdd(&ptr_wheel, wheel % 120);   /* (a part of a notch: kept for the next) */
    return ptr_in && hos_posix_window[0];
}
/* ((Triforce) 11-17; Linux 12-05, contributed) Text typed while the menu wants it (the Mods screen's search: rx_option
   HOS_OPT_TEXT_WANTED), to the menu as code points (HOS_OPT_TEXT_CHAR), as host/display.c does: the characters, 8 Backspace,
   127 Ctrl+Backspace; Ctrl+V the clipboard's text. Enter, Esc and Tab stay the menu's keys */
int rx_option(int id, int otherwise);
void rx_option_set(int id, int value);
static int text_on;   /* (SDL's text input is on: this thread's) */
static void typed_utf8(const char *t, int paste) {
    const unsigned char *u = (const unsigned char *)t;
    for (int n = 0; *u && n < 100; n++) {
        unsigned cp;
        int len;
        if (*u < 0x80) cp = *u, len = 1;
        else if ((*u & 0xE0) == 0xC0) cp = *u & 0x1F, len = 2;
        else if ((*u & 0xF0) == 0xE0) cp = *u & 0x0F, len = 3;
        else if ((*u & 0xF8) == 0xF0) cp = *u & 0x07, len = 4;
        else { u++; continue; }
        int ok = 1;
        for (int i = 1; i < len; i++) {
            if ((u[i] & 0xC0) != 0x80) { ok = 0; break; }   /* (also stops at the string's end) */
            cp = cp << 6 | (u[i] & 0x3F);
        }
        if (!ok) { u++; continue; }
        u += len;
        if (cp >= 0xD800 && cp < 0xE000) continue;
        if (paste && (cp < 0x20 || cp == 0x7f)) cp = ' ';   /* (a line's end, a tab: a space, never the menu's own codes) */
        if (cp < 0x20 || cp == 0x7f) continue;
        rx_option_set(HOS_OPT_TEXT_CHAR, (int)cp);
    }
}
static void typed_key(int scancode, uint16_t mod) {   /* (a key down while text is on) */
    const int ctrl = (mod & 0x00C0) != 0;
    if (scancode == 42) rx_option_set(HOS_OPT_TEXT_CHAR, ctrl ? 127 : 8);   /* Backspace */
    else if (scancode == 25 && ctrl) {   /* Ctrl+V */
        char clip[512];
        if (hos_sdl_clipboard_text(clip, sizeof clip)) typed_utf8(clip, 1);
    }
}

static uint32_t sdl_button_bit(int b) { return b == 1 ? HOS_MOUSE_LEFT : b == 3 ? HOS_MOUSE_RIGHT : b == 2 ? HOS_MOUSE_MIDDLE : 0; }

/* ---- ((Triforce) the cursor over the window, as host/display.c's on Windows (gm_cursor_shown): shown until the pads or the
   keys are used (nn_hid.c: hos_player_input_ns), and again once the mouse is (moved, or a button pressed). Before, it was
   hidden only while the mouse was captured, so a player on a controller had it in the middle of the picture. While it is
   hidden a move of up to 4 units (SDL's window units) does not bring it back, nor does the first move after the window
   changed size (SDL can report the cursor at rest at its new point in the window: F10). The Insert menu shows it, for its
   clicks; a move under it counts as the mouse used. Without the focus it is shown. The capture's relative mode hides it
   on its own. ((Triforce) 12-05) It hides after the mouse has been still for the idle delay while the window has the
   focus, too, unless the Insert menu has the pointer (its clicks need it shown); coming back to the window starts that
   delay again. Window thread only ---- */
int64_t hos_player_input_ns(void);
static int gm_shown = 1, gm_rebase = 1, cursor_hidden, gm_focused;
static float gm_mx, gm_my;
static int64_t gm_mouse_ns;
/* (the idle delay: 2.5 s, as on Windows, where the timer asks every 250 ms) */
#define GM_IDLE_HIDE_NS 2500000000LL
static void gm_mouse_init(void) { hos_sdl_mouse_position(&gm_mx, &gm_my); gm_rebase = 0; }
static void gm_mouse_used(void) { gm_mouse_ns = hos_now_ns(), gm_shown = 1; }
static int gm_cursor_shown(void) {
    if (gm_shown && hos_player_input_ns() > gm_mouse_ns) gm_shown = 0;
    return gm_shown;
}
/* the idle delay, asked before the cursor is applied. Coming back in front starts it again, and shows a cursor only the
   delay had hidden (not one the pads or keys hid). The free cursor only: the capture's relative mode hides it, and its
   motion is the camera's */
static void gm_focus_changed(int focused) {
    if (focused && !gm_focused && hos_player_input_ns() <= gm_mouse_ns) gm_mouse_used();
    gm_focused = focused;
}
static void gm_idle_tick(void) {
    const int focused = hos_posix_window[0];
    gm_focus_changed(focused);
    if (focused && gm_shown && !menu_open && !mouse_captured && hos_now_ns() - gm_mouse_ns >= GM_IDLE_HIDE_NS) gm_shown = 0;
}
/* a move to (x, y): from the last point a move counted at, any other point while shown, more than 4 units away while hidden */
static void gm_mouse_moved(float x, float y) {
    if (gm_rebase) {
        gm_rebase = 0, gm_mx = x, gm_my = y;
        return;
    }
    const float slack = gm_cursor_shown() ? 0.0f : 4.0f;
    if (fabsf(x - gm_mx) <= slack && fabsf(y - gm_my) <= slack) return;
    gm_mx = x, gm_my = y;
    gm_mouse_used();
}
static void cursor_apply(void) {
    gm_idle_tick();
    const int hide = !menu_open && hos_posix_window[0] && !gm_cursor_shown();
    if (hide == cursor_hidden) return;
    cursor_hidden = hide;
    hos_sdl_cursor(!hide);
}

/* ---- keys: SDL's scancodes (USB HID usages) as Windows' virtual keys ---- */
static void keys_update(void) {
    int n = 0;
    const uint8_t *k = hos_sdl_keys(&n);
    uint8_t v[256];
    memset(v, 0, sizeof v);
    if (k && hos_posix_window[0]) {
#define K(sc) ((sc) < n && k[sc])
        for (int i = 0; i < 26; i++) v['A' + i] = K(4 + i);
        for (int i = 0; i < 9; i++) v['1' + i] = K(30 + i);
        v['0'] = K(39);
        v[VK_RETURN] = K(40) || K(88), v[VK_ESCAPE] = K(41), v[VK_BACK] = K(42), v[VK_TAB] = K(43), v[VK_SPACE] = K(44);
        v[VK_OEM_MINUS] = K(45), v[VK_OEM_PLUS] = K(46), v[VK_OEM_1] = K(51), v[VK_OEM_3] = K(53);
        v[VK_OEM_COMMA] = K(54), v[VK_OEM_PERIOD] = K(55), v[VK_OEM_2] = K(56), v[VK_CAPITAL] = K(57);
        v[VK_OEM_4] = K(47), v[VK_OEM_6] = K(48), v[VK_OEM_5] = K(49), v[VK_OEM_7] = K(52);   /* ([ ] \ ') */
        for (int i = 0; i < 12; i++) v[VK_F1 + i] = K(58 + i);
        v[VK_PAUSE] = K(72), v[VK_INSERT] = K(73), v[VK_HOME] = K(74), v[VK_PRIOR] = K(75), v[VK_DELETE] = K(76);
        v[VK_END] = K(77), v[VK_NEXT] = K(78), v[VK_RIGHT] = K(79), v[VK_LEFT] = K(80), v[VK_DOWN] = K(81), v[VK_UP] = K(82);
        v[VK_DIVIDE] = K(84), v[VK_MULTIPLY] = K(85), v[VK_SUBTRACT] = K(86), v[VK_ADD] = K(87);
        for (int i = 0; i < 9; i++) v[VK_NUMPAD0 + 1 + i] = K(89 + i);
        v[VK_NUMPAD0] = K(98), v[VK_DECIMAL] = K(99);
        v[VK_LCONTROL] = K(224), v[VK_LSHIFT] = K(225), v[VK_LMENU] = K(226);
        v[VK_RCONTROL] = K(228), v[VK_RSHIFT] = K(229), v[VK_RMENU] = K(230);
#undef K
        v[VK_CONTROL] = v[VK_LCONTROL] || v[VK_RCONTROL];
        v[VK_SHIFT] = v[VK_LSHIFT] || v[VK_RSHIFT];
        v[VK_MENU] = v[VK_LMENU] || v[VK_RMENU];
        const uint32_t b = hos_sdl_mouse_buttons();
        v[VK_LBUTTON] = (b & 1) != 0, v[VK_MBUTTON] = (b & 2) != 0, v[VK_RBUTTON] = (b & 4) != 0;
    }
    for (int i = 0; i < 256; i++) hos_posix_keys[i] = v[i];
}

/* ---- the window ---- */
static volatile int renderer;   /* the renderer presents into the window */
static HANDLE renderer_up;   /* (set once rx_start has returned, ready or not: hos_renderer_wait) */
static int fullscreen;

static int create_surface(void *w, void *instance, void *surface) { return hos_sdl_vulkan_surface(w, instance, surface); }
static void drawable_size(void *w, int *width, int *height) { hos_sdl_pixel_size(w, width, height); }
/* (SDL's display calls belong on this thread: the loop asks every second, the renderer reads what it found) */
static volatile int refresh_now;
static int refresh_mhz(void *w) { (void)w; return __atomic_load_n(&refresh_now, __ATOMIC_RELAXED); }
static MkwVkWindow vk_window = {MKWVK_WINDOW_VERSION, create_surface, drawable_size, NULL, refresh_mhz};

/* Esc let the captured mouse go just before it opened the Insert menu (Menu shortcut "Insert, F1 or Esc"): the capture
   that comes back when the menu closes. Spent by the next capture or menu */
static int esc_had_capture;
static void mouse_capture(int on) {
    int rx_option(int id, int otherwise);
    if (on && rx_option(6, 0) == 2) return;   /* ((Triforce) Mouse camera Off: the mouse plays no part, a click does not capture it) */
    if (on == (int)mouse_captured) return;
    mouse_captured = on;
    InterlockedExchange(&mouse_dx, 0);
    InterlockedExchange(&mouse_dy, 0);
    if (on) esc_had_capture = 0;
    else if (gm_cursor_shown()) gm_mouse_ns = hos_now_ns();   /* ((Triforce) the free cursor's idle delay starts now, the pads' rule asked first) */
    hos_sdl_relative_mouse(window, on);
}
static void set_fullscreen(int on) {
    if (on == fullscreen) return;
    fullscreen = on;
    hos_posix_window[3] = on;
    hos_sdl_fullscreen(window, on);
    hos_log("display: %s", on ? "fullscreen" : "windowed");
}

static volatile int renderer_failed;   /* ((Triforce, 11-24) rx_start answered 0: the window's thread says so and ends the game) */
static DWORD WINAPI renderer_main(void *p) {
    (void)p;
    const int ok = rx_start(&vk_window);
    if (!ok) {
        /* ((Triforce, 11-24) as host/display.c on Windows: the game ends at once and says why. Behind a black window it
           played on, sound and all, until the player closed it. The message is the window's thread's to show (SDL's
           window calls belong there: hos_display_loop); the game's first work for the GPU goes on waiting meanwhile
           (hos_renderer_wait: renderer_up is never set) */
        __atomic_store_n(&renderer_failed, 1, __ATOMIC_RELEASE);
        return 0;
    }
    renderer = ok;
    if (ok) {   /* (a size change while it started) */
        int w = 0, h = 0;
        hos_sdl_pixel_size(window, &w, &h);
        if (w > 0 && h > 0) rx_resize(w, h);
    }
    SetEvent(renderer_up);
    return 0;
}

/* (hookshot) host/display.c's: the game's first work for the GPU waits for the renderer (nvn_native.c), so nothing it submits while
   the shaders are prepared is lost. Without a window the renderer starts on the game's own thread, before this is asked */
void hos_renderer_wait(void) {
    { const char *e = getenv("HOS_NO_RENDERER_WAIT"); if (e && atoi(e) != 0) return; }
    if (renderer_up) WaitForSingleObject(renderer_up, INFINITE);
}

static volatile int start_asked;
static volatile int fullscreen_asked = -1;   /* (the Insert menu's row, from the renderer's thread: applied on this one) */
static volatile int menu_asked = -1;         /* (the Insert menu opened or closed, likewise) */
static volatile int restart_asked;           /* (the Insert menu's Restart now: the window closes as by the player) */
static volatile int close_asked;             /* (the Insert menu's Quit: likewise, without the relaunch) */

/* PostMessageA to the window (host/posix/win32_posix.c): WM_APP + 7, the Insert menu's Fullscreen row, WM_APP + 8 the
   menu opened or closed, WM_APP + 9 its Restart now, WM_CLOSE its Quit (host/display.c's) */
__attribute__((visibility("default"))) void hos_posix_post_message(uint32_t msg, uintptr_t wp, intptr_t lp) {
    (void)lp;
    if (msg == WM_APP + 7) __atomic_store_n(&fullscreen_asked, wp ? 1 : 0, __ATOMIC_RELEASE);
    if (msg == WM_APP + 8) __atomic_store_n(&menu_asked, wp ? 1 : 0, __ATOMIC_RELEASE);
    if (msg == WM_APP + 9) __atomic_store_n(&restart_asked, 1, __ATOMIC_RELEASE);
    if (msg == WM_CLOSE) __atomic_store_n(&close_asked, 1, __ATOMIC_RELEASE);
}
/* ((Triforce, 11-19) benchmark mode's end, host/hos_bench.c: the window closes as at the Insert menu's Quit, on its own thread) */
void hos_window_close(void) { __atomic_store_n(&close_asked, 1, __ATOMIC_RELEASE); }
/* the menu opened: the mouse let go (its capture kept for later); closed: the capture back, if the window still has the focus */
static int captured_before_menu;
void hos_input_clear_toggles(void);   /* ((Triforce) 11-24: host/nn_hid.c, hold-to-toggle's latches) */
static void free_mouse(void) {
    static int had;
    const int on = free_now() && !menu_open;
    if (on && mouse_captured) had = 1, mouse_capture(0);
    else if (!on && had) {
        had = 0;
        if (!menu_open && hos_posix_window[0]) mouse_capture(1);
        else if (menu_open) captured_before_menu = 1;
    }
}
static void menu_mouse(int open) {
    if (open == menu_open) return;
    menu_open = open;
    if (open) {
        hos_input_clear_toggles();
        captured_before_menu = (int)mouse_captured || esc_had_capture;   /* (opened by Esc, which let it go) */
        esc_had_capture = 0;
        mouse_capture(0);
        InterlockedExchange(&ptr_pressed, 0), InterlockedExchange(&ptr_wheel, 0);
    } else {
        if (captured_before_menu && hos_posix_window[0]) mouse_capture(1);
        captured_before_menu = 0;
    }
}
/* ((Triforce) host/hos_screens.h) Every connected display, read once on the main thread in hos_display_init (SDL's video
   calls belong to it): SDL's list with the main display first, which is the one the window opens on as far as the host
   can say (the compositor places it); from an SDL without the list, the main display alone, by the size already read */
static HosScreen screens[16];
static int screens_n;
static void screens_read(int main_w, int main_h) {
    HosSdlDisplay d[16];
    const int n = hos_sdl_displays(d, 16);
    screens_n = 0;
    for (int i = 0; i < n; i++) {
        if (d[i].w <= 0 || d[i].h <= 0) continue;
        HosScreen *s = &screens[screens_n];
        memset(s, 0, sizeof *s);
        s->w = d[i].w, s->h = d[i].h, s->opens = screens_n == 0;
        snprintf(s->name, sizeof s->name, "%s", d[i].name);
        screens_n++;
    }
    if (!screens_n && main_w > 0 && main_h > 0) {
        memset(&screens[0], 0, sizeof screens[0]);
        screens[0].w = main_w, screens[0].h = main_h, screens[0].opens = 1;
        screens_n = 1;
    }
}
int hos_screens(HosScreen *out, int cap) {
    const int n = screens_n < cap ? screens_n : cap;
    memcpy(out, screens, (size_t)n * sizeof *out);
    return n;
}
static int sdl_ready;
int hos_display_owns_sdl(void) { return sdl_ready; }   /* (controllers stay on this thread while it runs SDL) */

/* main(), before the game: SDL's video on this, the main, thread; the screen's size for GetSystemMetrics.
   Returns 1 when ready, 0 for explicit headless, -1 for startup failure. */
int hos_display_init(void) {
    if (getenv("HOS_HEADLESS")) return 0;
    if (!hos_sdl_load()) {
        hos_log("display: no SDL: no window");
        fprintf(stderr, "display: no SDL: no window\n");
        return -1;
    }
    hos_sdl_identity("Triforce", HOS_APP_ID);
    hos_sdl_hint("SDL_VIDEO_X11_NET_WM_BYPASS_COMPOSITOR", "0");
    hos_sdl_hint("SDL_JOYSTICK_ALLOW_BACKGROUND_EVENTS", "1");
    /* (bundled SDL tries x11 before wayland. NVIDIA's X11 surface has no mailbox, and an immediate
       present then drops vblank for every output. Wayland has mailbox. SDL_VIDEODRIVER (SDL3: SDL_VIDEO_DRIVER) still wins.
       Under gamescope (XDG_CURRENT_DESKTOP names it: Steam Deck game mode) SDL keeps its own order.) */
    const char* desktop = getenv("XDG_CURRENT_DESKTOP");
    const int gamescope = desktop && strstr(desktop, "gamescope");
    /* ((Triforce) started by Steam on a Steam Deck's desktop session, an X11 window first. Steam is an X11 client and does
       not follow the focus of a native Wayland window, so it kept the desktop layout bound to the controller and the
       player's presses arrived as the desktop's keys (a face button opening the in-game menu, L2 sending Escape). Given an
       X11 window it follows the focus and hands the controller to the game, as in Game Mode. Only the Deck: elsewhere the
       cost of leaving Wayland's mailbox present is unmeasured (host/hos_video_order.h). A variable Steam sets is the
       evidence of its launch; one set to nothing is a wrapper's placeholder) */
    const int steam_launch = hos_env_set("SteamGameId") || hos_env_set("SteamAppId") ||
                             hos_env_set("STEAM_COMPAT_CLIENT_INSTALL_PATH");
    const char *order = hos_sdl_video_order(steam_launch, gamescope != 0, hos_sdl_is_deck());
    if (!hos_env_set("SDL_VIDEODRIVER") && !hos_env_set("SDL_VIDEO_DRIVER") && order)
        hos_sdl_hint(hos_sdl_load() == 3 ? "SDL_VIDEO_DRIVER" : "SDL_VIDEODRIVER", order);
    /* (SDL2 on Wayland: libdecor from the start. SDL2 2.32 asks for the compositor's decorations before the window's first
       configure, and a compositor that answers "the client draws them" (COSMIC) has it unmap and map the window again
       with libdecor inside that wait, which then waits forever on a field the switch cleared: no window, no renderer.
       libdecor takes the compositor's decorations itself where they are offered; with no libdecor SDL keeps
       its own. SDL3 waits on the window's state and is left alone; SDL_VIDEO_WAYLAND_PREFER_LIBDECOR still wins) */
    if (hos_sdl_load() == 2) hos_sdl_hint("SDL_VIDEO_WAYLAND_PREFER_LIBDECOR", "1");
    if (!hos_sdl_init(HOS_SDL_VIDEO | HOS_SDL_EVENTS)) {
        hos_log("display: SDL_Init: %s: no window", hos_sdl_error());
        fprintf(stderr, "display: SDL_Init: %s: no window\n", hos_sdl_error());
        return -1;
    }
    int w = 0, h = 0;
    if (hos_sdl_desktop_size(&w, &h)) hos_posix_window[1] = w, hos_posix_window[2] = h;
    screens_read(w, h);   /* ((Triforce) every display, on this thread: the game's asks later, hos_screens) */
    sdl_ready = 1;
    return 1;
}

/* (Triforce) The size, in pixels, of the display the game's window opens on, for the Output resolution
   (host/nn_applet.c): the desktop's main display, as hos_display_init read it before the game; 0 x 0 with no SDL or no
   display (HOS_HEADLESS). A window on another display keeps the picture it started with, fitted into it. */
void hos_screen_size(int *w, int *h) { *w = hos_posix_window[1], *h = hos_posix_window[2]; }

/* the game's thread, when NVN is up (hos_main.c): the window is made on the main thread, which waits for this */
void hos_display_start(void) {
    if (getenv("HOS_HEADLESS") || !sdl_ready) {   /* no window: the renderer still draws, offscreen (screenshots) */
        rx_start(NULL);
        return;
    }
    renderer_up = CreateEventA(NULL, TRUE, FALSE, NULL);
    __atomic_store_n(&start_asked, 1, __ATOMIC_RELEASE);
}

/* the main thread's loop, until the process ends: the window once asked for, then its events */
void hos_display_loop(void) {
    if (!sdl_ready) {
        for (;;) Sleep(1000);
    }
    HosSdlEvent e;
    while (!__atomic_load_n(&start_asked, __ATOMIC_ACQUIRE)) hos_sdl_wait_event(&e, 10);   /* (nothing to show yet) */
    extern float hos_aspect_ratio;
    /* (the picture's shape when it is not 16:9, the Output resolution's own or the Ultrawide row's: 960 x 720 for 4:3, 1728 x 720 for 3840 x 1600) */
    int win_w = hos_aspect_ratio > 0.0f ? (int)(720 * hos_aspect_ratio + 0.5f) : 1280, win_h = 720;
    if (getenv("HOS_WINDOW_SIZE")) {
        int w = 0, h = 0;
        if (sscanf(getenv("HOS_WINDOW_SIZE"), "%dx%d", &w, &h) == 2 && w >= 64 && h >= 64) win_w = w, win_h = h;
    }
    window = hos_sdl_window(HOS_GAME_TITLE, win_w, win_h);
    if (!window) {
        hos_log("display: SDL_CreateWindow: %s: no window", hos_sdl_error());
        fprintf(stderr, "display: SDL_CreateWindow: %s: no window\n", hos_sdl_error());
        hos_log_flush();
        { void hos_crash_clean_end(void); hos_crash_clean_end(); }   /* ((Triforce) no unclean-end record: host/hos_crash_record.c */
        ExitProcess(1);
    }
    vk_window.window = window;
    hos_posix_window[0] = 1;
    {   /* the window's icon: hookshot.png beside the game (make_game.py puts it there), for X11 and the compositors that
           take one from the window; the others find it through the menu entry */
        char png[MAX_PATH];
        DWORD n = GetModuleFileNameA(NULL, png, MAX_PATH);
        while (n && png[n - 1] != '/') n--;
        snprintf(png + n, sizeof png - n, "triforce.png");
        hos_sdl_icon(window, png);
    }
    if (getenv("HOS_FULLSCREEN") && atoi(getenv("HOS_FULLSCREEN"))) set_fullscreen(1);
    __atomic_store_n(&refresh_now, hos_sdl_refresh_mhz(window), __ATOMIC_RELAXED);
    gm_mouse_init();   /* ((Triforce) the cursor's point before the first motion, even if the pads are used first) */
    CloseHandle(CreateThread(NULL, 0, renderer_main, NULL, 0, NULL));
    DWORD refresh_asked = GetTickCount();
    for (;;) {
        hos_sdl_pads_pump();
        if (GetTickCount() - refresh_asked >= 1000) {   /* (the window may have moved to another display) */
            refresh_asked = GetTickCount();
            __atomic_store_n(&refresh_now, hos_sdl_refresh_mhz(window), __ATOMIC_RELAXED);
        }
        if (hos_sdl_wait_event(&e, 4)) {
            do {
                switch (e.type) {
                case HOS_SDL_EV_QUIT:
                case HOS_SDL_EV_CLOSE:
                    rx_close_asked();   /* (a start still preparing the shaders keeps what it made) */
                    hos_window_closed_exit();
                case HOS_SDL_EV_RESIZED:
                    gm_rebase = 1;
                    if (renderer) {
                        int w = 0, h = 0;
                        hos_sdl_pixel_size(window, &w, &h);
                        rx_resize(w, h);
                    }
                    break;
                case HOS_SDL_EV_FOCUS_GAINED:
                    hos_posix_window[0] = 1;
                    gm_focus_changed(1);
                    break;
                case HOS_SDL_EV_FOCUS_LOST:
                    gm_focus_changed(0);
                    hos_posix_window[0] = 0;
                    mouse_capture(0);
                    hos_input_clear_toggles();
                    ptr_in = 0, ptr_held = 0;
                    break;
                case HOS_SDL_EV_MOUSE_LEAVE:
                    /* (Wayland: turning the relative mode on sends a leave in the same millisecond (Mutter), and
                       releasing here dropped the capture before the first motion: the mouse turned nothing and its
                       buttons did nothing. The capture goes with the window's focus, not with the pointer: Windows
                       releases on WM_KILLFOCUS alone, host/display.c.) */
                    ptr_in = 0;
                    break;
                case HOS_SDL_EV_MOUSE_ENTER:
                    ptr_in = 1;
                    break;
                case HOS_SDL_EV_KEY_DOWN: {
                    const int scancode = e.scancode, mod = e.mod;
                    if (e.scancode == 41) {   /* Esc (it may open the Insert menu too: the capture comes back) */
                        if (!menu_open && mouse_captured) esc_had_capture = 1;
                        mouse_capture(0);
                    }
                    if (text_on) typed_key(scancode, (uint16_t)mod);
                    if (!e.repeat && ((scancode == 67 && !(mod & 0x0FC3)) || (scancode == 40 && (mod & 0x300)))) set_fullscreen(!fullscreen);   /* F10, Alt+Enter (Triforce: F11 is off) */
                    break;
                }
                case HOS_SDL_EV_TEXT:
                    if (text_on) typed_utf8(e.text, 0);
                    break;
                case HOS_SDL_EV_MOUSE_DOWN:
                    ptr_x = (LONG)e.x, ptr_y = (LONG)e.y, ptr_in = 1;
                    InterlockedOr(&ptr_held, (LONG)sdl_button_bit(e.button));
                    gm_mouse_used();
                    if (menu_open) InterlockedOr(&ptr_pressed, (LONG)sdl_button_bit(e.button));   /* (the menu's click) */
                    else if (renderer && !mouse_captured && !free_now()) mouse_capture(1);
                    break;
                case HOS_SDL_EV_MOUSE_UP:
                    ptr_x = (LONG)e.x, ptr_y = (LONG)e.y;
                    InterlockedAnd(&ptr_held, ~(LONG)sdl_button_bit(e.button));
                    break;
                case HOS_SDL_EV_MOUSE_WHEEL:
                    if (menu_open) InterlockedExchangeAdd(&ptr_wheel, (LONG)(e.wheel * 120));
                    break;
                case HOS_SDL_EV_MOUSE_MOTION:
                    if (!mouse_captured) ptr_x = (LONG)e.x, ptr_y = (LONG)e.y, ptr_in = 1, gm_mouse_moved(e.x, e.y);
                    if (mouse_captured) {   /* (SDL3's motion comes in fractions of a pixel: the remainders kept for the next) */
                        static float rx, ry;
                        rx += e.dx, ry += e.dy;
                        const LONG dx = (LONG)rx, dy = (LONG)ry;
                        rx -= (float)dx, ry -= (float)dy;
                        InterlockedExchangeAdd(&mouse_dx, dx);
                        InterlockedExchangeAdd(&mouse_dy, dy);
                    }
                    break;
                }
            } while (hos_sdl_poll_event(&e));
        }
        const int asked = __atomic_exchange_n(&fullscreen_asked, -1, __ATOMIC_ACQ_REL);
        if (asked >= 0) set_fullscreen(asked);
        const int menu = __atomic_exchange_n(&menu_asked, -1, __ATOMIC_ACQ_REL);
        if (menu >= 0) menu_mouse(menu);
        free_mouse();
        {   /* (text input follows the menu's want: SDL sends text events only then) */
            const int want = menu_open && rx_option(HOS_OPT_TEXT_WANTED, 0);
            if (want != text_on) text_on = want, hos_sdl_text_input(window, want);
        }
        if (__atomic_load_n(&restart_asked, __ATOMIC_ACQUIRE)) {
            hos_relaunch_ask();
            rx_close_asked();
            hos_window_closed_exit();
        }
        if (__atomic_load_n(&close_asked, __ATOMIC_ACQUIRE)) {
            rx_close_asked();
            hos_window_closed_exit();
        }
        if (__atomic_load_n(&renderer_failed, __ATOMIC_ACQUIRE)) {
            /* ((Triforce, 11-24) no renderer started (Vulkan lists no graphics card it can use, or triforce_vk.so is not
               there): said in the log, on stderr and in a message window, and the game ends. The renderer's own lines
               are in the log ("vk: no Vulkan 1.3 GPU", "rx: ... did not load"). A test's run (HOS_WINDOW_NOACTIVATE)
               has nobody to read a message: it only ends */
            static const char text[] =
                "Triforce could not start its renderer, so the game cannot show a picture and ends here.\n\n"
                "It needs a graphics card with Vulkan 1.3 and a current driver (Mesa or the vendor's): update your "
                "graphics driver and start the game again. If triforce_vk.so is missing from the game folder, run "
                "Triforce Setup again.\n\ntriforce_log.txt in the game folder says what was found.";
            hos_log("display: the renderer did not start: the game ends");
            fprintf(stderr, "display: the renderer did not start: the game ends\n");
            hos_log_flush();
            { void hos_fs_save_finish(void); hos_fs_save_finish(); }   /* (host/nn_fs.c: as every other end of the game) */
            mouse_capture(0);
            if (!getenv("HOS_WINDOW_NOACTIVATE") && !hos_sdl_message_box(window, "Triforce", text))
                hos_log("display: the message could not be shown (%s)", hos_sdl_error());
            hos_log_flush();
            /* ((Triforce) said already: no unclean-end record, and no second window after it (host/hos_crash_dialog.h) */
            { void hos_crash_clean_end(void); hos_crash_clean_end(); }
            ExitProcess(1);
        }
        keys_update();
        cursor_apply();
    }
}
