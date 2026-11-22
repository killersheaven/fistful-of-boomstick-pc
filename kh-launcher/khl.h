/*
 * Killers' Heaven launcher (khl): the shared launcher of the Evil Dead
 * Collection ports. Unofficial recompilation (c) 2026 Killers' Heaven, GPL-3.0.
 *
 * One look for every game: a title screen with Play / Options / Extras / Quit,
 * an options screen of pages and rows with a status tag on each row (works,
 * partly, not yet, PC only), remap screens for keys and controller buttons,
 * and an Extras screen with a text reader. Keyboard, mouse and game
 * controller all work. Drawn with SDL2's 2D renderer and stb_truetype
 * (Courier Prime, embedded) in a 960x720 logical canvas.
 *
 * The module knows nothing about any game. Each game fills in a khl_game
 * (its title, its option rows and callbacks that read and change its own
 * settings) and calls khl_run(). Each game ships its own copy of this folder,
 * so a game never needs another game to be installed. Keep the copies
 * identical; KHL_VERSION says which one a game has.
 *
 * Test hooks: KHL_KEYS="down,down,right,enter" feeds one key per frame
 * (up down left right enter esc tab del, key:<SDL key name>), then
 * KHL_SHOT=file.bmp saves a screenshot and closes the window.
 */
#ifndef KHL_H
#define KHL_H

#include <SDL.h>
#include <stddef.h>

#define KHL_VERSION "1.0.0"

/* What an option does in this release. */
enum { KHL_WORKS, KHL_PARTIAL, KHL_NOT_YET, KHL_PC_ONLY };

/* Row kinds on an options page. */
enum {
    KHL_ROW_CHOICE,    /* left/right (or a click) steps the value: game->change(id, dir) */
    KHL_ROW_ACTION,    /* Enter runs game->activate(id) */
    KHL_ROW_BINDS,     /* Enter opens remap screen game->binds[row.binds] */
};

typedef struct khl_row {
    const char *label;
    const char *help;          /* one or two lines, split with '\n' */
    int kind;                  /* KHL_ROW_* */
    int id;                    /* the game's own id, passed back to its callbacks */
    int binds;                 /* KHL_ROW_BINDS: index into game->binds */
} khl_row;

typedef struct khl_page {
    const char *name;          /* tab name; one page shows no tabs */
    int nrows;
    const khl_row *rows;
} khl_page;

/* What a remap screen waits for after Enter. */
enum { KHL_CAPTURE_KEY, KHL_CAPTURE_PAD };

typedef struct khl_binds {
    const char *title;         /* "Keyboard controls" */
    const char *hint;          /* shown under the list; '\n' splits two lines */
    int capture;               /* KHL_CAPTURE_* */
    int n;
    const char *(*label)(int i);
    void (*value)(int i, char *out, size_t n);
    /* The captured event: an SDL_KEYDOWN for KHL_CAPTURE_KEY, an
     * SDL_CONTROLLERBUTTONDOWN or SDL_CONTROLLERAXISMOTION (pushed past half
     * way) for KHL_CAPTURE_PAD. Return 1 when bound, 0 to keep waiting, -1 when
     * the input can't be used (the module says so). */
    int (*set)(int i, const SDL_Event *e);
    void (*change)(int i, int dir);    /* optional: left/right steps the value */
    void (*clear)(int i);              /* optional: Delete or controller X clears it */
    void (*reset)(void);               /* "Reset to defaults" row */
} khl_binds;

typedef struct khl_extra {
    const char *label;
    const char *help;
    int status; const char *status_text;
    const char *(*text)(void);         /* opens the text reader with this text (NULL: nothing to show) */
} khl_extra;

typedef struct khl_game {
    const char *window_title;  /* "Evil Dead: A Fistful of Boomstick" */
    const char *banner;        /* big red title on the home screen: "EVIL DEAD" */
    const char *subtitle;      /* "A Fistful of Boomstick" */
    const char *credit;        /* footer line */
    const char *about;         /* Extras -> About this port */

    int npages; const khl_page *pages;
    int nbinds; const khl_binds *binds;
    int nextras; const khl_extra *extras;   /* About this port and Back are added after these */

    void (*value)(int id, char *out, size_t n);
    void (*change)(int id, int dir);
    void (*activate)(int id);
    /* Optional: the status of row `id`. Unset rows say "Works.". */
    void (*status)(int id, int *lvl, const char **text);

    void (*load)(void);        /* (re)read the settings file */
    int  (*save)(void);        /* write it; 0 on failure */
    void (*defaults)(void);    /* reset everything (not saved until Save) */
    /* Play was chosen (settings are already saved). Return 1 to close the
     * launcher, 0 to stay (call khl_message to say why). */
    int  (*play)(void);

    /* Optional: art behind the menus. `src` may be left as the whole texture. */
    SDL_Texture *(*background)(SDL_Renderer *r, SDL_Rect *src);
} khl_game;

/* Runs the launcher until the player plays (returns 1) or quits (returns 0).
 * SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER) must have been called. */
int khl_run(const khl_game *g);

/* A short message at the bottom of the window for a few seconds.
 * lvl: KHL_WORKS (plain) or KHL_NOT_YET (an error, in red). */
void khl_message(int lvl, const char *fmt, ...);

/* The launcher's window, while khl_run is running (for native dialogs). */
SDL_Window *khl_window(void);

#endif
