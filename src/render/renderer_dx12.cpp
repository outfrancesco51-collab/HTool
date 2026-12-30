/* HTool - backend Direct3D 12 nativo C++20 (SOLO Windows, vedi CMake
 * HTOOL_RENDERER_DX12). Nessun WRL: RAII COM proprio (ComPtr sotto),
 * compatibile MinGW/MSYS2 e MSVC. Nessun header d3dx12 (helper CD3DX12
 * riscritti qui in forma minima).
 *
 * Percorso attivo: offscreen texture + readback SDL_Surface, come il
 * backend OpenGL. Lo swapchain DXGI e' predisposto (create/present/
 * resize) ma non presenta di default: la UI SDL software e' l'unica
 * a presentare sulla finestra, due present sullo stesso HWND si
 * disturbano. Costo readback dichiarato in renderer_dx12.hpp e
 * docs/RENDERER_DX12.md.
 *
 * NON verificato su Windows/RTX 4060 in questa fase: serve CI Windows
 * (build+selftest) e il test di Francy con log adapter. Il log
 * [dx12] su stdout/stderr e' pensato per essere incollato nel report.
 */
#ifndef _WIN32
#error "renderer_dx12.cpp e' solo Windows: su altre piattaforme CMake compila renderer_dx12_stub.cpp"
#endif

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <d3dcompiler.h>

#include "renderer_dx12.hpp"

#include <algorithm>
#include <climits>
#include <cstdarg>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

namespace {

/* ------------------------------------------------------------------ */
/* Log + errori HRESULT                                                */
/* ------------------------------------------------------------------ */
void logf_(const char *fmt, ...)
{
    std::fprintf(stderr, "[dx12] ");
    va_list ap;
    va_start(ap, fmt);
    std::vfprintf(stderr, fmt, ap);
    va_end(ap);
    std::fprintf(stderr, "\n");
    std::fflush(stderr);
}

std::string hr_string(HRESULT hr)
{
    char buf[512] = {};
    DWORD n = FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM |
                                 FORMAT_MESSAGE_IGNORE_INSERTS,
                             nullptr, static_cast<DWORD>(hr),
                             MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
                             buf, sizeof(buf) - 1, nullptr);
    std::string msg = n ? buf : "errore sconosciuto";
    while (!msg.empty() &&
           (msg.back() == '\n' || msg.back() == '\r' || msg.back() == ' '))
        msg.pop_back();
    char code[32];
    std::snprintf(code, sizeof(code), " (0x%08lX)",
                  static_cast<unsigned long>(hr));
    return msg + code;
}

bool check(HRESULT hr, const char *what)
{
    if (SUCCEEDED(hr)) return true;
    logf_("ERRORE %s: %s", what, hr_string(hr).c_str());
    return false;
}

std::string wide_to_utf8(const WCHAR *w)
{
    if (!w || !*w) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr,
                                nullptr);
    if (n <= 1) return {};
    std::string s(static_cast<size_t>(n - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
    return s;
}

bool env_flag(const char *name)
{
    const char *v = std::getenv(name);
    return v && v[0] && std::strcmp(v, "0") != 0;
}

/* ------------------------------------------------------------------ */
/* RAII COM proprio (niente WRL, MinGW-friendly)                       */
/* ------------------------------------------------------------------ */
template <typename T>
class ComPtr {
public:
    ComPtr() = default;
    explicit ComPtr(T *p) : p_(p) {}
    ~ComPtr() { reset(); }
    ComPtr(const ComPtr &) = delete;
    ComPtr &operator=(const ComPtr &) = delete;
    ComPtr(ComPtr &&o) noexcept : p_(o.p_) { o.p_ = nullptr; }
    ComPtr &operator=(ComPtr &&o) noexcept
    {
        if (this != &o) { reset(); p_ = o.p_; o.p_ = nullptr; }
        return *this;
    }
    void reset(T *p = nullptr)
    {
        if (p_) p_->Release();
        p_ = p;
    }
    T *get() const { return p_; }
    T *operator->() const { return p_; }
    explicit operator bool() const { return p_ != nullptr; }
    /* Per le API COM che scrivono un T**: rilascia prima il vecchio. */
    T **put() { reset(); return &p_; }
    void **put_void() { return reinterpret_cast<void **>(put()); }

private:
    T *p_ = nullptr;
};

/* ------------------------------------------------------------------ */
/* Matematica minima row-major (convenzione DirectXMath/HLSL mul(v,M)) */
/* ------------------------------------------------------------------ */
struct V3 { float x, y, z; };
V3 v3(float x, float y, float z) { return {x, y, z}; }
V3 vsub(V3 a, V3 b) { return v3(a.x - b.x, a.y - b.y, a.z - b.z); }
V3 vcross(V3 a, V3 b)
{
    return v3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z,
              a.x * b.y - a.y * b.x);
}
float vdot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
V3 vnorm(V3 a)
{
    float l = std::sqrt(vdot(a, a));
    return l < 1e-8f ? v3(0, 1, 0) : v3(a.x / l, a.y / l, a.z / l);
}

struct Mat4 { float m[16]; }; /* row-major: m[riga*4+colonna] */
Mat4 mat_identity()
{
    Mat4 r = {};
    r.m[0] = r.m[5] = r.m[10] = r.m[15] = 1.0f;
    return r;
}
Mat4 mat_mul(const Mat4 &a, const Mat4 &b)
{
    Mat4 r = {};
    for (int row = 0; row < 4; row++)
        for (int col = 0; col < 4; col++) {
            float s = 0;
            for (int k = 0; k < 4; k++) s += a.m[row * 4 + k] * b.m[k * 4 + col];
            r.m[row * 4 + col] = s;
        }
    return r;
}
/* Prospettiva left-handed, clip z in [0,w] (convenzione D3D). */
Mat4 mat_persp_lh(float fov_y, float aspect, float zn, float zf)
{
    float f = 1.0f / std::tan(fov_y * 0.5f);
    Mat4 r = {};
    r.m[0] = f / aspect;
    r.m[5] = f;
    r.m[10] = zf / (zf - zn);
    r.m[11] = 1.0f;
    r.m[14] = -zn * zf / (zf - zn);
    return r;
}
Mat4 mat_look_lh(V3 eye, V3 at, V3 up)
{
    V3 f = vnorm(vsub(at, eye));
    V3 s = vnorm(vcross(up, f));
    V3 u = vcross(f, s);
    Mat4 r = mat_identity();
    r.m[0] = s.x;  r.m[1] = u.x;  r.m[2] = f.x;
    r.m[4] = s.y;  r.m[5] = u.y;  r.m[6] = f.y;
    r.m[8] = s.z;  r.m[9] = u.z;  r.m[10] = f.z;
    r.m[12] = -vdot(s, eye);
    r.m[13] = -vdot(u, eye);
    r.m[14] = -vdot(f, eye);
    return r;
}

/* ------------------------------------------------------------------ */
/* Mesh CPU procedurale indicizzata (pos3 normal3 color4, emissivo in a)*/
/* ------------------------------------------------------------------ */
struct Vertex {
    float px, py, pz;
    float nx, ny, nz;
    float r, g, b, e;
};
struct Mesh {
    std::vector<Vertex> verts;
    std::vector<uint32_t> indices;
    void tri(V3 a, V3 b, V3 c, float r, float g, float bl, float e)
    {
        V3 n = vnorm(vcross(vsub(b, a), vsub(c, a)));
        uint32_t base = static_cast<uint32_t>(verts.size());
        verts.push_back({a.x, a.y, a.z, n.x, n.y, n.z, r, g, bl, e});
        verts.push_back({b.x, b.y, b.z, n.x, n.y, n.z, r, g, bl, e});
        verts.push_back({c.x, c.y, c.z, n.x, n.y, n.z, r, g, bl, e});
        indices.push_back(base);
        indices.push_back(base + 1);
        indices.push_back(base + 2);
    }
    void quad(V3 a, V3 b, V3 c, V3 d, float r, float g, float bl, float e)
    {
        tri(a, b, c, r, g, bl, e);
        tri(a, c, d, r, g, bl, e);
    }
};

/* yaw Y, poi pitch X, poi roll Z (stessa convenzione di gl3d.c) */
V3 xform(V3 p, V3 c, float yaw, float pitch, float roll)
{
    float cy = std::cos(yaw), sy = std::sin(yaw);
    float cp = std::cos(pitch), sp = std::sin(pitch);
    float cr = std::cos(roll), sr = std::sin(roll);
    V3 a = v3(p.x * cy + p.z * sy, p.y, -p.x * sy + p.z * cy);
    V3 b = v3(a.x, a.y * cp - a.z * sp, a.y * sp + a.z * cp);
    V3 d = v3(b.x * cr - b.y * sr, b.x * sr + b.y * cr, b.z);
    return v3(d.x + c.x, d.y + c.y, d.z + c.z);
}

void mesh_box(Mesh &m, V3 c, V3 s, float yaw, float pitch, float roll,
              float r, float g, float b, float e)
{
    float x = s.x / 2, y = s.y / 2, z = s.z / 2;
    V3 p[8] = {{-x, -y, -z}, {x, -y, -z}, {x, y, -z}, {-x, y, -z},
               {-x, -y, z},  {x, -y, z},  {x, y, z},  {-x, y, z}};
    for (auto &q : p) q = xform(q, c, yaw, pitch, roll);
    static const int f[12][3] = {{0, 1, 2}, {0, 2, 3}, {5, 4, 7}, {5, 7, 6},
                                 {4, 0, 3}, {4, 3, 7}, {1, 5, 6}, {1, 6, 2},
                                 {3, 2, 6}, {3, 6, 7}, {4, 5, 1}, {4, 1, 0}};
    for (auto &t : f) m.tri(p[t[0]], p[t[1]], p[t[2]], r, g, b, e);
}

void mesh_cyl(Mesh &m, V3 c, float radius, float len, int seg, float yaw,
              float pitch, float roll, float r, float g, float b, float e)
{
    /* asse lungo X locale */
    for (int i = 0; i < seg; i++) {
        float a0 = static_cast<float>(2 * M_PI * i / seg);
        float a1 = static_cast<float>(2 * M_PI * (i + 1) / seg);
        V3 p00 = v3(-len / 2, std::cos(a0) * radius, std::sin(a0) * radius);
        V3 p01 = v3(-len / 2, std::cos(a1) * radius, std::sin(a1) * radius);
        V3 p10 = v3(len / 2, std::cos(a0) * radius, std::sin(a0) * radius);
        V3 p11 = v3(len / 2, std::cos(a1) * radius, std::sin(a1) * radius);
        m.quad(xform(p00, c, yaw, pitch, roll), xform(p10, c, yaw, pitch, roll),
               xform(p11, c, yaw, pitch, roll), xform(p01, c, yaw, pitch, roll),
               r, g, b, e);
        m.tri(xform(v3(-len / 2, 0, 0), c, yaw, pitch, roll),
              xform(p01, c, yaw, pitch, roll), xform(p00, c, yaw, pitch, roll),
              r, g, b, e);
        m.tri(xform(v3(len / 2, 0, 0), c, yaw, pitch, roll),
              xform(p10, c, yaw, pitch, roll), xform(p11, c, yaw, pitch, roll),
              r, g, b, e);
    }
}

void mesh_cone(Mesh &m, V3 c, float radius, float height, int seg, float r,
               float g, float b, float e)
{
    V3 apex = v3(c.x, c.y + height, c.z);
    for (int i = 0; i < seg; i++) {
        float a0 = static_cast<float>(2 * M_PI * i / seg);
        float a1 = static_cast<float>(2 * M_PI * (i + 1) / seg);
        V3 p0 = v3(c.x + std::cos(a0) * radius, c.y, c.z + std::sin(a0) * radius);
        V3 p1 = v3(c.x + std::cos(a1) * radius, c.y, c.z + std::sin(a1) * radius);
        m.tri(p0, p1, apex, r, g, b, e);
    }
}

/* ------------------------------------------------------------------ */
/* Geometria procedurale originale (nessun asset SCS): camion,         */
/* officina/griglia, mappa Europa stilizzata. Stesse proporzioni e     */
/* semantica configuratore del backend OpenGL, mesh indicizzata.       */
/* ------------------------------------------------------------------ */
void build_wheel(Mesh &m, V3 c, float steer, float rot, float yaw)
{
    mesh_cyl(m, c, 0.52f, 0.38f, 24, yaw + steer, 0, 0, 0.07f, 0.07f, 0.08f, 0);
    mesh_cyl(m, c, 0.27f, 0.40f, 18, yaw + steer, 0, 0, 0.62f, 0.64f, 0.67f, 0);
    for (int i = 0; i < 6; i++) {
        float a = rot + static_cast<float>(i * M_PI / 3);
        V3 p = xform(v3(0, std::cos(a) * 0.17f, std::sin(a) * 0.17f), c,
                     yaw + steer, 0, 0);
        mesh_box(m, p, v3(0.42f, 0.10f, 0.10f), yaw + steer, 0, 0,
                 0.30f, 0.31f, 0.33f, 0);
    }
}

void build_truck(Mesh &m, const SceneParams *s)
{
    float yaw = s->truck_yaw;
    V3 base = v3(s->truck_x, 0, s->truck_z);
    float cr = s->cab_color[0], cg = s->cab_color[1], cb = s->cab_color[2];
    float tr = s->trailer_color[0], tg = s->trailer_color[1],
          tb = s->trailer_color[2];
    auto L = [&](float px, float py, float pz) {
        return xform(v3(px, py, pz), base, yaw, 0, 0);
    };
    auto BOX = [&](float px, float py, float pz, float sx, float sy, float sz,
                   float r, float g, float b, float e) {
        mesh_box(m, L(px, py, pz), v3(sx, sy, sz), yaw, 0, 0, r, g, b, e);
    };
    /* telaio, serbatoi, quinta ruota */
    BOX(-0.45f, 0.85f, 0.4f, 0.18f, 0.35f, 7.2f, 0.10f, 0.10f, 0.11f, 0);
    BOX(0.45f, 0.85f, 0.4f, 0.18f, 0.35f, 7.2f, 0.10f, 0.10f, 0.11f, 0);
    mesh_cyl(m, L(-0.95f, 0.75f, 1.6f), 0.34f, 1.5f, 18,
             yaw + static_cast<float>(M_PI / 2), 0, 0, 0.62f, 0.64f, 0.67f, 0);
    mesh_cyl(m, L(0.95f, 0.75f, 1.6f), 0.34f, 1.5f, 18,
             yaw + static_cast<float>(M_PI / 2), 0, 0, 0.62f, 0.64f, 0.67f, 0);
    BOX(0, 1.12f, -0.4f, 1.5f, 0.14f, 1.6f, 0.16f, 0.16f, 0.17f, 0);
    /* cabina: bassa, alta, parabrezza inclinato, tetto, griglia, paraurti */
    BOX(0, 1.15f, 3.05f, 2.48f, 1.15f, 2.15f, cr, cg, cb, 0);
    BOX(0, 2.45f, 2.95f, 2.42f, 1.55f, 1.95f, cr, cg, cb, 0);
    mesh_box(m, L(0, 2.72f, 3.98f), v3(2.16f, 1.15f, 0.10f), yaw, -0.32f, 0,
             0.08f, 0.13f, 0.20f, 0.25f);
    BOX(-1.22f, 2.62f, 3.25f, 0.06f, 0.85f, 1.15f, 0.08f, 0.13f, 0.20f, 0.2f);
    BOX(1.22f, 2.62f, 3.25f, 0.06f, 0.85f, 1.15f, 0.08f, 0.13f, 0.20f, 0.2f);
    BOX(0, 3.32f, 2.95f, 2.46f, 0.18f, 2.0f, cr * 0.85f, cg * 0.85f, cb * 0.85f, 0);
    BOX(0, 1.18f, 4.16f, 1.85f, 0.85f, 0.10f, 0.12f, 0.12f, 0.13f, 0);
    for (int i = 0; i < 4; i++)
        BOX(0, 0.92f + i * 0.19f, 4.22f, 1.7f, 0.07f, 0.04f,
            0.55f, 0.57f, 0.60f, 0);
    BOX(0, 0.48f, 4.18f, 2.52f, 0.42f, 0.28f, 0.14f, 0.14f, 0.15f, 0);
    float hl = s->headlights ? 1.6f : 0.35f;
    BOX(-0.88f, 1.05f, 4.20f, 0.52f, 0.30f, 0.08f, 1.0f, 0.95f, 0.80f, hl);
    BOX(0.88f, 1.05f, 4.20f, 0.52f, 0.30f, 0.08f, 1.0f, 0.95f, 0.80f, hl);
    BOX(-0.88f, 0.72f, 4.20f, 0.52f, 0.14f, 0.08f, 1.0f, 0.55f, 0.10f, 0.5f);
    BOX(0.88f, 0.72f, 4.20f, 0.52f, 0.14f, 0.08f, 1.0f, 0.55f, 0.10f, 0.5f);
    /* specchi, gradini, visiera, striscia */
    BOX(-1.42f, 2.75f, 3.85f, 0.10f, 0.55f, 0.28f, 0.08f, 0.08f, 0.09f, 0);
    BOX(1.42f, 2.75f, 3.85f, 0.10f, 0.55f, 0.28f, 0.08f, 0.08f, 0.09f, 0);
    BOX(-1.18f, 0.62f, 3.55f, 0.42f, 0.10f, 0.85f, 0.30f, 0.31f, 0.33f, 0);
    BOX(1.18f, 0.62f, 3.55f, 0.42f, 0.10f, 0.85f, 0.30f, 0.31f, 0.33f, 0);
    BOX(-1.18f, 0.30f, 3.55f, 0.42f, 0.10f, 0.85f, 0.30f, 0.31f, 0.33f, 0);
    BOX(1.18f, 0.30f, 3.55f, 0.42f, 0.10f, 0.85f, 0.30f, 0.31f, 0.33f, 0);
    mesh_box(m, L(0, 3.38f, 4.05f), v3(2.3f, 0.08f, 0.55f), yaw, 0.25f, 0,
             cr * 0.8f, cg * 0.8f, cb * 0.8f, 0);
    BOX(-1.25f, 1.85f, 3.0f, 0.04f, 0.28f, 1.9f, 0.92f, 0.92f, 0.94f, 0);
    BOX(1.25f, 1.85f, 3.0f, 0.04f, 0.28f, 1.9f, 0.92f, 0.92f, 0.94f, 0);
    if (s->spoiler)
        mesh_box(m, L(0, 3.85f, 2.55f), v3(2.35f, 0.10f, 1.15f), yaw, -0.42f, 0,
                 cr * 0.9f, cg * 0.9f, cb * 0.9f, 0);
    if (s->bullbar) {
        BOX(0, 0.85f, 4.55f, 2.2f, 0.12f, 0.12f, 0.65f, 0.67f, 0.70f, 0);
        BOX(0, 1.35f, 4.55f, 2.2f, 0.12f, 0.12f, 0.65f, 0.67f, 0.70f, 0);
        BOX(-1.0f, 1.1f, 4.55f, 0.12f, 0.85f, 0.12f, 0.65f, 0.67f, 0.70f, 0);
        BOX(1.0f, 1.1f, 4.55f, 0.12f, 0.85f, 0.12f, 0.65f, 0.67f, 0.70f, 0);
        BOX(0.0f, 1.1f, 4.55f, 0.12f, 0.85f, 0.12f, 0.65f, 0.67f, 0.70f, 0);
    }
    if (s->roof_lights)
        for (int i = 0; i < 5; i++)
            BOX(-0.8f + i * 0.4f, 3.52f, 3.85f, 0.22f, 0.18f, 0.18f,
                1.0f, 0.85f, 0.55f, s->headlights ? 1.8f : 0.4f);
    if (s->side_skirts) {
        BOX(-1.22f, 0.55f, 0.2f, 0.08f, 0.75f, 3.4f, cr * 0.85f, cg * 0.85f, cb * 0.85f, 0);
        BOX(1.22f, 0.55f, 0.2f, 0.08f, 0.75f, 3.4f, cr * 0.85f, cg * 0.85f, cb * 0.85f, 0);
    }
    if (s->exhaust_stack)
        mesh_cyl(m, L(1.18f, 2.3f, 1.85f), 0.11f, 3.4f, 12, yaw, 0,
                 static_cast<float>(M_PI / 2), 0.60f, 0.62f, 0.65f, 0);
    /* rimorchi */
    if (s->trailer_type == 1) { /* cisterna */
        mesh_cyl(m, L(0, 2.05f, -4.6f), 1.18f, 8.6f, 28,
                 yaw + static_cast<float>(M_PI / 2), 0, 0, tr, tg, tb, 0);
        BOX(0, 3.30f, -4.6f, 0.8f, 0.22f, 6.5f, 0.35f, 0.36f, 0.38f, 0);
        for (int i = 0; i < 4; i++)
            mesh_cyl(m, L(0, 2.05f, -1.6f - i * 2.0f), 1.21f, 0.16f, 28,
                     yaw + static_cast<float>(M_PI / 2), 0, 0, cr, cg, cb, 0);
    } else if (s->trailer_type == 2) { /* pianale + casse */
        BOX(0, 1.35f, -4.6f, 2.55f, 0.22f, 9.2f, 0.22f, 0.22f, 0.24f, 0);
        for (int i = 0; i < 3; i++) {
            BOX(-0.6f, 2.15f, -2.2f - i * 2.4f, 1.1f, 1.4f, 2.0f,
                0.55f, 0.42f, 0.28f, 0);
            BOX(0.62f, 2.0f, -2.2f - i * 2.4f, 1.05f, 1.1f, 1.9f,
                0.35f, 0.45f, 0.55f, 0);
        }
        BOX(0, 2.2f, -0.25f, 2.55f, 1.9f, 0.12f, 0.30f, 0.31f, 0.33f, 0);
    } else { /* box / centinato */
        BOX(0, 2.55f, -4.6f, 2.58f, 2.75f, 9.2f, tr, tg, tb, 0);
        BOX(0, 3.98f, -4.6f, 2.62f, 0.14f, 9.25f, 0.85f, 0.86f, 0.88f, 0);
        BOX(-1.31f, 2.9f, -4.6f, 0.04f, 0.55f, 8.6f, cr, cg, cb, 0);
        BOX(1.31f, 2.9f, -4.6f, 0.04f, 0.55f, 8.6f, cr, cg, cb, 0);
        if (s->trailer_type == 3)
            for (int i = 0; i < 12; i++) {
                BOX(-1.31f, 2.55f, -0.6f - i * 0.72f, 0.05f, 2.6f, 0.10f,
                    tr * 0.82f, tg * 0.82f, tb * 0.82f, 0);
                BOX(1.31f, 2.55f, -0.6f - i * 0.72f, 0.05f, 2.6f, 0.10f,
                    tr * 0.82f, tg * 0.82f, tb * 0.82f, 0);
            }
        BOX(0, 2.55f, -9.24f, 2.4f, 2.6f, 0.08f, tr * 0.92f, tg * 0.92f, tb * 0.92f, 0);
        BOX(0, 2.55f, -9.30f, 0.08f, 2.6f, 0.05f, 0.25f, 0.25f, 0.27f, 0);
    }
    BOX(0, 0.95f, -4.6f, 2.2f, 0.30f, 8.8f, 0.12f, 0.12f, 0.13f, 0);
    BOX(-0.95f, 0.85f, -9.25f, 0.45f, 0.28f, 0.08f, 0.85f, 0.08f, 0.06f, 0.8f);
    BOX(0.95f, 0.85f, -9.25f, 0.45f, 0.28f, 0.08f, 0.85f, 0.08f, 0.06f, 0.8f);
    BOX(-1.05f, 0.45f, -0.9f, 0.12f, 0.9f, 0.12f, 0.30f, 0.31f, 0.33f, 0);
    BOX(1.05f, 0.45f, -0.9f, 0.12f, 0.9f, 0.12f, 0.30f, 0.31f, 0.33f, 0);
    build_wheel(m, L(-1.08f, 0.52f, 3.15f), s->steer, s->wheel_rot, yaw);
    build_wheel(m, L(1.08f, 0.52f, 3.15f), s->steer, s->wheel_rot, yaw);
    build_wheel(m, L(-1.08f, 0.52f, 0.15f), 0, s->wheel_rot, yaw);
    build_wheel(m, L(1.08f, 0.52f, 0.15f), 0, s->wheel_rot, yaw);
    build_wheel(m, L(-1.08f, 0.52f, -6.9f), 0, s->wheel_rot, yaw);
    build_wheel(m, L(1.08f, 0.52f, -6.9f), 0, s->wheel_rot, yaw);
    build_wheel(m, L(-1.08f, 0.52f, -8.25f), 0, s->wheel_rot, yaw);
    build_wheel(m, L(1.08f, 0.52f, -8.25f), 0, s->wheel_rot, yaw);
}

void build_environment(Mesh &m, const SceneParams *s)
{
    /* piazzale asfalto + griglia di riferimento + segnaletica */
    m.quad(v3(-90, 0, -90), v3(90, 0, -90), v3(90, 0, 90), v3(-90, 0, 90),
           0.16f, 0.16f, 0.17f, 0);
    for (int i = -15; i <= 15; i++) {
        mesh_box(m, v3(i * 6.0f, 0.015f, 0), v3(0.06f, 0.02f, 180), 0, 0, 0,
                 0.24f, 0.24f, 0.26f, 0);
        mesh_box(m, v3(0, 0.015f, i * 6.0f), v3(180, 0.02f, 0.06f), 0, 0, 0,
                 0.24f, 0.24f, 0.26f, 0);
    }
    for (int i = -8; i <= 8; i++) {
        mesh_box(m, v3(0, 0.03f, i * 6.0f), v3(0.28f, 0.03f, 3.0f), 0, 0, 0,
                 0.92f, 0.92f, 0.90f, 0);
        mesh_box(m, v3(-7, 0.03f, i * 6.0f), v3(0.22f, 0.03f, 5.6f), 0, 0, 0,
                 0.85f, 0.70f, 0.15f, 0);
        mesh_box(m, v3(7, 0.03f, i * 6.0f), v3(0.22f, 0.03f, 5.6f), 0, 0, 0,
                 0.85f, 0.70f, 0.15f, 0);
    }
    /* capannone officina */
    mesh_box(m, v3(-22, 4.5f, -8), v3(18, 9, 26), 0, 0, 0,
             0.42f, 0.44f, 0.47f, 0);
    mesh_box(m, v3(-22, 9.4f, -8), v3(19, 0.8f, 27), 0, 0, 0,
             0.20f, 0.20f, 0.22f, 0);
    for (int i = 0; i < 4; i++)
        mesh_box(m, v3(-12.9f, 2.6f, -17 + i * 6.0f), v3(0.15f, 5.2f, 4.6f),
                 0, 0, 0, 0.55f, 0.58f, 0.62f, 0);
    mesh_box(m, v3(-12.9f, 7.6f, -8), v3(0.15f, 1.4f, 20), 0, 0, 0,
             0.10f, 0.16f, 0.24f, 0.3f);
    static const float cont[5][5] = {
        {16, -16, 0.15f, 0.35f, 0.55f}, {16, -9, 0.55f, 0.20f, 0.15f},
        {16, -2, 0.18f, 0.45f, 0.30f},  {22, -12, 0.45f, 0.45f, 0.48f},
        {-18, 14, 0.20f, 0.30f, 0.50f}};
    for (auto &c : cont) {
        mesh_box(m, v3(c[0], 1.45f, c[1]), v3(2.6f, 2.9f, 6.2f), 0, 0, 0,
                 c[2], c[3], c[4], 0);
        for (int k = 0; k < 7; k++)
            mesh_box(m, v3(c[0] - 1.32f, 1.45f, c[1] - 2.7f + k * 0.9f),
                     v3(0.06f, 2.7f, 0.28f), 0, 0, 0, c[2] * 0.8f,
                     c[3] * 0.8f, c[4] * 0.8f, 0);
    }
    for (int i = 0; i < 8; i++) {
        float x = -5.5f + (i % 2) * 11.0f, z = -18 + i * 5.0f;
        mesh_cone(m, v3(x, 0, z), 0.32f, 0.85f, 12, 0.90f, 0.38f, 0.08f, 0);
        mesh_box(m, v3(x, 0.42f, z), v3(0.42f, 0.16f, 0.42f), 0, 0, 0,
                 0.95f, 0.95f, 0.95f, 0);
    }
    for (int i = 0; i < 4; i++) {
        float x = i % 2 ? 11.0f : -11.0f, z = -20 + i * 13.0f;
        mesh_cyl(m, v3(x, 3.2f, z), 0.09f, 6.4f, 8, 0, 0,
                 static_cast<float>(M_PI / 2), 0.30f, 0.31f, 0.33f, 0);
        mesh_box(m, v3(x, 6.5f, z), v3(0.9f, 0.18f, 0.4f), 0, 0, 0,
                 1.0f, 0.92f, 0.70f, s->headlights ? 1.2f : 0.25f);
    }
    for (int i = 0; i < 10; i++) {
        float x = -34 + i * 7.5f;
        mesh_cyl(m, v3(x, 1.1f, 26), 0.16f, 2.2f, 8, 0, 0,
                 static_cast<float>(M_PI / 2), 0.35f, 0.24f, 0.15f, 0);
        mesh_cone(m, v3(x, 1.8f, 26), 1.7f, 4.6f, 10, 0.14f, 0.34f, 0.18f, 0);
        mesh_cone(m, v3(x, 3.6f, 26), 1.2f, 3.4f, 10, 0.17f, 0.40f, 0.21f, 0);
    }
    for (int i = 0; i < 7; i++)
        mesh_cone(m, v3(-75 + i * 25.0f, 0, -78), 20,
                  17 + (i % 3) * 6.0f, 7, 0.36f, 0.42f, 0.52f, 0);
    for (int i = 0; i < 6; i++) {
        float x = -55 + i * 21.0f + std::sin(s->time_s * 0.05f + i) * 2.0f;
        mesh_box(m, v3(x, 30 + (i % 3) * 4.0f, -55 - (i % 2) * 18.0f),
                 v3(15, 2.2f, 6), 0, 0, 0, 0.96f, 0.97f, 0.99f, 0.15f);
    }
    mesh_cyl(m, v3(13, 0.18f, 9), 4.2f, 0.36f, 36, 0, 0,
             static_cast<float>(M_PI / 2), 0.24f, 0.25f, 0.27f, 0);
}

V3 city_pos(double lat, double lon)
{
    return v3(static_cast<float>(lon - 10.0) * 3.4f, 0,
              static_cast<float>(48.5 - lat) * 4.4f);
}

void build_map(Mesh &m, const MapCity *cities, int city_count,
               const int (*routes)[2], int route_count, const MapParams *map)
{
    /* mare + piattaforma continente stilizzata originale + graticola */
    m.quad(v3(-160, -0.4f, -120), v3(160, -0.4f, -120), v3(160, -0.4f, 120),
           v3(-160, -0.4f, 120), 0.08f, 0.20f, 0.34f, 0);
    mesh_box(m, v3(2, 0, 2), v3(150, 1.2f, 96), 0, 0, 0,
             0.20f, 0.34f, 0.22f, 0);
    for (int i = -10; i <= 10; i++) {
        mesh_box(m, v3(i * 12.0f, 0.65f, 0), v3(0.08f, 0.05f, 96), 0, 0, 0,
                 0.30f, 0.44f, 0.32f, 0);
        mesh_box(m, v3(0, 0.65f, i * 9.0f), v3(150, 0.05f, 0.08f), 0, 0, 0,
                 0.30f, 0.44f, 0.32f, 0);
    }
    /* rotte come nastri sollevati; selezionata evidenziata */
    for (int i = 0; i < route_count; i++) {
        int a = routes[i][0], b = routes[i][1];
        if (a < 0 || b < 0 || a >= city_count || b >= city_count) continue;
        V3 pa = city_pos(cities[a].lat, cities[a].lon);
        V3 pb = city_pos(cities[b].lat, cities[b].lon);
        bool sel = (a == map->from && b == map->to) ||
                   (a == map->to && b == map->from);
        V3 mid = v3((pa.x + pb.x) / 2, sel ? 1.5f : 1.0f, (pa.z + pb.z) / 2);
        float len = std::sqrt((pb.x - pa.x) * (pb.x - pa.x) +
                              (pb.z - pa.z) * (pb.z - pa.z));
        float yaw = std::atan2(pb.x - pa.x, pb.z - pa.z);
        mesh_box(m, mid, v3(sel ? 0.9f : 0.45f, 0.18f, len), yaw, 0, 0,
                 sel ? 1.0f : 0.75f, sel ? 0.62f : 0.72f,
                 sel ? 0.15f : 0.30f, sel ? 0.55f : 0.08f);
    }
    /* marker citta' pulsanti + mini-camion sulla rotta selezionata */
    for (int i = 0; i < city_count; i++) {
        V3 p = city_pos(cities[i].lat, cities[i].lon);
        bool sel = i == map->from || i == map->to;
        float pulse = 1.0f + 0.18f * std::sin(map->time_s * 3.0f + i);
        mesh_cyl(m, v3(p.x, 1.6f, p.z), (sel ? 1.15f : 0.75f) * pulse, 2.2f,
                 18, 0, 0, static_cast<float>(M_PI / 2),
                 sel ? 1.0f : 0.92f, sel ? 0.62f : 0.92f,
                 sel ? 0.15f : 0.94f, sel ? 0.7f : 0.15f);
        mesh_box(m, v3(p.x, 3.1f, p.z), v3(0.5f, 1.0f, 0.5f), 0, 0, 0,
                 0.92f, 0.92f, 0.94f, 0.2f);
    }
    if (map->from >= 0 && map->to >= 0 && map->from < city_count &&
        map->to < city_count) {
        V3 pa = city_pos(cities[map->from].lat, cities[map->from].lon);
        V3 pb = city_pos(cities[map->to].lat, cities[map->to].lon);
        float t = map->anim_t < 0 ? 0 : map->anim_t > 1 ? 1 : map->anim_t;
        V3 p = v3(pa.x + (pb.x - pa.x) * t, 2.3f, pa.z + (pb.z - pa.z) * t);
        float yaw = std::atan2(pb.x - pa.x, pb.z - pa.z);
        mesh_box(m, p, v3(1.6f, 1.1f, 3.6f), yaw, 0, 0,
                 0.92f, 0.92f, 0.94f, 0.1f);
        mesh_box(m, xform(v3(0, 0.25f, 2.2f), p, yaw, 0, 0),
                 v3(1.5f, 1.3f, 1.2f), yaw, 0, 0, 0.75f, 0.10f, 0.12f, 0.1f);
    }
}

/* ------------------------------------------------------------------ */
/* HLSL embedded, compilato a runtime con D3DCompile (vs/ps 5.0).      */
/* Errori di compilazione loggati con il blob diagnostico completo.    */
/* ------------------------------------------------------------------ */
const char *kHlsl = R"HLSL(
cbuffer Frame : register(b0)
{
    float4x4 viewProj;
    float4 lightDir;   /* xyz direzione verso il sole */
    float4 camPos;     /* xyz */
    float4 fog;        /* rgb colore, a densita' (0 = off) */
    float4 misc;       /* x tempo, y fari, z qualita', w libero */
};
cbuffer Draw : register(b1)
{
    float4x4 model;    /* root constants, identita' nel percorso attuale */
};
struct VSIn
{
    float3 pos    : POSITION;
    float3 normal : NORMAL;
    float4 color  : COLOR;
};
struct VSOut
{
    float4 clip   : SV_Position;
    float3 world  : TEXCOORD0;
    float3 normal : TEXCOORD1;
    float4 color  : TEXCOORD2;
};
VSOut VSMain(VSIn i)
{
    VSOut o;
    float4 world = mul(float4(i.pos, 1.0), model);
    o.world = world.xyz;
    o.clip = mul(world, viewProj);
    /* normale con sola rotazione/scala uniforme dichiarata */
    o.normal = normalize(mul(float4(i.normal, 0.0), model).xyz);
    o.color = i.color;
    return o;
}
float4 PSMain(VSOut i) : SV_Target
{
    float3 n = normalize(i.normal);
    float3 l = normalize(lightDir.xyz);
    float3 v = normalize(camPos.xyz - i.world);
    float diff = saturate(dot(n, l));
    float hemi = 0.5 + 0.5 * n.y;
    float3 ambient = lerp(float3(0.16, 0.15, 0.14),
                          float3(0.42, 0.50, 0.62), hemi);
    float3 sun = float3(1.05, 0.98, 0.88) * diff;
    float3 h = normalize(l + v);
    float spec = pow(saturate(dot(n, h)), 42.0) * 0.28;
    float3 col = i.color.rgb * (ambient + sun) + spec;
    col += i.color.rgb * i.color.a;          /* emissivo (fari, marker) */
    float dist = length(camPos.xyz - i.world);
    float f = 1.0 - exp(-fog.a * fog.a * dist * dist * 0.00012);
    col = lerp(col, fog.rgb, saturate(f));
    col = pow(col, 0.92);                    /* tonemap leggero dichiarato */
    return float4(col, 1.0);
}
)HLSL";

struct FrameConstants {
    float view_proj[16];
    float light_dir[4];
    float cam_pos[4];
    float fog[4];
    float misc[4];
};
static_assert(sizeof(FrameConstants) <= 256, "CBV slot 256 byte");

constexpr int kFramesInFlight = 2;
constexpr DXGI_FORMAT kColorFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
constexpr DXGI_FORMAT kDepthFormat = DXGI_FORMAT_D32_FLOAT;

UINT align_up(UINT v, UINT a) { return (v + a - 1) & ~(a - 1); }

D3D12_HEAP_PROPERTIES heap_props(D3D12_HEAP_TYPE type)
{
    D3D12_HEAP_PROPERTIES p = {};
    p.Type = type;
    p.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
    p.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
    return p;
}
D3D12_RESOURCE_DESC buffer_desc(UINT64 bytes)
{
    D3D12_RESOURCE_DESC d = {};
    d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    d.Width = bytes;
    d.Height = 1;
    d.DepthOrArraySize = 1;
    d.MipLevels = 1;
    d.Format = DXGI_FORMAT_UNKNOWN;
    d.SampleDesc.Count = 1;
    d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    return d;
}
D3D12_RESOURCE_DESC texture_desc(UINT w, UINT h, DXGI_FORMAT fmt,
                                 D3D12_RESOURCE_FLAGS flags)
{
    D3D12_RESOURCE_DESC d = {};
    d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    d.Width = w;
    d.Height = h;
    d.DepthOrArraySize = 1;
    d.MipLevels = 1;
    d.Format = fmt;
    d.SampleDesc.Count = 1;
    d.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    d.Flags = flags;
    return d;
}
void barrier(ID3D12GraphicsCommandList *list, ID3D12Resource *res,
             D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after)
{
    D3D12_RESOURCE_BARRIER b = {};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = res;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = before;
    b.Transition.StateAfter = after;
    list->ResourceBarrier(1, &b);
}

/* ------------------------------------------------------------------ */
/* Renderer DX12                                                       */
/* ------------------------------------------------------------------ */
class Renderer {
public:
    bool init(SDL_Window *window, bool debug_layer);
    void shutdown();
    bool ready() const { return device_ && pso_; }
    const std::string &adapter_name() const { return adapter_name_; }
    const std::string &status() const { return status_; }
    bool resize(int w, int h);
    SDL_Surface *render(const Mesh &mesh, const Mat4 &view_proj, V3 eye,
                        const float clear_rgb[3], float fog_density,
                        float time_s, bool headlights, int quality);

private:
    bool create_device_and_queue(bool debug_layer);
    bool create_heaps_and_pso();
    bool create_frame_resources();
    bool ensure_upload_buffers(size_t vb_bytes, size_t ib_bytes);
    bool wait_idle(const char *what);
    /* Swapchain predisposto: non presenta nel percorso offscreen. */
    bool create_swapchain(HWND hwnd, int w, int h);
    bool present_swapchain();
    bool resize_swapchain(int w, int h);

    ComPtr<IDXGIFactory4> factory_;
    ComPtr<IDXGIAdapter1> adapter_;
    ComPtr<ID3D12Device> device_;
    ComPtr<ID3D12CommandQueue> queue_;
    ComPtr<ID3D12CommandAllocator> allocators_[kFramesInFlight];
    ComPtr<ID3D12GraphicsCommandList> list_;
    ComPtr<ID3D12RootSignature> root_sig_;
    ComPtr<ID3D12PipelineState> pso_;
    ComPtr<ID3D12DescriptorHeap> rtv_heap_;
    ComPtr<ID3D12DescriptorHeap> dsv_heap_;
    ComPtr<ID3D12DescriptorHeap> cbv_srv_heap_; /* shader-visible */
    UINT rtv_stride_ = 0, dsv_stride_ = 0, cbv_stride_ = 0;

    ComPtr<ID3D12Resource> color_rt_;
    ComPtr<ID3D12Resource> depth_;
    ComPtr<ID3D12Resource> readback_;
    UINT readback_row_pitch_ = 0;
    int width_ = 0, height_ = 0;

    ComPtr<ID3D12Resource> vb_, ib_, cb_;
    size_t vb_capacity_ = 0, ib_capacity_ = 0;
    uint8_t *vb_mapped_ = nullptr, *ib_mapped_ = nullptr,
            *cb_mapped_ = nullptr;

    ComPtr<ID3D12Fence> fence_;
    HANDLE fence_event_ = nullptr;
    UINT64 fence_value_ = 0;
    int frame_index_ = 0;

    /* swapchain predisposto (2 backbuffer) */
    ComPtr<IDXGISwapChain1> swapchain_;
    ComPtr<ID3D12DescriptorHeap> swap_rtv_heap_;
    ComPtr<ID3D12Resource> swap_buffers_[2];
    HWND hwnd_ = nullptr;

    std::string adapter_name_ = "Direct3D 12 non inizializzato";
    std::string status_ = "DX12 non inizializzato";
    std::string feature_level_ = "?";
    bool debug_layer_ = false;
};

int adapter_score(const DXGI_ADAPTER_DESC1 &d, const std::string &name)
{
    if (d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) return -1000;
    int score = 0;
    if (d.VendorId == 0x10DE) score += 120;       /* NVIDIA */
    else if (d.VendorId == 0x1002) score += 110;  /* AMD */
    else if (d.VendorId == 0x8086) score += 20;   /* Intel (spesso iGPU) */
    if (name.find("RTX") != std::string::npos) score += 60;
    if (name.find("GTX") != std::string::npos) score += 35;
    if (name.find("Radeon RX") != std::string::npos) score += 45;
    double vram_gb = static_cast<double>(d.DedicatedVideoMemory) /
                     (1024.0 * 1024.0 * 1024.0);
    score += static_cast<int>(std::min(vram_gb, 24.0) * 4);
    if (d.DedicatedVideoMemory == 0) score -= 40; /* shared-only: iGPU */
    return score;
}

const char *feature_level_name(D3D_FEATURE_LEVEL fl)
{
    switch (fl) {
    case D3D_FEATURE_LEVEL_12_1: return "12_1";
    case D3D_FEATURE_LEVEL_12_0: return "12_0";
    case D3D_FEATURE_LEVEL_11_1: return "11_1";
    case D3D_FEATURE_LEVEL_11_0: return "11_0";
    default: return "?";
    }
}

bool Renderer::create_device_and_queue(bool debug_layer)
{
    if (debug_layer) {
        ComPtr<ID3D12Debug> debug;
        if (SUCCEEDED(D3D12GetDebugInterface(IID_ID3D12Debug,
                                             debug.put_void()))) {
            debug->EnableDebugLayer();
            debug_layer_ = true;
            logf_("debug layer D3D12 abilitato");
        } else {
            logf_("debug layer richiesto ma non disponibile "
                  "(Graphics Tools non installati?): continuo senza");
        }
    }
    UINT factory_flags = debug_layer_ ? DXGI_CREATE_FACTORY_DEBUG : 0;
    if (!check(CreateDXGIFactory2(factory_flags, IID_IDXGIFactory4,
                                  factory_.put_void()),
               "CreateDXGIFactory2"))
        return false;

    struct Candidate {
        ComPtr<IDXGIAdapter1> adapter;
        DXGI_ADAPTER_DESC1 desc;
        std::string name;
        int score;
    };
    std::vector<Candidate> candidates;
    for (UINT i = 0;; i++) {
        ComPtr<IDXGIAdapter1> ad;
        HRESULT hr = factory_->EnumAdapters1(i, ad.put());
        if (hr == DXGI_ERROR_NOT_FOUND) break;
        if (FAILED(hr)) {
            logf_("EnumAdapters1(%u): %s", i, hr_string(hr).c_str());
            break;
        }
        DXGI_ADAPTER_DESC1 desc = {};
        if (FAILED(ad->GetDesc1(&desc))) continue;
        Candidate c;
        c.name = wide_to_utf8(desc.Description);
        c.desc = desc;
        c.score = adapter_score(desc, c.name);
        logf_("adapter[%u] \"%s\" vendor=0x%04X device=0x%04X VRAM=%.0f MB "
              "shared=%.0f MB flags=0x%X score=%d",
              i, c.name.c_str(), desc.VendorId, desc.DeviceId,
              desc.DedicatedVideoMemory / (1024.0 * 1024.0),
              desc.SharedSystemMemory / (1024.0 * 1024.0), desc.Flags,
              c.score);
        c.adapter = std::move(ad);
        candidates.push_back(std::move(c));
    }
    std::sort(candidates.begin(), candidates.end(),
              [](const Candidate &a, const Candidate &b) {
                  return a.score > b.score;
              });

    static const D3D_FEATURE_LEVEL kLevels[] = {
        D3D_FEATURE_LEVEL_12_1, D3D_FEATURE_LEVEL_12_0,
        D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    for (auto &c : candidates) {
        if (c.desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) continue;
        for (D3D_FEATURE_LEVEL fl : kLevels) {
            ComPtr<ID3D12Device> dev;
            HRESULT hr = D3D12CreateDevice(c.adapter.get(), fl,
                                           IID_ID3D12Device, dev.put_void());
            if (SUCCEEDED(hr)) {
                device_ = std::move(dev);
                adapter_ = std::move(c.adapter);
                adapter_name_ = c.name;
                feature_level_ = feature_level_name(fl);
                logf_("adapter scelto: \"%s\" feature level %s%s",
                      adapter_name_.c_str(), feature_level_.c_str(),
                      &c == &candidates.front()
                          ? " (preferita discreta)"
                          : " (FALLBACK dichiarato: la preferita ha "
                            "fallito D3D12CreateDevice)");
                break;
            }
            logf_("D3D12CreateDevice \"%s\" FL %s fallito: %s",
                  c.name.c_str(), feature_level_name(fl),
                  hr_string(hr).c_str());
        }
        if (device_) break;
    }
    if (!device_) {
        /* Ultimo fallback dichiarato: WARP software. */
        ComPtr<IDXGIAdapter> warp;
        if (SUCCEEDED(factory_->EnumWarpAdapter(IID_IDXGIAdapter,
                                                warp.put_void()))) {
            for (D3D_FEATURE_LEVEL fl : kLevels) {
                ComPtr<ID3D12Device> dev;
                if (SUCCEEDED(D3D12CreateDevice(warp.get(), fl,
                                                IID_ID3D12Device,
                                                dev.put_void()))) {
                    device_ = std::move(dev);
                    adapter_name_ = "WARP (software, fallback dichiarato)";
                    feature_level_ = feature_level_name(fl);
                    logf_("FALLBACK WARP software, feature level %s",
                          feature_level_.c_str());
                    break;
                }
            }
        }
    }
    if (!device_) {
        status_ = "DX12: nessun adapter utilizzabile, fallback OpenGL";
        logf_("%s", status_.c_str());
        return false;
    }

    D3D12_COMMAND_QUEUE_DESC qd = {};
    qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    qd.Priority = D3D12_COMMAND_QUEUE_PRIORITY_NORMAL;
    qd.Flags = D3D12_COMMAND_QUEUE_FLAG_NONE;
    if (!check(device_->CreateCommandQueue(&qd, IID_ID3D12CommandQueue,
                                           queue_.put_void()),
               "CreateCommandQueue"))
        return false;
    for (int i = 0; i < kFramesInFlight; i++)
        if (!check(device_->CreateCommandAllocator(
                       D3D12_COMMAND_LIST_TYPE_DIRECT,
                       IID_ID3D12CommandAllocator, allocators_[i].put_void()),
                   "CreateCommandAllocator"))
            return false;
    if (!check(device_->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT,
                                          allocators_[0].get(), nullptr,
                                          IID_ID3D12GraphicsCommandList,
                                          list_.put_void()),
               "CreateCommandList"))
        return false;
    if (!check(list_->Close(), "command list iniziale Close")) return false;
    if (!check(device_->CreateFence(0, D3D12_FENCE_FLAG_NONE,
                                    IID_ID3D12Fence, fence_.put_void()),
               "CreateFence"))
        return false;
    fence_event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!fence_event_) {
        logf_("CreateEventW fence fallito: %s",
              hr_string(HRESULT_FROM_WIN32(GetLastError())).c_str());
        return false;
    }
    return true;
}

bool Renderer::create_heaps_and_pso()
{
    auto make_heap = [&](D3D12_DESCRIPTOR_HEAP_TYPE type, UINT count,
                         D3D12_DESCRIPTOR_HEAP_FLAGS flags,
                         ComPtr<ID3D12DescriptorHeap> &heap, UINT &stride,
                         const char *what) {
        D3D12_DESCRIPTOR_HEAP_DESC d = {};
        d.Type = type;
        d.NumDescriptors = count;
        d.Flags = flags;
        if (!check(device_->CreateDescriptorHeap(
                       &d, IID_ID3D12DescriptorHeap, heap.put_void()), what))
            return false;
        stride = device_->GetDescriptorHandleIncrementSize(type);
        return true;
    };
    if (!make_heap(D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1,
                   D3D12_DESCRIPTOR_HEAP_FLAG_NONE, rtv_heap_, rtv_stride_,
                   "RTV heap"))
        return false;
    if (!make_heap(D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 1,
                   D3D12_DESCRIPTOR_HEAP_FLAG_NONE, dsv_heap_, dsv_stride_,
                   "DSV heap"))
        return false;
    /* CBV per frame (2) + slot SRV riservati per texture future. */
    if (!make_heap(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 16,
                   D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, cbv_srv_heap_,
                   cbv_stride_, "CBV/SRV heap"))
        return false;

    /* Root signature: [0] tabella CBV b0, [1] root constants b1 (model). */
    D3D12_DESCRIPTOR_RANGE range = {};
    range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_CBV;
    range.NumDescriptors = 1;
    range.BaseShaderRegister = 0;
    range.OffsetInDescriptorsFromTableStart = 0;
    D3D12_ROOT_PARAMETER params[2] = {};
    params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[0].DescriptorTable.NumDescriptorRanges = 1;
    params[0].DescriptorTable.pDescriptorRanges = &range;
    params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    params[1].Constants.ShaderRegister = 1;
    params[1].Constants.Num32BitValues = 16;
    params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;
    D3D12_ROOT_SIGNATURE_DESC rsd = {};
    rsd.NumParameters = 2;
    rsd.pParameters = params;
    rsd.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
    ComPtr<ID3DBlob> sig_blob, sig_err;
    HRESULT hr = D3D12SerializeRootSignature(
        &rsd, D3D_ROOT_SIGNATURE_VERSION_1, sig_blob.put(), sig_err.put());
    if (FAILED(hr)) {
        logf_("D3D12SerializeRootSignature: %s %s", hr_string(hr).c_str(),
              sig_err ? static_cast<const char *>(sig_err->GetBufferPointer())
                      : "");
        return false;
    }
    if (!check(device_->CreateRootSignature(
                   0, sig_blob->GetBufferPointer(), sig_blob->GetBufferSize(),
                   IID_ID3D12RootSignature, root_sig_.put_void()),
               "CreateRootSignature"))
        return false;

    auto compile = [&](const char *entry, const char *target,
                       ComPtr<ID3DBlob> &out) {
        ComPtr<ID3DBlob> err;
        UINT flags = D3DCOMPILE_ENABLE_STRICTNESS;
        if (debug_layer_) flags |= D3DCOMPILE_DEBUG | D3DCOMPILE_SKIP_OPTIMIZATION;
        HRESULT chr = D3DCompile(kHlsl, std::strlen(kHlsl), "htool_dx12.hlsl",
                                 nullptr, nullptr, entry, target, flags, 0,
                                 out.put(), err.put());
        if (err && err->GetBufferSize() > 1)
            logf_("D3DCompile %s/%s diagnostica:\n%s", entry, target,
                  static_cast<const char *>(err->GetBufferPointer()));
        if (FAILED(chr)) {
            logf_("ERRORE D3DCompile %s/%s: %s", entry, target,
                  hr_string(chr).c_str());
            return false;
        }
        logf_("shader %s (%s) compilato, %zu byte DXBC", entry, target,
              out->GetBufferSize());
        return true;
    };
    ComPtr<ID3DBlob> vs, ps;
    if (!compile("VSMain", "vs_5_0", vs)) return false;
    if (!compile("PSMain", "ps_5_0", ps)) return false;

    static const D3D12_INPUT_ELEMENT_DESC kLayout[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0,
         D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12,
         D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 24,
         D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
    };
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pso = {};
    pso.pRootSignature = root_sig_.get();
    pso.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
    pso.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
    pso.BlendState.AlphaToCoverageEnable = FALSE;
    pso.BlendState.IndependentBlendEnable = FALSE;
    auto &rt_blend = pso.BlendState.RenderTarget[0];
    rt_blend.BlendEnable = FALSE;
    rt_blend.LogicOpEnable = FALSE;
    rt_blend.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    pso.SampleMask = UINT_MAX;
    pso.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    /* Cull NONE dichiarato: mesh procedurali con winding misto. */
    pso.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    pso.RasterizerState.FrontCounterClockwise = FALSE;
    pso.RasterizerState.DepthClipEnable = TRUE;
    pso.DepthStencilState.DepthEnable = TRUE;
    pso.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
    pso.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS;
    pso.DepthStencilState.StencilEnable = FALSE;
    pso.InputLayout = {kLayout, 3};
    pso.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pso.NumRenderTargets = 1;
    pso.RTVFormats[0] = kColorFormat;
    pso.DSVFormat = kDepthFormat;
    pso.SampleDesc.Count = 1;
    if (!check(device_->CreateGraphicsPipelineState(
                   &pso, IID_ID3D12PipelineState, pso_.put_void()),
               "CreateGraphicsPipelineState"))
        return false;
    return true;
}

bool Renderer::create_frame_resources()
{
    /* Constant buffer upload, uno slot 256B per frame in flight. */
    auto heap = heap_props(D3D12_HEAP_TYPE_UPLOAD);
    auto desc = buffer_desc(256ull * kFramesInFlight);
    if (!check(device_->CreateCommittedResource(
                   &heap, D3D12_HEAP_FLAG_NONE, &desc,
                   D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                   IID_ID3D12Resource, cb_.put_void()),
               "constant buffer"))
        return false;
    D3D12_RANGE read_none = {0, 0};
    void *mapped = nullptr;
    if (!check(cb_->Map(0, &read_none, &mapped), "Map constant buffer"))
        return false;
    cb_mapped_ = static_cast<uint8_t *>(mapped);
    D3D12_CPU_DESCRIPTOR_HANDLE cpu =
        cbv_srv_heap_->GetCPUDescriptorHandleForHeapStart();
    for (int i = 0; i < kFramesInFlight; i++) {
        D3D12_CONSTANT_BUFFER_VIEW_DESC cbv = {};
        cbv.BufferLocation = cb_->GetGPUVirtualAddress() + 256ull * i;
        cbv.SizeInBytes = 256;
        D3D12_CPU_DESCRIPTOR_HANDLE h = cpu;
        h.ptr += static_cast<SIZE_T>(cbv_stride_) * i;
        device_->CreateConstantBufferView(&cbv, h);
    }
    return true;
}

bool Renderer::wait_idle(const char *what)
{
    if (!queue_ || !fence_) return true;
    UINT64 value = ++fence_value_;
    if (!check(queue_->Signal(fence_.get(), value), what)) return false;
    if (fence_->GetCompletedValue() < value) {
        if (!check(fence_->SetEventOnCompletion(value, fence_event_), what))
            return false;
        DWORD wr = WaitForSingleObject(fence_event_, 10000);
        if (wr != WAIT_OBJECT_0) {
            HRESULT removed = device_->GetDeviceRemovedReason();
            logf_("ERRORE attesa fence (%s) wr=%lu deviceRemoved=%s", what,
                  wr, hr_string(removed).c_str());
            return false;
        }
    }
    return true;
}

bool Renderer::resize(int w, int h)
{
    if (!device_ || w < 16 || h < 16) return false;
    if (color_rt_ && w == width_ && h == height_) return true;
    if (!wait_idle("resize")) return false;
    color_rt_.reset();
    depth_.reset();
    readback_.reset();
    width_ = w;
    height_ = h;

    auto default_heap = heap_props(D3D12_HEAP_TYPE_DEFAULT);
    D3D12_CLEAR_VALUE clear = {};
    clear.Format = kColorFormat;
    clear.Color[3] = 1.0f;
    auto color_desc = texture_desc(static_cast<UINT>(w), static_cast<UINT>(h),
                                   kColorFormat,
                                   D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
    if (!check(device_->CreateCommittedResource(
                   &default_heap, D3D12_HEAP_FLAG_NONE, &color_desc,
                   D3D12_RESOURCE_STATE_COMMON, &clear, IID_ID3D12Resource,
                   color_rt_.put_void()),
               "offscreen render target"))
        return false;
    device_->CreateRenderTargetView(
        color_rt_.get(), nullptr,
        rtv_heap_->GetCPUDescriptorHandleForHeapStart());

    D3D12_CLEAR_VALUE depth_clear = {};
    depth_clear.Format = kDepthFormat;
    depth_clear.DepthStencil.Depth = 1.0f;
    auto depth_desc = texture_desc(static_cast<UINT>(w), static_cast<UINT>(h),
                                   kDepthFormat,
                                   D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL);
    if (!check(device_->CreateCommittedResource(
                   &default_heap, D3D12_HEAP_FLAG_NONE, &depth_desc,
                   D3D12_RESOURCE_STATE_DEPTH_WRITE, &depth_clear,
                   IID_ID3D12Resource, depth_.put_void()),
               "depth buffer"))
        return false;
    device_->CreateDepthStencilView(
        depth_.get(), nullptr,
        dsv_heap_->GetCPUDescriptorHandleForHeapStart());

    readback_row_pitch_ = align_up(static_cast<UINT>(w) * 4,
                                   D3D12_TEXTURE_DATA_PITCH_ALIGNMENT);
    auto rb_heap = heap_props(D3D12_HEAP_TYPE_READBACK);
    auto rb_desc = buffer_desc(static_cast<UINT64>(readback_row_pitch_) * h);
    if (!check(device_->CreateCommittedResource(
                   &rb_heap, D3D12_HEAP_FLAG_NONE, &rb_desc,
                   D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                   IID_ID3D12Resource, readback_.put_void()),
               "readback buffer"))
        return false;
    logf_("target offscreen %dx%d (RTV+DSV+readback pitch %u)", w, h,
          readback_row_pitch_);
    if (swapchain_) resize_swapchain(w, h);
    return true;
}

/* --- Swapchain predisposto: creato solo con HTOOL_DX12_SWAPCHAIN=1.
 * present_swapchain() NON e' chiamato dal percorso offscreen: per
 * usarlo serve renderizzare nei backbuffer invece che nella texture
 * offscreen e smettere di presentare la UI SDL sulla stessa finestra.
 * E' il passo successivo dichiarato, non il comportamento attuale. --- */
bool Renderer::create_swapchain(HWND hwnd, int w, int h)
{
    if (!factory_ || !queue_ || !hwnd) return false;
    DXGI_SWAP_CHAIN_DESC1 desc = {};
    desc.Width = static_cast<UINT>(w);
    desc.Height = static_cast<UINT>(h);
    desc.Format = kColorFormat;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 2;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
    if (!check(factory_->CreateSwapChainForHwnd(queue_.get(), hwnd, &desc,
                                                nullptr, nullptr,
                                                swapchain_.put()),
               "CreateSwapChainForHwnd"))
        return false;
    factory_->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER);
    D3D12_DESCRIPTOR_HEAP_DESC hd = {};
    hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    hd.NumDescriptors = 2;
    if (!check(device_->CreateDescriptorHeap(&hd, IID_ID3D12DescriptorHeap,
                                             swap_rtv_heap_.put_void()),
               "swapchain RTV heap"))
        return false;
    for (UINT i = 0; i < 2; i++) {
        if (!check(swapchain_->GetBuffer(i, IID_ID3D12Resource,
                                         swap_buffers_[i].put_void()),
                   "swapchain GetBuffer"))
            return false;
        D3D12_CPU_DESCRIPTOR_HANDLE handle =
            swap_rtv_heap_->GetCPUDescriptorHandleForHeapStart();
        handle.ptr += static_cast<SIZE_T>(rtv_stride_) * i;
        device_->CreateRenderTargetView(swap_buffers_[i].get(), nullptr,
                                        handle);
    }
    hwnd_ = hwnd;
    logf_("swapchain DXGI predisposto %dx%d (present NON attivo nel "
          "percorso offscreen+UI SDL)", w, h);
    return true;
}

bool Renderer::present_swapchain()
{
    if (!swapchain_) return false;
    return check(swapchain_->Present(1, 0), "swapchain Present");
}

bool Renderer::resize_swapchain(int w, int h)
{
    if (!swapchain_) return false;
    if (!wait_idle("resize swapchain")) return false;
    for (auto &b : swap_buffers_) b.reset();
    if (!check(swapchain_->ResizeBuffers(2, static_cast<UINT>(w),
                                         static_cast<UINT>(h), kColorFormat,
                                         0),
               "swapchain ResizeBuffers"))
        return false;
    for (UINT i = 0; i < 2; i++) {
        if (!check(swapchain_->GetBuffer(i, IID_ID3D12Resource,
                                         swap_buffers_[i].put_void()),
                   "swapchain GetBuffer dopo resize"))
            return false;
        D3D12_CPU_DESCRIPTOR_HANDLE handle =
            swap_rtv_heap_->GetCPUDescriptorHandleForHeapStart();
        handle.ptr += static_cast<SIZE_T>(rtv_stride_) * i;
        device_->CreateRenderTargetView(swap_buffers_[i].get(), nullptr,
                                        handle);
    }
    return true;
}

bool Renderer::ensure_upload_buffers(size_t vb_bytes, size_t ib_bytes)
{
    /* VB/IB in upload heap, persistenti mappati, crescita geometrica.
     * La mesh procedurale e' ricostruita su CPU ogni frame (come nel
     * backend OpenGL): upload heap e' la scelta onesta per dati
     * dinamici; il readback sincrono garantisce che la GPU abbia
     * finito prima della riscrittura. */
    auto grow = [&](ComPtr<ID3D12Resource> &res, size_t &capacity,
                    uint8_t *&mapped, size_t needed, const char *what) {
        if (res && capacity >= needed) return true;
        if (!wait_idle(what)) return false;
        if (res && mapped) res->Unmap(0, nullptr);
        res.reset();
        mapped = nullptr;
        capacity = 1024 * 1024;
        while (capacity < needed) capacity *= 2;
        auto heap = heap_props(D3D12_HEAP_TYPE_UPLOAD);
        auto desc = buffer_desc(capacity);
        if (!check(device_->CreateCommittedResource(
                       &heap, D3D12_HEAP_FLAG_NONE, &desc,
                       D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                       IID_ID3D12Resource, res.put_void()), what))
            return false;
        D3D12_RANGE read_none = {0, 0};
        void *p = nullptr;
        if (!check(res->Map(0, &read_none, &p), what)) return false;
        mapped = static_cast<uint8_t *>(p);
        logf_("%s: upload buffer %zu KB", what, capacity / 1024);
        return true;
    };
    return grow(vb_, vb_capacity_, vb_mapped_, vb_bytes, "vertex buffer") &&
           grow(ib_, ib_capacity_, ib_mapped_, ib_bytes, "index buffer");
}

SDL_Surface *Renderer::render(const Mesh &mesh, const Mat4 &view_proj, V3 eye,
                              const float clear_rgb[3], float fog_density,
                              float time_s, bool headlights, int quality)
{
    if (!ready() || mesh.indices.empty()) return nullptr;
    if (!ensure_upload_buffers(mesh.verts.size() * sizeof(Vertex),
                               mesh.indices.size() * sizeof(uint32_t)))
        return nullptr;
    std::memcpy(vb_mapped_, mesh.verts.data(),
                mesh.verts.size() * sizeof(Vertex));
    std::memcpy(ib_mapped_, mesh.indices.data(),
                mesh.indices.size() * sizeof(uint32_t));

    int frame = frame_index_;
    FrameConstants fc = {};
    std::memcpy(fc.view_proj, view_proj.m, sizeof(fc.view_proj));
    V3 sun = vnorm(v3(0.55f, 0.85f, 0.35f));
    fc.light_dir[0] = sun.x; fc.light_dir[1] = sun.y; fc.light_dir[2] = sun.z;
    fc.cam_pos[0] = eye.x; fc.cam_pos[1] = eye.y; fc.cam_pos[2] = eye.z;
    fc.fog[0] = clear_rgb[0]; fc.fog[1] = clear_rgb[1];
    fc.fog[2] = clear_rgb[2]; fc.fog[3] = fog_density;
    fc.misc[0] = time_s;
    fc.misc[1] = headlights ? 1.0f : 0.0f;
    fc.misc[2] = static_cast<float>(quality);
    std::memcpy(cb_mapped_ + 256 * frame, &fc, sizeof(fc));

    auto *alloc = allocators_[frame].get();
    if (!check(alloc->Reset(), "command allocator Reset")) return nullptr;
    if (!check(list_->Reset(alloc, pso_.get()), "command list Reset"))
        return nullptr;
    auto *list = list_.get();
    list->SetGraphicsRootSignature(root_sig_.get());
    ID3D12DescriptorHeap *heaps[] = {cbv_srv_heap_.get()};
    list->SetDescriptorHeaps(1, heaps);
    D3D12_GPU_DESCRIPTOR_HANDLE cbv_gpu =
        cbv_srv_heap_->GetGPUDescriptorHandleForHeapStart();
    cbv_gpu.ptr += static_cast<UINT64>(cbv_stride_) * frame;
    list->SetGraphicsRootDescriptorTable(0, cbv_gpu);
    Mat4 model = mat_identity();
    list->SetGraphicsRoot32BitConstants(1, 16, model.m, 0);

    barrier(list, color_rt_.get(), D3D12_RESOURCE_STATE_COMMON,
            D3D12_RESOURCE_STATE_RENDER_TARGET);
    D3D12_CPU_DESCRIPTOR_HANDLE rtv =
        rtv_heap_->GetCPUDescriptorHandleForHeapStart();
    D3D12_CPU_DESCRIPTOR_HANDLE dsv =
        dsv_heap_->GetCPUDescriptorHandleForHeapStart();
    list->OMSetRenderTargets(1, &rtv, FALSE, &dsv);
    const float clear[4] = {clear_rgb[0], clear_rgb[1], clear_rgb[2], 1.0f};
    list->ClearRenderTargetView(rtv, clear, 0, nullptr);
    list->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0,
                                nullptr);
    D3D12_VIEWPORT vp = {0, 0, static_cast<float>(width_),
                         static_cast<float>(height_), 0.0f, 1.0f};
    D3D12_RECT scissor = {0, 0, width_, height_};
    list->RSSetViewports(1, &vp);
    list->RSSetScissorRects(1, &scissor);
    list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    D3D12_VERTEX_BUFFER_VIEW vbv = {};
    vbv.BufferLocation = vb_->GetGPUVirtualAddress();
    vbv.SizeInBytes = static_cast<UINT>(mesh.verts.size() * sizeof(Vertex));
    vbv.StrideInBytes = sizeof(Vertex);
    list->IASetVertexBuffers(0, 1, &vbv);
    D3D12_INDEX_BUFFER_VIEW ibv = {};
    ibv.BufferLocation = ib_->GetGPUVirtualAddress();
    ibv.SizeInBytes =
        static_cast<UINT>(mesh.indices.size() * sizeof(uint32_t));
    ibv.Format = DXGI_FORMAT_R32_UINT;
    list->IASetIndexBuffer(&ibv);
    list->DrawIndexedInstanced(static_cast<UINT>(mesh.indices.size()), 1, 0,
                               0, 0);

    barrier(list, color_rt_.get(), D3D12_RESOURCE_STATE_RENDER_TARGET,
            D3D12_RESOURCE_STATE_COPY_SOURCE);
    D3D12_TEXTURE_COPY_LOCATION dst = {};
    dst.pResource = readback_.get();
    dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    dst.PlacedFootprint.Offset = 0;
    dst.PlacedFootprint.Footprint.Format = kColorFormat;
    dst.PlacedFootprint.Footprint.Width = static_cast<UINT>(width_);
    dst.PlacedFootprint.Footprint.Height = static_cast<UINT>(height_);
    dst.PlacedFootprint.Footprint.Depth = 1;
    dst.PlacedFootprint.Footprint.RowPitch = readback_row_pitch_;
    D3D12_TEXTURE_COPY_LOCATION src = {};
    src.pResource = color_rt_.get();
    src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    src.SubresourceIndex = 0;
    list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
    barrier(list, color_rt_.get(), D3D12_RESOURCE_STATE_COPY_SOURCE,
            D3D12_RESOURCE_STATE_COMMON);
    if (!check(list->Close(), "command list Close")) return nullptr;
    ID3D12CommandList *lists[] = {list};
    queue_->ExecuteCommandLists(1, lists);
    /* Readback sincrono dichiarato: fence wait per frame. */
    if (!wait_idle("present/readback")) return nullptr;
    frame_index_ = (frame_index_ + 1) % kFramesInFlight;

    SDL_Surface *surf =
        SDL_CreateSurface(width_, height_, SDL_PIXELFORMAT_RGBA32);
    if (!surf) return nullptr;
    D3D12_RANGE read_all = {0, static_cast<SIZE_T>(readback_row_pitch_) *
                                   static_cast<SIZE_T>(height_)};
    void *mapped = nullptr;
    if (!check(readback_->Map(0, &read_all, &mapped), "Map readback")) {
        SDL_DestroySurface(surf);
        return nullptr;
    }
    const uint8_t *src_rows = static_cast<const uint8_t *>(mapped);
    uint8_t *dst_rows = static_cast<uint8_t *>(surf->pixels);
    for (int y = 0; y < height_; y++)
        std::memcpy(dst_rows + static_cast<size_t>(y) * surf->pitch,
                    src_rows + static_cast<size_t>(y) * readback_row_pitch_,
                    static_cast<size_t>(width_) * 4);
    D3D12_RANGE write_none = {0, 0};
    readback_->Unmap(0, &write_none);
    return surf;
}

bool Renderer::init(SDL_Window *window, bool debug_layer)
{
    if (ready()) return true;
    debug_layer = debug_layer || env_flag("HTOOL_DX12_DEBUG");
    logf_("init Direct3D 12 (offscreen+readback, swapchain predisposto%s)",
          debug_layer ? ", debug layer richiesto" : "");
    if (!create_device_and_queue(debug_layer)) return false;
    if (!create_heaps_and_pso()) return false;
    if (!create_frame_resources()) return false;
    if (!resize(640, 360)) return false;
    if (window && env_flag("HTOOL_DX12_SWAPCHAIN")) {
        void *hwnd = SDL_GetPointerProperty(SDL_GetWindowProperties(window),
                                            SDL_PROP_WINDOW_WIN32_HWND_POINTER,
                                            nullptr);
        if (hwnd)
            create_swapchain(static_cast<HWND>(hwnd), 640, 360);
        else
            logf_("HTOOL_DX12_SWAPCHAIN=1 ma HWND SDL non disponibile");
    }
    status_ = "Direct3D 12 attivo (offscreen+readback) - " + adapter_name_ +
              " FL " + feature_level_;
    logf_("%s", status_.c_str());
    return true;
}

void Renderer::shutdown()
{
    if (queue_ && fence_) wait_idle("shutdown");
    for (auto &b : swap_buffers_) b.reset();
    swapchain_.reset();
    swap_rtv_heap_.reset();
    if (vb_ && vb_mapped_) vb_->Unmap(0, nullptr);
    if (ib_ && ib_mapped_) ib_->Unmap(0, nullptr);
    if (cb_ && cb_mapped_) cb_->Unmap(0, nullptr);
    vb_mapped_ = ib_mapped_ = cb_mapped_ = nullptr;
    vb_.reset(); ib_.reset(); cb_.reset();
    vb_capacity_ = ib_capacity_ = 0;
    color_rt_.reset(); depth_.reset(); readback_.reset();
    width_ = height_ = 0;
    pso_.reset(); root_sig_.reset();
    rtv_heap_.reset(); dsv_heap_.reset(); cbv_srv_heap_.reset();
    list_.reset();
    for (auto &a : allocators_) a.reset();
    if (fence_event_) { CloseHandle(fence_event_); fence_event_ = nullptr; }
    fence_.reset();
    queue_.reset();
    device_.reset();
    adapter_.reset();
    factory_.reset();
    status_ = "DX12 non inizializzato";
}

Renderer &renderer()
{
    static Renderer r;
    return r;
}

} /* namespace */

extern "C" {

bool dx12_compiled_in(void) { return true; }

bool dx12_init(SDL_Window *window, bool debug_layer)
{
    return renderer().init(window, debug_layer);
}

void dx12_shutdown(void) { renderer().shutdown(); }
bool dx12_is_ready(void) { return renderer().ready(); }
const char *dx12_adapter_name(void) { return renderer().adapter_name().c_str(); }
const char *dx12_status(void) { return renderer().status().c_str(); }

bool dx12_resize(int w, int h)
{
    return renderer().ready() && renderer().resize(w, h);
}

SDL_Surface *dx12_render_viewer(int w, int h, const SceneParams *scene,
                                const CameraParams *cam)
{
    Renderer &r = renderer();
    if (!r.ready() || !scene || !cam || w < 16 || h < 16) return nullptr;
    if (!r.resize(w, h)) return nullptr;
    Mesh mesh;
    build_environment(mesh, scene);
    build_truck(mesh, scene);
    if (scene->obj_verts && scene->obj_tris && scene->obj_tri_count > 0) {
        float scale = 5.5f / (scene->obj_radius > 0.01f ? scene->obj_radius
                                                         : 1.0f);
        float rot = scene->time_s * 0.35f;
        for (int i = 0; i < scene->obj_tri_count; i++) {
            V3 p[3];
            for (int k = 0; k < 3; k++) {
                int idx = scene->obj_tris[i * 3 + k];
                if (idx < 0 || idx >= scene->obj_vert_count) {
                    p[k] = v3(13, 1, 9);
                    continue;
                }
                V3 v = v3((scene->obj_verts[idx * 3] - scene->obj_center[0]) * scale,
                          (scene->obj_verts[idx * 3 + 1] - scene->obj_center[1]) * scale,
                          (scene->obj_verts[idx * 3 + 2] - scene->obj_center[2]) * scale);
                p[k] = xform(v, v3(13, 3.0f, 9), rot, 0, 0);
            }
            mesh.tri(p[0], p[1], p[2], 0.72f, 0.76f, 0.82f, 0);
        }
    }
    V3 eye, at;
    if (cam->mode == 2) { /* cabina */
        eye = xform(v3(0.0f, 2.65f, 3.55f),
                    v3(scene->truck_x, 0, scene->truck_z), scene->truck_yaw,
                    0, 0);
        float fy = scene->truck_yaw + cam->yaw;
        at = v3(eye.x + std::sin(fy) * std::cos(cam->pitch),
                eye.y + std::sin(cam->pitch),
                eye.z + std::cos(fy) * std::cos(cam->pitch));
    } else if (cam->mode == 1) { /* inseguimento */
        eye = v3(scene->truck_x -
                     std::sin(scene->truck_yaw + cam->yaw) * cam->distance,
                 2.2f + cam->pitch * 7.0f,
                 scene->truck_z -
                     std::cos(scene->truck_yaw + cam->yaw) * cam->distance);
        at = v3(scene->truck_x, 1.8f, scene->truck_z);
    } else { /* orbitale */
        eye = v3(scene->truck_x +
                     std::sin(cam->yaw) * std::cos(cam->pitch) * cam->distance,
                 1.8f + std::sin(cam->pitch) * cam->distance,
                 scene->truck_z +
                     std::cos(cam->yaw) * std::cos(cam->pitch) * cam->distance);
        at = v3(scene->truck_x, 1.8f, scene->truck_z);
    }
    Mat4 vp = mat_mul(mat_look_lh(eye, at, v3(0, 1, 0)),
                      mat_persp_lh(0.95f, static_cast<float>(w) / h, 0.1f,
                                   320.0f));
    const float sky[3] = {0.62f, 0.74f, 0.88f};
    return r.render(mesh, vp, eye, sky, scene->fog ? 0.55f : 0.0f,
                    scene->time_s, scene->headlights, scene->quality);
}

SDL_Surface *dx12_render_map(int w, int h, const MapCity *cities,
                             int city_count, const int (*routes)[2],
                             int route_count, const MapParams *map)
{
    Renderer &r = renderer();
    if (!r.ready() || !cities || !map || w < 16 || h < 16) return nullptr;
    if (!r.resize(w, h)) return nullptr;
    Mesh mesh;
    build_map(mesh, cities, city_count, routes, route_count, map);
    V3 at = v3(map->pan_x, 0, map->pan_z);
    V3 eye = v3(map->pan_x + std::sin(map->yaw) * std::cos(map->pitch) *
                                 map->distance,
                std::sin(map->pitch) * map->distance,
                map->pan_z + std::cos(map->yaw) * std::cos(map->pitch) *
                                 map->distance);
    Mat4 vp = mat_mul(mat_look_lh(eye, at, v3(0, 1, 0)),
                      mat_persp_lh(0.9f, static_cast<float>(w) / h, 0.5f,
                                   600.0f));
    const float sky[3] = {0.55f, 0.68f, 0.85f};
    return r.render(mesh, vp, eye, sky, map->fog ? 0.35f : 0.0f,
                    map->time_s, false, 2);
}

int dx12_selftest(void)
{
    std::printf("[dx12] selftest headless (nessuna finestra)\n");
    if (!dx12_init(nullptr, env_flag("HTOOL_DX12_DEBUG"))) {
        std::printf("FAIL dx12 init: %s\n", dx12_status());
        return 1;
    }
    std::printf("OK   dx12 adapter: %s\n", dx12_adapter_name());
    std::printf("OK   dx12 stato: %s\n", dx12_status());
    int fails = 0;
    SceneParams scene = {};
    scene.cab_color[0] = 0.75f; scene.cab_color[1] = 0.10f;
    scene.cab_color[2] = 0.12f;
    scene.trailer_color[0] = 0.92f; scene.trailer_color[1] = 0.92f;
    scene.trailer_color[2] = 0.94f;
    scene.trailer_type = 0;
    scene.spoiler = scene.bullbar = scene.roof_lights = true;
    scene.side_skirts = scene.exhaust_stack = true;
    scene.truck_yaw = 0.35f;
    scene.headlights = true;
    scene.quality = 2;
    scene.shadows = true; /* DX12 fase 2: nessuna shadow map, dichiarato */
    scene.fog = true;
    scene.time_s = 2.5f;
    CameraParams cam = {};
    cam.yaw = 0.75f; cam.pitch = 0.42f; cam.distance = 17.0f; cam.mode = 0;
    SDL_Surface *surf = dx12_render_viewer(320, 180, &scene, &cam);
    if (!surf) {
        std::printf("FAIL dx12 render viewer NULL\n");
        fails++;
    } else {
        /* pixel non uniformi: varianza + colori distinti campionati */
        const uint8_t *px = static_cast<const uint8_t *>(surf->pixels);
        long distinct = 0;
        uint32_t seen[256] = {};
        double mean = 0, mean2 = 0;
        long n = 0;
        for (int y = 0; y < surf->h; y += 3)
            for (int x = 0; x < surf->w; x += 3) {
                const uint8_t *p = px + static_cast<size_t>(y) * surf->pitch +
                                   static_cast<size_t>(x) * 4;
                uint32_t key = (static_cast<uint32_t>(p[0]) << 16) |
                               (static_cast<uint32_t>(p[1]) << 8) | p[2];
                uint32_t slot = (key * 2654435761u) >> 24;
                if (seen[slot] != key + 1) { seen[slot] = key + 1; distinct++; }
                double lum = 0.299 * p[0] + 0.587 * p[1] + 0.114 * p[2];
                mean += lum; mean2 += lum * lum; n++;
            }
        mean /= n;
        double var = mean2 / n - mean * mean;
        std::printf("%s dx12 viewer 320x180 colori~%ld varianza=%.1f\n",
                    (distinct > 12 && var > 50) ? "OK  " : "FAIL", distinct,
                    var);
        if (!(distinct > 12 && var > 50)) fails++;
        SDL_DestroySurface(surf);
    }
    static const MapCity cities[] = {{"Milano", "Italia", 45.464, 9.190},
                                     {"Roma", "Italia", 41.903, 12.496},
                                     {"Berlino", "Germania", 52.520, 13.405}};
    static const int routes[][2] = {{0, 1}, {0, 2}};
    MapParams map = {};
    map.yaw = 0; map.pitch = 0.95f; map.distance = 115.0f;
    map.from = 0; map.to = 1; map.anim_t = 0.5f; map.time_s = 2.5f;
    map.fog = true;
    surf = dx12_render_map(320, 180, cities, 3, routes, 2, &map);
    if (!surf) {
        std::printf("FAIL dx12 render mappa NULL\n");
        fails++;
    } else {
        std::printf("OK   dx12 mappa 320x180 renderizzata\n");
        SDL_DestroySurface(surf);
    }
    dx12_shutdown();
    std::printf("dx12 selftest: %d failures\n", fails);
    return fails;
}

} /* extern "C" */
