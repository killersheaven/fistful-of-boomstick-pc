/*
 * Evil Dead: A Fistful of Boomstick -- launcher.
 * Unofficial PC recompilation (c) 2026 Killers' Heaven.
 *
 * A small native window that edits settings.ini (read by the game at start,
 * see src/settings.c) and starts fistful_of_boomstick.exe next to it, with the
 * game's log going to log.txt. Four tabs: Display, Keyboard, Controller, Game.
 *
 * The key names and the default key map come from the toolkit's own input
 * code (keyboard.c / input_map.c, compiled in), so what is written here is
 * exactly what the game parses.
 */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#define _WIN32_WINNT 0x0601
#include <windows.h>
#include <commctrl.h>
#include <shlobj.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#include "input_map.h"
#include "../version.h"

void xbox_InputKeyboardBindings(InputBindings *b);   /* keyboard.c: the default map */

#define GAME_EXE   "fistful_of_boomstick.exe"
#define TITLE      "Evil Dead: A Fistful of Boomstick"

/* ---- settings model --------------------------------------------------------- */

static struct {
    int renderer;        /* 0 gpu, 1 cpu */
    int fullscreen;
    int window;          /* index into k_windows */
    int scale;           /* index into k_scales */
    int aspect;          /* 0 4:3, 1 16:9, 2 stretch */
    int vsync;
    int texfilter;       /* 0 auto 1 linear 2 point 3 aniso */
    int widescreen, progressive, sound;
    char data[MAX_PATH];
    InputBindings keys;
    InputPadMap pad;
} S;

/* Window sizes: the resolutions this monitor reports (no larger than the
 * desktop), each shown with its aspect ratio. Filled by build_windows(). */
#define MAX_WINDOWS 40
static char g_win_key[MAX_WINDOWS][16], g_win_label[MAX_WINDOWS][48];
static const char *k_windows[MAX_WINDOWS], *k_window_labels[MAX_WINDOWS];
static int N_WINDOWS, g_win_default;

static const char *aspect_name(int w, int h)
{
    static char buf[16];
    int a = w * 100 / h;
    if (a == 133) return "4:3";
    if (a == 125) return "5:4";
    if (a == 177) return "16:9";
    if (a == 160) return "16:10";
    if (a >= 233 && a <= 240) return "21:9";
    snprintf(buf, sizeof buf, "%d.%02d:1", a / 100, a % 100);
    return buf;
}

static int add_window(int w, int h)
{
    int i;
    for (i = 0; i < N_WINDOWS; i++) {
        int ww, hh;
        sscanf(g_win_key[i], "%dx%d", &ww, &hh);
        if (ww == w && hh == h) return i;
    }
    if (N_WINDOWS >= MAX_WINDOWS) return -1;
    i = N_WINDOWS++;
    snprintf(g_win_key[i], sizeof g_win_key[i], "%dx%d", w, h);
    k_windows[i] = g_win_key[i];
    k_window_labels[i] = g_win_label[i];
    return i;
}

static int win_cmp(const void *a, const void *b)
{
    int aw, ah, bw, bh;
    sscanf((const char *)a, "%dx%d", &aw, &ah);
    sscanf((const char *)b, "%dx%d", &bw, &bh);
    return aw != bw ? aw - bw : ah - bh;
}

static void build_windows(void)
{
    static const int fallback[][2] = { {1280,720}, {1280,960}, {1600,900}, {1920,1080}, {2560,1440} };
    int dw = GetSystemMetrics(SM_CXSCREEN), dh = GetSystemMetrics(SM_CYSCREEN);
    DEVMODEA dm;
    DWORD m;
    int i, best = -1, best_area = 0;

    N_WINDOWS = 0;
    memset(&dm, 0, sizeof dm); dm.dmSize = sizeof dm;
    for (m = 0; EnumDisplaySettingsA(NULL, m, &dm); m++) {
        int w = (int)dm.dmPelsWidth, h = (int)dm.dmPelsHeight;
        if (w < 640 || h < 480 || w > dw || h > dh || w < h) continue;
        add_window(w, h);
    }
    if (N_WINDOWS < 2)
        for (i = 0; i < (int)(sizeof fallback / sizeof fallback[0]); i++)
            if (fallback[i][0] <= dw && fallback[i][1] <= dh) add_window(fallback[i][0], fallback[i][1]);
    if (dw >= 640 && dh >= 480) add_window(dw, dh);
    qsort(g_win_key, N_WINDOWS, sizeof g_win_key[0], win_cmp);
    for (i = 0; i < N_WINDOWS; i++) {
        int w, h, area;
        sscanf(g_win_key[i], "%dx%d", &w, &h);
        snprintf(g_win_label[i], sizeof g_win_label[i], "%d x %d  (%s)%s", w, h, aspect_name(w, h),
                 (w == dw && h == dh) ? "  - your screen" : "");
        k_windows[i] = g_win_key[i];
        k_window_labels[i] = g_win_label[i];
        /* default window: the largest size that leaves room for the
         * taskbar and title bar (at most 85% of the screen height) */
        area = w * h;
        if (h * 100 <= dh * 85 && area > best_area) { best_area = area; best = i; }
    }
    g_win_default = best >= 0 ? best : 0;
}
static const int k_scales[] = { 1, 2, 3, 4, 6 };
static const char *k_scale_names[] = { "1x  (640x480, original)", "2x  (1280x960)",
                                       "3x  (1920x1440)", "4x  (2560x1920)", "6x  (3840x2880)" };
#define N_SCALES 5
static const char *k_aspects[] = { "4:3 (original)", "16:9 (use with widescreen)", "Stretch to window" };
static const char *k_aspect_keys[] = { "4:3", "16:9", "stretch" };
static const char *k_filters[] = { "Game default", "Smooth (linear)", "Sharp (point)", "Anisotropic 16x" };
static const char *k_filter_keys[] = { "auto", "linear", "point", "aniso" };

/* Controls shown on the controller tab and the physical sources offered. */
static const int k_pad_sources[] = {
    INPUT_SRC_NONE, INPUT_SRC_SOUTH, INPUT_SRC_EAST, INPUT_SRC_WEST, INPUT_SRC_NORTH,
    INPUT_SRC_BACK, INPUT_SRC_START, INPUT_SRC_LEFT_STICK_CLICK, INPUT_SRC_RIGHT_STICK_CLICK,
    INPUT_SRC_LEFT_SHOULDER, INPUT_SRC_RIGHT_SHOULDER,
    INPUT_SRC_DPAD_UP, INPUT_SRC_DPAD_DOWN, INPUT_SRC_DPAD_LEFT, INPUT_SRC_DPAD_RIGHT,
    INPUT_SRC_LEFT_TRIGGER, INPUT_SRC_RIGHT_TRIGGER,
};
#define N_PAD_SOURCES (int)(sizeof k_pad_sources / sizeof k_pad_sources[0])
static const char *k_source_label[] = {
    "(nothing)", "A (bottom)", "B (right)", "X (left)", "Y (top)",
    "Back / View", "Start / Menu", "Left stick click", "Right stick click",
    "Left bumper", "Right bumper", "D-pad up", "D-pad down", "D-pad left", "D-pad right",
    "Left trigger", "Right trigger",
};
static const char *k_control_label[INPUT_CONTROL_COUNT] = {
    "D-pad up", "D-pad down", "D-pad left", "D-pad right",
    "Start", "Back", "Left stick click", "Right stick click",
    "A", "B", "X", "Y", "Black", "White", "Left trigger", "Right trigger",
    "Move up", "Move down", "Move left", "Move right",
    "Look up", "Look down", "Look left", "Look right",
};

static char g_dir[MAX_PATH];         /* the launcher's folder */
static char g_ini[MAX_PATH + 16];

static void defaults(void)
{
    memset(&S, 0, sizeof S);
    S.renderer = 0; S.fullscreen = 0; S.window = g_win_default; S.scale = 1; S.aspect = 0;
    S.vsync = 1; S.texfilter = 0; S.widescreen = 0; S.progressive = 0; S.sound = 1;
    strcpy(S.data, "game");
    xbox_InputKeyboardBindings(&S.keys);
    xbox_InputMap_PadMapDefaults(&S.pad);
}

static char *trim(char *s)
{
    char *e;
    while (*s == ' ' || *s == '\t') s++;
    e = s + strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' || e[-1] == '\n')) *--e = 0;
    return s;
}

static int find(const char *const *list, int n, const char *v)
{
    int i;
    for (i = 0; i < n; i++)
        if (!_stricmp(list[i], v)) return i;
    return -1;
}

static void load(void)
{
    FILE *f = fopen(g_ini, "r");
    char line[512], sec[64] = "";
    defaults();
    if (!f) return;
    while (fgets(line, sizeof line, f)) {
        char *s = trim(line), *eq, *k, *v;
        int i;
        if (!*s || *s == ';' || *s == '#') continue;
        if (*s == '[') { char *e = strchr(s, ']'); if (e) { *e = 0; strncpy(sec, s + 1, 63); } continue; }
        if (!(eq = strchr(s, '='))) continue;
        *eq = 0; k = trim(s); v = trim(eq + 1);
        if (!_stricmp(sec, "display")) {
            if (!_stricmp(k, "renderer")) S.renderer = !_stricmp(v, "cpu");
            else if (!_stricmp(k, "fullscreen")) S.fullscreen = atoi(v) != 0;
            else if (!_stricmp(k, "window")) {
                int w, h;
                if ((i = find(k_windows, N_WINDOWS, v)) >= 0) S.window = i;
                else if (sscanf(v, "%dx%d", &w, &h) == 2 && w >= 320 && h >= 240 && (i = add_window(w, h)) >= 0) {
                    snprintf(g_win_label[i], sizeof g_win_label[i], "%d x %d  (%s)  - custom", w, h, aspect_name(w, h));
                    S.window = i;
                }
            }
            else if (!_stricmp(k, "render_scale")) {
                int n = atoi(v);
                for (i = 0; i < N_SCALES; i++) if (k_scales[i] == n) S.scale = i;
            }
            else if (!_stricmp(k, "aspect") && (i = find(k_aspect_keys, 3, v)) >= 0) S.aspect = i;
            else if (!_stricmp(k, "vsync")) S.vsync = atoi(v) != 0;
            else if (!_stricmp(k, "texture_filter") && (i = find(k_filter_keys, 4, v)) >= 0) S.texfilter = i;
        } else if (!_stricmp(sec, "game")) {
            if (!_stricmp(k, "widescreen")) S.widescreen = 0;   /* crashes the game for now */
            else if (!_stricmp(k, "progressive")) S.progressive = atoi(v) != 0;
            else if (!_stricmp(k, "data") && *v) strncpy(S.data, v, MAX_PATH - 1);
        } else if (!_stricmp(sec, "audio")) {
            if (!_stricmp(k, "enabled")) S.sound = atoi(v) != 0;
        } else if (!_stricmp(sec, "keyboard")) {
            int c = xbox_InputMap_ControlFromName(k);
            if (c >= 0) xbox_InputMap_BindingsParse(&S.keys, c, v);
        } else if (!_stricmp(sec, "controller")) {
            int c = xbox_InputMap_ControlFromName(k), src;
            if (c >= 0 && c < INPUT_PAD_CONTROL_COUNT && (src = xbox_InputMap_SourceFromName(v)) >= 0)
                S.pad.source[c] = (uint8_t)src;
            else if (!_stricmp(k, "deadzone_left")) S.pad.deadzone_left = (uint8_t)atoi(v);
            else if (!_stricmp(k, "deadzone_right")) S.pad.deadzone_right = (uint8_t)atoi(v);
            else if (!_stricmp(k, "trigger_threshold")) S.pad.trigger_threshold = (uint8_t)atoi(v);
            else if (!_stricmp(k, "swap_sticks")) {
                if (atoi(v)) { S.pad.left_stick = INPUT_STICK_RIGHT; S.pad.right_stick = INPUT_STICK_LEFT; }
            }
        }
    }
    fclose(f);
}

static int save(void)
{
    FILE *f = fopen(g_ini, "w");
    char buf[128];
    int c;
    if (!f) return 0;
    fprintf(f, "; Evil Dead: A Fistful of Boomstick -- written by Launcher.exe\n\n");
    fprintf(f, "[display]\nrenderer = %s\nfullscreen = %d\nwindow = %s\nrender_scale = %d\n"
               "aspect = %s\nvsync = %d\ntexture_filter = %s\n\n",
            S.renderer ? "cpu" : "gpu", S.fullscreen, k_windows[S.window], k_scales[S.scale],
            k_aspect_keys[S.aspect], S.vsync, k_filter_keys[S.texfilter]);
    fprintf(f, "[game]\nwidescreen = %d\nprogressive = %d\ndata = %s\n\n",
            S.widescreen, S.progressive, S.data);
    fprintf(f, "[audio]\nenabled = %d\n\n", S.sound);
    fprintf(f, "[keyboard]\n");
    for (c = 0; c < INPUT_CONTROL_COUNT; c++) {
        const char *t = xbox_InputMap_BindingsFormat(&S.keys, c, buf, sizeof buf);
        fprintf(f, "%s = %s\n", xbox_InputMap_ControlName(c), (t && *t) ? t : "none");
    }
    fprintf(f, "\n[controller]\n");
    for (c = 0; c < INPUT_PAD_CONTROL_COUNT; c++)
        fprintf(f, "%s = %s\n", xbox_InputMap_ControlName(c), xbox_InputMap_SourceName(S.pad.source[c]));
    fprintf(f, "deadzone_left = %d\ndeadzone_right = %d\ntrigger_threshold = %d\nswap_sticks = %d\n",
            S.pad.deadzone_left, S.pad.deadzone_right, S.pad.trigger_threshold,
            S.pad.left_stick == INPUT_STICK_RIGHT);
    fclose(f);
    return 1;
}

/* ---- UI -------------------------------------------------------------------- */

enum {
    ID_TAB = 100, ID_PLAY, ID_SAVE, ID_DEFAULTS, ID_QUIT,
    ID_RENDERER, ID_MODE, ID_WINDOW, ID_SCALE, ID_ASPECT, ID_VSYNC, ID_FILTER,
    ID_WIDE, ID_480P, ID_SOUND, ID_DATA, ID_BROWSE,
    ID_DZL, ID_DZR, ID_TRIG, ID_SWAP, ID_KEYS_RESET, ID_PAD_RESET,
    ID_KEY0 = 300,      /* + control */
    ID_PAD0 = 400,      /* + control */
};

static HWND g_main, g_tab, g_page[4], g_status;
static HWND h_renderer, h_mode, h_window, h_scale, h_aspect, h_vsync, h_filter;
static HWND h_wide, h_480p, h_sound, h_data;
static HWND h_key[INPUT_CONTROL_COUNT], h_pad[INPUT_PAD_CONTROL_COUNT];
static HWND h_dzl, h_dzr, h_trig, h_swap;
static HFONT g_font, g_font_bold;
static int g_dpi = 96;
static int g_capture = -1;          /* keyboard control waiting for a key */

static int D(int v) { return MulDiv(v, g_dpi, 96); }

/* ---- the Killers' Heaven logo (RCDATA 101: width, height, RGBA rows) ---------
 * Resampled once to the exact size it is drawn at (area average, so it stays
 * crisp at any display scaling), premultiplied, drawn with AlphaBlend. */
static HBITMAP g_logo;
static int g_logo_w, g_logo_h;

static void logo_build(int want_w)
{
    HRSRC r = FindResourceA(NULL, MAKEINTRESOURCEA(101), (LPCSTR)RT_RCDATA);
    HGLOBAL g;
    const unsigned char *p;
    unsigned sw, sh;
    BITMAPINFO bi;
    unsigned char *dst = NULL;
    int x, y;
    if (!r || !(g = LoadResource(NULL, r)) || !(p = (const unsigned char *)LockResource(g)))
        return;
    memcpy(&sw, p, 4); memcpy(&sh, p + 4, 4); p += 8;
    g_logo_w = want_w;
    g_logo_h = (int)((double)sh * want_w / sw + 0.5);
    memset(&bi, 0, sizeof bi);
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = g_logo_w;
    bi.bmiHeader.biHeight = -g_logo_h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    g_logo = CreateDIBSection(NULL, &bi, DIB_RGB_COLORS, (void **)&dst, NULL, 0);
    if (!g_logo) return;
    for (y = 0; y < g_logo_h; y++) {
        double y0 = (double)y * sh / g_logo_h, y1 = (double)(y + 1) * sh / g_logo_h;
        for (x = 0; x < g_logo_w; x++) {
            double x0 = (double)x * sw / g_logo_w, x1 = (double)(x + 1) * sw / g_logo_w;
            double acc[4] = { 0, 0, 0, 0 }, area = 0;
            int sy, sx;
            for (sy = (int)y0; sy < (int)ceil(y1) && sy < (int)sh; sy++) {
                double wy = (sy + 1 < y1 ? sy + 1 : y1) - (sy > y0 ? sy : y0);
                for (sx = (int)x0; sx < (int)ceil(x1) && sx < (int)sw; sx++) {
                    double wx = (sx + 1 < x1 ? sx + 1 : x1) - (sx > x0 ? sx : x0);
                    const unsigned char *q = p + ((size_t)sy * sw + sx) * 4;
                    double w = wx * wy, a = q[3] / 255.0;
                    acc[0] += q[0] * a * w; acc[1] += q[1] * a * w; acc[2] += q[2] * a * w;
                    acc[3] += q[3] * w; area += w;
                }
            }
            {
                unsigned char *o = dst + ((size_t)y * g_logo_w + x) * 4;
                if (area <= 0) area = 1;
                o[0] = (unsigned char)(acc[2] / area + 0.5);   /* B (premultiplied) */
                o[1] = (unsigned char)(acc[1] / area + 0.5);   /* G */
                o[2] = (unsigned char)(acc[0] / area + 0.5);   /* R */
                o[3] = (unsigned char)(acc[3] / area + 0.5);   /* A */
            }
        }
    }
}

static void logo_paint(HDC dc, int x, int y)
{
    HDC mem;
    BLENDFUNCTION bf = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    if (!g_logo) return;
    mem = CreateCompatibleDC(dc);
    SelectObject(mem, g_logo);
    AlphaBlend(dc, x, y, g_logo_w, g_logo_h, mem, 0, 0, g_logo_w, g_logo_h, bf);
    DeleteDC(mem);
}

static HWND mk(HWND parent, const char *cls, const char *text, DWORD style, int x, int y, int w, int h, int id)
{
    HWND c = CreateWindowExA(0, cls, text, WS_CHILD | WS_VISIBLE | style, D(x), D(y), D(w), D(h),
                             parent, (HMENU)(INT_PTR)id, GetModuleHandleA(NULL), NULL);
    SendMessageA(c, WM_SETFONT, (WPARAM)g_font, TRUE);
    return c;
}

static HWND label(HWND p, const char *t, int x, int y, int w)
{
    return mk(p, "STATIC", t, SS_LEFT, x, y + 3, w, 20, 0);
}

static HWND combo(HWND p, int x, int y, int w, int id, const char *const *items, int n, int sel)
{
    HWND c = mk(p, "COMBOBOX", "", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, x, y, w, 300, id);
    int i;
    for (i = 0; i < n; i++) SendMessageA(c, CB_ADDSTRING, 0, (LPARAM)items[i]);
    SendMessageA(c, CB_SETCURSEL, sel, 0);
    return c;
}

static HWND check(HWND p, const char *t, int x, int y, int w, int id, int on)
{
    HWND c = mk(p, "BUTTON", t, BS_AUTOCHECKBOX | WS_TABSTOP, x, y, w, 22, id);
    SendMessageA(c, BM_SETCHECK, on ? BST_CHECKED : BST_UNCHECKED, 0);
    return c;
}

static void key_text(int c)
{
    char buf[128];
    const char *t = xbox_InputMap_BindingsFormat(&S.keys, c, buf, sizeof buf);
    SetWindowTextA(h_key[c], (t && *t) ? t : "(none)");
}

static int src_index(int src)
{
    int i;
    for (i = 0; i < N_PAD_SOURCES; i++) if (k_pad_sources[i] == src) return i;
    return 0;
}

static void set_num(HWND h, int v) { char b[16]; sprintf(b, "%d", v); SetWindowTextA(h, b); }
static int get_num(HWND h, int lo, int hi)
{
    char b[16]; int v;
    GetWindowTextA(h, b, sizeof b); v = atoi(b);
    return v < lo ? lo : v > hi ? hi : v;
}

static void refresh(void)
{
    int c;
    SendMessageA(h_renderer, CB_SETCURSEL, S.renderer, 0);
    SendMessageA(h_mode, CB_SETCURSEL, S.fullscreen, 0);
    SendMessageA(h_window, CB_SETCURSEL, S.window, 0);
    SendMessageA(h_scale, CB_SETCURSEL, S.scale, 0);
    SendMessageA(h_aspect, CB_SETCURSEL, S.aspect, 0);
    SendMessageA(h_filter, CB_SETCURSEL, S.texfilter, 0);
    SendMessageA(h_vsync, BM_SETCHECK, S.vsync, 0);
    SendMessageA(h_wide, BM_SETCHECK, S.widescreen, 0);
    SendMessageA(h_480p, BM_SETCHECK, S.progressive, 0);
    SendMessageA(h_sound, BM_SETCHECK, S.sound, 0);
    SetWindowTextA(h_data, S.data);
    for (c = 0; c < INPUT_CONTROL_COUNT; c++) key_text(c);
    for (c = 0; c < INPUT_PAD_CONTROL_COUNT; c++)
        SendMessageA(h_pad[c], CB_SETCURSEL, src_index(S.pad.source[c]), 0);
    set_num(h_dzl, S.pad.deadzone_left); set_num(h_dzr, S.pad.deadzone_right);
    set_num(h_trig, S.pad.trigger_threshold);
    SendMessageA(h_swap, BM_SETCHECK, S.pad.left_stick == INPUT_STICK_RIGHT, 0);
}

static void collect(void)
{
    int c;
    S.renderer = (int)SendMessageA(h_renderer, CB_GETCURSEL, 0, 0);
    S.fullscreen = (int)SendMessageA(h_mode, CB_GETCURSEL, 0, 0);
    S.window = (int)SendMessageA(h_window, CB_GETCURSEL, 0, 0);
    S.scale = (int)SendMessageA(h_scale, CB_GETCURSEL, 0, 0);
    S.aspect = (int)SendMessageA(h_aspect, CB_GETCURSEL, 0, 0);
    S.texfilter = (int)SendMessageA(h_filter, CB_GETCURSEL, 0, 0);
    S.vsync = SendMessageA(h_vsync, BM_GETCHECK, 0, 0) == BST_CHECKED;
    S.widescreen = SendMessageA(h_wide, BM_GETCHECK, 0, 0) == BST_CHECKED;
    S.progressive = SendMessageA(h_480p, BM_GETCHECK, 0, 0) == BST_CHECKED;
    S.sound = SendMessageA(h_sound, BM_GETCHECK, 0, 0) == BST_CHECKED;
    GetWindowTextA(h_data, S.data, MAX_PATH);
    for (c = 0; c < INPUT_PAD_CONTROL_COUNT; c++) {
        int i = (int)SendMessageA(h_pad[c], CB_GETCURSEL, 0, 0);
        S.pad.source[c] = (uint8_t)k_pad_sources[i < 0 ? 0 : i];
    }
    S.pad.deadzone_left = (uint8_t)get_num(h_dzl, 0, 95);
    S.pad.deadzone_right = (uint8_t)get_num(h_dzr, 0, 95);
    S.pad.trigger_threshold = (uint8_t)get_num(h_trig, 0, 95);
    if (SendMessageA(h_swap, BM_GETCHECK, 0, 0) == BST_CHECKED) {
        S.pad.left_stick = INPUT_STICK_RIGHT; S.pad.right_stick = INPUT_STICK_LEFT;
    } else {
        S.pad.left_stick = INPUT_STICK_LEFT; S.pad.right_stick = INPUT_STICK_RIGHT;
    }
}

static void status(const char *t) { SetWindowTextA(g_status, t); }

static void show_page(int i)
{
    int k;
    for (k = 0; k < 4; k++) ShowWindow(g_page[k], k == i ? SW_SHOW : SW_HIDE);
}

static LRESULT CALLBACK page_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == WM_COMMAND || m == WM_NOTIFY)
        return SendMessageA(g_main, m, w, l);
    if (m == WM_CTLCOLORSTATIC || m == WM_CTLCOLORBTN) {
        SetBkMode((HDC)w, TRANSPARENT);
        return (LRESULT)GetSysColorBrush(COLOR_WINDOW);
    }
    return DefWindowProcA(h, m, w, l);
}

static void build_pages(HWND parent, int x0, int y0, int w, int h)
{
    WNDCLASSA wc;
    int i, c;
    memset(&wc, 0, sizeof wc);
    wc.lpfnWndProc = page_proc;
    wc.hInstance = GetModuleHandleA(NULL);
    wc.hbrBackground = GetSysColorBrush(COLOR_WINDOW);
    wc.lpszClassName = "FobPage";
    RegisterClassA(&wc);
    for (i = 0; i < 4; i++)
        g_page[i] = CreateWindowExA(WS_EX_CONTROLPARENT, "FobPage", "", WS_CHILD | (i ? 0 : WS_VISIBLE),
                                    D(x0), D(y0), D(w), D(h), parent, NULL, wc.hInstance, NULL);

    /* Display */
    {
        HWND p = g_page[0];
        static const char *rend[] = { "Direct3D 11 (GPU, recommended)", "Software (CPU, slow reference)" };
        static const char *modes[] = { "Windowed", "Fullscreen (borderless)" };
        int y = 16;
        label(p, "Renderer", 16, y, 170); h_renderer = combo(p, 190, y, 330, ID_RENDERER, rend, 2, 0); y += 36;
        label(p, "Display mode", 16, y, 170); h_mode = combo(p, 190, y, 330, ID_MODE, modes, 2, 0); y += 36;
        label(p, "Window size", 16, y, 170); h_window = combo(p, 190, y, 330, ID_WINDOW, k_window_labels, N_WINDOWS, S.window); y += 36;
        label(p, "Render resolution", 16, y, 170); h_scale = combo(p, 190, y, 330, ID_SCALE, k_scale_names, N_SCALES, 1); y += 36;
        label(p, "Aspect ratio", 16, y, 170); h_aspect = combo(p, 190, y, 330, ID_ASPECT, k_aspects, 3, 0); y += 36;
        label(p, "Texture filtering", 16, y, 170); h_filter = combo(p, 190, y, 330, ID_FILTER, k_filters, 4, 0); y += 40;
        h_vsync = check(p, "V-Sync (no tearing; the game is held to 60 fps either way)", 16, y, 520, ID_VSYNC, 1); y += 40;
        mk(p, "STATIC", "In game: Alt+Enter or F11 switches between window and fullscreen.",
           SS_LEFT, 16, y, 520, 20, 0);
    }
    /* Keyboard */
    {
        HWND p = g_page[1];
        for (c = 0; c < INPUT_CONTROL_COUNT; c++) {
            int col = c < 12 ? 0 : 1, row = c % 12;
            int x = 16 + col * 280, y = 12 + row * 30;
            label(p, k_control_label[c], x, y, 110);
            h_key[c] = mk(p, "BUTTON", "", BS_PUSHBUTTON | WS_TABSTOP, x + 112, y, 150, 26, ID_KEY0 + c);
        }
        mk(p, "STATIC", "Click a control, then press its key. Esc cancels, Delete clears.",
           SS_LEFT, 16, 382, 420, 20, 0);
        mk(p, "BUTTON", "Reset keys", BS_PUSHBUTTON | WS_TABSTOP, 448, 376, 110, 28, ID_KEYS_RESET);
    }
    /* Controller */
    {
        HWND p = g_page[2];
        for (c = 0; c < INPUT_PAD_CONTROL_COUNT; c++) {
            int col = c < 8 ? 0 : 1, row = c % 8;
            int x = 16 + col * 280, y = 12 + row * 32;
            label(p, k_control_label[c], x, y, 110);
            h_pad[c] = combo(p, x + 112, y, 150, ID_PAD0 + c, k_source_label, N_PAD_SOURCES, 0);
        }
        {
            int y = 12 + 8 * 32 + 8;
            label(p, "Left stick deadzone %", 16, y, 170);  h_dzl = mk(p, "EDIT", "", WS_BORDER | ES_NUMBER | WS_TABSTOP, 190, y, 60, 24, ID_DZL);
            label(p, "Right stick deadzone %", 296, y, 170); h_dzr = mk(p, "EDIT", "", WS_BORDER | ES_NUMBER | WS_TABSTOP, 470, y, 60, 24, ID_DZR);
            y += 34;
            label(p, "Trigger threshold %", 16, y, 170); h_trig = mk(p, "EDIT", "", WS_BORDER | ES_NUMBER | WS_TABSTOP, 190, y, 60, 24, ID_TRIG);
            h_swap = check(p, "Swap left and right sticks", 296, y, 240, ID_SWAP, 0);
            y += 40;
            mk(p, "STATIC", "Pick which controller button drives each Xbox button.",
               SS_LEFT, 16, y + 6, 400, 20, 0);
            mk(p, "BUTTON", "Reset controller", BS_PUSHBUTTON | WS_TABSTOP, 430, y, 128, 28, ID_PAD_RESET);
        }
    }
    /* Game */
    {
        HWND p = g_page[3];
        int y = 16;
        h_wide = check(p, "Widescreen (16:9) -- not working yet: the game crashes on start-up", 16, y, 540, ID_WIDE, 0); EnableWindow(h_wide, FALSE); y += 26;
        mk(p, "STATIC", "    Pair it with the 16:9 aspect ratio on the Display tab. Experimental.", SS_LEFT, 16, y, 540, 20, 0); y += 34;
        h_480p = check(p, "Progressive scan (480p) -- the console setting; experimental", 16, y, 540, ID_480P, 0); y += 34;
        h_sound = check(p, "Sound", 16, y, 540, ID_SOUND, 1); y += 44;
        label(p, "Game data folder", 16, y, 170);
        h_data = mk(p, "EDIT", "", WS_BORDER | ES_AUTOHSCROLL | WS_TABSTOP, 190, y, 260, 24, ID_DATA);
        mk(p, "BUTTON", "Browse...", BS_PUSHBUTTON | WS_TABSTOP, 458, y - 1, 100, 26, ID_BROWSE); y += 32;
        mk(p, "STATIC", "The folder holding the files from your disc (default.xbe and the rest).",
           SS_LEFT, 16, y, 540, 20, 0); y += 40;
        mk(p, "STATIC", FOB_COPYRIGHT ".  Version " FOB_VERSION_STR ".", SS_LEFT, 16, y, 540, 20, 0); y += 24;
        mk(p, "STATIC", "Uses your own copy of the game; no game data is included. Built on xboxrecomp"
                        " (MIT; APU and NV2A register code LGPL-2.1, from xemu).", SS_LEFT, 16, y, 540, 40, 0);
    }
}

static void browse(void)
{
    BROWSEINFOA bi;
    char path[MAX_PATH];
    LPITEMIDLIST id;
    memset(&bi, 0, sizeof bi);
    bi.hwndOwner = g_main;
    bi.lpszTitle = "Choose the folder with the game's files (default.xbe)";
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    if ((id = SHBrowseForFolderA(&bi)) && SHGetPathFromIDListA(id, path))
        SetWindowTextA(h_data, path);
}

static int data_ok(void)
{
    char p[MAX_PATH * 2];
    if (S.data[0] && (S.data[1] == ':' || S.data[0] == '\\'))
        snprintf(p, sizeof p, "%s\\default.xbe", S.data);
    else
        snprintf(p, sizeof p, "%s\\%s\\default.xbe", g_dir, S.data);
    return GetFileAttributesA(p) != INVALID_FILE_ATTRIBUTES;
}

static void play(void)
{
    char exe[MAX_PATH + 64], log[MAX_PATH + 16];
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    SECURITY_ATTRIBUTES sa = { sizeof sa, NULL, TRUE };
    HANDLE hlog;

    collect();
    if (!save()) { MessageBoxA(g_main, "Could not write settings.ini.", TITLE, MB_ICONERROR); return; }
    if (!data_ok()) {
        MessageBoxA(g_main, "The game data folder (Game tab) does not contain default.xbe.\n"
                            "Point it at the folder with the files from your disc.", TITLE, MB_ICONWARNING);
        return;
    }
    snprintf(exe, sizeof exe, "%s\\" GAME_EXE, g_dir);
    snprintf(log, sizeof log, "%s\\log.txt", g_dir);
    hlog = CreateFileA(log, GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    si.hStdOutput = hlog; si.hStdError = hlog;
    if (!CreateProcessA(exe, NULL, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, g_dir, &si, &pi)) {
        MessageBoxA(g_main, "Could not start " GAME_EXE " (it should be next to Launcher.exe).", TITLE, MB_ICONERROR);
        if (hlog != INVALID_HANDLE_VALUE) CloseHandle(hlog);
        return;
    }
    CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    if (hlog != INVALID_HANDLE_VALUE) CloseHandle(hlog);
    PostQuitMessage(0);
}

static void finish_capture(int vk)
{
    int c = g_capture;
    g_capture = -1;
    if (c < 0) return;
    if (vk == VK_DELETE) {
        xbox_InputMap_BindingsParse(&S.keys, c, "none");
    } else if (vk && vk != VK_ESCAPE) {
        const char *n = xbox_InputMap_KeyName(vk);
        if (n) xbox_InputMap_BindingsParse(&S.keys, c, n);
        else { status("That key cannot be bound."); }
    }
    key_text(c);
    status("");
}

static LRESULT CALLBACK main_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    switch (m) {
    case WM_NOTIFY:
        if (((NMHDR *)l)->idFrom == ID_TAB && ((NMHDR *)l)->code == TCN_SELCHANGE)
            show_page(TabCtrl_GetCurSel(g_tab));
        return 0;
    case WM_COMMAND: {
        int id = LOWORD(w);
        if (id >= ID_KEY0 && id < ID_KEY0 + INPUT_CONTROL_COUNT && HIWORD(w) == BN_CLICKED) {
            if (g_capture >= 0) key_text(g_capture);
            g_capture = id - ID_KEY0;
            SetWindowTextA(h_key[g_capture], "Press a key...");
            status("Press the key for this control. Esc cancels, Delete clears it.");
            return 0;
        }
        switch (id) {
        case ID_PLAY: play(); return 0;
        case ID_SAVE: collect(); status(save() ? "Settings saved." : "Could not write settings.ini."); return 0;
        case ID_DEFAULTS: defaults(); refresh(); status("Defaults restored (not saved yet)."); return 0;
        case ID_QUIT: PostQuitMessage(0); return 0;
        case ID_BROWSE: browse(); return 0;
        case ID_KEYS_RESET: collect(); xbox_InputKeyboardBindings(&S.keys); refresh(); return 0;
        case ID_PAD_RESET: collect(); xbox_InputMap_PadMapDefaults(&S.pad); refresh(); return 0;
        case ID_WIDE:
            if (HIWORD(w) == BN_CLICKED && SendMessageA(h_wide, BM_GETCHECK, 0, 0) == BST_CHECKED
                    && SendMessageA(h_aspect, CB_GETCURSEL, 0, 0) == 0) {
                SendMessageA(h_aspect, CB_SETCURSEL, 1, 0);
                status("Aspect ratio set to 16:9 to match.");
            }
            return 0;
        }
        return 0;
    }
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        RECT rc;
        GetClientRect(h, &rc);
        FillRect(dc, &rc, GetSysColorBrush(COLOR_WINDOW));
        logo_paint(dc, (rc.right - g_logo_w) / 2, D(18));
        EndPaint(h, &ps);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_CTLCOLORSTATIC:
        SetBkMode((HDC)w, TRANSPARENT);
        return (LRESULT)GetSysColorBrush(COLOR_WINDOW);
    case WM_CLOSE:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcA(h, m, w, l);
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE prev, LPSTR cmd, int show)
{
    WNDCLASSA wc;
    INITCOMMONCONTROLSEX icc = { sizeof icc, ICC_TAB_CLASSES | ICC_STANDARD_CLASSES };
    RECT r;
    MSG msg;
    char *slash;
    HWND title;
    (void)prev; (void)cmd;

    {   /* crisp on high-DPI screens */
        typedef BOOL (WINAPI *dpi_fn)(void);
        dpi_fn f = (dpi_fn)(void *)GetProcAddress(GetModuleHandleA("user32.dll"), "SetProcessDPIAware");
        HDC dc;
        if (f) f();
        dc = GetDC(NULL); g_dpi = GetDeviceCaps(dc, LOGPIXELSY); ReleaseDC(NULL, dc);
    }
    InitCommonControlsEx(&icc);
    GetModuleFileNameA(NULL, g_dir, MAX_PATH);
    if ((slash = strrchr(g_dir, '\\'))) *slash = 0;
    snprintf(g_ini, sizeof g_ini, "%s\\settings.ini", g_dir);
    build_windows();
    load();

    g_font = CreateFontA(-D(14), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, "Segoe UI");
    g_font_bold = CreateFontA(-D(22), 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, "Segoe UI");

    memset(&wc, 0, sizeof wc);
    wc.lpfnWndProc = main_proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hIcon = LoadIcon(inst, MAKEINTRESOURCE(1));
    wc.hbrBackground = GetSysColorBrush(COLOR_WINDOW);
    wc.lpszClassName = "FobLauncher";
    RegisterClassA(&wc);
    r.left = 0; r.top = 0; r.right = D(600); r.bottom = D(670);
    AdjustWindowRect(&r, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, FALSE);
    g_main = CreateWindowExA(WS_EX_CONTROLPARENT, "FobLauncher", TITLE,
                             WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                             CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top,
                             NULL, NULL, inst, NULL);
    logo_build(D(380));
    title = mk(g_main, "STATIC", TITLE, SS_CENTER, 20, 108, 560, 30, 0);
    SendMessageA(title, WM_SETFONT, (WPARAM)g_font_bold, TRUE);
    mk(g_main, "STATIC", "Native PC port of the Xbox version  -  a Killers' Heaven project",
       SS_CENTER, 20, 138, 560, 20, 0);

    g_tab = mk(g_main, WC_TABCONTROLA, "", WS_CLIPSIBLINGS | WS_TABSTOP, 12, 168, 576, 430, ID_TAB);
    {
        static const char *names[] = { "Display", "Keyboard", "Controller", "Game" };
        TCITEMA it;
        int i;
        memset(&it, 0, sizeof it);
        it.mask = TCIF_TEXT;
        for (i = 0; i < 4; i++) { it.pszText = (char *)names[i]; TabCtrl_InsertItem(g_tab, i, &it); }
    }
    build_pages(g_main, 16, 196, 568, 398);
    g_status = mk(g_main, "STATIC", "", SS_LEFT, 20, 616, 236, 40, 0);
    mk(g_main, "BUTTON", "Defaults", BS_PUSHBUTTON | WS_TABSTOP, 262, 612, 74, 32, ID_DEFAULTS);
    mk(g_main, "BUTTON", "Save", BS_PUSHBUTTON | WS_TABSTOP, 342, 612, 74, 32, ID_SAVE);
    mk(g_main, "BUTTON", "Quit", BS_PUSHBUTTON | WS_TABSTOP, 422, 612, 74, 32, ID_QUIT);
    mk(g_main, "BUTTON", "Play", BS_DEFPUSHBUTTON | WS_TABSTOP, 502, 612, 86, 32, ID_PLAY);
    refresh();
    {   /* FOB_LAUNCHER_TAB=n opens on a tab (screenshots in tests). */
        const char *t = getenv("FOB_LAUNCHER_TAB");
        if (t && *t >= '0' && *t <= '3') { TabCtrl_SetCurSel(g_tab, *t - '0'); show_page(*t - '0'); }
    }
    ShowWindow(g_main, show);
    UpdateWindow(g_main);

    while (GetMessageA(&msg, NULL, 0, 0) > 0) {
        if (g_capture >= 0 && (msg.message == WM_KEYDOWN || msg.message == WM_SYSKEYDOWN)) {
            int vk = (int)msg.wParam;
            /* Shift, Ctrl and Alt as their left/right halves. */
            if (vk == VK_SHIFT || vk == VK_CONTROL || vk == VK_MENU) {
                int side = 0;
                extern int xbox_InputWin32SideVk(int vk, uint32_t lparam);
                side = xbox_InputWin32SideVk(vk, (uint32_t)msg.lParam);
                if (side) vk = side;
            }
            finish_capture(vk);
            continue;
        }
        if (!IsDialogMessageA(g_main, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }
    }
    return 0;
}
