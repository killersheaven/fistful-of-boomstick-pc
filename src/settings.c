/*
 * Unofficial recompilation (c) 2026 Killers' Heaven.
 *
 * settings.ini -> environment, read once at start-up, before anything reads
 * its RECOMP_* / FOB_* switches. The launcher writes this file; every key is
 * optional, and a variable already set in the environment wins (so a debug
 * run can still override one setting).
 *
 *   [display]  renderer = gpu|cpu   fullscreen = 0|1   window = 1280x960
 *              render_scale = 1..8  aspect = 4:3|16:9|stretch  vsync = 0|1
 *              texture_filter = auto|linear|point|aniso
 *              hd_textures = 0|1 (replacement pictures in textures\, default 1)
 *   [game]     widescreen = 0|1 (the console's 16:9 setting, which the game
 *              reads)   progressive = 0|1 (480p)   data = <folder with default.xbe>
 *   [audio]    enabled = 0|1
 *   [keyboard] <control> = <keys>     e.g.  a = Z, Space
 *   [controller] <control> = <source> e.g.  a = south;  deadzone_left = 15,
 *              deadzone_right = 15, trigger_threshold = 5, swap_sticks = 0
 *
 * Control names: dpad_up dpad_down dpad_left dpad_right start back left_thumb
 * right_thumb a b x y black white left_trigger right_trigger, and for the
 * keyboard also left_stick_up/down/left/right, right_stick_up/down/left/right.
 * Sources: south east west north back start left_stick_click
 * right_stick_click left_shoulder right_shoulder dpad_up dpad_down dpad_left
 * dpad_right left_trigger right_trigger left_stick_up ... right_stick_right,
 * none.
 */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "version.h"
#ifdef _WIN32
#include <windows.h>
#endif

static char s_data_dir[1024];

const char *fob_settings_data_dir(void)
{
    return s_data_dir[0] ? s_data_dir : NULL;
}

static void put(const char *name, const char *value)
{
    if (getenv(name))
        return;                       /* the environment wins */
#ifdef _WIN32
    _putenv_s(name, value);
#else
    setenv(name, value, 0);
#endif
}

static char *trim(char *s)
{
    char *e;
    while (*s && isspace((unsigned char)*s)) s++;
    e = s + strlen(s);
    while (e > s && isspace((unsigned char)e[-1])) *--e = 0;
    return s;
}

static int truthy(const char *v)
{
    return v[0] == '1' || v[0] == 'y' || v[0] == 'Y' || v[0] == 't' || v[0] == 'T'
        || !strcmp(v, "on") || !strcmp(v, "On");
}

static void apply(const char *sec, const char *key, const char *val)
{
    char name[96];

    if (!strcmp(sec, "display")) {
        if (!strcmp(key, "renderer"))       put("FOB_RENDERER", val);
        else if (!strcmp(key, "fullscreen")) put("FOB_FULLSCREEN", truthy(val) ? "1" : "0");
        else if (!strcmp(key, "window"))     put("FOB_WINDOW", val);
        else if (!strcmp(key, "render_scale")) put("FOB_RENDER_SCALE", val);
        else if (!strcmp(key, "aspect"))     put("FOB_ASPECT", val);
        else if (!strcmp(key, "vsync"))      put("FOB_VSYNC", truthy(val) ? "1" : "0");
        else if (!strcmp(key, "texture_filter")) put("FOB_TEXFILTER", val);
        else if (!strcmp(key, "cull"))       put("FOB_CULL", truthy(val) ? "1" : "0");
        else if (!strcmp(key, "hd_textures")) put("FOB_HD_TEXTURES", truthy(val) ? "1" : "0");
    } else if (!strcmp(sec, "game")) {
        if (!strcmp(key, "widescreen") && truthy(val)) put("RECOMP_VIDEO_WIDESCREEN", "1");
        else if (!strcmp(key, "progressive") && truthy(val)) put("RECOMP_VIDEO_480P", "1");
        else if (!strcmp(key, "data") && *val) {
            strncpy(s_data_dir, val, sizeof s_data_dir - 1);
        }
    } else if (!strcmp(sec, "debug")) {          /* debug.ini: troubleshooting only */
        if (!strcmp(key, "dump_dir"))        put("FOB_DUMP_DIR", val);
        else if (!strcmp(key, "dump_every")) put("FOB_DUMP_EVERY", val);
        else if (!strcmp(key, "draw_log") && truthy(val)) put("FOB_DRAW_LOG", "1");
        else {                                   /* any other switch, by its name */
            char up[96]; size_t i;
            for (i = 0; key[i] && i < sizeof up - 1; i++) up[i] = (char)toupper((unsigned char)key[i]);
            up[i] = 0;
            put(up, val);
        }
    } else if (!strcmp(sec, "audio")) {
        if (!strcmp(key, "enabled") && !truthy(val)) put("RECOMP_AUDIO_OFF", "1");
    } else if (!strcmp(sec, "keyboard")) {
        snprintf(name, sizeof name, "RECOMP_KEYS_%s", key);
        put(name, val);
    } else if (!strcmp(sec, "controller")) {
        if (!strcmp(key, "deadzone_left"))       put("RECOMP_PAD_DEADZONE_LEFT", val);
        else if (!strcmp(key, "deadzone_right")) put("RECOMP_PAD_DEADZONE_RIGHT", val);
        else if (!strcmp(key, "trigger_threshold")) put("RECOMP_PAD_TRIGGER_THRESHOLD", val);
        else if (!strcmp(key, "swap_sticks"))   put("RECOMP_PAD_SWAP_STICKS", truthy(val) ? "1" : "0");
        else {
            snprintf(name, sizeof name, "RECOMP_PAD_%s", key);
            put(name, val);
        }
    }
}

/* Where settings.ini lives: next to the executable (Windows), else the
 * current folder. */
static FILE *open_named(const char *name)
{
#ifdef _WIN32
    char path[MAX_PATH + 32];
    DWORD n = GetModuleFileNameA(NULL, path, MAX_PATH);
    if (n && n < MAX_PATH) {
        char *slash = strrchr(path, '\\');
        if (slash) {
            FILE *f;
            strcpy(slash + 1, name);
            if ((f = fopen(path, "r")) != NULL)
                return f;
        }
    }
#endif
    return fopen(name, "r");
}

static FILE *open_settings(void)
{
#ifdef _WIN32
    char path[MAX_PATH + 32];
    DWORD n = GetModuleFileNameA(NULL, path, MAX_PATH);
    if (n && n < MAX_PATH) {
        char *slash = strrchr(path, '\\');
        if (slash) {
            FILE *f;
            strcpy(slash + 1, "settings.ini");
            if ((f = fopen(path, "r")) != NULL)
                return f;
        }
    }
#endif
    return fopen("settings.ini", "r");
}

static int parse(FILE *f);

void fob_load_settings(void)
{
    FILE *f;
    fprintf(stderr, "Evil Dead: A Fistful of Boomstick - native port " FOB_VERSION_STR "\n"
                    "Unofficial recompilation (c) 2026 Killers' Heaven\n");
    if ((f = open_named("debug.ini")) != NULL) {     /* read first: it wins */
        fprintf(stderr, "[settings] %d values from debug.ini\n", parse(f));
    }
    if ((f = open_settings()) != NULL)
        fprintf(stderr, "[settings] %d values from settings.ini\n", parse(f));
}

static int parse(FILE *f)
{
    char line[1024], sec[64] = "";
    int n = 0;

    while (fgets(line, sizeof line, f)) {
        char *s = trim(line), *eq, *c;
        if (!*s || *s == ';' || *s == '#')
            continue;
        if (*s == '[') {
            char *e = strchr(s, ']');
            if (e) {
                *e = 0;
                strncpy(sec, trim(s + 1), sizeof sec - 1);
                sec[sizeof sec - 1] = 0;
                for (c = sec; *c; c++) *c = (char)tolower((unsigned char)*c);
            }
            continue;
        }
        if (!(eq = strchr(s, '=')))
            continue;
        *eq = 0;
        for (c = s; *c; c++) *c = (char)tolower((unsigned char)*c);
        {
            char *val = trim(eq + 1), *cm = strchr(val, ';');
            if (cm) { *cm = 0; val = trim(val); }
            apply(sec, trim(s), val);
            n++;
        }
    }
    fclose(f);
    return n;
}
