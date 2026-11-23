/*
 * Evil Dead: A Fistful of Boomstick -- launcher.
 * Unofficial recompilation (c) 2026 Killers' Heaven.
 *
 * Edits settings.ini (read by the game at start, see src/settings.c) and
 * starts fistful_of_boomstick.exe next to it, with the game's log going to
 * log.txt. The window itself is the shared Killers' Heaven launcher
 * (kh-launcher/, the same look as Hail to the King's); this file is only what
 * is particular to this game: its settings and its four option pages
 * (Display, Keyboard, Controller, Game).
 *
 * The key names and the default key map come from the toolkit's own input
 * code (keyboard.c / input_map.c, compiled in), so what is written here is
 * exactly what the game parses.
 *
 * It builds on Linux too (the play button only says where the game would
 * start), so the window can be tested without Windows.
 */
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#define _WIN32_WINNT 0x0601
#include <windows.h>
#include <shlobj.h>
#endif
#define SDL_MAIN_HANDLED
#include <SDL.h>
#include <SDL_syswm.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "input_map.h"
#include "../version.h"
#include "khl.h"
#include "xbd.h"

void xbox_InputKeyboardBindings(InputBindings *b);   /* keyboard.c: the default map */

#define GAME_EXE   "fistful_of_boomstick.exe"
#define TITLE      "Evil Dead: A Fistful of Boomstick"
#define PATH_LEN   1024

#ifdef _WIN32
#define SEP "\\"
#else
#define SEP "/"
#endif

/* ---- settings model --------------------------------------------------------- */

static struct {
    int renderer;        /* 0 gpu, 1 cpu */
    int fullscreen;
    int window;          /* index into k_windows */
    int scale;           /* index into k_scales */
    int aspect;          /* 0 4:3, 1 16:9, 2 stretch */
    int vsync;
    int texfilter;       /* 0 auto 1 linear 2 point 3 aniso */
    int hd;              /* HD replacement pictures (textures folder) */
    int widescreen, progressive, sound;
    char data[PATH_LEN];
    InputBindings keys;
    InputPadMap pad;
} S;

/* Window sizes: the resolutions this monitor reports (no larger than the
 * desktop), each shown with its aspect ratio. Filled by build_windows(). */
#define MAX_WINDOWS 40
static char g_win_key[MAX_WINDOWS][16], g_win_label[MAX_WINDOWS][48];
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
    g_win_label[i][0] = 0;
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
    SDL_DisplayMode desk, dm;
    int dw = 1920, dh = 1080, m, i, best = -1, best_area = 0;

    if (SDL_GetDesktopDisplayMode(0, &desk) == 0) { dw = desk.w; dh = desk.h; }
    N_WINDOWS = 0;
    for (m = 0; m < SDL_GetNumDisplayModes(0); m++) {
        if (SDL_GetDisplayMode(0, m, &dm)) continue;
        if (dm.w < 640 || dm.h < 480 || dm.w > dw || dm.h > dh || dm.w < dm.h) continue;
        add_window(dm.w, dm.h);
    }
    if (N_WINDOWS < 2)
        for (i = 0; i < (int)(sizeof fallback / sizeof fallback[0]); i++)
            if (fallback[i][0] <= dw && fallback[i][1] <= dh) add_window(fallback[i][0], fallback[i][1]);
    if (dw >= 640 && dh >= 480) add_window(dw, dh);
    if (!N_WINDOWS) add_window(640, 480);
    qsort(g_win_key, N_WINDOWS, sizeof g_win_key[0], win_cmp);
    for (i = 0; i < N_WINDOWS; i++) {
        int w, h, area;
        sscanf(g_win_key[i], "%dx%d", &w, &h);
        snprintf(g_win_label[i], sizeof g_win_label[i], "%d x %d (%s)%s", w, h, aspect_name(w, h),
                 (w == dw && h == dh) ? " - screen" : "");
        /* default window: the largest size that leaves room for the
         * taskbar and title bar (at most 85% of the screen height) */
        area = w * h;
        if (h * 100 <= dh * 85 && area > best_area) { best_area = area; best = i; }
    }
    g_win_default = best >= 0 ? best : 0;
}

static const int k_scales[] = { 1, 2, 3, 4, 6 };
static const char *k_scale_names[] = { "1x (640x480, original)", "2x (1280x960)",
                                       "3x (1920x1440)", "4x (2560x1920)", "6x (3840x2880)" };
#define N_SCALES 5
static const char *k_aspects[] = { "4:3 (original)", "16:9 (widescreen)", "Stretch to window" };
static const char *k_aspect_keys[] = { "4:3", "16:9", "stretch" };
static const char *k_filters[] = { "Game default", "Smooth (linear)", "Sharp (point)", "Anisotropic 16x" };
static const char *k_filter_keys[] = { "auto", "linear", "point", "aniso" };

/* Controls shown on the controller page and the physical sources offered. */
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

static char g_dir[PATH_LEN];          /* the launcher's folder, no trailing separator */
static char g_ini[PATH_LEN + 16];

static void defaults(void)
{
    memset(&S, 0, sizeof S);
    S.renderer = 0; S.fullscreen = 0; S.window = g_win_default; S.scale = 1; S.aspect = 0;
    S.vsync = 1; S.texfilter = 0; S.hd = 1; S.widescreen = 0; S.progressive = 0; S.sound = 1;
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
        if (!SDL_strcasecmp(list[i], v)) return i;
    return -1;
}

static void load(void)
{
    FILE *f = fopen(g_ini, "r");
    char line[PATH_LEN + 64], sec[64] = "";
    defaults();
    if (!f) return;
    while (fgets(line, sizeof line, f)) {
        char *s = trim(line), *eq, *k, *v;
        int i;
        if (!*s || *s == ';' || *s == '#') continue;
        if (*s == '[') { char *e = strchr(s, ']'); if (e) { *e = 0; snprintf(sec, sizeof sec, "%s", s + 1); } continue; }
        if (!(eq = strchr(s, '='))) continue;
        *eq = 0; k = trim(s); v = trim(eq + 1);
        if (!SDL_strcasecmp(sec, "display")) {
            if (!SDL_strcasecmp(k, "renderer")) S.renderer = !SDL_strcasecmp(v, "cpu");
            else if (!SDL_strcasecmp(k, "fullscreen")) S.fullscreen = atoi(v) != 0;
            else if (!SDL_strcasecmp(k, "window")) {
                int w, h;
                for (i = 0; i < N_WINDOWS; i++) if (!SDL_strcasecmp(g_win_key[i], v)) break;
                if (i < N_WINDOWS) S.window = i;
                else if (sscanf(v, "%dx%d", &w, &h) == 2 && w >= 320 && h >= 240 && (i = add_window(w, h)) >= 0) {
                    snprintf(g_win_label[i], sizeof g_win_label[i], "%d x %d (%s) - custom", w, h, aspect_name(w, h));
                    S.window = i;
                }
            }
            else if (!SDL_strcasecmp(k, "render_scale")) {
                int n = atoi(v);
                for (i = 0; i < N_SCALES; i++) if (k_scales[i] == n) S.scale = i;
            }
            else if (!SDL_strcasecmp(k, "aspect") && (i = find(k_aspect_keys, 3, v)) >= 0) S.aspect = i;
            else if (!SDL_strcasecmp(k, "vsync")) S.vsync = atoi(v) != 0;
            else if (!SDL_strcasecmp(k, "texture_filter") && (i = find(k_filter_keys, 4, v)) >= 0) S.texfilter = i;
            else if (!SDL_strcasecmp(k, "hd_textures")) S.hd = atoi(v) != 0;
        } else if (!SDL_strcasecmp(sec, "game")) {
            if (!SDL_strcasecmp(k, "widescreen")) S.widescreen = 0;   /* crashes the game for now */
            else if (!SDL_strcasecmp(k, "progressive")) S.progressive = atoi(v) != 0;
            else if (!SDL_strcasecmp(k, "data") && *v) snprintf(S.data, sizeof S.data, "%s", v);
        } else if (!SDL_strcasecmp(sec, "audio")) {
            if (!SDL_strcasecmp(k, "enabled")) S.sound = atoi(v) != 0;
        } else if (!SDL_strcasecmp(sec, "keyboard")) {
            int c = xbox_InputMap_ControlFromName(k);
            if (c >= 0) xbox_InputMap_BindingsParse(&S.keys, c, v);
        } else if (!SDL_strcasecmp(sec, "controller")) {
            int c = xbox_InputMap_ControlFromName(k), src;
            if (c >= 0 && c < INPUT_PAD_CONTROL_COUNT && (src = xbox_InputMap_SourceFromName(v)) >= 0)
                S.pad.source[c] = (uint8_t)src;
            else if (!SDL_strcasecmp(k, "deadzone_left")) S.pad.deadzone_left = (uint8_t)atoi(v);
            else if (!SDL_strcasecmp(k, "deadzone_right")) S.pad.deadzone_right = (uint8_t)atoi(v);
            else if (!SDL_strcasecmp(k, "trigger_threshold")) S.pad.trigger_threshold = (uint8_t)atoi(v);
            else if (!SDL_strcasecmp(k, "swap_sticks")) {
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
               "aspect = %s\nvsync = %d\ntexture_filter = %s\nhd_textures = %d\n\n",
            S.renderer ? "cpu" : "gpu", S.fullscreen, g_win_key[S.window], k_scales[S.scale],
            k_aspect_keys[S.aspect], S.vsync, k_filter_keys[S.texfilter], S.hd);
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

/* ---- the option rows ---------------------------------------------------------- */

enum {
    O_RENDERER, O_MODE, O_WINDOW, O_SCALE, O_ASPECT, O_FILTER, O_VSYNC, O_HD,
    O_KEYS,
    O_PAD, O_DZL, O_DZR, O_TRIG, O_SWAP,
    O_WIDE, O_480P, O_SOUND, O_DATA,
};

static const khl_row rows_display[] = {
    { "Renderer", "Direct3D 11 draws the game on your graphics card.\nSoftware is a slow reference renderer for testing.", KHL_ROW_CHOICE, O_RENDERER, 0 },
    { "Display", "Fullscreen is borderless at your screen's resolution.\nIn game, Alt+Enter or F11 switches.", KHL_ROW_CHOICE, O_MODE, 0 },
    { "Window size", "Size of the window when not fullscreen.", KHL_ROW_CHOICE, O_WINDOW, 0 },
    { "Render resolution", "Internal resolution the game is drawn at.\nHigher is sharper and needs a faster graphics card.", KHL_ROW_CHOICE, O_SCALE, 0 },
    { "Aspect ratio", "4:3 keeps the original shape with black bars on wide\nscreens. Stretch fills the window (wider image).", KHL_ROW_CHOICE, O_ASPECT, 0 },
    { "Texture filtering", "Game default is the original look. Sharp shows the\ntextures as unfiltered pixels.", KHL_ROW_CHOICE, O_FILTER, 0 },
    { "V-Sync", "No tearing. The game is held to 60 fps either way.", KHL_ROW_CHOICE, O_VSYNC, 0 },
    { "HD art", "High-resolution redraws of the game's own pictures\n(textures folder, made from your disc). Off shows the originals.", KHL_ROW_CHOICE, O_HD, 0 },
};
static const khl_row rows_keys[] = {
    { "Keyboard controls", "Choose which keys act as the Xbox controller's buttons\nand sticks. Press Enter to change them.", KHL_ROW_BINDS, O_KEYS, 0 },
};
static const khl_row rows_pad[] = {
    { "Button mapping", "Choose which button on your controller drives each\nXbox button. Press Enter to change them.", KHL_ROW_BINDS, O_PAD, 1 },
    { "Left stick deadzone", "How far the left stick moves before the game sees it.", KHL_ROW_CHOICE, O_DZL, 0 },
    { "Right stick deadzone", "How far the right stick moves before the game sees it.", KHL_ROW_CHOICE, O_DZR, 0 },
    { "Trigger threshold", "How far a trigger is pulled before it counts.", KHL_ROW_CHOICE, O_TRIG, 0 },
    { "Swap sticks", "Moves with the right stick and looks with the left.", KHL_ROW_CHOICE, O_SWAP, 0 },
};
static const khl_row rows_game[] = {
    { "Widescreen (16:9)", "The game's own widescreen mode. Pair it with the 16:9\naspect ratio on the Display page.", KHL_ROW_CHOICE, O_WIDE, 0 },
    { "Progressive (480p)", "Progressive scan: the console's 480p setting.", KHL_ROW_CHOICE, O_480P, 0 },
    { "Sound", "Music, speech and effects.", KHL_ROW_CHOICE, O_SOUND, 0 },
    { "Game data folder", "The folder with the files from your disc (default.xbe and\nthe rest). Press Enter to choose it.", KHL_ROW_ACTION, O_DATA, 0 },
};
static const khl_page pages[] = {
    { "Display", (int)(sizeof rows_display / sizeof *rows_display), rows_display },
    { "Keyboard", (int)(sizeof rows_keys / sizeof *rows_keys), rows_keys },
    { "Controller", (int)(sizeof rows_pad / sizeof *rows_pad), rows_pad },
    { "Game", (int)(sizeof rows_game / sizeof *rows_game), rows_game },
};

static int wrap_step(int v, int d, int n) { return ((v + d) % n + n) % n; }
static int clamp_step(int v, int d, int lo, int hi) { v += d; return v < lo ? lo : v > hi ? hi : v; }

static void row_value(int id, char *out, size_t n)
{
    switch (id) {
    case O_RENDERER: snprintf(out, n, "%s", S.renderer ? "Software (CPU)" : "Direct3D 11 (GPU)"); break;
    case O_MODE: snprintf(out, n, "%s", S.fullscreen ? "Fullscreen" : "Windowed"); break;
    case O_WINDOW: snprintf(out, n, "%s", g_win_label[S.window]); break;
    case O_SCALE: snprintf(out, n, "%s", k_scale_names[S.scale]); break;
    case O_ASPECT: snprintf(out, n, "%s", k_aspects[S.aspect]); break;
    case O_FILTER: snprintf(out, n, "%s", k_filters[S.texfilter]); break;
    case O_VSYNC: snprintf(out, n, "%s", S.vsync ? "On" : "Off"); break;
    case O_HD: snprintf(out, n, "%s", S.hd ? "On" : "Off"); break;
    case O_DZL: snprintf(out, n, "%d%%", S.pad.deadzone_left); break;
    case O_DZR: snprintf(out, n, "%d%%", S.pad.deadzone_right); break;
    case O_TRIG: snprintf(out, n, "%d%%", S.pad.trigger_threshold); break;
    case O_SWAP: snprintf(out, n, "%s", S.pad.left_stick == INPUT_STICK_RIGHT ? "On" : "Off"); break;
    case O_WIDE: snprintf(out, n, "%s", S.widescreen ? "On" : "Off"); break;
    case O_480P: snprintf(out, n, "%s", S.progressive ? "On" : "Off"); break;
    case O_SOUND: snprintf(out, n, "%s", S.sound ? "On" : "Off"); break;
    case O_DATA: snprintf(out, n, "%s", S.data); break;
    default: out[0] = 0;
    }
}

static void row_change(int id, int d)
{
    switch (id) {
    case O_RENDERER: S.renderer = !S.renderer; break;
    case O_MODE: S.fullscreen = !S.fullscreen; break;
    case O_WINDOW: S.window = wrap_step(S.window, d, N_WINDOWS); break;
    case O_SCALE: S.scale = wrap_step(S.scale, d, N_SCALES); break;
    case O_ASPECT: S.aspect = wrap_step(S.aspect, d, 3); break;
    case O_FILTER: S.texfilter = wrap_step(S.texfilter, d, 4); break;
    case O_VSYNC: S.vsync = !S.vsync; break;
    case O_HD: S.hd = !S.hd; break;
    case O_DZL: S.pad.deadzone_left = (uint8_t)clamp_step(S.pad.deadzone_left, d * 5, 0, 95); break;
    case O_DZR: S.pad.deadzone_right = (uint8_t)clamp_step(S.pad.deadzone_right, d * 5, 0, 95); break;
    case O_TRIG: S.pad.trigger_threshold = (uint8_t)clamp_step(S.pad.trigger_threshold, d * 5, 0, 95); break;
    case O_SWAP:
        if (S.pad.left_stick == INPUT_STICK_RIGHT) { S.pad.left_stick = INPUT_STICK_LEFT; S.pad.right_stick = INPUT_STICK_RIGHT; }
        else { S.pad.left_stick = INPUT_STICK_RIGHT; S.pad.right_stick = INPUT_STICK_LEFT; }
        break;
    case O_WIDE: khl_message(KHL_NOT_YET, "Widescreen isn't working yet: the game crashes on start-up."); break;
    case O_480P: S.progressive = !S.progressive; break;
    case O_SOUND: S.sound = !S.sound; break;
    }
}

static void row_status(int id, int *lvl, const char **text)
{
    switch (id) {
    case O_HD: *lvl = KHL_WORKS; *text = "Works: the copyright screen. More pictures can follow."; break;
    case O_ASPECT: *lvl = KHL_WORKS; *text = "Works. 16:9 needs the game's widescreen mode, which isn't working yet."; break;
    case O_WIDE: *lvl = KHL_NOT_YET; *text = "Not yet: the game crashes on start-up in widescreen."; break;
    case O_480P: *lvl = KHL_PARTIAL; *text = "Partly: experimental."; break;
    }
}

#ifdef _WIN32
static void browse(void)
{
    BROWSEINFOA bi;
    char path[MAX_PATH];
    LPITEMIDLIST id;
    SDL_SysWMinfo wm;
    memset(&bi, 0, sizeof bi);
    SDL_VERSION(&wm.version);
    if (SDL_GetWindowWMInfo(khl_window(), &wm)) bi.hwndOwner = wm.info.win.window;
    bi.lpszTitle = "Choose the folder with the game's files (default.xbe)";
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    CoInitialize(NULL);
    if ((id = SHBrowseForFolderA(&bi)) && SHGetPathFromIDListA(id, path)) {
        snprintf(S.data, sizeof S.data, "%s", path);
        khl_message(KHL_WORKS, "Game data folder set. Press Save to keep it.");
    }
    if (id) CoTaskMemFree(id);
}
#endif

static void row_activate(int id)
{
    if (id != O_DATA) return;
#ifdef _WIN32
    browse();
#else
    khl_message(KHL_WORKS, "Set data = <folder> under [game] in settings.ini.");
#endif
}

/* ---- remap screens ---------------------------------------------------------- */

/* An SDL scancode as the Windows virtual-key code the toolkit's key names use. */
static int sdl_to_vk(SDL_Scancode s)
{
    if (s >= SDL_SCANCODE_A && s <= SDL_SCANCODE_Z) return 'A' + (s - SDL_SCANCODE_A);
    if (s >= SDL_SCANCODE_1 && s <= SDL_SCANCODE_9) return '1' + (s - SDL_SCANCODE_1);
    if (s == SDL_SCANCODE_0) return '0';
    if (s >= SDL_SCANCODE_F1 && s <= SDL_SCANCODE_F12) return XBOX_VK_F1 + (s - SDL_SCANCODE_F1);
    if (s >= SDL_SCANCODE_KP_1 && s <= SDL_SCANCODE_KP_9) return XBOX_VK_NUMPAD0 + 1 + (s - SDL_SCANCODE_KP_1);
    switch (s) {
    case SDL_SCANCODE_KP_0: return XBOX_VK_NUMPAD0;
    case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: return XBOX_VK_RETURN;
    case SDL_SCANCODE_ESCAPE: return XBOX_VK_ESCAPE;
    case SDL_SCANCODE_BACKSPACE: return XBOX_VK_BACK;
    case SDL_SCANCODE_TAB: return XBOX_VK_TAB;
    case SDL_SCANCODE_SPACE: return XBOX_VK_SPACE;
    case SDL_SCANCODE_MINUS: return XBOX_VK_OEM_MINUS;
    case SDL_SCANCODE_EQUALS: return XBOX_VK_OEM_PLUS;
    case SDL_SCANCODE_LEFTBRACKET: return XBOX_VK_OEM_4;
    case SDL_SCANCODE_RIGHTBRACKET: return XBOX_VK_OEM_6;
    case SDL_SCANCODE_BACKSLASH: return XBOX_VK_OEM_5;
    case SDL_SCANCODE_SEMICOLON: return XBOX_VK_OEM_1;
    case SDL_SCANCODE_APOSTROPHE: return XBOX_VK_OEM_7;
    case SDL_SCANCODE_GRAVE: return XBOX_VK_OEM_3;
    case SDL_SCANCODE_COMMA: return XBOX_VK_OEM_COMMA;
    case SDL_SCANCODE_PERIOD: return XBOX_VK_OEM_PERIOD;
    case SDL_SCANCODE_SLASH: return XBOX_VK_OEM_2;
    case SDL_SCANCODE_CAPSLOCK: return XBOX_VK_CAPITAL;
    case SDL_SCANCODE_PAUSE: return XBOX_VK_PAUSE;
    case SDL_SCANCODE_INSERT: return XBOX_VK_INSERT;
    case SDL_SCANCODE_HOME: return XBOX_VK_HOME;
    case SDL_SCANCODE_PAGEUP: return XBOX_VK_PRIOR;
    case SDL_SCANCODE_DELETE: return XBOX_VK_DELETE;
    case SDL_SCANCODE_END: return XBOX_VK_END;
    case SDL_SCANCODE_PAGEDOWN: return XBOX_VK_NEXT;
    case SDL_SCANCODE_RIGHT: return XBOX_VK_RIGHT;
    case SDL_SCANCODE_LEFT: return XBOX_VK_LEFT;
    case SDL_SCANCODE_DOWN: return XBOX_VK_DOWN;
    case SDL_SCANCODE_UP: return XBOX_VK_UP;
    case SDL_SCANCODE_KP_DIVIDE: return XBOX_VK_DIVIDE;
    case SDL_SCANCODE_KP_MULTIPLY: return XBOX_VK_MULTIPLY;
    case SDL_SCANCODE_KP_MINUS: return XBOX_VK_SUBTRACT;
    case SDL_SCANCODE_KP_PLUS: return XBOX_VK_ADD;
    case SDL_SCANCODE_KP_PERIOD: return XBOX_VK_DECIMAL;
    case SDL_SCANCODE_LCTRL: return XBOX_VK_LCONTROL;
    case SDL_SCANCODE_LSHIFT: return XBOX_VK_LSHIFT;
    case SDL_SCANCODE_LALT: return XBOX_VK_LMENU;
    case SDL_SCANCODE_RCTRL: return XBOX_VK_RCONTROL;
    case SDL_SCANCODE_RSHIFT: return XBOX_VK_RSHIFT;
    case SDL_SCANCODE_RALT: return XBOX_VK_RMENU;
    default: return 0;
    }
}

static const char *key_label(int i) { return k_control_label[i]; }
static void key_value(int i, char *out, size_t n)
{
    char buf[128];
    const char *t = xbox_InputMap_BindingsFormat(&S.keys, i, buf, sizeof buf);
    char *p;
    snprintf(out, n, "%s", (t && *t) ? t : "(none)");
    for (p = out; *p; p++)                      /* "up, numpad8" -> "Up, Numpad8" */
        if ((p == out || p[-1] == ' ') && *p >= 'a' && *p <= 'z' && strcmp(out, "(none)")) *p = (char)(*p - 32);
}

/* The pressed key becomes this control's only key. A key already used by
 * another control swaps: that control gets this one's old first key. */
static int key_set(int i, const SDL_Event *e)
{
    int vk = sdl_to_vk(e->key.keysym.scancode), c, k, old;
    if (!vk || !xbox_InputMap_KeyName(vk)) return -1;
    old = S.keys.count[i] ? S.keys.key[i][0] : 0;
    for (c = 0; c < INPUT_CONTROL_COUNT; c++) {
        if (c == i) continue;
        for (k = 0; k < S.keys.count[c]; k++) if (S.keys.key[c][k] == vk) {
            if (old && old != vk) S.keys.key[c][k] = (uint8_t)old;
            else { memmove(&S.keys.key[c][k], &S.keys.key[c][k + 1], (size_t)(S.keys.count[c] - k - 1)); S.keys.count[c]--; k--; }
        }
    }
    S.keys.key[i][0] = (uint8_t)vk;
    S.keys.count[i] = 1;
    return 1;
}
static void key_clear(int i) { S.keys.count[i] = 0; }
static void key_reset(void) { xbox_InputKeyboardBindings(&S.keys); }

static int src_index(int src)
{
    int i;
    for (i = 0; i < N_PAD_SOURCES; i++) if (k_pad_sources[i] == src) return i;
    return 0;
}
static const char *pad_label(int i) { return k_control_label[i]; }
static void pad_value(int i, char *out, size_t n) { snprintf(out, n, "%s", k_source_label[src_index(S.pad.source[i])]); }
static int pad_set(int i, const SDL_Event *e)
{
    int src = -1;
    if (e->type == SDL_CONTROLLERBUTTONDOWN) {
        int b = e->cbutton.button;
        if (b <= SDL_CONTROLLER_BUTTON_DPAD_RIGHT) src = INPUT_SRC_SOUTH + b;   /* same order as SDL's buttons */
    } else if (e->type == SDL_CONTROLLERAXISMOTION && e->caxis.value > 0) {
        if (e->caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERLEFT) src = INPUT_SRC_LEFT_TRIGGER;
        else if (e->caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERRIGHT) src = INPUT_SRC_RIGHT_TRIGGER;
        else return 0;                   /* a stick: keep waiting */
    } else return 0;
    if (src < 0 || src == INPUT_SRC_GUIDE) return -1;
    S.pad.source[i] = (uint8_t)src;
    return 1;
}
static void pad_change(int i, int d) { S.pad.source[i] = (uint8_t)k_pad_sources[wrap_step(src_index(S.pad.source[i]), d, N_PAD_SOURCES)]; }
static void pad_clear(int i) { S.pad.source[i] = INPUT_SRC_NONE; }
static void pad_reset(void)
{
    InputPadMap d;
    int c;
    xbox_InputMap_PadMapDefaults(&d);
    for (c = 0; c < INPUT_PAD_CONTROL_COUNT; c++) S.pad.source[c] = d.source[c];
}

static const khl_binds binds[] = {
    { "Keyboard controls", "Enter: change the key. A key already in use swaps with this one.\nSave on the Options screen to keep changes.",
      KHL_CAPTURE_KEY, INPUT_CONTROL_COUNT, key_label, key_value, key_set, NULL, key_clear, key_reset },
    { "Controller buttons", "Enter, then press the button on your controller. Left / right\nalso picks one. Save on the Options screen to keep changes.",
      KHL_CAPTURE_PAD, INPUT_PAD_CONTROL_COUNT, pad_label, pad_value, pad_set, pad_change, pad_clear, pad_reset },
};

/* ---- extras ----------------------------------------------------------------- */

static char *g_readme;
static const char *readme_text(void)
{
    char p[PATH_LEN + 16];
    FILE *f;
    long n;
    if (g_readme) return g_readme;
    snprintf(p, sizeof p, "%s" SEP "README.txt", g_dir);
    if (!(f = fopen(p, "rb"))) return NULL;
    fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);
    if (n > 0 && n < (1 << 20) && (g_readme = malloc((size_t)n + 1))) {
        n = (long)fread(g_readme, 1, (size_t)n, f);
        g_readme[n] = 0;
    }
    fclose(f);
    return g_readme;
}

/* A file in the game data folder (S.data: absolute, or relative to the launcher). */
static void data_path(const char *rel, char *out, size_t n)
{
    int abs = S.data[0] == '/' || S.data[0] == '\\' || (S.data[0] && S.data[1] == ':');
    if (abs) snprintf(out, n, "%s" SEP "%s", S.data, rel);
    else snprintf(out, n, "%s" SEP "%s" SEP "%s", g_dir, S.data, rel);
}

/* ---- Extras: the art gallery ---------------------------------------------------
 * The game's own Gallery (main menu, unlocked as you play) shows 72 pictures from
 * gfx/dvd/GAL<g>_<nn>.xmf: concept art in groups 0-6 (ten each) and two pages of
 * VIS team photos in group 7. Each file is an XMF1 texture holding one 640x448
 * linear X8R8G8B8 picture after a 300-byte header, the same layout as the legal
 * screen (gfx/LGL.xmf). Here every picture is shown, read from the player's disc. */
enum { GAL_W = 640, GAL_H = 448, GAL_OFFSET = 300, GAL_GROUPS = 10, GAL_MAX = 200 };
static struct { char data[PATH_LEN]; int n, grp[GAL_MAX], num[GAL_MAX]; } gal;
static int gal_sel = 0, gal_shown = -1;
static SDL_Texture *gal_tex;

static FILE *gal_open(int g, int k)
{
    char rel[64], p[PATH_LEN * 2 + 64];
    FILE *f;
    snprintf(rel, sizeof rel, "gfx" SEP "dvd" SEP "GAL%d_%02d.xmf", g, k);      /* as on the disc */
    data_path(rel, p, sizeof p);
    if ((f = fopen(p, "rb"))) return f;
    snprintf(rel, sizeof rel, "GFX" SEP "DVD" SEP "GAL%d_%02d.XMF", g, k);      /* as the game asks for it */
    data_path(rel, p, sizeof p);
    return fopen(p, "rb");
}

static int gal_count(void)
{
    int g, k;
    if (gal.n && !strcmp(gal.data, S.data)) return gal.n;
    snprintf(gal.data, sizeof gal.data, "%s", S.data);
    gal.n = 0;
    for (g = 0; g < GAL_GROUPS; g++)
        for (k = 1; k <= 20 && gal.n < GAL_MAX; k++) {
            FILE *f = gal_open(g, k);
            if (!f) break;
            fclose(f);
            gal.grp[gal.n] = g; gal.num[gal.n] = k; gal.n++;
        }
    return gal.n;
}

static void gal_enter(void) { if (gal_sel >= gal.n) gal_sel = 0; gal_shown = -1; }

/* loads picture i into gal_tex; 0 if the file isn't the expected picture */
static int gal_load(int i)
{
    static unsigned char px[GAL_W * GAL_H * 4];
    unsigned char head[4];
    FILE *f = gal_open(gal.grp[i], gal.num[i]);
    int ok = 0;
    if (gal_tex) { SDL_DestroyTexture(gal_tex); gal_tex = NULL; }
    if (!f) return 0;
    if (fread(head, 1, 4, f) == 4 && !memcmp(head, "XMF1", 4) && fseek(f, GAL_OFFSET, SEEK_SET) == 0 &&
        fread(px, 1, sizeof px, f) == sizeof px) ok = 1;
    fclose(f);
    if (!ok) return 0;
    /* bytes B, G, R, X: SDL's RGB888 on a little-endian machine, the unused byte ignored */
    gal_tex = SDL_CreateTexture(khl_renderer(), SDL_PIXELFORMAT_RGB888, SDL_TEXTUREACCESS_STATIC, GAL_W, GAL_H);
    if (!gal_tex) return 0;
    SDL_UpdateTexture(gal_tex, NULL, px, GAL_W * 4);
    SDL_SetTextureScaleMode(gal_tex, SDL_ScaleModeLinear);
    return 1;
}

static int gal_frame(const khl_input *in)
{
    const SDL_FRect box = { 80, 116, 800, 560 };    /* the picture, 640x448 scaled by 1.25 */
    char sub[96];
    int n = gal.n, g, first, cnt, i;
    if (in->cancel || n == 0) {
        if (gal_tex) { SDL_DestroyTexture(gal_tex); gal_tex = NULL; }
        gal_shown = -1;
        return 1;
    }
    if (in->dx) gal_sel = (gal_sel + in->dx + n) % n;
    if (in->click && in->my >= box.y && in->my < box.y + box.h) gal_sel = (gal_sel + (in->mx < 480 ? n - 1 : 1)) % n;
    if (in->dy == 1 || in->dy == -1) {               /* up / down: the next or previous group */
        int cur = gal.grp[gal_sel], want = -1;
        for (i = 0; i < n; i++)          /* the nearest group above or below that is on the disc */
            if (in->dy > 0 ? gal.grp[i] > cur && (want < 0 || gal.grp[i] < want) : gal.grp[i] < cur && gal.grp[i] > want) want = gal.grp[i];
        if (want >= 0) for (i = 0; i < n; i++) if (gal.grp[i] == want) { gal_sel = i; break; }
    }
    if (gal_sel != gal_shown) { gal_shown = gal_sel; gal_load(gal_sel); }

    g = gal.grp[gal_sel];
    for (first = gal_sel; first > 0 && gal.grp[first - 1] == g; first--) ;
    for (cnt = 0; first + cnt < n && gal.grp[first + cnt] == g; cnt++) ;
    if (g == 7) snprintf(sub, sizeof sub, "The VIS team, page %d of %d", gal_sel - first + 1, cnt);
    else snprintf(sub, sizeof sub, "Gallery %d, picture %d of %d", g + 1, gal_sel - first + 1, cnt);
    khl_header("Art gallery", sub);
    khl_fill(box.x - 4, box.y - 4, box.w + 8, box.h + 8, 0x000000, 255);
    if (gal_tex) SDL_RenderCopyF(khl_renderer(), gal_tex, NULL, &box);
    else khl_text(KHL_NORMAL, 480, 400, KHL_CENTRE, 0x8A847C, "Couldn't read this picture");
    {
        char pos[32];
        snprintf(pos, sizeof pos, "%d / %d", gal_sel + 1, n);
        khl_text(KHL_SMALL, 900, 98, KHL_RIGHT, 0x8A847C, pos);
    }
    khl_keys_line("Left / right: picture     Up / down: gallery     Esc / B: back");
    return 0;
}

/* ---- Extras: the movies ------------------------------------------------------
 * The six movies on the disc (XMV\\30FPS4x3), played by the game itself:
 * fistful_of_boomstick.exe with FOB_PLAY_MOVIE set plays one and closes. */
static const struct { const char *file, *title; } k_movies[] = {
    { "intro", "Intro" }, { "mid", "Mid-game" }, { "outro", "Ending" },
    { "attract", "Attract (title screen demo)" }, { "THQ", "THQ logo" }, { "VIS", "VIS Entertainment logo" },
};
enum { N_MOVIES = (int)(sizeof k_movies / sizeof k_movies[0]) };
static int g_movie_idx[N_MOVIES], g_nmovies;
static int start_game(const char *movie);
static int movie_count(void)
{
    int i;
    g_nmovies = 0;
    for (i = 0; i < N_MOVIES; i++) {
        char rel[64], p[PATH_LEN * 2 + 64];
        FILE *f;
        snprintf(rel, sizeof rel, "XMV" SEP "30FPS4x3" SEP "%s.xmv", k_movies[i].file);
        data_path(rel, p, sizeof p);
        if ((f = fopen(p, "rb"))) { fclose(f); g_movie_idx[g_nmovies++] = i; }
    }
    return g_nmovies;
}
static void movie_item(int i, char *out, size_t n) { snprintf(out, n, "%s", k_movies[g_movie_idx[i]].title); }
static void movie_run(int i)
{
    if (start_game(k_movies[g_movie_idx[i]].file)) khl_message(KHL_WORKS, "Movie over.");
}

/* ---- Extras: the character models ---------------------------------------------
 * Ash, the bosses and every crowd costume, read from ANM on the player's disc
 * (xbd.c has the file format), shown in their rest pose and turned by hand. */
enum { MOD_MAX = 128 };
static xbd_entry g_mods[MOD_MAX];
static int g_nmods, g_mod_sel, g_mod_top, g_mod_shown = -1;
static xbd_model *g_mod;
static SDL_Texture *g_mod_tex;
static float g_yaw = 0.5f, g_pitch = 0.1f, g_zoom = 1;

static void mod_dir(char *out, size_t n) { data_path(".", out, n); }
static int mod_count(void)        /* called every frame on the Extras page: scan once per data folder */
{
    static char scanned[PATH_LEN * 2 + 8];
    char d[PATH_LEN * 2 + 8];
    mod_dir(d, sizeof d);
    if (strcmp(d, scanned)) { g_nmods = xbd_scan(d, g_mods, MOD_MAX); snprintf(scanned, sizeof scanned, "%s", d); }
    return g_nmods;
}
static void mod_unload(void)
{
    xbd_free(g_mod); g_mod = NULL;
    if (g_mod_tex) { SDL_DestroyTexture(g_mod_tex); g_mod_tex = NULL; }
    g_mod_shown = -1;
}
static void mod_show(int i)
{
    char d[PATH_LEN * 2 + 8];
    if (i == g_mod_shown) return;
    mod_unload();
    g_mod_shown = i; g_zoom = 1;
    mod_dir(d, sizeof d);
    if (!(g_mod = xbd_load(d, &g_mods[i]))) return;
    if (g_mod->atlas && (g_mod_tex = SDL_CreateTexture(khl_renderer(), SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC, g_mod->aw, g_mod->ah))) {
        SDL_UpdateTexture(g_mod_tex, NULL, g_mod->atlas, g_mod->aw * 4);
        SDL_SetTextureBlendMode(g_mod_tex, SDL_BLENDMODE_BLEND);
        SDL_SetTextureScaleMode(g_mod_tex, SDL_ScaleModeLinear);
    }
}
static void mod_enter(void) { g_mod_sel = g_mod_top = 0; g_yaw = 0.5f; g_pitch = 0.1f; mod_show(0); }

typedef struct { float z; int at; } mod_tri;
static int mod_tri_cmp(const void *a, const void *b) { float d = ((const mod_tri *)a)->z - ((const mod_tri *)b)->z; return d < 0 ? -1 : d > 0; }

/* the model in the box (x, y, w, h): perspective, far triangles first, lit by its normals */
static void mod_draw(float bx, float by, float bw, float bh)
{
    static SDL_Vertex *vb, *sorted;
    static mod_tri *tris;
    static int cap;
    const xbd_model *m = g_mod;
    float cy = cosf(g_yaw), sy = sinf(g_yaw), cp = cosf(g_pitch), sp = sinf(g_pitch);
    float D = m->radius * 3.2f, f = bh * 0.46f * (D - m->radius) / m->radius * g_zoom;
    const float lx = -0.35f, ly = 0.55f, lz = 0.76f;            /* light from the upper left, toward the viewer */
    int t, c, ax;
    SDL_Rect clip;
    if (m->ntri > cap) {
        cap = m->ntri;
        vb = realloc(vb, (size_t)cap * 3 * sizeof *vb); sorted = realloc(sorted, (size_t)cap * 3 * sizeof *sorted);
        tris = realloc(tris, (size_t)cap * sizeof *tris);
        if (!vb || !sorted || !tris) { cap = 0; return; }
    }
    for (t = 0; t < m->ntri; t++) {
        SDL_Vertex *o = &vb[t * 3];
        int tile = m->tile[t];
        float zs = 0;
        for (c = 0; c < 3; c++) {
            const xbd_vert *v = &m->v[t * 3 + c];
            float x = v->p[0] - m->center[0], y = v->p[1] - m->center[1], z = v->p[2] - m->center[2];
            float xr = x * cy + z * sy, zr = -x * sy + z * cy;                     /* turn about y */
            float yr = y * cp - zr * sp, nx, ny, nz, n0, sh, dz;
            zr = y * sp + zr * cp;                                                 /* tilt */
            nx = v->n[0] * cy + v->n[2] * sy; n0 = -v->n[0] * sy + v->n[2] * cy;
            ny = v->n[1] * cp - n0 * sp; nz = v->n[1] * sp + n0 * cp;
            sh = 0.42f + 0.68f * fabsf(nx * lx + ny * ly + nz * lz); if (sh > 1) sh = 1;
            dz = D - zr; if (dz < 0.05f) dz = 0.05f;
            o[c].position.x = bx + bw / 2 + f * xr / dz;
            o[c].position.y = by + bh / 2 - f * yr / dz;
            o[c].color.r = o[c].color.g = o[c].color.b = (Uint8)(sh * 255); o[c].color.a = 255;
            o[c].tex_coord.x = v->uv[0]; o[c].tex_coord.y = v->uv[1];
            zs += zr;
        }
        for (ax = 0; ax < 2; ax++) {      /* SDL can't repeat a texture: move the triangle into 0..1, clamp what spills, then into its tile */
            float lo = 1e30f, base;
            for (c = 0; c < 3; c++) { float u = ax ? o[c].tex_coord.y : o[c].tex_coord.x; if (u < lo) lo = u; }
            base = floorf(lo);
            for (c = 0; c < 3; c++) {
                float *u = ax ? &o[c].tex_coord.y : &o[c].tex_coord.x;
                *u -= base; if (*u > 1) *u = 1; if (*u < 0) *u = 0;
                if (tile < XBD_TILES) *u = m->tile_rect[tile][ax] + *u * m->tile_rect[tile][2 + ax];
                else *u = 0;
            }
        }
        tris[t].z = zs; tris[t].at = t * 3;
    }
    qsort(tris, (size_t)m->ntri, sizeof *tris, mod_tri_cmp);
    for (t = 0; t < m->ntri; t++) memcpy(&sorted[t * 3], &vb[tris[t].at], 3 * sizeof *vb);
    clip.x = (int)bx; clip.y = (int)by; clip.w = (int)bw; clip.h = (int)bh;
    SDL_RenderSetClipRect(khl_renderer(), &clip);
    if (SDL_RenderGeometry(khl_renderer(), g_mod_tex, sorted, m->ntri * 3, NULL, 0) < 0) {
        static int warned;
        if (!warned++) fprintf(stderr, "[launcher] models: %s\n", SDL_GetError());
    }
    SDL_RenderSetClipRect(khl_renderer(), NULL);
}

static int mod_frame(const khl_input *in)
{
    enum { VIS = 15, LIST_X = 40, LIST_W = 330, BOX_X = 390, BOX_Y = 120, BOX = 540 };
    const Uint8 *ks = SDL_GetKeyboardState(NULL);
    float spin = 0, tilt = 0, zm = 0, over = in->mx > BOX_X;
    static Uint32 idle_since;
    Uint32 now = SDL_GetTicks();
    int i;
    if (in->cancel || g_nmods == 0) { mod_unload(); return 1; }
    for (i = 0; i < VIS && g_mod_top + i < g_nmods; i++)          /* hover picks */
        if (in->mx > LIST_X && in->mx < LIST_X + LIST_W && in->my >= 150 + i * 34 - 25 && in->my < 150 + i * 34 + 9) g_mod_sel = g_mod_top + i;
    if (in->dy && !in->wheel) g_mod_sel += in->dy > 0 ? 1 : -1;
    if (in->wheel && over) g_zoom *= in->wheel < 0 ? 1.12f : 1 / 1.12f;     /* the wheel over the model zooms */
    else if (in->wheel) g_mod_sel += in->wheel > 0 ? 3 : -3;
    if (g_mod_sel >= g_nmods) g_mod_sel = g_nmods - 1;
    if (g_mod_sel < 0) g_mod_sel = 0;
    if (g_mod_sel < g_mod_top) g_mod_top = g_mod_sel;
    if (g_mod_sel >= g_mod_top + VIS) g_mod_top = g_mod_sel - VIS + 1;
    mod_show(g_mod_sel);

    /* turn, tilt and zoom: held keys, the sticks and triggers, or a drag over the model */
    if (ks[SDL_SCANCODE_LEFT]) spin -= 1;
    if (ks[SDL_SCANCODE_RIGHT]) spin += 1;
    if (ks[SDL_SCANCODE_PAGEUP]) tilt += 1;
    if (ks[SDL_SCANCODE_PAGEDOWN]) tilt -= 1;
    if (ks[SDL_SCANCODE_EQUALS] || ks[SDL_SCANCODE_KP_PLUS]) zm += 1;
    if (ks[SDL_SCANCODE_MINUS] || ks[SDL_SCANCODE_KP_MINUS]) zm -= 1;
    if (in->pad) {
        float rx = SDL_GameControllerGetAxis(in->pad, SDL_CONTROLLER_AXIS_RIGHTX) / 32767.f;
        float ry = SDL_GameControllerGetAxis(in->pad, SDL_CONTROLLER_AXIS_RIGHTY) / 32767.f;
        if (fabsf(rx) > 0.2f) spin += rx;
        if (fabsf(ry) > 0.2f) tilt -= ry;
        zm += SDL_GameControllerGetAxis(in->pad, SDL_CONTROLLER_AXIS_TRIGGERRIGHT) / 32767.f
            - SDL_GameControllerGetAxis(in->pad, SDL_CONTROLLER_AXIS_TRIGGERLEFT) / 32767.f;
    }
    if (spin || tilt || zm || (over && (in->drag_x || in->drag_y))) idle_since = now;
    g_yaw += spin * 0.035f + (over ? in->drag_x * 0.01f : 0);
    g_pitch += tilt * 0.025f + (over ? in->drag_y * 0.01f : 0);
    if (g_pitch > 1.4f) g_pitch = 1.4f;
    if (g_pitch < -1.4f) g_pitch = -1.4f;
    g_zoom *= 1 + zm * 0.02f;
    if (g_zoom < 0.3f) g_zoom = 0.3f;
    if (g_zoom > 6) g_zoom = 6;
    if (now - idle_since > 2500) g_yaw += 0.006f;                  /* turn slowly when left alone */

    {
        char sub[48];
        snprintf(sub, sizeof sub, "%d characters, read from your disc", g_nmods);
        khl_header("Models", sub);
    }
    for (i = 0; i < VIS && g_mod_top + i < g_nmods; i++) {
        float y = 150 + i * 34;
        int on = g_mod_sel == g_mod_top + i;
        if (on) khl_selbar(LIST_X, y - 25, LIST_W, 32);
        khl_text(KHL_SMALL, LIST_X + 20, y - 2, KHL_LEFT, on ? 0xFFFFFF : 0xD8D2C8, g_mods[g_mod_top + i].label);
    }
    khl_fill(BOX_X, BOX_Y, BOX, BOX, 0x0A080A, 235);
    if (g_mod && g_mod->ntri) {
        char info[96];
        const char *file = strrchr(g_mods[g_mod_sel].file, '/');
        mod_draw(BOX_X, BOX_Y, BOX, BOX);
        snprintf(info, sizeof info, "%s  -  %d triangles", file ? file + 1 : g_mods[g_mod_sel].file, g_mod->ntri);
        khl_text(KHL_SMALL, BOX_X + BOX - 10, BOX_Y + BOX - 10, KHL_RIGHT, 0x8A847C, info);
    } else khl_text(KHL_NORMAL, BOX_X + BOX / 2, BOX_Y + BOX / 2, KHL_CENTRE, 0x8A847C, "Couldn't read this one");
    khl_keys_line("Up/Down: character   Left/Right, drag: turn   +/-, wheel: zoom   Esc: back");
    return 0;
}

static const khl_extra extras[] = {
    { "Art gallery", "The concept art and team pages from the game's Gallery,\nread from your disc (all of it, unlocked or not).", KHL_WORKS, NULL, NULL,
      gal_count, NULL, NULL, NULL, 0, NULL, NULL, gal_enter, gal_frame },
    { "Movies", "The game's movies, played by the game itself from your disc.\nThe launcher comes back when a movie ends.", KHL_WORKS, NULL, NULL,
      movie_count, movie_item, NULL, movie_run, 0, "Played from your disc", "Enter / A: play     Esc / B: back", NULL, NULL },
    { "Models", "Ash, the bosses and every deadite and townsperson costume,\nread from your disc and shown in their rest pose.", KHL_PARTIAL,
      "Partly: rest pose only (no animations yet).", NULL,
      mod_count, NULL, NULL, NULL, 0, NULL, NULL, mod_enter, mod_frame },
    { "Read me", "How to set up and play this port (README.txt).", KHL_WORKS, NULL, readme_text,
      NULL, NULL, NULL, NULL, 0, NULL, NULL, NULL, NULL },
};

static const char *about_text =
    "Evil Dead: A Fistful of Boomstick (Xbox, 2003) by VIS Entertainment and THQ, "
    "running natively on this computer through static recompilation: the game's own "
    "x86 machine code is translated to C ahead of time and runs on an emulation of "
    "the Xbox's graphics, sound and controller hardware.\n\n"
    "Version " FOB_VERSION_STR ". " FOB_COPYRIGHT ".\n\n"
    "All game content is read from your own disc; none is included.\n\n"
    "Built on xboxrecomp (MIT; the APU and NV2A register code is LGPL-2.1, from xemu). "
    "Font: Courier Prime (SIL Open Font License). Libraries: SDL2 and stb_truetype.\n\n"
    "Evil Dead and its related characters are trademarks of their respective owners. "
    "This port is not affiliated with or endorsed by them.";

/* ---- play ------------------------------------------------------------------- */

static int data_ok(void)
{
    char p[PATH_LEN * 2 + 32];
    FILE *f;
    data_path("default.xbe", p, sizeof p);
    if (!(f = fopen(p, "rb"))) return 0;
    fclose(f);
    return 1;
}

/* Starts the game. movie: NULL for a normal start, or a movie name to play on
 * its own (FOB_PLAY_MOVIE, see src/main.c); then the launcher hides and waits. */
static int start_game(const char *movie)
{
    if (!data_ok()) {
        khl_message(KHL_NOT_YET, "No default.xbe in the game data folder (Options, Game).");
        return 0;
    }
#ifdef _WIN32
    {
        char exe[PATH_LEN + 64], log[PATH_LEN + 16];
        STARTUPINFOA si;
        PROCESS_INFORMATION pi;
        SECURITY_ATTRIBUTES sa = { sizeof sa, NULL, TRUE };
        HANDLE hlog;
        BOOL ok;
        snprintf(exe, sizeof exe, "%s\\" GAME_EXE, g_dir);
        snprintf(log, sizeof log, "%s\\log.txt", g_dir);
        hlog = CreateFileA(log, GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        memset(&si, 0, sizeof si);
        si.cb = sizeof si;
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
        si.hStdOutput = hlog; si.hStdError = hlog;
        _putenv_s("FOB_PLAY_MOVIE", movie ? movie : "");      /* the child inherits it */
        ok = CreateProcessA(exe, NULL, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, g_dir, &si, &pi);
        _putenv_s("FOB_PLAY_MOVIE", "");
        if (!ok) {
            if (hlog != INVALID_HANDLE_VALUE) CloseHandle(hlog);
            khl_message(KHL_NOT_YET, "Could not start " GAME_EXE " (it goes next to Launcher.exe).");
            return 0;
        }
        if (movie) {          /* stay out of the way until the movie is over */
            SDL_HideWindow(khl_window());
            WaitForSingleObject(pi.hProcess, INFINITE);
            SDL_ShowWindow(khl_window());
            SDL_RaiseWindow(khl_window());
        }
        CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
        if (hlog != INVALID_HANDLE_VALUE) CloseHandle(hlog);
    }
#else
    fprintf(stderr, "[launcher] would start %s" SEP "%s%s%s\n", g_dir, GAME_EXE, movie ? " with FOB_PLAY_MOVIE=" : "", movie ? movie : "");
#endif
    return 1;
}

static int play(void) { return start_game(NULL); }

static const khl_game game = {
    TITLE, "EVIL DEAD", "A Fistful of Boomstick",
    FOB_COPYRIGHT " - version " FOB_VERSION_STR,
    NULL,  /* about: set in main (string literal concatenation above) */
    (int)(sizeof pages / sizeof *pages), pages,
    (int)(sizeof binds / sizeof *binds), binds,
    (int)(sizeof extras / sizeof *extras), extras,
    row_value, row_change, row_activate, row_status,
    load, save, defaults, play,
    NULL,                       /* background: the launcher's own glow */
    KHL_SCREEN_HOME, NULL,
};

int main(int argc, char **argv)
{
    khl_game g = game;
    char *base;
    size_t l;
    (void)argc; (void)argv;
#ifdef _WIN32
    SetProcessDPIAware();
#endif
    SDL_SetMainReady();
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER) != 0) {
        fprintf(stderr, "[launcher] SDL: %s\n", SDL_GetError());
        return 1;
    }
    base = SDL_GetBasePath();
    snprintf(g_dir, sizeof g_dir, "%s", base ? base : ".");
    if (base) SDL_free(base);
    l = strlen(g_dir);
    if (l > 1 && (g_dir[l - 1] == '/' || g_dir[l - 1] == '\\')) g_dir[l - 1] = 0;
    if (getenv("FOB_LAUNCHER_DIR")) snprintf(g_dir, sizeof g_dir, "%s", getenv("FOB_LAUNCHER_DIR"));   /* tests */
    snprintf(g_ini, sizeof g_ini, "%s" SEP "settings.ini", g_dir);
    build_windows();
    g.about = about_text;
    khl_run(&g);
    free(g_readme);
    SDL_Quit();
    return 0;
}
