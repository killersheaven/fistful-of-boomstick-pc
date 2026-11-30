/* xbd.c - reads the game's character models (the .XBD files in ANM) for the launcher.
 *
 * Worked out from the files themselves (no documentation exists); see
 * docs/HANDOFF.md, discovery 14. All numbers are little-endian.
 *
 * Container: an XBD file is an XMF1 file, the same container as the game's
 * pictures. Header: "XMF1", four u32 counts (I, O, R, T records), then five u32
 * chunk sizes (I, O, R, T, F). The chunks follow from offset 0x28, each starting
 * with its tag: IXMF (one 4x4 matrix per object), OXMF (objects), RXMF
 * (materials), TXMF (textures), FXMF (the raw vertex, index and pixel data).
 * Offsets inside a chunk count from that chunk's tag.
 *
 * OXMF holds one 0x4C-byte record per object:
 *   +0x00 u32 offset of its primitive groups     +0x04 u16 group count
 *   +0x08 u32 offset of its index-buffer record  +0x0C u32 index bytes
 *   +0x10 u32 offset of its vertex-range record  +0x1C u16 bone count
 *   +0x24 6 floats: bounding box (min xyz, max xyz); y is up
 * A primitive group (0x4C bytes) is one triangle strip with one material:
 *   +0x04 u32 vertices used  +0x08 u32 index count  +0x10 u32 first index
 *   +0x18 u32 material (offset in RXMF)  +0x44 u32 first vertex, within the object
 * A strip's u16 indices count from the object's first vertex in the vertex
 * buffer (see below), and the group's first vertex is added on top (D3D's base
 * vertex index); repeated indices stitch strips together (degenerate triangles,
 * skipped here).
 * The index-buffer record is [u16 1][u16 1][u32 offset of the u16 indices].
 * The vertex-range record is [u32 groups][u32 vertex-buffer record][u32 first
 * vertex][u32 vertex count], then the bone palette. The vertex-buffer record is
 * [u16 1][u16 0x80][u32 offset in FXMF]. A vertex is 44 bytes: position (3
 * floats), skinning (12 bytes: weights and bone-palette slots), normal (3 floats),
 * texture coordinates (2 floats). Positions are already in the rest pose.
 *
 * RXMF: a u32 count, then 0x50-byte materials. +0x08 is the texture (offset of a
 * TXMF entry), or 0xFFFFFFFF when the texture comes from a costume; then +0x38
 * (low 16 bits) is the costume's texture slot, 1-4.
 * TXMF: a u32 count, then 16-byte entries [u32 1][u32 picture record][u32
 * palette record or 0xFFFFFFFF][char name[4]]. A picture record is [u32 type]
 * [u32 offset in FXMF][u32 0][u32 NV2A format word]: format in bits 8-15 (0x0B:
 * 8-bit palettised and swizzled, 0x0C: DXT1), log2 width in bits 20-23, log2
 * height in bits 24-27, mip levels in bits 16-19 (only the first is read). A
 * palette record is [u32 type][u32 offset in FXMF]: 256 B,G,R,A colours.
 *
 * Crowd characters: ANM/Male, ANM/Dog and ANM/BigType hold bodies with no
 * textures of their own. ANM/Costumes.cos dresses them:
 *   u16 model count, then per model 4 bytes [file][object LOD 0][LOD 1][LOD 2]
 *     (file 1 = Male, 3 = Dog, 4 = BigType; 0 and 2 are never used)
 *   u16 costume count, then per costume 52 bytes: char name[32], u32 model,
 *     char textures[16] (four 4-character numbers padded with 'X', e.g. "XX45")
 * The numbers name textures in ANM/Textures/CrowdTex.xmf, whose TXMF entries
 * carry the same 4-character names.
 */
#include "xbd.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define SEP "\\"
#else
#define SEP "/"
#endif

/* ---- reading ---- */

typedef struct { uint8_t *d; size_t n; } blob;

static blob read_file(const char *dir, const char *rel)
{
    blob b = { NULL, 0 };
    char p[1024], fixed[64];
    size_t i;
    FILE *f;
    long n;
    snprintf(fixed, sizeof fixed, "%s", rel);
    for (i = 0; fixed[i]; i++) if (fixed[i] == '/') fixed[i] = SEP[0];
    snprintf(p, sizeof p, "%s" SEP "%s", dir, fixed);
    if (!(f = fopen(p, "rb"))) return b;
    if (fseek(f, 0, SEEK_END) == 0 && (n = ftell(f)) > 0 && fseek(f, 0, SEEK_SET) == 0 && (b.d = malloc((size_t)n))) {
        b.n = fread(b.d, 1, (size_t)n, f);
        if (b.n != (size_t)n) { free(b.d); b.d = NULL; b.n = 0; }
    }
    fclose(f);
    return b;
}

static uint32_t rd32(const blob *b, size_t o) { return o + 4 <= b->n ? (uint32_t)b->d[o] | b->d[o + 1] << 8 | b->d[o + 2] << 16 | (uint32_t)b->d[o + 3] << 24 : 0; }
static uint16_t rd16(const blob *b, size_t o) { return o + 2 <= b->n ? (uint16_t)(b->d[o] | b->d[o + 1] << 8) : 0; }
static float rdf(const blob *b, size_t o) { uint32_t u = rd32(b, o); float f; memcpy(&f, &u, 4); return f; }

/* where the five chunks start (at their tags); 0 if this isn't an XMF1 file */
typedef struct { size_t I, O, R, T, F; uint32_t nO, nR, nT; } xmf;

static int xmf_open(const blob *b, xmf *x)
{
    size_t o = 0x28, sz[5];
    int i;
    if (b->n < 0x28 || memcmp(b->d, "XMF1", 4)) return 0;
    for (i = 0; i < 5; i++) sz[i] = rd32(b, 20 + 4 * i);
    x->nO = rd32(b, 8); x->nR = rd32(b, 12); x->nT = rd32(b, 16);
    x->I = o; o += sz[0];
    x->O = o; o += sz[1];
    x->R = o; o += sz[2];
    x->T = o; o += sz[3];
    x->F = o; o += sz[4];
    return o <= b->n && !memcmp(b->d + x->O, "OXMF", 4) && !memcmp(b->d + x->F, "FXMF", 4);
}

/* ---- textures ---- */

typedef struct { int w, h; uint32_t *px; } picture;    /* RGBA bytes in memory order */

static uint32_t rgba(unsigned r, unsigned g, unsigned b, unsigned a) { uint32_t v; uint8_t c[4] = { (uint8_t)r, (uint8_t)g, (uint8_t)b, (uint8_t)a }; memcpy(&v, c, 4); return v; }

/* the NV2A's swizzled address of texel (x, y): the bits of x and y interleaved */
static uint32_t swizzle(uint32_t x, uint32_t y, uint32_t w, uint32_t h)
{
    uint32_t o = 0, m;
    int bit = 0;
    for (m = 1; m < w || m < h; m <<= 1) {
        if (m < w) { if (x & m) o |= 1u << bit; bit++; }
        if (m < h) { if (y & m) o |= 1u << bit; bit++; }
    }
    return o;
}

static void rgb565(uint16_t c, unsigned *r, unsigned *g, unsigned *b)
{
    *r = (c >> 11 & 31) * 255 / 31; *g = (c >> 5 & 63) * 255 / 63; *b = (c & 31) * 255 / 31;
}

/* decodes TXMF entry `e` (offset from the TXMF tag) of b; 0 if it can't */
static int texture_decode(const blob *b, const xmf *x, uint32_t e, picture *out)
{
    uint32_t rec = (uint32_t)x->T + rd32(b, x->T + e + 4), pal = rd32(b, x->T + e + 8);
    uint32_t fmt = rd32(b, rec + 12), data = (uint32_t)x->F + rd32(b, rec + 4);
    int kind = fmt >> 8 & 0xFF, w = 1 << (fmt >> 20 & 15), h = 1 << (fmt >> 24 & 15), X, Y;
    out->w = w; out->h = h;
    if (w > 2048 || h > 2048 || !(out->px = malloc((size_t)w * h * 4))) return 0;
    if (kind == 0x0B && pal != 0xFFFFFFFFu) {                         /* 8-bit, palettised, swizzled */
        uint32_t pd = (uint32_t)x->F + rd32(b, x->T + pal + 4);
        if (data + (size_t)w * h > b->n || pd + 1024 > b->n) goto fail;
        for (Y = 0; Y < h; Y++)
            for (X = 0; X < w; X++) {
                const uint8_t *c = b->d + pd + 4 * b->d[data + swizzle((uint32_t)X, (uint32_t)Y, (uint32_t)w, (uint32_t)h)];
                out->px[Y * w + X] = rgba(c[2], c[1], c[0], c[3]);
            }
        return 1;
    }
    if (kind == 0x0C) {                                                 /* DXT1, linear blocks */
        if (data + (size_t)(w / 4) * (h / 4) * 8 > b->n || w < 4 || h < 4) goto fail;
        for (Y = 0; Y < h; Y += 4)
            for (X = 0; X < w; X += 4) {
                size_t blk = data + ((size_t)(Y / 4) * (w / 4) + X / 4) * 8;
                uint16_t c0 = rd16(b, blk), c1 = rd16(b, blk + 2);
                uint32_t bits = rd32(b, blk + 4), pal4[4];
                unsigned r0, g0, b0, r1, g1, b1, i;
                rgb565(c0, &r0, &g0, &b0); rgb565(c1, &r1, &g1, &b1);
                pal4[0] = rgba(r0, g0, b0, 255); pal4[1] = rgba(r1, g1, b1, 255);
                if (c0 > c1) {
                    pal4[2] = rgba((2 * r0 + r1) / 3, (2 * g0 + g1) / 3, (2 * b0 + b1) / 3, 255);
                    pal4[3] = rgba((r0 + 2 * r1) / 3, (g0 + 2 * g1) / 3, (b0 + 2 * b1) / 3, 255);
                } else {
                    pal4[2] = rgba((r0 + r1) / 2, (g0 + g1) / 2, (b0 + b1) / 2, 255);
                    pal4[3] = rgba(0, 0, 0, 0);
                }
                for (i = 0; i < 16; i++) out->px[(Y + i / 4) * w + X + i % 4] = pal4[bits >> (2 * i) & 3];
            }
        return 1;
    }
fail:
    free(out->px); out->px = NULL;
    return 0;
}

/* ---- costumes ---- */

enum { COS_SIZE = 52 };
static const char *const k_crowd_files[5] = { NULL, "ANM/Male/Male.XBD", NULL, "ANM/Dog/Dog.XBD", "ANM/BigType/BigType.XBD" };

typedef struct { int file, object; int tex[4]; char name[33]; } costume;

static int costume_get(const blob *c, int i, costume *out)
{
    size_t nm = rd16(c, 0), base = 2 + 4 * nm, nc = rd16(c, base), r = base + 2 + (size_t)i * COS_SIZE;
    uint32_t model;
    int k;
    if ((size_t)i >= nc || r + COS_SIZE > c->n) return 0;
    memcpy(out->name, c->d + r, 32); out->name[32] = 0;
    model = rd32(c, r + 32);
    for (k = 0; k < 4; k++) {
        char num[5];
        int j, v = 0;
        memcpy(num, c->d + r + 36 + 4 * k, 4); num[4] = 0;
        for (j = 0; j < 4; j++) if (num[j] >= '0' && num[j] <= '9') v = v * 10 + num[j] - '0';
        out->tex[k] = v;
    }
    if (model >= nm) return 0;
    out->file = c->d[2 + 4 * model];
    out->object = c->d[2 + 4 * model + 1];                  /* LOD 0: the most detailed */
    return out->file > 0 && out->file < 5 && k_crowd_files[out->file];
}

/* What the list calls each costume. The costume table's own names are the
 * developers' shorthand, some of them crude ("Babe", "Slob") or racial
 * ("BlackVillager"); they are not shown. Where the game or its guides name a
 * character or enemy type (Trisha Pettywood, the Deadite Guardian, Slavelord
 * and Warrior, the sabre-toothed tigers) that name is used; everyone else is
 * described by role or by what they wear. "Dead..." costumes are the same
 * people as deadites. Costumes not listed here fall back to a spaced-out
 * version of the raw name. */
static const struct { const char *raw, *label; } k_costume_labels[] = {
    { "Eldridge", "Professor Eldridge" },
    { "EldridgeBoss", "Eldridge, scrambled textures" },   /* his textures on a body they don't fit */
    { "Trisha", "Trisha Pettywood" },
    { "CopSgt", "Police sergeant" },
    { "Cop", "Police officer" },
    { "DeadCop", "Deadite police officer" },
    { "DeadCopLevel1", "Deadite police officer, downtown" },
    { "Necromancer", "Necromancer" },
    { "Priest", "Priest" },
    { "Preacher", "Preacher" },
    { "Dog1", "Dog" },
    { "Dog2", "Hell hound" },
    { "FriendlyDog", "Dog" },
    { "Sabretooth", "Sabre-toothed tiger" },
    { "Guardian1", "Deadite Guardian" },
    { "ArmouredGuardian", "Deadite Guardian, armoured" },
    { "Elite", "Deadite Warrior" },
    { "EliteUnarmoured", "Deadite Warrior, unarmoured" },
    { "Slavemaster", "Deadite Slavelord" },
    { "SlavemasterArmoured", "Deadite Slavelord, armoured" },
    { "GenericDeadite", "Deadite 1" },
    { "GenericDeadite2", "Deadite 2" },
    { "GenericDeadite3", "Deadite 3" },
    { "DeaditeSkeleton", "Deadite skeleton" },
    { "UnionSoldier", "Union soldier" },
    { "DeadUnionSoldier", "Deadite Union soldier" },
    { "UnionCommander", "Union commander" },
    { "ConfederateSoldier", "Confederate soldier" },
    { "DeadConfederateSoldier", "Deadite Confederate soldier" },
    { "ConfedCommander", "Confederate commander" },
    { "Slob", "Shirtless man" },
    { "DeadSlob", "Deadite shirtless man" },
    { "FatStudent", "Student in green shirt" },
    { "DeadFatStudent", "Deadite student in green shirt" },
    { "ThinStudent", "Student in red top" },
    { "DeadThinStudent", "Deadite student in red top" },
    { "LeatherJacket", "Man in leather jacket" },
    { "DeadLeatherJacket", "Deadite in leather jacket" },
    { "Biker", "Biker" },
    { "DeadBiker", "Deadite biker" },
    { "Banker", "Banker" },
    { "DeadBanker", "Deadite banker" },
    { "Professor", "Professor" },
    { "DeadProfessor", "Deadite professor" },
    { "Mechanic", "Mechanic" },
    { "DeadMechanic", "Deadite mechanic" },
    { "Cheerleader", "Cheerleader" },
    { "DeadCheerleader", "Deadite cheerleader" },
    { "Babe", "Woman in striped top" },
    { "DeadBabe", "Deadite woman in striped top" },
    { "Hooker", "Woman in red" },
    { "DeadHooker", "Deadite woman in red" },
    { "Jogger", "Jogger" },
    { "DeadJogger", "Deadite jogger" },
    { "FatLady", "Woman in yellow top" },
    { "DeadFatLady", "Deadite woman in yellow top" },
    { "Businesswoman", "Businesswoman" },
    { "DeadBusinesswoman", "Deadite businesswoman" },
    { "Teacher", "Teacher" },
    { "DeadTeacher", "Deadite teacher" },
    { "Blacksmith", "Blacksmith" },
    { "Mayor", "Mayor" },
    { "BlackVillager", "Colonial villager 1" },
    { "BlackVillager2", "Colonial villager 2" },
    { "DeadBlackVillager", "Deadite colonial villager 1" },
    { "DeadBlackVillager2", "Deadite colonial villager 2" },
    { "RichBlackMan", "Colonial gentleman" },
    { "DeadRichBlackMan", "Deadite colonial gentleman" },
    { "Merchant", "Merchant" },
    { "DeadMerchant", "Deadite merchant" },
    { "Publican", "Publican" },
    { "DeadPublican", "Deadite publican" },
    { "Cobbler", "Cobbler" },
    { "DeadCobbler", "Deadite cobbler" },
    { "Farmer", "Farmer" },
    { "DeadFarmer", "Deadite farmer" },
};

static void costume_label(const char *raw, char *out, size_t n)
{
    size_t i, o = 0;
    for (i = 0; i < sizeof k_costume_labels / sizeof *k_costume_labels; i++)
        if (!strcmp(raw, k_costume_labels[i].raw)) { snprintf(out, n, "%s", k_costume_labels[i].label); return; }
    if (!strncmp(raw, "Dead", 4) && raw[4] >= 'A' && raw[4] <= 'Z') {    /* "DeadX" -> "Deadite x" */
        snprintf(out, n, "Deadite "); o = 8; raw += 4;
    }
    for (i = 0; raw[i] && o + 2 < n; i++) {                              /* "CamelCase2" -> "Camel case 2" */
        char ch = raw[i];
        int up = ch >= 'A' && ch <= 'Z', dig = ch >= '0' && ch <= '9';
        int first = i == 0 && o == 0;                                      /* keep the first capital */
        if (!first && (up || (dig && !(i && raw[i - 1] >= '0' && raw[i - 1] <= '9')))) out[o++] = ' ';
        out[o++] = (char)(up && !first ? ch - 'A' + 'a' : ch);
    }
    out[o] = 0;
}

/* ---- the list ---- */

/* the files with their own textures, named by what they are in the game
   (EldBoss.XBD is left out: it holds the same 1546-triangle Eldridge as Male
   object 79 and no textures of its own, likely kept apart for the boss
   fight's own animations.) */
static const struct { const char *file, *label; int object; } k_own[] = {
    { "ANM/ASH.XBD", "Ash", 0 },
    { "ANM/BOSS1.XBD", "Nathaniel Payne (boss)", 0 },                 /* the museum, level 3 */
    { "ANM/BOSS2.XBD", "Eldridge, demon form (boss)", 0 },            /* Civil War Dearborn, level 5 */
    { "ANM/Boss3.XBD", "Trisha, Deadite Queen (boss)", -1 },           /* Evil Dearborn, level 6; two meshes, one character */
};

static int file_exists(const char *dir, const char *rel)
{
    char p[1024], fixed[64];
    size_t i;
    FILE *f;
    snprintf(fixed, sizeof fixed, "%s", rel);
    for (i = 0; fixed[i]; i++) if (fixed[i] == '/') fixed[i] = SEP[0];
    snprintf(p, sizeof p, "%s" SEP "%s", dir, fixed);
    if (!(f = fopen(p, "rb"))) return 0;
    fclose(f);
    return 1;
}

int xbd_scan(const char *dir, xbd_entry *out, int max)
{
    int n = 0, i, j;
    size_t k;
    blob c = read_file(dir, "ANM/Costumes.cos");
    for (k = 0; k < sizeof k_own / sizeof *k_own && n < max; k++) {
        if (!file_exists(dir, k_own[k].file)) continue;
        snprintf(out[n].label, sizeof out[n].label, "%s", k_own[k].label);
        snprintf(out[n].file, sizeof out[n].file, "%s", k_own[k].file);
        out[n].object = k_own[k].object; out[n].costume = -1;
        n++;
    }
    for (i = 0; c.d && n < max; i++) {
        costume cs, prev;
        int dup = 0;
        if (2 + 4 * (size_t)rd16(&c, 0) + 2 > c.n || i >= rd16(&c, 2 + 4 * (size_t)rd16(&c, 0))) break;
        if (!costume_get(&c, i, &cs) || !file_exists(dir, k_crowd_files[cs.file])) continue;
        for (j = 0; j < i && !dup; j++)       /* the same body in the same clothes, under another name */
            if (costume_get(&c, j, &prev) && prev.file == cs.file && prev.object == cs.object && !memcmp(prev.tex, cs.tex, sizeof cs.tex)) dup = 1;
        if (dup) continue;
        costume_label(cs.name, out[n].label, sizeof out[n].label);
        snprintf(out[n].file, sizeof out[n].file, "%s", k_crowd_files[cs.file]);
        out[n].object = cs.object; out[n].costume = i;
        n++;
    }
    free(c.d);
    return n;
}

/* ---- loading one model ---- */

typedef struct { const blob *b; const xmf *x; uint32_t entry; } texref;   /* a TXMF entry in some file */

static int tex_find(texref *list, int *n, texref t)
{
    int i;
    for (i = 0; i < *n; i++) if (list[i].b == t.b && list[i].entry == t.entry) return i;
    if (*n >= XBD_TILES) return 0xFF;
    list[*n] = t;
    return (*n)++;
}

/* the TXMF entry of CrowdTex named like texture number `num` ("XX45" for 45) */
static int crowd_entry(const blob *ct, const xmf *cx, int num, uint32_t *entry)
{
    uint32_t i;
    for (i = 0; i < cx->nT; i++) {
        size_t e = cx->T + 4 + 16 * (size_t)i;
        int j, v = 0;
        if (e + 16 > ct->n) break;
        for (j = 0; j < 4; j++) { char ch = (char)ct->d[e + 12 + j]; if (ch >= '0' && ch <= '9') v = v * 10 + ch - '0'; }
        if (v == num) { *entry = (uint32_t)(e - cx->T); return 1; }
    }
    return 0;
}

/* packs the pictures into one atlas, each with a 2-texel border copied from its edges */
static void build_atlas(xbd_model *m, picture *pics, int n)
{
    enum { PAD = 2 };
    int cw = 1, ch = 1, cols, rows, i, x, y;
    for (i = 0; i < n; i++) { if (pics[i].w > cw) cw = pics[i].w; if (pics[i].h > ch) ch = pics[i].h; }
    cw += 2 * PAD; ch += 2 * PAD;
    cols = (int)ceil(sqrt((double)n)); rows = (n + cols - 1) / cols;
    m->aw = cols * cw; m->ah = rows * ch;
    if (!(m->atlas = calloc((size_t)m->aw * m->ah, 4))) return;
    for (i = 0; i < n; i++) {
        int ox = i % cols * cw + PAD, oy = i / cols * ch + PAD, w = pics[i].w, h = pics[i].h;
        if (!pics[i].px) continue;
        for (y = -PAD; y < h + PAD; y++)
            for (x = -PAD; x < w + PAD; x++) {
                int sx = x < 0 ? 0 : x >= w ? w - 1 : x, sy = y < 0 ? 0 : y >= h ? h - 1 : y;
                m->atlas[(size_t)(oy + y) * m->aw + ox + x] = pics[i].px[sy * w + sx];
            }
        m->tile_rect[i][0] = (float)ox / m->aw; m->tile_rect[i][1] = (float)oy / m->ah;
        m->tile_rect[i][2] = (float)w / m->aw; m->tile_rect[i][3] = (float)h / m->ah;
    }
}

xbd_model *xbd_load(const char *dir, const xbd_entry *e)
{
    blob b = read_file(dir, e->file), ct = { NULL, 0 }, cos = { NULL, 0 };
    xmf x, cx;
    costume cs;
    xbd_model *m = NULL;
    texref used[XBD_TILES];
    picture pics[XBD_TILES];
    int nused = 0, i, have_crowd = 0;
    size_t cap = 0;
    uint32_t o, o_first, o_last;
    float lo[3] = { 1e30f, 1e30f, 1e30f }, hi[3] = { -1e30f, -1e30f, -1e30f };

    memset(pics, 0, sizeof pics);
    if (!b.d || !xmf_open(&b, &x) || (e->object >= 0 && (uint32_t)e->object >= x.nO)) goto done;
    o_first = e->object >= 0 ? (uint32_t)e->object : 0;
    o_last = e->object >= 0 ? (uint32_t)e->object : x.nO - 1;
    if (e->costume >= 0) {
        cos = read_file(dir, "ANM/Costumes.cos");
        ct = read_file(dir, "ANM/Textures/CrowdTex.xmf");
        have_crowd = cos.d && ct.d && xmf_open(&ct, &cx) && costume_get(&cos, e->costume, &cs);
    }
    if (!(m = calloc(1, sizeof *m))) goto done;

    for (o = o_first; o <= o_last; o++) {
    size_t ob = x.O + 4 + (size_t)o * 0x4C;
    uint32_t g, ng, vr, vbuf, vstart, ib;
    for (i = 0; i < 3; i++) {
        float l = rdf(&b, ob + 0x24 + 4 * i), h = rdf(&b, ob + 0x30 + 4 * i);
        if (l < lo[i]) lo[i] = l;
        if (h > hi[i]) hi[i] = h;
    }
    ng = rd16(&b, ob + 4);
    ib = (uint32_t)x.O + rd32(&b, x.O + rd32(&b, ob + 8) + 4);           /* the object's u16 indices */
    vr = (uint32_t)x.O + rd32(&b, ob + 16);
    vbuf = (uint32_t)x.F + rd32(&b, x.O + rd32(&b, vr + 4) + 4);
    vstart = rd32(&b, vr + 8);

    for (g = 0; g < ng; g++) {
        size_t gr = x.O + rd32(&b, ob) + (size_t)g * 0x4C, mat;
        uint32_t nv = rd32(&b, gr + 4), ni = rd32(&b, gr + 8), first = rd32(&b, gr + 16), vbase = rd32(&b, gr + 68), t;
        int tile = 0xFF;
        mat = x.R + rd32(&b, gr + 24);
        if (mat + 0x50 <= b.n) {                          /* which texture: the file's own, or the costume's */
            uint32_t te = rd32(&b, mat + 8), slot = rd32(&b, mat + 56) & 0xFFFF;
            texref tr;
            if (te != 0xFFFFFFFFu && x.T + (size_t)te + 16 <= b.n) { tr.b = &b; tr.x = &x; tr.entry = te; tile = tex_find(used, &nused, tr); }
            else if (have_crowd && slot >= 1 && slot <= 4 && crowd_entry(&ct, &cx, cs.tex[slot - 1], &tr.entry)) { tr.b = &ct; tr.x = &cx; tile = tex_find(used, &nused, tr); }
        }
        for (t = 0; t + 2 < ni; t++) {
            uint32_t k[3], c;
            for (c = 0; c < 3; c++) k[c] = rd16(&b, ib + 2 * ((size_t)first + t + c));
            if (k[0] == k[1] || k[1] == k[2] || k[0] == k[2]) continue;          /* stitching */
            if (k[0] - vstart >= nv || k[1] - vstart >= nv || k[2] - vstart >= nv) continue;   /* (unsigned: below vstart fails too) */
            if ((size_t)m->ntri >= cap) {
                cap = cap ? cap * 2 : 1024;
                m->v = realloc(m->v, cap * 3 * sizeof *m->v);
                m->tile = realloc(m->tile, cap);
                if (!m->v || !m->tile) { xbd_free(m); m = NULL; goto done; }
            }
            for (c = 0; c < 3; c++) {
                size_t p = vbuf + ((size_t)vbase + k[t & 1 ? 2 - c : c]) * 44;   /* odd strip triangles turn the other way */
                xbd_vert *v = &m->v[(size_t)m->ntri * 3 + c];
                int a;
                if (p + 44 > b.n) { memset(v, 0, sizeof *v); continue; }
                for (a = 0; a < 3; a++) { v->p[a] = rdf(&b, p + 4 * a); v->n[a] = rdf(&b, p + 24 + 4 * a); }
                v->uv[0] = rdf(&b, p + 36); v->uv[1] = rdf(&b, p + 40);
            }
            m->tile[m->ntri++] = (uint8_t)tile;
        }
    }
    }
    for (i = 0; i < 3; i++) m->center[i] = (lo[i] + hi[i]) / 2;
    m->radius = 0;
    for (i = 0; i < m->ntri * 3; i++) {
        float dx = m->v[i].p[0] - m->center[0], dy = m->v[i].p[1] - m->center[1], dz = m->v[i].p[2] - m->center[2];
        float r = sqrtf(dx * dx + dy * dy + dz * dz);
        if (r > m->radius) m->radius = r;
    }
    if (m->radius <= 0) m->radius = 1;
    for (i = 0; i < nused; i++) texture_decode(used[i].b, used[i].x, used[i].entry, &pics[i]);
    if (nused) build_atlas(m, pics, nused);

done:
    for (i = 0; i < nused; i++) free(pics[i].px);
    free(b.d); free(ct.d); free(cos.d);
    return m;
}

void xbd_free(xbd_model *m)
{
    if (!m) return;
    free(m->v); free(m->tile); free(m->atlas);
    free(m);
}
