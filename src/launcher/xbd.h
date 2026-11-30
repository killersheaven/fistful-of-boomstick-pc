/* xbd.h - the game's character models (the .XBD files in ANM), for the launcher's Models extra.
 *
 * Reads the player's own disc files; nothing from the game is shipped. The file
 * format is described at the top of xbd.c and in docs/HANDOFF.md (discovery 14).
 * Plain C, no SDL: the launcher draws the triangles itself.
 */
#ifndef FOB_XBD_H
#define FOB_XBD_H

#include <stdint.h>

/* One character the viewer can show: a whole model file (Ash, the bosses) or a
 * crowd costume (a model from Male / Dog / BigType dressed in CrowdTex textures). */
typedef struct {
    char label[48];         /* "Ash", "Dead cheerleader", ... */
    char file[32];          /* relative to the game folder, e.g. "ANM/Male/Male.XBD" */
    int object;             /* which object in the file (the most detailed one), or -1: all of them */
    int costume;            /* index in ANM/Costumes.cos, or -1: the file's own textures */
} xbd_entry;

typedef struct { float p[3], n[3], uv[2]; } xbd_vert;

/* A loaded model: a plain triangle list in the rest pose, with every texture it
 * uses packed into one RGBA atlas. Triangle t uses atlas tile tile[t] (or none
 * when tile[t] is 0xFF); its UVs are the game's own, which may repeat, so map them
 * into the tile per triangle (see xbd_tile). */
#define XBD_TILES 8
typedef struct {
    int ntri;
    xbd_vert *v;            /* 3 * ntri */
    uint8_t *tile;          /* ntri */
    float center[3], radius;
    uint32_t *atlas;        /* RGBA bytes in memory order (SDL_PIXELFORMAT_ABGR8888), or NULL */
    int aw, ah;
    float tile_rect[XBD_TILES][4];   /* u0, v0, width, height in the atlas, 0..1 */
} xbd_model;

/* The characters in <game_dir>; returns how many were written to out. */
int xbd_scan(const char *game_dir, xbd_entry *out, int max);
xbd_model *xbd_load(const char *game_dir, const xbd_entry *e);
void xbd_free(xbd_model *m);

#endif
