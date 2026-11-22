/*
 * Evil Dead: A Fistful of Boomstick -- Direct3D 11 render back end.
 * Unofficial recompilation (c) 2026 Killers' Heaven.
 *
 * The pushbuffer executor (xboxrecomp nv2a_pb_exec.c) decodes what the game
 * asks the NV2A to draw and runs its vertex programs on the CPU. Without a
 * back end it also rasterises, textures and runs the register combiners on
 * the CPU, which is where all the frame time went (about 2 fps in movies).
 * This back end takes the draw_ex batches -- surface-space vertices with both
 * colours, fog and four texture coordinates -- and does the rest on the GPU:
 *
 *   - texture stages by their SHADER_STAGE_PROGRAM modes and the register
 *     combiners in one pixel shader (a port of nv2a_combiner.c's rules,
 *     themselves from xemu's psh.c), alpha test by discard;
 *   - blending, depth, stencil and colour masks as D3D11 state;
 *   - one render target per colour surface address, scaled by the render
 *     resolution setting, so a surface the game later samples as a texture
 *     (render-to-texture) is read from the GPU copy;
 *   - a texture cache keyed by address and format, re-hashed once a frame;
 *   - its own window (own thread), letterboxed, borderless fullscreen,
 *     keyboard forwarded to the toolkit's keyboard pad.
 *
 * Settings come from the environment (main.c fills them from settings.ini):
 *   FOB_RENDER_SCALE  1..8   internal resolution as a multiple of 640x480
 *   FOB_WINDOW        WxH    window client size
 *   FOB_FULLSCREEN    0/1    borderless fullscreen on the primary monitor
 *   FOB_VSYNC         0/1    present with vsync
 *   FOB_ASPECT        4:3 | 16:9 | stretch
 *   FOB_TEXFILTER     auto | linear | point | aniso
 *   FOB_HD_TEXTURES   1 (default): use textures\<hash>_<w>x<h>.png replacement pictures
 *   FOB_CULL          0/1    back-face culling (the CPU rasteriser draws both)
 */
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>
#include <d3dcompiler.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#include <unordered_map>
#include <vector>
#include <atomic>
#include <mutex>

extern "C" {
#include "kernel/nv2a_backend.h"

#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_ONLY_PNG
#include "../third_party/stb_image.h"
void *xbox_GetMemoryOffset(void);
void xbox_InputKeySet(int vk, int down);
void xbox_InputKeysClear(void);
int  xbox_InputWin32SideVk(int vk, uint32_t lparam);
}

#define SAFE_RELEASE(p) do { if (p) { (p)->Release(); (p) = nullptr; } } while (0)

/* ---- settings ------------------------------------------------------------ */

static int env_int(const char *n, int def)
{
    const char *v = getenv(n);
    return (v && *v) ? atoi(v) : def;
}

static struct {
    int scale, win_w, win_h, fullscreen, vsync, cull;
    int aspect;      /* 0 4:3, 1 16:9, 2 stretch */
    int texfilter;   /* 0 auto, 1 linear, 2 point, 3 aniso */
    int hd;          /* load replacement pictures from the textures folder */
} g_cfg;

static void load_settings(void)
{
    const char *v;
    g_cfg.scale = env_int("FOB_RENDER_SCALE", 2);
    if (g_cfg.scale < 1) g_cfg.scale = 1;
    if (g_cfg.scale > 8) g_cfg.scale = 8;
    g_cfg.win_w = 1280; g_cfg.win_h = 960;
    if ((v = getenv("FOB_WINDOW")) && *v) {
        int w = 0, h = 0;
        if (sscanf(v, "%dx%d", &w, &h) == 2 && w >= 320 && h >= 240) {
            g_cfg.win_w = w; g_cfg.win_h = h;
        }
    }
    g_cfg.fullscreen = env_int("FOB_FULLSCREEN", 0);
    g_cfg.vsync = env_int("FOB_VSYNC", 0);
    g_cfg.cull = env_int("FOB_CULL", 0);
    g_cfg.aspect = 0;
    if ((v = getenv("FOB_ASPECT"))) {
        if (!strcmp(v, "16:9")) g_cfg.aspect = 1;
        else if (!strcmp(v, "stretch")) g_cfg.aspect = 2;
    }
    g_cfg.texfilter = 0;
    if ((v = getenv("FOB_TEXFILTER"))) {
        if (!strcmp(v, "linear")) g_cfg.texfilter = 1;
        else if (!strcmp(v, "point")) g_cfg.texfilter = 2;
        else if (!strcmp(v, "aniso")) g_cfg.texfilter = 3;
    }
    g_cfg.hd = env_int("FOB_HD_TEXTURES", 1);
}

/* ---- window (own thread) --------------------------------------------------- */

static HWND g_hwnd;
static HANDLE g_window_ready;
static std::atomic<int> g_resize_pending{0};
static std::atomic<int> g_client_w{0}, g_client_h{0};
static RECT g_windowed_rect;
static int g_is_fullscreen;

static void apply_fullscreen(HWND h, int on)
{
    if (on) {
        MONITORINFO mi = { sizeof mi };
        GetWindowRect(h, &g_windowed_rect);
        GetMonitorInfoA(MonitorFromWindow(h, MONITOR_DEFAULTTOPRIMARY), &mi);
        SetWindowLongA(h, GWL_STYLE, WS_POPUP | WS_VISIBLE);
        SetWindowPos(h, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top,
                     mi.rcMonitor.right - mi.rcMonitor.left,
                     mi.rcMonitor.bottom - mi.rcMonitor.top,
                     SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    } else {
        SetWindowLongA(h, GWL_STYLE, WS_OVERLAPPEDWINDOW | WS_VISIBLE);
        SetWindowPos(h, HWND_NOTOPMOST, g_windowed_rect.left, g_windowed_rect.top,
                     g_windowed_rect.right - g_windowed_rect.left,
                     g_windowed_rect.bottom - g_windowed_rect.top,
                     SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    }
    g_is_fullscreen = on;
}

static volatile LONG g_splash_skip;

static LRESULT CALLBACK wnd_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    switch (m) {
    case WM_SIZE: {
        int cw = LOWORD(l), ch = HIWORD(l);
        if (cw > 0 && ch > 0) {
            g_client_w = cw; g_client_h = ch;
            g_resize_pending = 1;
        }
        return 0;
    }
    case WM_SYSKEYDOWN:
        if (w == VK_RETURN && (l & (1 << 29))) {          /* Alt+Enter */
            apply_fullscreen(h, !g_is_fullscreen);
            return 0;
        }
        if (w == VK_F4 && (l & (1 << 29))) {              /* Alt+F4 */
            ExitProcess(0);
            return 0;
        }
        /* fall through: Alt-held keys still drive the pad */
    case WM_KEYDOWN:
        g_splash_skip = 1;
        if (w == VK_F11) { apply_fullscreen(h, !g_is_fullscreen); return 0; }
        {
            int side = xbox_InputWin32SideVk((int)w, (uint32_t)l);
            xbox_InputKeySet((int)w, 1);
            if (side) xbox_InputKeySet(side, 1);
        }
        return 0;
    case WM_SYSKEYUP:
    case WM_KEYUP: {
        int side = xbox_InputWin32SideVk((int)w, (uint32_t)l);
        xbox_InputKeySet((int)w, 0);
        if (side) xbox_InputKeySet(side, 0);
        return 0;
    }
    case WM_KILLFOCUS:
        xbox_InputKeysClear();
        return 0;
    case WM_CLOSE:
        ExitProcess(0);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    }
    return DefWindowProcA(h, m, w, l);
}

static DWORD WINAPI window_thread(LPVOID)
{
    WNDCLASSA wc;
    RECT r = { 0, 0, g_cfg.win_w, g_cfg.win_h };
    MSG msg;

    memset(&wc, 0, sizeof wc);
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = GetModuleHandleA(NULL);
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hIcon = LoadIcon(GetModuleHandleA(NULL), MAKEINTRESOURCE(1));
    wc.lpszClassName = "FistfulOfBoomstick";
    RegisterClassA(&wc);
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    g_hwnd = CreateWindowExA(0, wc.lpszClassName,
                             "Evil Dead: A Fistful of Boomstick  -  Killers' Heaven Recomp",
                             WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                             r.right - r.left, r.bottom - r.top,
                             NULL, NULL, wc.hInstance, NULL);
    ShowWindow(g_hwnd, SW_SHOW);
    GetWindowRect(g_hwnd, &g_windowed_rect);
    if (g_cfg.fullscreen)
        apply_fullscreen(g_hwnd, 1);
    {
        RECT cr;
        GetClientRect(g_hwnd, &cr);
        g_client_w = cr.right; g_client_h = cr.bottom;
    }
    SetEvent(g_window_ready);
    while (GetMessageA(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
    return 0;
}

/* ---- device ---------------------------------------------------------------- */

static ID3D11Device *g_dev;
static ID3D11DeviceContext *g_ctx;
static IDXGISwapChain *g_swap;
static ID3D11RenderTargetView *g_bb_rtv;
static int g_bb_w, g_bb_h;
static int g_failed;

static ID3D11VertexShader *g_vs, *g_blit_vs;
static ID3D11PixelShader *g_ps, *g_blit_ps;
static ID3D11InputLayout *g_layout;
static ID3D11Buffer *g_vb, *g_cb_ps, *g_cb_vs;
static UINT g_vb_size = 4u << 20 /* vertices */, g_vb_pos;
static ID3D11SamplerState *g_blit_sampler;
static ID3D11RasterizerState *g_rs_scissor;
static ID3D11Texture2D *g_white_tex;
static ID3D11ShaderResourceView *g_white_srv;
static uint32_t g_frame = 1;

/* stats, printed every few seconds */
static struct { uint32_t draws, tris, uploads, rt_samples, clears; } g_st;
static DWORD g_st_t0;

static const char *k_shader_src = R"HLSL(
cbuffer VSCB : register(b0) {
    float4 vp;          /* 2/W, 2/H, 1/zmax, 0 */
};
struct VSIn {
    float4 pos : POSITION;
    float4 d0 : COLOR0;
    float4 d1 : COLOR1;
    float4 fog : FOG;
    float4 t0 : TEXCOORD0;
    float4 t1 : TEXCOORD1;
    float4 t2 : TEXCOORD2;
    float4 t3 : TEXCOORD3;
};
struct PSIn {
    float4 pos : SV_Position;
    float4 d0 : COLOR0;
    float4 d1 : COLOR1;
    float  fog : FOG;
    float4 t0 : TEXCOORD0;
    float4 t1 : TEXCOORD1;
    float4 t2 : TEXCOORD2;
    float4 t3 : TEXCOORD3;
};
PSIn vs_main(VSIn i) {
    PSIn o;
    float w = i.pos.w;
    float x = i.pos.x * vp.x - 1.0;
    float y = 1.0 - i.pos.y * vp.y;
    float z = i.pos.z * vp.z;
    if (vp.w > 0.5) z = saturate(z);      /* FOB_DEPTH_CLIP=0: clamp instead of clip */
    o.pos = float4(x * w, y * w, z * w, w);
    o.d0 = i.d0; o.d1 = i.d1; o.fog = i.fog.x;
    o.t0 = i.t0; o.t1 = i.t1; o.t2 = i.t2; o.t3 = i.t3;
    return o;
}

cbuffer PSCB : register(b0) {
    uint4  icw[2], aicw[2], ocw[2], aocw[2];
    float4 fac0[8], fac1[8];
    float4 fin_c0, fin_c1;
    uint4  m0;          /* final0, final1, control, stage_program */
    uint4  m1;          /* flags (1 rc, 2 texels), alpha test on, func, ref */
    float4 fogc;
    float4 texinfo[4];  /* width, height, divide by size (1), valid (1) */
    uint4  m2;          /* clip_plane_mode */
};
Texture2D tex0 : register(t0); Texture2D tex1 : register(t1);
Texture2D tex2 : register(t2); Texture2D tex3 : register(t3);
SamplerState smp0 : register(s0); SamplerState smp1 : register(s1);
SamplerState smp2 : register(s2); SamplerState smp3 : register(s3);

uint u8(uint4 a[2], uint i) { return a[i >> 2][i & 3]; }

/* SPEC: a shader built for one combiner set-up, its registers compiled in
 * (the loops unroll and every register index is a constant). Without it the
 * same code reads them from the constant buffer: the slow general shader,
 * used while a specialised one compiles. */
#ifdef SPEC
static const uint k_icw[8] = { SPEC_ICW }, k_ocw[8] = { SPEC_OCW };
static const uint k_aicw[8] = { SPEC_AICW }, k_aocw[8] = { SPEC_AOCW };
#define RC_ON      (SPEC_RC != 0)
#define STAGEPROG  ((uint)SPEC_SP)
#define CONTROL    ((uint)SPEC_CTL)
#define FIN0       ((uint)SPEC_F0)
#define FIN1       ((uint)SPEC_F1)
#define ATEST      (SPEC_AT != 0)
#define AFUNC      ((uint)SPEC_AF)
#define ICW(s)     k_icw[s]
#define OCW(s)     k_ocw[s]
#define AICW(s)    k_aicw[s]
#define AOCW(s)    k_aocw[s]
#define STAGE_LOOP [unroll]
#else
#define RC_ON      ((m1.x & 1) != 0)
#define STAGEPROG  (m0.w)
#define CONTROL    (m0.z)
#define FIN0       (m0.x)
#define FIN1       (m0.y)
#define ATEST      (m1.y != 0)
#define AFUNC      (m1.z)
#define ICW(s)     u8(icw, s)
#define OCW(s)     u8(ocw, s)
#define AICW(s)    u8(aicw, s)
#define AOCW(s)    u8(aocw, s)
#define STAGE_LOOP [loop]
#endif

float4 tsample(uint st, float2 uv) {
    if (texinfo[st].w < 0.5) return float4(1, 1, 1, 1);
    if (texinfo[st].z > 0.5) uv /= texinfo[st].xy;
    if (st == 0) return tex0.Sample(smp0, uv);
    if (st == 1) return tex1.Sample(smp1, uv);
    if (st == 2) return tex2.Sample(smp2, uv);
    return tex3.Sample(smp3, uv);
}

/* What texture stage st contributes, by its SHADER_STAGE_PROGRAM mode. */
float4 stage_fetch(uint st, float4 c) {
    uint mode = (STAGEPROG >> (st * 5)) & 31;
    float q = c.w != 0.0 ? c.w : 1.0;
    if (mode == 0) return float4(0, 0, 0, 1);
    if (mode == 1 || mode == 2 || mode == 3) return tsample(st, c.xy / q);
    if (mode == 4) return saturate(c);
    if (mode == 5) {
        [unroll] for (uint j = 0; j < 4; j++) {
            uint ge = (m2.x >> (st * 4 + j)) & 1;
            if (ge != 0 ? c[j] >= 0.0 : c[j] < 0.0) discard;
        }
        return float4(0, 0, 0, 0);
    }
    return float4(0, 0, 0, 0);
}

float map_in(float x, uint b) {
    float p = max(x, 0.0);
    switch ((b >> 5) & 7) {
    case 0: return p;
    case 1: return 1.0 - saturate(x);
    case 2: return 2.0 * p - 1.0;
    case 3: return -2.0 * p + 1.0;
    case 4: return p - 0.5;
    case 5: return -p + 0.5;
    case 6: return x;
    default: return -x;
    }
}
float map_out(float x, uint m) {
    if (m == 0x08) return x - 0.5;
    if (m == 0x10) return x * 2.0;
    if (m == 0x18) return (x - 0.5) * 2.0;
    if (m == 0x20) return x * 4.0;
    if (m == 0x30) return x * 0.5;
    return x;
}
float3 read_rgb(float4 R[16], uint b) {
    float4 r = R[b & 15];
    float3 v = (b & 0x10) ? r.aaa : r.rgb;
    return float3(map_in(v.x, b), map_in(v.y, b), map_in(v.z, b));
}
float read_a(float4 R[16], uint b) {
    float4 r = R[b & 15];
    return map_in((b & 0x10) ? r.a : r.b, b);
}

bool alpha_pass(float a) {
    int v = (int)(a * 255.0 + 0.5), r = (int)(m1.w & 0xFF);
    switch (AFUNC) {
    case 0x200: return false;
    case 0x201: return v <  r;
    case 0x202: return v == r;
    case 0x203: return v <= r;
    case 0x204: return v >  r;
    case 0x205: return v != r;
    case 0x206: return v >= r;
    default:    return true;
    }
}

float4 ps_main(PSIn i) : SV_Target {
    float4 o;
    if (!RC_ON) {
        o = i.d0;
        if (texinfo[0].w > 0.5) {
            float q = i.t0.w != 0.0 ? i.t0.w : 1.0;
            o *= tsample(0, i.t0.xy / q);
        }
    } else {
        float4 R[16];
        float4 t[4];
        t[0] = stage_fetch(0, i.t0); t[1] = stage_fetch(1, i.t1);
        t[2] = stage_fetch(2, i.t2); t[3] = stage_fetch(3, i.t3);
        [unroll] for (uint k = 0; k < 16; k++) R[k] = float4(0, 0, 0, 0);
        R[3] = float4(fogc.rgb, i.fog);
        R[4] = i.d0; R[5] = i.d1;
        R[8] = t[0]; R[9] = t[1]; R[10] = t[2]; R[11] = t[3];
        R[12].a = (STAGEPROG & 31) != 0 ? t[0].a : 1.0;
        uint n = min(CONTROL & 0xFF, 8u), flags = CONTROL >> 8;
        STAGE_LOOP for (uint s = 0; s < n; s++) {
            uint ic = ICW(s), oc = OCW(s), aic = AICW(s), aoc = AOCW(s);
            uint fl = oc >> 12, afl = aoc >> 12;
            R[1] = fac0[(flags & 0x010) ? s : 0];
            R[2] = fac1[(flags & 0x100) ? s : 0];
            bool mux = (flags & 1) ? (R[12].a >= 0.5) : (((uint)(R[12].a * 255.0)) & 1) != 0;
            float3 A = read_rgb(R, ic >> 24), B = read_rgb(R, (ic >> 16) & 0xFF);
            float3 C = read_rgb(R, (ic >> 8) & 0xFF), D = read_rgb(R, ic & 0xFF);
            float aA = read_a(R, aic >> 24), aB = read_a(R, (aic >> 16) & 0xFF);
            float aC = read_a(R, (aic >> 8) & 0xFF), aD = read_a(R, aic & 0xFF);
            float dab = dot(A, B), dcd = dot(C, D);
            float3 pab = (fl & 2) ? dab.xxx : A * B;
            float3 pcd = (fl & 1) ? dcd.xxx : C * D;
            float3 sum = (fl & 4) ? (mux ? pcd : pab) : pab + pcd;
            uint om = fl & 0x38;
            float3 ab = clamp(float3(map_out(pab.x, om), map_out(pab.y, om), map_out(pab.z, om)), -1.0, 1.0);
            float3 cd = clamp(float3(map_out(pcd.x, om), map_out(pcd.y, om), map_out(pcd.z, om)), -1.0, 1.0);
            float3 ms = clamp(float3(map_out(sum.x, om), map_out(sum.y, om), map_out(sum.z, om)), -1.0, 1.0);
            float apab = aA * aB, apcd = aC * aD;
            float asum = (afl & 4) ? (mux ? apcd : apab) : apab + apcd;
            uint aom = afl & 0x38;
            float aab = clamp(map_out(apab, aom), -1.0, 1.0);
            float acd = clamp(map_out(apcd, aom), -1.0, 1.0);
            float ams = clamp(map_out(asum, aom), -1.0, 1.0);
            uint d;
            d = (oc >> 4) & 15; if (d) { R[d].rgb = ab; if (fl & 0x80) R[d].a = ab.z; }
            d = oc & 15;        if (d) { R[d].rgb = cd; if (fl & 0x40) R[d].a = cd.z; }
            d = (oc >> 8) & 15; if (d) { R[d].rgb = ms; }
            d = (aoc >> 4) & 15; if (d) R[d].a = aab;
            d = aoc & 15;        if (d) R[d].a = acd;
            d = (aoc >> 8) & 15; if (d) R[d].a = ams;
            R[0] = float4(0, 0, 0, 0);
        }
        if (FIN0 != 0 || FIN1 != 0) {
            uint f0 = FIN0, f1 = FIN1, ff = f1 & 0xFF;
            R[1] = fin_c0; R[2] = fin_c1;
            float3 a = (ff & 0x40) ? 1.0 - R[5].rgb : R[5].rgb;
            float3 b = (ff & 0x20) ? 1.0 - R[12].rgb : R[12].rgb;
            R[14] = float4((ff & 0x80) ? saturate(a + b) : a + b, 0.0);
            float3 E = read_rgb(R, f1 >> 24), F = read_rgb(R, (f1 >> 16) & 0xFF);
            R[15] = float4(E * F, 0.0);
            float3 A = read_rgb(R, f0 >> 24), B = read_rgb(R, (f0 >> 16) & 0xFF);
            float3 C = read_rgb(R, (f0 >> 8) & 0xFF), D = read_rgb(R, f0 & 0xFF);
            o.rgb = D + C * (1.0 - A) + B * A;
            o.a = read_a(R, (f1 >> 8) & 0xFF);
        } else {
            o = R[12];
        }
        o = saturate(o);
    }
    if (ATEST && !alpha_pass(o.a)) discard;
    return o;
}

/* Present: one big triangle sampling the finished surface. */
Texture2D src : register(t0);
SamplerState bs : register(s0);
cbuffer BCB : register(b0) { float4 uvr; };   /* u scale, v scale */
struct BOut { float4 pos : SV_Position; float2 uv : TEXCOORD0; };
BOut blit_vs(uint id : SV_VertexID) {
    BOut o;
    float2 p = float2((id << 1) & 2, id & 2);
    o.pos = float4(p * float2(2, -2) + float2(-1, 1), 0, 1);
    o.uv = p * uvr.xy;
    return o;
}
float4 blit_ps(BOut i) : SV_Target { return float4(src.Sample(bs, i.uv).rgb, 1.0); }
)HLSL";

struct GVert {
    float pos[4], d0[4], d1[4], fog[4], t[4][4];
};

struct PSConsts {
    uint32_t icw[8], aicw[8], ocw[8], aocw[8];
    float fac0[8][4], fac1[8][4];
    float fin_c0[4], fin_c1[4];
    uint32_t m0[4];
    uint32_t m1[4];
    float fogc[4];
    float texinfo[4][4];
    uint32_t m2[4];
};

static ID3DBlob *compile_with(const char *entry, const char *target, const D3D_SHADER_MACRO *defs)
{
    ID3DBlob *code = nullptr, *err = nullptr;
    HRESULT hr = D3DCompile(k_shader_src, strlen(k_shader_src), "fob_d3d11", defs,
                            nullptr, entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3,
                            0, &code, &err);
    if (FAILED(hr)) {
        fprintf(stderr, "[D3D11] shader %s failed (0x%08lX): %s\n", entry, (unsigned long)hr,
                err ? (const char *)err->GetBufferPointer() : "");
        SAFE_RELEASE(err);
        return nullptr;
    }
    SAFE_RELEASE(err);
    return code;
}
static ID3DBlob *compile(const char *entry, const char *target)
{
    return compile_with(entry, target, nullptr);
}

/* ---- timing (reported with the stats line) --------------------------------- */
static LARGE_INTEGER g_qpf;
static double g_ms_draw, g_ms_tex, g_ms_present, g_ms_gpu, g_ms_frame;
static uint32_t g_gpu_samples;
static LARGE_INTEGER g_frame_t0;
static double qpc_ms(LARGE_INTEGER a, LARGE_INTEGER b)
{
    return (double)(b.QuadPart - a.QuadPart) * 1000.0 / (double)g_qpf.QuadPart;
}
static inline LARGE_INTEGER qpc_now(void) { LARGE_INTEGER t; QueryPerformanceCounter(&t); return t; }

/* GPU time per frame: timestamp queries, read back a few frames later. */
#define GPU_Q 4
static ID3D11Query *g_q_dis[GPU_Q], *g_q_beg[GPU_Q], *g_q_end[GPU_Q];
static int g_q_live[GPU_Q], g_q_open = -1;
static void gpu_timer_begin(void)
{
    int i = (int)(g_frame % GPU_Q);
    if (!g_q_dis[i]) {
        D3D11_QUERY_DESC d = { D3D11_QUERY_TIMESTAMP_DISJOINT, 0 };
        if (FAILED(g_dev->CreateQuery(&d, &g_q_dis[i]))) return;
        d.Query = D3D11_QUERY_TIMESTAMP;
        g_dev->CreateQuery(&d, &g_q_beg[i]);
        g_dev->CreateQuery(&d, &g_q_end[i]);
    }
    if (g_q_live[i]) {               /* collect the frame that used this slot */
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj;
        UINT64 a, b;
        if (g_ctx->GetData(g_q_dis[i], &dj, sizeof dj, 0) == S_OK
            && g_ctx->GetData(g_q_beg[i], &a, sizeof a, 0) == S_OK
            && g_ctx->GetData(g_q_end[i], &b, sizeof b, 0) == S_OK && !dj.Disjoint && dj.Frequency) {
            g_ms_gpu += (double)(b - a) * 1000.0 / (double)dj.Frequency;
            g_gpu_samples++;
        }
        g_q_live[i] = 0;
    }
    g_ctx->Begin(g_q_dis[i]);
    g_ctx->End(g_q_beg[i]);
    g_q_open = i;
}
static void gpu_timer_end(void)
{
    if (g_q_open < 0) return;
    g_ctx->End(g_q_end[g_q_open]);
    g_ctx->End(g_q_dis[g_q_open]);
    g_q_live[g_q_open] = 1;
    g_q_open = -1;
}

/* FOB_DUMP_DIR=<folder>: write the presented picture as a BMP every
 * FOB_DUMP_EVERY frames (default 60), for looking at what a scene draws. */
static void dump_frame(ID3D11Texture2D *bb)
{
    static const char *dir = (const char *)-1;
    static int every;
    static ID3D11Texture2D *stage;
    static UINT sw, sh;
    D3D11_TEXTURE2D_DESC d;
    D3D11_MAPPED_SUBRESOURCE m;
    char path[512];
    FILE *f;

    if (dir == (const char *)-1) {
        dir = getenv("FOB_DUMP_DIR");
        every = env_int("FOB_DUMP_EVERY", 60);
        if (every < 1) every = 1;
    }
    if (!dir || !*dir || g_frame % (uint32_t)every) return;
    CreateDirectoryA(dir, NULL);
    bb->GetDesc(&d);
    if (!stage || sw != d.Width || sh != d.Height) {
        SAFE_RELEASE(stage);
        d.Usage = D3D11_USAGE_STAGING; d.BindFlags = 0; d.MiscFlags = 0;
        d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(g_dev->CreateTexture2D(&d, nullptr, &stage))) return;
        sw = d.Width; sh = d.Height;
    }
    g_ctx->CopyResource(stage, bb);
    if (FAILED(g_ctx->Map(stage, 0, D3D11_MAP_READ, 0, &m))) return;
    snprintf(path, sizeof path, "%s\\frame_%06u.bmp", dir, g_frame);
    if ((f = fopen(path, "wb"))) {
        uint32_t row = sw * 3, pad = (4 - row % 4) % 4, size = (row + pad) * sh;
        uint8_t hdr[54] = { 'B', 'M' };
        uint32_t v;
        v = 54 + size; memcpy(hdr + 2, &v, 4);
        v = 54; memcpy(hdr + 10, &v, 4);
        v = 40; memcpy(hdr + 14, &v, 4);
        memcpy(hdr + 18, &sw, 4); memcpy(hdr + 22, &sh, 4);
        hdr[26] = 1; hdr[28] = 24;
        memcpy(hdr + 34, &size, 4);
        fwrite(hdr, 1, 54, f);
        std::vector<uint8_t> line(row + pad);
        for (int y = (int)sh - 1; y >= 0; y--) {
            const uint8_t *src = (const uint8_t *)m.pData + (size_t)y * m.RowPitch;
            for (UINT x = 0; x < sw; x++) {      /* R8G8B8A8 -> B, G, R */
                line[x * 3 + 0] = src[x * 4 + 2];
                line[x * 3 + 1] = src[x * 4 + 1];
                line[x * 3 + 2] = src[x * 4 + 0];
            }
            fwrite(line.data(), 1, row + pad, f);
        }
        fclose(f);
    }
    g_ctx->Unmap(stage, 0);
}

static void make_backbuffer(void)
{
    ID3D11Texture2D *bb = nullptr;
    SAFE_RELEASE(g_bb_rtv);
    if (SUCCEEDED(g_swap->GetBuffer(0, __uuidof(ID3D11Texture2D), (void **)&bb))) {
        D3D11_TEXTURE2D_DESC d;
        bb->GetDesc(&d);
        g_bb_w = (int)d.Width; g_bb_h = (int)d.Height;
        g_dev->CreateRenderTargetView(bb, nullptr, &g_bb_rtv);
        bb->Release();
    }
}

static int device_init(void)
{
    DXGI_SWAP_CHAIN_DESC sd;
    D3D_FEATURE_LEVEL want[] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0 };
    D3D_FEATURE_LEVEL got;
    HRESULT hr;
    ID3DBlob *vs, *ps, *bvs, *bps;

    if (g_dev) return 1;
    if (g_failed) return 0;
    load_settings();
    g_window_ready = CreateEventA(NULL, TRUE, FALSE, NULL);
    CreateThread(NULL, 0, window_thread, NULL, 0, NULL);
    WaitForSingleObject(g_window_ready, 10000);
    if (!g_hwnd) { g_failed = 1; return 0; }

    memset(&sd, 0, sizeof sd);
    sd.BufferCount = 2;
    sd.BufferDesc.Width = (UINT)g_client_w;
    sd.BufferDesc.Height = (UINT)g_client_h;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = g_hwnd;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
    hr = D3D11CreateDeviceAndSwapChain(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, want, 3,
                                       D3D11_SDK_VERSION, &sd, &g_swap, &g_dev, &got, &g_ctx);
    if (FAILED(hr))
        hr = D3D11CreateDeviceAndSwapChain(NULL, D3D_DRIVER_TYPE_WARP, NULL, 0, want, 3,
                                           D3D11_SDK_VERSION, &sd, &g_swap, &g_dev, &got, &g_ctx);
    if (FAILED(hr)) {
        fprintf(stderr, "[D3D11] device creation failed (0x%08lX)\n", (unsigned long)hr);
        g_failed = 1;
        return 0;
    }
    {
        IDXGIFactory *f = nullptr;
        if (SUCCEEDED(g_swap->GetParent(__uuidof(IDXGIFactory), (void **)&f))) {
            f->MakeWindowAssociation(g_hwnd, DXGI_MWA_NO_ALT_ENTER);
            f->Release();
        }
    }
    make_backbuffer();

    vs = compile("vs_main", "vs_4_0"); ps = compile("ps_main", "ps_4_0");
    bvs = compile("blit_vs", "vs_4_0"); bps = compile("blit_ps", "ps_4_0");
    if (!vs || !ps || !bvs || !bps) { g_failed = 1; return 0; }
    g_dev->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &g_vs);
    g_dev->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &g_ps);
    g_dev->CreateVertexShader(bvs->GetBufferPointer(), bvs->GetBufferSize(), nullptr, &g_blit_vs);
    g_dev->CreatePixelShader(bps->GetBufferPointer(), bps->GetBufferSize(), nullptr, &g_blit_ps);
    {
        D3D11_INPUT_ELEMENT_DESC el[] = {
            { "POSITION", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0,  D3D11_INPUT_PER_VERTEX_DATA, 0 },
            { "COLOR",    0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 16, D3D11_INPUT_PER_VERTEX_DATA, 0 },
            { "COLOR",    1, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 32, D3D11_INPUT_PER_VERTEX_DATA, 0 },
            { "FOG",      0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 48, D3D11_INPUT_PER_VERTEX_DATA, 0 },
            { "TEXCOORD", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 64, D3D11_INPUT_PER_VERTEX_DATA, 0 },
            { "TEXCOORD", 1, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 80, D3D11_INPUT_PER_VERTEX_DATA, 0 },
            { "TEXCOORD", 2, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 96, D3D11_INPUT_PER_VERTEX_DATA, 0 },
            { "TEXCOORD", 3, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 112, D3D11_INPUT_PER_VERTEX_DATA, 0 },
        };
        g_dev->CreateInputLayout(el, 8, vs->GetBufferPointer(), vs->GetBufferSize(), &g_layout);
    }
    vs->Release(); ps->Release(); bvs->Release(); bps->Release();
    {
        D3D11_BUFFER_DESC bd;
        memset(&bd, 0, sizeof bd);
        bd.ByteWidth = g_vb_size * (UINT)sizeof(GVert) / 16;   /* 256K vertices, 36 MB */
        g_vb_size = bd.ByteWidth / (UINT)sizeof(GVert);
        bd.Usage = D3D11_USAGE_DYNAMIC;
        bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        g_dev->CreateBuffer(&bd, nullptr, &g_vb);
        bd.ByteWidth = (sizeof(PSConsts) + 15) & ~15u;
        bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        g_dev->CreateBuffer(&bd, nullptr, &g_cb_ps);
        bd.ByteWidth = 16;
        g_dev->CreateBuffer(&bd, nullptr, &g_cb_vs);
    }
    {
        D3D11_SAMPLER_DESC s;
        memset(&s, 0, sizeof s);
        s.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        s.AddressU = s.AddressV = s.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        s.MaxLOD = D3D11_FLOAT32_MAX;
        g_dev->CreateSamplerState(&s, &g_blit_sampler);
    }
    {
        D3D11_RASTERIZER_DESC r;
        memset(&r, 0, sizeof r);
        r.FillMode = D3D11_FILL_SOLID;
        r.CullMode = D3D11_CULL_NONE;
        r.DepthClipEnable = env_int("FOB_DEPTH_CLIP", 1) ? TRUE : FALSE;
        r.ScissorEnable = TRUE;
        g_dev->CreateRasterizerState(&r, &g_rs_scissor);
    }
    {
        uint32_t white = 0xFFFFFFFFu;
        D3D11_TEXTURE2D_DESC td;
        D3D11_SUBRESOURCE_DATA sdata = { &white, 4, 4 };
        memset(&td, 0, sizeof td);
        td.Width = td.Height = 1; td.MipLevels = td.ArraySize = 1;
        td.Format = DXGI_FORMAT_B8G8R8A8_UNORM; td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_IMMUTABLE; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        g_dev->CreateTexture2D(&td, &sdata, &g_white_tex);
        g_dev->CreateShaderResourceView(g_white_tex, nullptr, &g_white_srv);
    }
    fprintf(stderr, "[D3D11] renderer up: feature level %x, window %dx%d, render scale %dx\n",
            (unsigned)got, (int)g_client_w, (int)g_client_h, g_cfg.scale);
    g_st_t0 = GetTickCount();
    QueryPerformanceFrequency(&g_qpf);
    g_frame_t0 = qpc_now();
    return 1;
}

/* ---- specialised pixel shaders -----------------------------------------------
 * The general shader reads the combiner set-up from constants: every register
 * read is an indexed array access and every stage a loop iteration, which on
 * a GPU means scratch memory and divergent branches -- fine for a menu, far
 * too slow for a 3D scene with hundreds of draws. Each distinct set-up gets a
 * shader of its own with the set-up compiled in, built on a worker thread;
 * draws use the general shader until theirs is ready. */
#include <thread>
#include <condition_variable>
#include <deque>
#include <string>

struct SpecKey {
    uint32_t icw[8], aicw[8], ocw[8], aocw[8];
    uint32_t f0, f1, ctl, sp, rc, at, af;
    bool operator==(const SpecKey &o) const { return !memcmp(this, &o, sizeof *this); }
};
struct SpecKeyHash {
    size_t operator()(const SpecKey &k) const {
        const uint8_t *p = (const uint8_t *)&k;
        uint64_t h = 0xCBF29CE484222325ull;
        for (size_t i = 0; i < sizeof k; i++) h = (h ^ p[i]) * 0x100000001B3ull;
        return (size_t)h;
    }
};
struct SpecEntry { std::atomic<ID3D11PixelShader *> ps{nullptr}; std::atomic<int> state{0}; };
static std::unordered_map<SpecKey, SpecEntry *, SpecKeyHash> g_spec;
static std::deque<std::pair<SpecKey, SpecEntry *>> g_spec_queue;
static std::mutex g_spec_mx;
static std::condition_variable g_spec_cv;
static std::atomic<int> g_spec_built{0}, g_spec_hits{0}, g_spec_misses{0};
static int g_spec_off = -1;

static void spec_worker(void)
{
    for (;;) {
        std::pair<SpecKey, SpecEntry *> job;
        {
            std::unique_lock<std::mutex> lk(g_spec_mx);
            g_spec_cv.wait(lk, [] { return !g_spec_queue.empty(); });
            job = g_spec_queue.front();
            g_spec_queue.pop_front();
        }
        const SpecKey &k = job.first;
        char icw[160], ocw[160], aicw[160], aocw[160], sp[16], ctl[16], f0[16], f1[16], rc[4], at[4], af[16];
        auto list = [](char *o, size_t n, const uint32_t *v) {
            snprintf(o, n, "%uu,%uu,%uu,%uu,%uu,%uu,%uu,%uu", v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7]);
        };
        list(icw, sizeof icw, k.icw); list(ocw, sizeof ocw, k.ocw);
        list(aicw, sizeof aicw, k.aicw); list(aocw, sizeof aocw, k.aocw);
        snprintf(sp, sizeof sp, "%uu", k.sp); snprintf(ctl, sizeof ctl, "%uu", k.ctl);
        snprintf(f0, sizeof f0, "%uu", k.f0); snprintf(f1, sizeof f1, "%uu", k.f1);
        snprintf(rc, sizeof rc, "%u", k.rc); snprintf(at, sizeof at, "%u", k.at);
        snprintf(af, sizeof af, "%uu", k.af);
        D3D_SHADER_MACRO defs[] = {
            { "SPEC", "1" }, { "SPEC_ICW", icw }, { "SPEC_OCW", ocw }, { "SPEC_AICW", aicw },
            { "SPEC_AOCW", aocw }, { "SPEC_SP", sp }, { "SPEC_CTL", ctl }, { "SPEC_F0", f0 },
            { "SPEC_F1", f1 }, { "SPEC_RC", rc }, { "SPEC_AT", at }, { "SPEC_AF", af },
            { nullptr, nullptr } };
        ID3DBlob *b = compile_with("ps_main", "ps_4_0", defs);
        ID3D11PixelShader *ps = nullptr;
        if (b) {
            g_dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &ps);
            b->Release();
        }
        job.second->ps.store(ps);
        job.second->state.store(ps ? 1 : 2);
        g_spec_built++;
    }
}

/* The shader for this draw's set-up: its own if built, else the general one. */
static ID3D11PixelShader *spec_get(const PSConsts &pc, ID3D11PixelShader *general)
{
    SpecKey k;
    if (g_spec_off < 0) {
        g_spec_off = env_int("FOB_GENERAL_SHADER", 0);
        if (!g_spec_off)
            for (int i = 0; i < 2; i++) std::thread(spec_worker).detach();
    }
    if (g_spec_off) return general;
    memset(&k, 0, sizeof k);
    k.rc = pc.m1[0] & 1;
    k.at = pc.m1[1] ? 1 : 0;
    k.af = k.at ? pc.m1[2] : 0;
    if (k.rc) {
        uint32_t n = pc.m0[2] & 0xFF;
        if (n > 8) n = 8;
        for (uint32_t i = 0; i < n; i++) {
            k.icw[i] = pc.icw[i]; k.ocw[i] = pc.ocw[i];
            k.aicw[i] = pc.aicw[i]; k.aocw[i] = pc.aocw[i];
        }
        k.f0 = pc.m0[0]; k.f1 = pc.m0[1]; k.ctl = pc.m0[2]; k.sp = pc.m0[3];
    }
    auto it = g_spec.find(k);
    SpecEntry *e;
    if (it == g_spec.end()) {
        e = new SpecEntry;
        g_spec.emplace(k, e);
        {
            std::lock_guard<std::mutex> lk(g_spec_mx);
            g_spec_queue.emplace_back(k, e);
        }
        g_spec_cv.notify_one();
    } else {
        e = it->second;
    }
    if (e->state.load() == 1) { g_spec_hits++; return e->ps.load(); }
    g_spec_misses++;
    return general;
}

/* ---- render targets ---------------------------------------------------------- */

struct Surf {
    ID3D11Texture2D *tex = nullptr;
    ID3D11RenderTargetView *rtv = nullptr;
    ID3D11ShaderResourceView *srv = nullptr;
    uint32_t w = 0, h = 0;        /* guest real pixels the texture covers */
    uint32_t last_frame = 0;
    uint32_t aa_sx = 1, aa_sy = 1;
};
struct Depth {
    ID3D11Texture2D *tex = nullptr;
    ID3D11DepthStencilView *dsv = nullptr;
    uint32_t w = 0, h = 0;
};
static std::unordered_map<uint32_t, Surf> g_surfs;
static std::unordered_map<uint32_t, Depth> g_depths;

static Surf *surf_get(const Nv2aSurface *s)
{
    uint32_t w = s->bytes_per_pixel ? s->pitch / s->bytes_per_pixel : 0;
    uint32_t h;
    Surf &r = g_surfs[s->color_va];
    if (!w || w > 4096) w = s->width;
    if (w < s->width) w = s->width;
    h = 480u * s->aa_sy;
    if (h < s->height) h = s->height;
    if (w > 4096) w = 4096;
    if (h > 4096) h = 4096;
    if (!r.tex || r.w < w || r.h < h) {
        D3D11_TEXTURE2D_DESC td;
        SAFE_RELEASE(r.rtv); SAFE_RELEASE(r.srv); SAFE_RELEASE(r.tex);
        if (r.w > w) w = r.w;
        if (r.h > h) h = r.h;
        memset(&td, 0, sizeof td);
        td.Width = w * (UINT)g_cfg.scale; td.Height = h * (UINT)g_cfg.scale;
        td.MipLevels = 1; td.ArraySize = 1;
        td.Format = DXGI_FORMAT_B8G8R8A8_UNORM; td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(g_dev->CreateTexture2D(&td, nullptr, &r.tex)))
            return nullptr;
        g_dev->CreateRenderTargetView(r.tex, nullptr, &r.rtv);
        g_dev->CreateShaderResourceView(r.tex, nullptr, &r.srv);
        {
            const float black[4] = { 0, 0, 0, 1 };
            g_ctx->ClearRenderTargetView(r.rtv, black);
        }
        r.w = w; r.h = h;
    }
    r.aa_sx = s->aa_sx; r.aa_sy = s->aa_sy;
    r.last_frame = g_frame;
    return &r;
}

static Depth *depth_get(uint32_t va, uint32_t w, uint32_t h)
{
    Depth &d = g_depths[va];
    if (!d.tex || d.w < w || d.h < h) {
        D3D11_TEXTURE2D_DESC td;
        SAFE_RELEASE(d.dsv); SAFE_RELEASE(d.tex);
        if (d.w > w) w = d.w;
        if (d.h > h) h = d.h;
        memset(&td, 0, sizeof td);
        td.Width = w * (UINT)g_cfg.scale; td.Height = h * (UINT)g_cfg.scale;
        td.MipLevels = 1; td.ArraySize = 1;
        td.Format = DXGI_FORMAT_D24_UNORM_S8_UINT; td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_DEPTH_STENCIL;
        if (FAILED(g_dev->CreateTexture2D(&td, nullptr, &d.tex)))
            return nullptr;
        g_dev->CreateDepthStencilView(d.tex, nullptr, &d.dsv);
        g_ctx->ClearDepthStencilView(d.dsv, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.0f, 0);
        d.w = w; d.h = h;
    }
    return &d;
}

/* ---- textures ------------------------------------------------------------------- */

/* Bytes per texel by NV097 colour format, for hashing guest memory. 0: DXT. */
static uint32_t fmt_bpp(uint32_t f)
{
    switch (f) {
    case 0x00: case 0x01: case 0x0B: case 0x13: case 0x19: case 0x1B: case 0x1F:
        return 1;
    case 0x02: case 0x03: case 0x04: case 0x05: case 0x10: case 0x11: case 0x16:
    case 0x17: case 0x1A: case 0x1C: case 0x1D: case 0x20: case 0x24: case 0x25:
    case 0x27: case 0x28: case 0x29: case 0x2C: case 0x2D: case 0x30: case 0x31:
        return 2;
    case 0x0C: case 0x0E: case 0x0F:
        return 0;
    default:
        return 4;
    }
}

static uint64_t hash_bytes(const uint8_t *p, size_t n)
{
    uint64_t h = 0x9E3779B97F4A7C15ull ^ n;
    size_t i = 0;
    for (; i + 8 <= n; i += 8) {
        uint64_t v;
        memcpy(&v, p + i, 8);
        h = (h ^ v) * 0x100000001B3ull;
        h ^= h >> 29;
    }
    for (; i < n; i++)
        h = (h ^ p[i]) * 0x100000001B3ull;
    return h;
}

struct Tex {
    ID3D11Texture2D *tex = nullptr;
    ID3D11ShaderResourceView *srv = nullptr;
    uint64_t hash = 0;
    uint32_t checked_frame = 0, w = 0, h = 0;
    int bad_logged = 0;
};

/* ---- HD replacement pictures ------------------------------------------------
 * textures\<hash>_<w>x<h>.png next to the exe replaces the game texture whose
 * contents hash to <hash> (16 hex digits, hash_bytes below; FOB_TEX_DUMP
 * names its files with the same hash). The picture may be any size: shaders
 * scale texture coordinates by the game's own width and height, so a 4x
 * picture simply has four times the detail. The packs are made from the
 * player's own disc by tools in tools/ (legalpack.py: the copyright screen),
 * so nothing from the game is shipped. Off with hd_textures = 0
 * (FOB_HD_TEXTURES=0). */
struct HdPic {
    std::vector<uint32_t> px;      /* BGRA, as the decoder writes */
    uint32_t w = 0, h = 0;
};
static std::unordered_map<uint64_t, HdPic> g_hd;   /* by content hash; w == 0: no file */

static const HdPic *hd_find(uint64_t hash, uint32_t gw, uint32_t gh)
{
    static char dir[MAX_PATH] = "";
    auto it = g_hd.find(hash);
    if (it != g_hd.end())
        return it->second.w ? &it->second : nullptr;
    HdPic &p = g_hd[hash];
    if (!dir[0]) {
        char *slash;
        GetModuleFileNameA(NULL, dir, MAX_PATH);
        if ((slash = strrchr(dir, '\\'))) slash[1] = 0;
    }
    char path[MAX_PATH + 64];
    snprintf(path, sizeof path, "%stextures\\%016llX_%ux%u.png", dir, (unsigned long long)hash, gw, gh);
    int w, h, n;
    unsigned char *rgba = stbi_load(path, &w, &h, &n, 4);
    if (!rgba) return nullptr;
    if (w <= 0 || h <= 0 || w > 16384 || h > 16384) { stbi_image_free(rgba); return nullptr; }
    p.px.resize((size_t)w * h);
    for (size_t i = 0; i < p.px.size(); i++) {        /* RGBA -> BGRA */
        const unsigned char *q = rgba + i * 4;
        p.px[i] = (uint32_t)q[2] | (uint32_t)q[1] << 8 | (uint32_t)q[0] << 16 | (uint32_t)q[3] << 24;
    }
    stbi_image_free(rgba);
    p.w = (uint32_t)w; p.h = (uint32_t)h;
    fprintf(stderr, "[D3D11] HD picture %016llX_%ux%u.png: %dx%d\n", (unsigned long long)hash, gw, gh, w, h);
    return &p;
}
static std::unordered_map<uint64_t, Tex> g_texs;
static std::vector<uint32_t> g_decode;

static size_t tex_bytes(const Nv2aTexture *t)
{
    uint32_t bpp = fmt_bpp(t->color);
    size_t n;
    if (t->pitch)
        n = (size_t)t->pitch * t->height;
    else if (bpp)
        n = (size_t)t->width * t->height * bpp;
    else
        n = (size_t)((t->width + 3) / 4) * ((t->height + 3) / 4) * (t->color == 0x0C ? 8 : 16);
    if (t->palette)
        n += 0;       /* the palette is hashed separately */
    return n > (16u << 20) ? (16u << 20) : n;
}

static ID3D11ShaderResourceView *tex_get_inner(const Nv2aTexture *t);
static ID3D11ShaderResourceView *tex_get(const Nv2aTexture *t)
{
    LARGE_INTEGER t0 = qpc_now();
    ID3D11ShaderResourceView *r = tex_get_inner(t);
    g_ms_tex += qpc_ms(t0, qpc_now());
    return r;
}
static ID3D11ShaderResourceView *tex_get_inner(const Nv2aTexture *t)
{
    const uint8_t *mem = (const uint8_t *)xbox_GetMemoryOffset();
    uint64_t key = ((uint64_t)t->offset << 32) ^ ((uint64_t)t->color << 24)
                 ^ ((uint64_t)t->width << 12) ^ t->height ^ ((uint64_t)t->pitch << 40)
                 ^ ((uint64_t)t->palette * 0x9E3779B1ull);
    Tex &e = g_texs[key];
    uint64_t h;

    if (!t->width || !t->height || t->width > 4096 || t->height > 4096)
        return nullptr;
    /* Render to texture: the game draws into a surface and samples it. */
    {
        auto it = g_surfs.find(t->offset);
        if (it != g_surfs.end() && it->second.srv) {
            g_st.rt_samples++;
            return it->second.srv;
        }
    }
    if (e.checked_frame == g_frame)
        return e.srv;           /* null if it failed to decode this frame */
    h = hash_bytes(mem + t->offset, tex_bytes(t));
    if (t->palette)
        h ^= hash_bytes(mem + t->palette, 1024) * 31;
    e.checked_frame = g_frame;
    if (e.tex && e.hash == h)
        return e.srv;
    /* (Re)decode. */
    g_decode.resize((size_t)t->width * t->height);
    if (!nv2a_backend_decode_texture(t, g_decode.data())) {
        if (!e.bad_logged) {
            fprintf(stderr, "[D3D11] texture format 0x%02X %ux%u at 0x%08X cannot be decoded\n",
                    t->color, t->width, t->height, t->offset);
            e.bad_logged = 1;
        }
        return e.srv;           /* last good copy, if any */
    }
    {   /* FOB_TEX_DUMP=<dir>: each upload as a BMP, colour left, alpha right. */
        static const char *td = (const char *)-1;
        if (td == (const char *)-1) td = getenv("FOB_TEX_DUMP");
        if (td && *td && t->width <= 1024 && t->height <= 1024) {
            char path[512];
            FILE *f;
            CreateDirectoryA(td, NULL);
            snprintf(path, sizeof path, "%s\\t_%08X_f%02X_%ux%u_%016llX.bmp", td, t->offset, t->color, t->width, t->height,
                     (unsigned long long)h);
            if ((f = fopen(path, "wb"))) {
                uint32_t W = t->width * 2, H = t->height, row = W * 3, pad = (4 - row % 4) % 4, size = (row + pad) * H, v;
                uint8_t hdr[54] = { 'B', 'M' };
                v = 54 + size; memcpy(hdr + 2, &v, 4); v = 54; memcpy(hdr + 10, &v, 4);
                v = 40; memcpy(hdr + 14, &v, 4); memcpy(hdr + 18, &W, 4); memcpy(hdr + 22, &H, 4);
                hdr[26] = 1; hdr[28] = 24; memcpy(hdr + 34, &size, 4);
                fwrite(hdr, 1, 54, f);
                std::vector<uint8_t> line(row + pad);
                for (int y = (int)H - 1; y >= 0; y--) {
                    const uint8_t *src = (const uint8_t *)g_decode.data() + (size_t)y * t->width * 4;
                    for (uint32_t x = 0; x < t->width; x++) {      /* BGRA */
                        memcpy(&line[x * 3], src + x * 4, 3);
                        line[(t->width + x) * 3 + 0] = line[(t->width + x) * 3 + 1] =
                            line[(t->width + x) * 3 + 2] = src[x * 4 + 3];
                    }
                    fwrite(line.data(), 1, row + pad, f);
                }
                fclose(f);
            }
        }
    }
    const HdPic *hd = g_cfg.hd ? hd_find(h, t->width, t->height) : nullptr;
    const uint32_t up_w = hd ? hd->w : t->width, up_h = hd ? hd->h : t->height;
    if (!e.tex || e.w != up_w || e.h != up_h) {
        D3D11_TEXTURE2D_DESC td;
        D3D11_SHADER_RESOURCE_VIEW_DESC sv;
        SAFE_RELEASE(e.srv); SAFE_RELEASE(e.tex);
        memset(&td, 0, sizeof td);
        td.Width = up_w; td.Height = up_h;
        td.MipLevels = 0; td.ArraySize = 1;
        td.Format = DXGI_FORMAT_B8G8R8A8_UNORM; td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        td.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
        if (FAILED(g_dev->CreateTexture2D(&td, nullptr, &e.tex)))
            return nullptr;
        memset(&sv, 0, sizeof sv);
        sv.Format = td.Format;
        sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        sv.Texture2D.MipLevels = (UINT)-1;
        g_dev->CreateShaderResourceView(e.tex, &sv, &e.srv);
        e.w = up_w; e.h = up_h;
    }
    if (hd) g_ctx->UpdateSubresource(e.tex, 0, nullptr, hd->px.data(), hd->w * 4, 0);
    else g_ctx->UpdateSubresource(e.tex, 0, nullptr, g_decode.data(), t->width * 4, 0);
    g_ctx->GenerateMips(e.srv);
    e.hash = h;
    g_st.uploads++;
    return e.srv;
}

/* ---- state objects --------------------------------------------------------- */

static D3D11_BLEND map_blend(uint32_t f, int alpha)
{
    switch (f) {
    case 0: return D3D11_BLEND_ZERO;
    case 1: return D3D11_BLEND_ONE;
    case 0x300: return alpha ? D3D11_BLEND_SRC_ALPHA : D3D11_BLEND_SRC_COLOR;
    case 0x301: return alpha ? D3D11_BLEND_INV_SRC_ALPHA : D3D11_BLEND_INV_SRC_COLOR;
    case 0x302: return D3D11_BLEND_SRC_ALPHA;
    case 0x303: return D3D11_BLEND_INV_SRC_ALPHA;
    case 0x304: return D3D11_BLEND_DEST_ALPHA;
    case 0x305: return D3D11_BLEND_INV_DEST_ALPHA;
    case 0x306: return alpha ? D3D11_BLEND_DEST_ALPHA : D3D11_BLEND_DEST_COLOR;
    case 0x307: return alpha ? D3D11_BLEND_INV_DEST_ALPHA : D3D11_BLEND_INV_DEST_COLOR;
    case 0x308: return D3D11_BLEND_SRC_ALPHA_SAT;
    case 0x8001: case 0x8003: return D3D11_BLEND_BLEND_FACTOR;
    case 0x8002: case 0x8004: return D3D11_BLEND_INV_BLEND_FACTOR;
    default: return D3D11_BLEND_ONE;
    }
}

static D3D11_BLEND_OP map_blend_op(uint32_t e)
{
    switch (e) {
    case 0x800A: return D3D11_BLEND_OP_SUBTRACT;
    case 0x800B: return D3D11_BLEND_OP_REV_SUBTRACT;
    case 0x8007: return D3D11_BLEND_OP_MIN;
    case 0x8008: return D3D11_BLEND_OP_MAX;
    default:     return D3D11_BLEND_OP_ADD;
    }
}

static D3D11_COMPARISON_FUNC map_cmp(uint32_t f)
{
    switch (f) {
    case 0x200: return D3D11_COMPARISON_NEVER;
    case 0x201: return D3D11_COMPARISON_LESS;
    case 0x202: return D3D11_COMPARISON_EQUAL;
    case 0x203: return D3D11_COMPARISON_LESS_EQUAL;
    case 0x204: return D3D11_COMPARISON_GREATER;
    case 0x205: return D3D11_COMPARISON_NOT_EQUAL;
    case 0x206: return D3D11_COMPARISON_GREATER_EQUAL;
    default:    return D3D11_COMPARISON_ALWAYS;
    }
}

static D3D11_STENCIL_OP map_sop(uint32_t o)
{
    switch (o) {
    case 0:      return D3D11_STENCIL_OP_ZERO;
    case 0x1E01: return D3D11_STENCIL_OP_REPLACE;
    case 0x1E02: return D3D11_STENCIL_OP_INCR_SAT;
    case 0x1E03: return D3D11_STENCIL_OP_DECR_SAT;
    case 0x150A: return D3D11_STENCIL_OP_INVERT;
    case 0x8507: return D3D11_STENCIL_OP_INCR;
    case 0x8508: return D3D11_STENCIL_OP_DECR;
    default:     return D3D11_STENCIL_OP_KEEP;
    }
}

static uint64_t mix64(uint64_t h, uint64_t v) { return (h ^ v) * 0x100000001B3ull; }

static std::unordered_map<uint64_t, ID3D11BlendState *> g_blends;
static std::unordered_map<uint64_t, ID3D11DepthStencilState *> g_dss;
static std::unordered_map<uint64_t, ID3D11SamplerState *> g_samplers;

static ID3D11BlendState *blend_get(const Nv2aRenderState *r)
{
    uint64_t k = 0xCBF29CE484222325ull;
    uint8_t mask = 0;
    if (r->color_mask & 0x00010000u) mask |= D3D11_COLOR_WRITE_ENABLE_RED;
    if (r->color_mask & 0x00000100u) mask |= D3D11_COLOR_WRITE_ENABLE_GREEN;
    if (r->color_mask & 0x00000001u) mask |= D3D11_COLOR_WRITE_ENABLE_BLUE;
    if (r->color_mask & 0x01000000u) mask |= D3D11_COLOR_WRITE_ENABLE_ALPHA;
    k = mix64(k, r->blend_enable); k = mix64(k, r->blend_src); k = mix64(k, r->blend_dst);
    k = mix64(k, r->blend_eq); k = mix64(k, mask);
    auto it = g_blends.find(k);
    if (it != g_blends.end()) return it->second;
    D3D11_BLEND_DESC d;
    memset(&d, 0, sizeof d);
    d.RenderTarget[0].BlendEnable = r->blend_enable ? TRUE : FALSE;
    d.RenderTarget[0].SrcBlend = map_blend(r->blend_src, 0);
    d.RenderTarget[0].DestBlend = map_blend(r->blend_dst, 0);
    d.RenderTarget[0].BlendOp = map_blend_op(r->blend_eq);
    d.RenderTarget[0].SrcBlendAlpha = map_blend(r->blend_src, 1);
    d.RenderTarget[0].DestBlendAlpha = map_blend(r->blend_dst, 1);
    d.RenderTarget[0].BlendOpAlpha = map_blend_op(r->blend_eq);
    d.RenderTarget[0].RenderTargetWriteMask = mask;
    ID3D11BlendState *b = nullptr;
    g_dev->CreateBlendState(&d, &b);
    g_blends[k] = b;
    return b;
}

static ID3D11DepthStencilState *dss_get(const Nv2aRenderState *r, int has_depth)
{
    uint64_t k = 0xCBF29CE484222325ull;
    k = mix64(k, has_depth); k = mix64(k, r->depth_test_enable); k = mix64(k, r->depth_func);
    k = mix64(k, r->depth_write); k = mix64(k, r->stencil_enable); k = mix64(k, r->stencil_func);
    k = mix64(k, r->stencil_func_mask); k = mix64(k, r->stencil_write_mask);
    k = mix64(k, r->stencil_fail); k = mix64(k, r->stencil_zfail); k = mix64(k, r->stencil_zpass);
    auto it = g_dss.find(k);
    if (it != g_dss.end()) return it->second;
    D3D11_DEPTH_STENCIL_DESC d;
    memset(&d, 0, sizeof d);
    d.DepthEnable = (has_depth && (r->depth_test_enable || r->depth_write)) ? TRUE : FALSE;
    { static int nd = -1; if (nd < 0) nd = env_int("FOB_NO_DEPTH", 0); if (nd) d.DepthEnable = FALSE; }
    d.DepthFunc = r->depth_test_enable ? map_cmp(r->depth_func) : D3D11_COMPARISON_ALWAYS;
    d.DepthWriteMask = r->depth_write ? D3D11_DEPTH_WRITE_MASK_ALL : D3D11_DEPTH_WRITE_MASK_ZERO;
    d.StencilEnable = (has_depth && r->stencil_enable) ? TRUE : FALSE;
    d.StencilReadMask = (UINT8)r->stencil_func_mask;
    d.StencilWriteMask = (UINT8)r->stencil_write_mask;
    d.FrontFace.StencilFunc = map_cmp(r->stencil_func);
    d.FrontFace.StencilFailOp = map_sop(r->stencil_fail);
    d.FrontFace.StencilDepthFailOp = map_sop(r->stencil_zfail);
    d.FrontFace.StencilPassOp = map_sop(r->stencil_zpass);
    d.BackFace = d.FrontFace;
    ID3D11DepthStencilState *s = nullptr;
    g_dev->CreateDepthStencilState(&d, &s);
    g_dss[k] = s;
    return s;
}

static D3D11_TEXTURE_ADDRESS_MODE map_addr(uint32_t a)
{
    switch (a) {
    case 1: return D3D11_TEXTURE_ADDRESS_WRAP;
    case 2: return D3D11_TEXTURE_ADDRESS_MIRROR;
    case 4: return D3D11_TEXTURE_ADDRESS_BORDER;
    default: return D3D11_TEXTURE_ADDRESS_CLAMP;
    }
}

static ID3D11SamplerState *sampler_get(const Nv2aTexture *t)
{
    uint32_t mag = (t->filter >> 24) & 0xF, min = (t->filter >> 16) & 0xF;
    int linear, mip;
    uint64_t k;
    switch (g_cfg.texfilter) {
    case 1: linear = 1; break;
    case 2: linear = 0; break;
    case 3: linear = 2; break;
    default: linear = (mag != 1); break;
    }
    mip = t->levels > 1 || (min >= 3 && min <= 6);
    k = mix64(mix64(mix64(mix64(0xCBF29CE484222325ull, t->addr_u), t->addr_v), linear), mip);
    k = mix64(k, t->border);
    auto it = g_samplers.find(k);
    if (it != g_samplers.end()) return it->second;
    D3D11_SAMPLER_DESC s;
    memset(&s, 0, sizeof s);
    if (linear == 2) { s.Filter = D3D11_FILTER_ANISOTROPIC; s.MaxAnisotropy = 16; }
    else if (linear) s.Filter = mip ? D3D11_FILTER_MIN_MAG_MIP_LINEAR : D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;
    else s.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    s.AddressU = map_addr(t->addr_u);
    s.AddressV = map_addr(t->addr_v);
    s.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    s.BorderColor[0] = ((t->border >> 16) & 0xFF) / 255.0f;
    s.BorderColor[1] = ((t->border >> 8) & 0xFF) / 255.0f;
    s.BorderColor[2] = (t->border & 0xFF) / 255.0f;
    s.BorderColor[3] = (t->border >> 24) / 255.0f;
    s.MinLOD = 0; s.MaxLOD = mip ? D3D11_FLOAT32_MAX : 0.0f;
    ID3D11SamplerState *ss = nullptr;
    g_dev->CreateSamplerState(&s, &ss);
    g_samplers[k] = ss;
    return ss;
}

/* ---- back end callbacks ---------------------------------------------------------- */

static void unpack(uint32_t c, float o[4])
{
    o[0] = ((c >> 16) & 0xFF) / 255.0f; o[1] = ((c >> 8) & 0xFF) / 255.0f;
    o[2] = (c & 0xFF) / 255.0f; o[3] = (c >> 24) / 255.0f;
}

static Surf *g_bound_surf;
static Depth *g_bound_depth;

static void bind_targets(Surf *sf, Depth *dp, uint32_t sw, uint32_t sh)
{
    D3D11_VIEWPORT vp;
    ID3D11ShaderResourceView *nulls[4] = { nullptr, nullptr, nullptr, nullptr };
    g_ctx->PSSetShaderResources(0, 4, nulls);
    g_ctx->OMSetRenderTargets(1, &sf->rtv, dp ? dp->dsv : nullptr);
    vp.TopLeftX = 0; vp.TopLeftY = 0;
    vp.Width = (float)(sw * (uint32_t)g_cfg.scale);
    vp.Height = (float)(sh * (uint32_t)g_cfg.scale);
    vp.MinDepth = 0; vp.MaxDepth = 1;
    g_ctx->RSSetViewports(1, &vp);
    g_bound_surf = sf; g_bound_depth = dp;
}

static void be_clear(const Nv2aSurface *s, const Nv2aRenderState *rs,
                     uint32_t flags, uint32_t argb, uint32_t zstencil)
{
    Surf *sf;
    if (!device_init()) return;
    sf = surf_get(s);
    if (!sf) return;
    g_st.clears++;
    if (flags & 0xF0) {
        float c[4];
        unpack(argb, c);
        g_ctx->ClearRenderTargetView(sf->rtv, c);
    }
    if ((flags & 0x3) && rs->zeta_va) {
        Depth *d = depth_get(rs->zeta_va, sf->w, sf->h);
        if (d) {
            /* Z24S8: depth in the top 24 bits; Z16: the low 16. */
            float z = (zstencil > 0xFFFF) ? (float)(zstencil >> 8) / 16777215.0f
                                          : (float)(zstencil & 0xFFFF) / 65535.0f;
            UINT f = ((flags & 1) ? D3D11_CLEAR_DEPTH : 0) | ((flags & 2) ? D3D11_CLEAR_STENCIL : 0);
            g_ctx->ClearDepthStencilView(d->dsv, f, z, (UINT8)(zstencil & 0xFF));
        }
    }
}

static void be_draw_ex_inner(const Nv2aSurface *s, const Nv2aBatchEx *b)
{
    Surf *sf;
    Depth *dp = nullptr;
    const Nv2aRenderState *r = b->state;
    PSConsts pc;
    D3D11_MAPPED_SUBRESOURCE m;
    uint32_t n = b->count - b->count % 3, i, st, written = 0;
    UINT stride = sizeof(GVert), off = 0;

    if (!n || !device_init()) return;
    sf = surf_get(s);
    if (!sf) return;
    if (r->zeta_va && (r->depth_test_enable || r->depth_write || r->stencil_enable))
        dp = depth_get(r->zeta_va, sf->w, sf->h);
    bind_targets(sf, dp, sf->w, sf->h);

    /* Vertices: ring buffer, discarded when it wraps. */
    if (n > g_vb_size) n = g_vb_size - g_vb_size % 3;
    if (g_vb_pos + n > g_vb_size) g_vb_pos = 0;
    if (FAILED(g_ctx->Map(g_vb, 0, g_vb_pos ? D3D11_MAP_WRITE_NO_OVERWRITE : D3D11_MAP_WRITE_DISCARD, 0, &m)))
        return;
    {
        GVert *out = (GVert *)m.pData + g_vb_pos;
        for (i = 0; i < n; i += 3) {
            const Nv2aVertexEx *v = &b->vertices[i];
            if (g_cfg.cull && r->cull_enable && v[0].pos[3] > 0 && v[1].pos[3] > 0 && v[2].pos[3] > 0) {
                float area = (v[1].pos[0] - v[0].pos[0]) * (v[2].pos[1] - v[0].pos[1])
                           - (v[1].pos[1] - v[0].pos[1]) * (v[2].pos[0] - v[0].pos[0]);
                /* y down: area > 0 is clockwise on screen. */
                int cw = area > 0.0f;
                int front = (r->front_face == 0x900) ? cw : !cw;
                if (r->cull_face == 0x408) continue;
                if (r->cull_face == 0x404 && front) continue;
                if (r->cull_face == 0x405 && !front) continue;
            }
            for (int k = 0; k < 3; k++) {
                GVert *g = &out[written + k];
                memcpy(g->pos, v[k].pos, 16);
                if (g->pos[3] == 0.0f || isinf(g->pos[3]) || g->pos[3] != g->pos[3]) g->pos[3] = 1.0f;
                memcpy(g->d0, v[k].d0, 16);
                memcpy(g->d1, v[k].d1, 16);
                g->fog[0] = v[k].fog; g->fog[1] = g->fog[2] = g->fog[3] = 0.0f;
                memcpy(g->t, v[k].tex, 64);
            }
            written += 3;
        }
    }
    g_ctx->Unmap(g_vb, 0);
    if (!written) return;

    /* Vertex constants: surface size in guest real pixels, zmax. */
    if (SUCCEEDED(g_ctx->Map(g_cb_vs, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
        float *c = (float *)m.pData;
        c[0] = 2.0f / (float)sf->w; c[1] = 2.0f / (float)sf->h;
        c[2] = 1.0f / (float)(b->zmax ? b->zmax : 0xFFFFFF);
        { static int dc = -1; if (dc < 0) dc = env_int("FOB_DEPTH_CLIP", 1); c[3] = dc ? 0.0f : 1.0f; }
        g_ctx->Unmap(g_cb_vs, 0);
    }

    /* Pixel constants and textures. */
    memset(&pc, 0, sizeof pc);
    {
        const Nv2aCombiner *rc = b->rc;
        if ((b->flags & NV2A_BATCH_RC) && rc) {
            memcpy(pc.icw, rc->color_icw, 32); memcpy(pc.aicw, rc->alpha_icw, 32);
            memcpy(pc.ocw, rc->color_ocw, 32); memcpy(pc.aocw, rc->alpha_ocw, 32);
            for (i = 0; i < 8; i++) { unpack(rc->factor0[i], pc.fac0[i]); unpack(rc->factor1[i], pc.fac1[i]); }
            unpack(rc->final_c0, pc.fin_c0); unpack(rc->final_c1, pc.fin_c1);
            pc.m0[0] = rc->final0; pc.m0[1] = rc->final1;
            pc.m0[2] = rc->control; pc.m0[3] = rc->stage_program;
            pc.m1[0] = 1;
        }
        pc.m1[1] = r->alpha_test_enable ? 1 : 0;
        pc.m1[2] = r->alpha_func;
        pc.m1[3] = r->alpha_ref;
        memcpy(pc.fogc, b->fog_color, 16);
    }
    {
        ID3D11ShaderResourceView *srv[4];
        ID3D11SamplerState *smp[4];
        for (st = 0; st < 4; st++) {
            srv[st] = g_white_srv;
            smp[st] = g_blit_sampler;
            if (!(b->tex_valid & (1u << st))) continue;
            {
                const Nv2aTexture *t = &b->tex[st];
                ID3D11ShaderResourceView *v = tex_get(t);
                if (!v) continue;
                /* A render target bound as both target and texture reads nothing. */
                if (g_surfs.count(t->offset) && &g_surfs[t->offset] == sf) continue;
                srv[st] = v;
                smp[st] = sampler_get(t);
                pc.texinfo[st][0] = (float)t->width;
                pc.texinfo[st][1] = (float)t->height;
                /* Linear (pitch) textures take texel coordinates; swizzled
                 * and DXT ones take normalised coordinates, screen-space or not. */
                pc.texinfo[st][2] = t->pitch ? 1.0f : 0.0f;
                pc.texinfo[st][3] = 1.0f;
            }
        }
        g_ctx->PSSetShaderResources(0, 4, srv);
        g_ctx->PSSetSamplers(0, 4, smp);
    }
    if (SUCCEEDED(g_ctx->Map(g_cb_ps, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
        memcpy(m.pData, &pc, sizeof pc);
        g_ctx->Unmap(g_cb_ps, 0);
    }

    {
        float bf[4];
        D3D11_RECT sc;
        unpack(r->blend_color, bf);
        g_ctx->OMSetBlendState(blend_get(r), bf, 0xFFFFFFFFu);
        g_ctx->OMSetDepthStencilState(dss_get(r, dp != nullptr), r->stencil_ref & 0xFF);
        sc.left = (LONG)(b->clip_x * (uint32_t)g_cfg.scale);
        sc.top = (LONG)(b->clip_y * (uint32_t)g_cfg.scale);
        sc.right = (LONG)((b->clip_x + (b->clip_w ? b->clip_w : sf->w)) * (uint32_t)g_cfg.scale);
        sc.bottom = (LONG)((b->clip_y + (b->clip_h ? b->clip_h : sf->h)) * (uint32_t)g_cfg.scale);
        g_ctx->RSSetScissorRects(1, &sc);
    }
    g_ctx->RSSetState(g_rs_scissor);
    g_ctx->IASetInputLayout(g_layout);
    g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_ctx->IASetVertexBuffers(0, 1, &g_vb, &stride, &off);
    g_ctx->VSSetShader(g_vs, nullptr, 0);
    g_ctx->VSSetConstantBuffers(0, 1, &g_cb_vs);
    {   /* FOB_DRAW_LOG=1: list the draws of every dumped frame */
        static int lg = -1, every = 60;
        if (lg < 0) { lg = env_int("FOB_DRAW_LOG", 0); every = env_int("FOB_DUMP_EVERY", 60); if (every < 1) every = 1; }
        if (lg && (g_frame % (uint32_t)every) == 0) {
            float x0 = 1e9f, x1 = -1e9f, y0 = 1e9f, y1 = -1e9f, u0 = 1e9f, u1 = -1e9f, v0 = 1e9f, v1 = -1e9f, w0 = 1e9f, w1 = -1e9f;
            for (i = 0; i < b->count; i++) {
                const Nv2aVertexEx *v = &b->vertices[i];
                x0 = fminf(x0, v->pos[0]); x1 = fmaxf(x1, v->pos[0]);
                y0 = fminf(y0, v->pos[1]); y1 = fmaxf(y1, v->pos[1]);
                w0 = fminf(w0, v->pos[3]); w1 = fmaxf(w1, v->pos[3]);
                u0 = fminf(u0, v->tex[0][0]); u1 = fmaxf(u1, v->tex[0][0]);
                v0 = fminf(v0, v->tex[0][1]); v1 = fmaxf(v1, v->tex[0][1]);
            }
            float c0 = 1e9f, c1 = -1e9f, a0 = 1e9f, a1 = -1e9f, fg0 = 1e9f, fg1 = -1e9f;
            for (i = 0; i < b->count; i++) {
                const Nv2aVertexEx *v = &b->vertices[i];
                float l = (v->d0[0] + v->d0[1] + v->d0[2]) / 3.0f;
                c0 = fminf(c0, l); c1 = fmaxf(c1, l); a0 = fminf(a0, v->d0[3]); a1 = fmaxf(a1, v->d0[3]);
                fg0 = fminf(fg0, v->fog); fg1 = fmaxf(fg1, v->fog);
            }
            fprintf(stderr, "[DRAW] d0 %.2f..%.2f a %.2f..%.2f fog %.2f..%.2f fin %08X %08X fogc %.2f %.2f %.2f blend %u %X %X\n",
                    c0, c1, a0, a1, fg0, fg1, pc.m0[0], pc.m0[1], pc.fogc[0], pc.fogc[1], pc.fogc[2],
                    r->blend_enable, r->blend_src, r->blend_dst);
            fprintf(stderr, "[DRAW] f%u surf %08X %ux%u aa%ux%u | %u v x %.0f..%.0f y %.0f..%.0f w %.2f..%.2f | t0 %.2f..%.2f, %.2f..%.2f | fl %X rc %u sp %08X",
                    g_frame, s->color_va, sf->w, sf->h, s->aa_sx, s->aa_sy, b->count, x0, x1, y0, y1, w0, w1, u0, u1, v0, v1,
                    b->flags, pc.m1[0], pc.m0[3]);
            for (st = 0; st < 4; st++)
                if (b->tex_valid & (1u << st))
                    fprintf(stderr, " | T%u %08X fmt %02X %ux%u p%u%s", st, b->tex[st].offset, b->tex[st].color,
                            b->tex[st].width, b->tex[st].height, b->tex[st].pitch,
                            g_surfs.count(b->tex[st].offset) ? " RT" : "");
            fprintf(stderr, "\n");
        }
    }
    g_ctx->PSSetShader(spec_get(pc, g_ps), nullptr, 0);
    g_ctx->PSSetConstantBuffers(0, 1, &g_cb_ps);
    g_ctx->Draw(written, g_vb_pos);
    g_vb_pos += written;
    g_st.draws++;
    g_st.tris += written / 3;
}

static void be_draw_ex(const Nv2aSurface *s, const Nv2aBatchEx *b)
{
    LARGE_INTEGER t0 = qpc_now();
    if (g_q_open < 0 && g_dev) gpu_timer_begin();
    be_draw_ex_inner(s, b);
    g_ms_draw += qpc_ms(t0, qpc_now());
}

/* The flip shows this surface. A surface nothing drew on the GPU (written by
 * the CPU) is uploaded from guest memory. */
static uint32_t g_present_va, g_present_pitch, g_present_aa = 1;
static ID3D11Texture2D *g_cpu_fb;
static ID3D11ShaderResourceView *g_cpu_fb_srv;
static uint32_t g_cpu_fb_w, g_cpu_fb_h;

static void be_present(uint32_t va, uint32_t pitch, uint32_t aa_sy)
{
    if (getenv("FOB_DRAW_LOG") && (g_frame % (uint32_t)env_int("FOB_DUMP_EVERY", 60)) == 0)
        fprintf(stderr, "[DRAW] f%u present %08X pitch %u aa %u%s\n", g_frame, va, pitch, aa_sy,
                g_surfs.count(va) ? "" : " (not a GPU surface)");
    g_present_va = va; g_present_pitch = pitch; g_present_aa = aa_sy ? aa_sy : 1;
}

static void be_flip(void)
{
    ID3D11ShaderResourceView *srv = nullptr;
    float su = 1.0f, sv = 1.0f, aspect;
    uint32_t lw = 640, lh = 480;
    D3D11_VIEWPORT vp;
    const float black[4] = { 0, 0, 0, 1 };

    if (!device_init()) return;
    if (g_resize_pending.exchange(0)) {
        g_ctx->OMSetRenderTargets(0, nullptr, nullptr);
        SAFE_RELEASE(g_bb_rtv);
        g_swap->ResizeBuffers(0, (UINT)g_client_w, (UINT)g_client_h, DXGI_FORMAT_UNKNOWN, 0);
        make_backbuffer();
    }
    {
        auto it = g_surfs.find(g_present_va);
        if (it != g_surfs.end() && it->second.srv) {
            Surf &s = it->second;
            uint32_t vis_w = g_present_pitch ? g_present_pitch / 4 : 640;
            if (vis_w > s.w || vis_w < 64) vis_w = 640 * s.aa_sx;
            uint32_t vis_h = 480 * g_present_aa;
            if (vis_h > s.h) vis_h = s.h;
            srv = s.srv;
            su = (float)vis_w / (float)s.w;
            sv = (float)vis_h / (float)s.h;
            lw = vis_w / s.aa_sx; lh = vis_h / s.aa_sy;
        } else if (g_present_va && g_present_pitch) {
            uint32_t w = g_present_pitch / 4, h = 480 * g_present_aa;
            const uint8_t *mem = (const uint8_t *)xbox_GetMemoryOffset();
            if (w && w <= 4096) {
                if (!g_cpu_fb || g_cpu_fb_w != w || g_cpu_fb_h != h) {
                    D3D11_TEXTURE2D_DESC td;
                    SAFE_RELEASE(g_cpu_fb_srv); SAFE_RELEASE(g_cpu_fb);
                    memset(&td, 0, sizeof td);
                    td.Width = w; td.Height = h; td.MipLevels = 1; td.ArraySize = 1;
                    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM; td.SampleDesc.Count = 1;
                    td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                    g_dev->CreateTexture2D(&td, nullptr, &g_cpu_fb);
                    g_dev->CreateShaderResourceView(g_cpu_fb, nullptr, &g_cpu_fb_srv);
                    g_cpu_fb_w = w; g_cpu_fb_h = h;
                }
                g_ctx->UpdateSubresource(g_cpu_fb, 0, nullptr, mem + g_present_va, g_present_pitch, 0);
                srv = g_cpu_fb_srv;
                lw = w > 640 ? w / 2 : w; lh = h / g_present_aa;
            }
        }
    }

    g_ctx->OMSetRenderTargets(1, &g_bb_rtv, nullptr);
    g_ctx->ClearRenderTargetView(g_bb_rtv, black);
    if (srv) {
        float sw = (float)g_bb_w, sh = (float)g_bb_h, vw, vh;
        D3D11_MAPPED_SUBRESOURCE m;
        (void)lw; (void)lh;
        aspect = g_cfg.aspect == 1 ? 16.0f / 9.0f : 4.0f / 3.0f;   /* the console's picture */
        if (g_cfg.aspect == 2) { vw = sw; vh = sh; }
        else if (sw / sh > aspect) { vh = sh; vw = sh * aspect; }
        else { vw = sw; vh = sw / aspect; }
        vp.TopLeftX = (sw - vw) * 0.5f; vp.TopLeftY = (sh - vh) * 0.5f;
        vp.Width = vw; vp.Height = vh; vp.MinDepth = 0; vp.MaxDepth = 1;
        g_ctx->RSSetViewports(1, &vp);
        g_ctx->RSSetState(nullptr);
        g_ctx->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFFu);
        g_ctx->OMSetDepthStencilState(nullptr, 0);
        if (SUCCEEDED(g_ctx->Map(g_cb_vs, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
            float *c = (float *)m.pData;
            c[0] = su; c[1] = sv; c[2] = c[3] = 0;
            g_ctx->Unmap(g_cb_vs, 0);
        }
        g_ctx->IASetInputLayout(nullptr);
        g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        g_ctx->VSSetShader(g_blit_vs, nullptr, 0);
        g_ctx->VSSetConstantBuffers(0, 1, &g_cb_vs);
        g_ctx->PSSetShader(g_blit_ps, nullptr, 0);
        g_ctx->PSSetShaderResources(0, 1, &srv);
        g_ctx->PSSetSamplers(0, 1, &g_blit_sampler);
        g_ctx->Draw(3, 0);
        {
            ID3D11ShaderResourceView *null1 = nullptr;
            g_ctx->PSSetShaderResources(0, 1, &null1);
        }
    }
    gpu_timer_end();
    {
        ID3D11Texture2D *bb = nullptr;
        if (SUCCEEDED(g_swap->GetBuffer(0, __uuidof(ID3D11Texture2D), (void **)&bb))) {
            dump_frame(bb);
            bb->Release();
        }
    }
    {
        LARGE_INTEGER t0 = qpc_now(), t1;
        g_swap->Present(g_cfg.vsync ? 1 : 0, 0);
        t1 = qpc_now();
        g_ms_present += qpc_ms(t0, t1);
        g_ms_frame += qpc_ms(g_frame_t0, t1);
        g_frame_t0 = t1;
    }
    g_frame++;

    {
        static uint32_t frames0;
        DWORD now = GetTickCount();
        if (now - g_st_t0 >= 5000) {
            uint32_t f = g_frame - frames0;
            double secs = (double)(now - g_st_t0) / 1000.0;
            if (!f) f = 1;
            fprintf(stderr, "[D3D11] %.1f fps | per frame: %u draws, %u tris, %u uploads, %u clears, %u RT samples"
                            " | %zu textures, %zu surfaces\n",
                    (double)(g_frame - frames0) / secs, g_st.draws / f, g_st.tris / f,
                    g_st.uploads / f, g_st.clears / f, g_st.rt_samples / f,
                    g_texs.size(), g_surfs.size());
            fprintf(stderr, "[D3D11] ms per frame: total %.2f | draw calls %.2f (textures %.2f) | present %.2f | GPU %.2f\n",
                    g_ms_frame / f, g_ms_draw / f, g_ms_tex / f, g_ms_present / f,
                    g_gpu_samples ? g_ms_gpu / g_gpu_samples : -1.0);
            fprintf(stderr, "[D3D11] shaders: %d built, %zu set-ups; draws on own shader %d, on general %d\n",
                    g_spec_built.load(), g_spec.size(), g_spec_hits.load(), g_spec_misses.load());
            g_spec_hits = 0; g_spec_misses = 0;
            g_ms_frame = g_ms_draw = g_ms_tex = g_ms_present = g_ms_gpu = 0;
            g_gpu_samples = 0;
            fflush(stderr);
            memset(&g_st, 0, sizeof g_st);
            frames0 = g_frame;
            g_st_t0 = now;
        }
    }
}

static const Nv2aBackend k_backend = {
    be_clear,
    nullptr,
    be_flip,
    be_draw_ex,
    be_present,
};

/* The Killers' Heaven splash, shown once before the game starts: about
 * three seconds with a fade in and out, skipped by any key. The picture is
 * resource 102, made by tools/make_splash.py (<u32 w><u32 h> RGBA). */
extern "C" void fob_d3d11_splash(void)
{
    HRSRC rs;
    HGLOBAL rh;
    const uint32_t *hdr;
    ID3D11Texture2D *tex = nullptr;
    ID3D11ShaderResourceView *srv = nullptr;
    ID3D11BlendState *fade = nullptr;
    D3D11_TEXTURE2D_DESC td;
    D3D11_SUBRESOURCE_DATA sd;
    D3D11_BLEND_DESC bd;
    LARGE_INTEGER t0;
    const double fade_in = 400, hold = 2200, fade_out = 400;

    if (env_int("FOB_NO_SPLASH", 0) || !device_init()) return;
    rs = FindResourceA(NULL, MAKEINTRESOURCEA(102), (LPCSTR)RT_RCDATA);
    if (!rs || !(rh = LoadResource(NULL, rs)) || !(hdr = (const uint32_t *)LockResource(rh)))
        return;
    memset(&td, 0, sizeof td);
    td.Width = hdr[0]; td.Height = hdr[1]; td.MipLevels = 1; td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM; td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_IMMUTABLE; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    sd.pSysMem = hdr + 2; sd.SysMemPitch = hdr[0] * 4; sd.SysMemSlicePitch = 0;
    if (FAILED(g_dev->CreateTexture2D(&td, &sd, &tex))) return;
    g_dev->CreateShaderResourceView(tex, nullptr, &srv);
    memset(&bd, 0, sizeof bd);
    bd.RenderTarget[0].BlendEnable = TRUE;
    bd.RenderTarget[0].SrcBlend = D3D11_BLEND_BLEND_FACTOR;
    bd.RenderTarget[0].DestBlend = D3D11_BLEND_INV_BLEND_FACTOR;
    bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ZERO;
    bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    g_dev->CreateBlendState(&bd, &fade);

    g_splash_skip = 0;
    t0 = qpc_now();
    for (;;) {
        double ms = qpc_ms(t0, qpc_now()), a;
        const float black[4] = { 0, 0, 0, 1 };
        float bf[4], sw, sh, vw, vh, aspect = (float)td.Width / (float)td.Height;
        D3D11_VIEWPORT vp;
        D3D11_MAPPED_SUBRESOURCE m;

        if (g_splash_skip || ms >= fade_in + hold + fade_out) break;
        a = ms < fade_in ? ms / fade_in : ms > fade_in + hold ? 1.0 - (ms - fade_in - hold) / fade_out : 1.0;
        if (g_resize_pending.exchange(0)) {
            g_ctx->OMSetRenderTargets(0, nullptr, nullptr);
            SAFE_RELEASE(g_bb_rtv);
            g_swap->ResizeBuffers(0, (UINT)g_client_w, (UINT)g_client_h, DXGI_FORMAT_UNKNOWN, 0);
            make_backbuffer();
        }
        g_ctx->OMSetRenderTargets(1, &g_bb_rtv, nullptr);
        {   /* white bars at the logo's own colour, faded like the picture */
            float wv = (float)a;
            const float bar[4] = { wv, wv, wv, 1 };
            g_ctx->ClearRenderTargetView(g_bb_rtv, a > 0 ? bar : black);
        }
        sw = (float)g_bb_w; sh = (float)g_bb_h;
        if (sw / sh > aspect) { vh = sh; vw = sh * aspect; } else { vw = sw; vh = sw / aspect; }
        vp.TopLeftX = (sw - vw) * 0.5f; vp.TopLeftY = (sh - vh) * 0.5f;
        vp.Width = vw; vp.Height = vh; vp.MinDepth = 0; vp.MaxDepth = 1;
        g_ctx->RSSetViewports(1, &vp);
        g_ctx->RSSetState(nullptr);
        bf[0] = bf[1] = bf[2] = bf[3] = (float)a;
        g_ctx->OMSetBlendState(fade, bf, 0xFFFFFFFFu);
        g_ctx->OMSetDepthStencilState(nullptr, 0);
        if (SUCCEEDED(g_ctx->Map(g_cb_vs, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
            float *c = (float *)m.pData;
            c[0] = 1; c[1] = 1; c[2] = c[3] = 0;
            g_ctx->Unmap(g_cb_vs, 0);
        }
        g_ctx->IASetInputLayout(nullptr);
        g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        g_ctx->VSSetShader(g_blit_vs, nullptr, 0);
        g_ctx->VSSetConstantBuffers(0, 1, &g_cb_vs);
        g_ctx->PSSetShader(g_blit_ps, nullptr, 0);
        g_ctx->PSSetShaderResources(0, 1, &srv);
        g_ctx->PSSetSamplers(0, 1, &g_blit_sampler);
        g_ctx->Draw(3, 0);
        g_swap->Present(1, 0);
    }
    {
        ID3D11ShaderResourceView *null1 = nullptr;
        g_ctx->PSSetShaderResources(0, 1, &null1);
        g_ctx->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFFu);
    }
    SAFE_RELEASE(fade); SAFE_RELEASE(srv); SAFE_RELEASE(tex);
}

extern "C" void fob_d3d11_register(void)
{
    nv2a_backend_register(&k_backend);
    fprintf(stderr, "[D3D11] GPU renderer registered\n");
}
