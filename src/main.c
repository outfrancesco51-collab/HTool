/*
 * HTool - ETS2 Modding Toolkit (v0.1)
 *
 * Applicazione SDL3 in un unico file:
 *   [1] Viewer 3D  - modelli OBJ esportati dai tool di modding (Blender/SCS
 *                    Blender Tools), camera orbitale, shading piatto software
 *   [2] Mappa      - citta' europee reali, rotte, distanze haversine
 *   [3] Mod        - scanner archivi .scs/.zip (formato ZIP) e cartella mod/
 *
 * Onesta' tecnica: PMD/PMG, settori mappa .base/.aux e archivi .scs "hash"
 * dei DLC ufficiali NON sono supportati in questa versione (vedi roadmap nel
 * README). Gli archivi non-ZIP vengono segnalati senza crash.
 *
 * Uso: htool [modello.obj | archivio.scs]
 * Drag & drop di file .obj/.scs/.zip supportato.
 */
#include <SDL3/SDL.h>

#include <ctype.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#endif

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define WINDOW_W 1280
#define WINDOW_H 720
#define TOPBAR_H 44
#define MAX_ARCHIVE_ENTRIES 4096
#define MAX_MOD_FILES 256

/* ------------------------------------------------------------------ */
/* Tipi base                                                           */
/* ------------------------------------------------------------------ */
typedef struct {
    float x, y, z;
} Vec3;

typedef struct {
    int v[3];          /* indici vertice */
    SDL_Color color;   /* colore base della faccia */
} Triangle;

typedef struct {
    Vec3 *verts;
    int vert_count, vert_cap;
    Triangle *tris;
    int tri_count, tri_cap;
    Vec3 center;
    float radius;
    char name[256];
    bool loaded;       /* true se da file OBJ, false se demo procedurale */
} Model;

typedef enum {
    MODE_VIEWER = 0,
    MODE_MAP,
    MODE_MOD
} Mode;

typedef struct {
    const char *name;
    const char *country;
    double lat, lon;
} City;

/* Citta' reali (coordinate geografiche approssimate del centro). */
static const City kCities[] = {
    { "Berlino",    "Germania",   52.520, 13.405 },
    { "Milano",     "Italia",     45.464,  9.190 },
    { "Monaco",     "Germania",   48.137, 11.575 },
    { "Vienna",     "Austria",    48.208, 16.374 },
    { "Praga",      "Cechia",     50.075, 14.438 },
    { "Parigi",     "Francia",    48.857,  2.352 },
    { "Amsterdam",  "Paesi Bassi",52.368,  4.904 },
    { "Varsavia",   "Polonia",    52.230, 21.011 },
    { "Roma",       "Italia",     41.903, 12.496 },
    { "Madrid",     "Spagna",     40.417, -3.704 },
    { "Amburgo",    "Germania",   53.551,  9.993 },
    { "Zurigo",     "Svizzera",   47.376,  8.542 },
    { "Budapest",   "Ungheria",   47.498, 19.040 },
    { "Bruxelles",  "Belgio",     50.847,  4.357 },
    { "Copenaghen", "Danimarca",  55.676, 12.568 },
    { "Lione",      "Francia",    45.764,  4.836 },
};
#define CITY_COUNT ((int)(sizeof(kCities) / sizeof(kCities[0])))

/* Rotte principali (indici in kCities): rete schematica, non la mappa ETS2. */
static const int kRoutes[][2] = {
    { 0, 2 }, { 0, 4 }, { 0, 7 }, { 0, 10 }, { 0, 14 }, { 0, 6 },
    { 1, 2 }, { 1, 11 }, { 1, 15 }, { 1, 8 },
    { 2, 3 }, { 2, 4 }, { 2, 11 },
    { 3, 4 }, { 3, 12 },
    { 4, 7 }, { 4, 12 },
    { 5, 6 }, { 5, 13 }, { 5, 15 }, { 5, 9 },
    { 6, 13 }, { 6, 10 },
    { 10, 14 }, { 15, 9 }, { 15, 11 },
};
#define ROUTE_COUNT ((int)(sizeof(kRoutes) / sizeof(kRoutes[0])))

typedef struct {
    char name[512];
    uint32_t size;
} ArchiveEntry;

typedef struct {
    SDL_Window *window;
    SDL_Renderer *renderer;
    bool running;
    Mode mode;
    bool show_help;

    /* Viewer 3D */
    Model model;
    float yaw, pitch, distance;
    bool dragging;
    bool wireframe;
    float last_mouse_x, last_mouse_y;

    /* Mappa */
    float map_scale;          /* pixel per grado */
    float map_pan_x, map_pan_y;
    int city_from, city_to;   /* -1 = non selezionata */
    bool map_dragging;

    /* Mod */
    ArchiveEntry entries[MAX_ARCHIVE_ENTRIES];
    int entry_count;
    char archive_name[512];
    char archive_status[256];
    int mod_scroll;
    char mod_files[MAX_MOD_FILES][256];
    int mod_file_count;

    char status[256];
} App;

/* ------------------------------------------------------------------ */
/* Utility                                                             */
/* ------------------------------------------------------------------ */
static float clampf(float v, float lo, float hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

static bool has_suffix_ci(const char *path, const char *suffix)
{
    size_t lp = strlen(path), ls = strlen(suffix);
    if (lp < ls) return false;
    const char *tail = path + lp - ls;
    for (size_t i = 0; i < ls; i++) {
        if (tolower((unsigned char)tail[i]) != tolower((unsigned char)suffix[i]))
            return false;
    }
    return true;
}

static const char *base_name(const char *path)
{
    const char *slash = strrchr(path, '/');
    const char *back = strrchr(path, '\\');
    const char *p = slash > back ? slash : back;
    return p ? p + 1 : path;
}

static Vec3 vec_sub(Vec3 a, Vec3 b) { return (Vec3){ a.x - b.x, a.y - b.y, a.z - b.z }; }
static Vec3 vec_cross(Vec3 a, Vec3 b)
{
    return (Vec3){ a.y * b.z - a.z * b.y,
                   a.z * b.x - a.x * b.z,
                   a.x * b.y - a.y * b.x };
}
static float vec_len(Vec3 a) { return sqrtf(a.x * a.x + a.y * a.y + a.z * a.z); }
static Vec3 vec_norm(Vec3 a)
{
    float l = vec_len(a);
    if (l < 1e-8f) return (Vec3){ 0, 1, 0 };
    return (Vec3){ a.x / l, a.y / l, a.z / l };
}

/* ------------------------------------------------------------------ */
/* Modello: gestione dinamica                                          */
/* ------------------------------------------------------------------ */
static void model_clear(Model *m)
{
    free(m->verts);
    free(m->tris);
    memset(m, 0, sizeof(*m));
    m->radius = 1.0f;
}

static int model_add_vert(Model *m, Vec3 v)
{
    if (m->vert_count >= m->vert_cap) {
        int cap = m->vert_cap ? m->vert_cap * 2 : 1024;
        Vec3 *nv = realloc(m->verts, (size_t)cap * sizeof(Vec3));
        if (!nv) return -1;
        m->verts = nv;
        m->vert_cap = cap;
    }
    m->verts[m->vert_count] = v;
    return m->vert_count++;
}

static void model_add_tri(Model *m, int a, int b, int c, SDL_Color color)
{
    if (a < 0 || b < 0 || c < 0) return;
    if (m->tri_count >= m->tri_cap) {
        int cap = m->tri_cap ? m->tri_cap * 2 : 1024;
        Triangle *nt = realloc(m->tris, (size_t)cap * sizeof(Triangle));
        if (!nt) return;
        m->tris = nt;
        m->tri_cap = cap;
    }
    m->tris[m->tri_count].v[0] = a;
    m->tris[m->tri_count].v[1] = b;
    m->tris[m->tri_count].v[2] = c;
    m->tris[m->tri_count].color = color;
    m->tri_count++;
}

static void model_compute_bounds(Model *m)
{
    if (m->vert_count == 0) {
        m->center = (Vec3){ 0, 0, 0 };
        m->radius = 1.0f;
        return;
    }
    Vec3 mn = m->verts[0], mx = m->verts[0];
    for (int i = 1; i < m->vert_count; i++) {
        Vec3 v = m->verts[i];
        mn.x = fminf(mn.x, v.x); mn.y = fminf(mn.y, v.y); mn.z = fminf(mn.z, v.z);
        mx.x = fmaxf(mx.x, v.x); mx.y = fmaxf(mx.y, v.y); mx.z = fmaxf(mx.z, v.z);
    }
    m->center = (Vec3){ (mn.x + mx.x) * 0.5f, (mn.y + mx.y) * 0.5f, (mn.z + mx.z) * 0.5f };
    m->radius = fmaxf(0.5f, vec_len(vec_sub(mx, mn)) * 0.5f);
}

/* Box orientato agli assi: usato dal veicolo demo procedurale. */
static void model_add_box(Model *m, Vec3 c, Vec3 s, SDL_Color color)
{
    float x0 = c.x - s.x / 2, x1 = c.x + s.x / 2;
    float y0 = c.y - s.y / 2, y1 = c.y + s.y / 2;
    float z0 = c.z - s.z / 2, z1 = c.z + s.z / 2;
    int v[8];
    v[0] = model_add_vert(m, (Vec3){ x0, y0, z0 });
    v[1] = model_add_vert(m, (Vec3){ x1, y0, z0 });
    v[2] = model_add_vert(m, (Vec3){ x1, y1, z0 });
    v[3] = model_add_vert(m, (Vec3){ x0, y1, z0 });
    v[4] = model_add_vert(m, (Vec3){ x0, y0, z1 });
    v[5] = model_add_vert(m, (Vec3){ x1, y0, z1 });
    v[6] = model_add_vert(m, (Vec3){ x1, y1, z1 });
    v[7] = model_add_vert(m, (Vec3){ x0, y1, z1 });
    static const int faces[12][3] = {
        { 0, 1, 2 }, { 0, 2, 3 },   /* retro   */
        { 5, 4, 7 }, { 5, 7, 6 },   /* fronte  */
        { 4, 0, 3 }, { 4, 3, 7 },   /* sinistra*/
        { 1, 5, 6 }, { 1, 6, 2 },   /* destra  */
        { 3, 2, 6 }, { 3, 6, 7 },   /* sopra   */
        { 4, 5, 1 }, { 4, 1, 0 },   /* sotto   */
    };
    for (int i = 0; i < 12; i++)
        model_add_tri(m, v[faces[i][0]], v[faces[i][1]], v[faces[i][2]], color);
}

/* Veicolo demo: motrice + rimorchio stilizzati, nessuna pretesa di realismo. */
static void model_build_demo_truck(Model *m)
{
    model_clear(m);
    SDL_Color cab    = { 30, 120, 220, 255 };
    SDL_Color glass  = { 20, 30, 45, 255 };
    SDL_Color trailer= { 225, 228, 232, 255 };
    SDL_Color dark   = { 25, 25, 28, 255 };
    SDL_Color accent = { 240, 140, 20, 255 };

    /* Rimorchio (asse Z = lunghezza, fronte verso +Z) */
    model_add_box(m, (Vec3){ 0, 1.85f, -3.4f }, (Vec3){ 2.55f, 2.7f, 7.6f }, trailer);
    model_add_box(m, (Vec3){ 0, 2.45f, -3.4f }, (Vec3){ 2.6f, 0.35f, 7.65f }, accent);
    /* Motrice */
    model_add_box(m, (Vec3){ 0, 1.05f, 2.6f }, (Vec3){ 2.4f, 1.1f, 2.6f }, cab);
    model_add_box(m, (Vec3){ 0, 2.35f, 2.85f }, (Vec3){ 2.35f, 1.6f, 2.1f }, cab);
    model_add_box(m, (Vec3){ 0, 2.55f, 3.92f }, (Vec3){ 2.1f, 1.0f, 0.08f }, glass);
    model_add_box(m, (Vec3){ 0, 0.45f, 4.0f }, (Vec3){ 2.45f, 0.5f, 0.25f }, dark);
    model_add_box(m, (Vec3){ 0, 0.55f, 0.9f }, (Vec3){ 2.2f, 0.35f, 2.4f }, dark);
    /* Ruote (box, stilizzate) */
    const float wheel_z[] = { 3.1f, 1.2f, -4.6f, -5.9f };
    for (int i = 0; i < 4; i++) {
        model_add_box(m, (Vec3){ -1.15f, 0.5f, wheel_z[i] }, (Vec3){ 0.35f, 1.0f, 1.0f }, dark);
        model_add_box(m, (Vec3){  1.15f, 0.5f, wheel_z[i] }, (Vec3){ 0.35f, 1.0f, 1.0f }, dark);
    }
    snprintf(m->name, sizeof(m->name), "Veicolo demo (trascina un .obj per caricare il tuo modello)");
    m->loaded = false;
    model_compute_bounds(m);
}

/* ------------------------------------------------------------------ */
/* Loader OBJ                                                          */
/* Supporta v / vn (ignorate) / f con indici v, v/vt, v//vn, v/vt/vn,  */
/* indici negativi relativi e poligoni triangolati a ventaglio.        */
/* ------------------------------------------------------------------ */
static int obj_resolve_index(int idx, int count)
{
    if (idx > 0) return idx - 1;
    if (idx < 0) return count + idx;
    return -1;
}

static bool model_load_obj(Model *m, const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f) return false;

    Model tmp;
    memset(&tmp, 0, sizeof(tmp));
    SDL_Color base = { 190, 200, 215, 255 };

    char line[4096];
    while (fgets(line, sizeof(line), f)) {
        if (line[0] == 'v' && line[1] == ' ') {
            Vec3 v;
            if (sscanf(line + 2, "%f %f %f", &v.x, &v.y, &v.z) == 3)
                model_add_vert(&tmp, v);
        } else if (line[0] == 'f' && line[1] == ' ') {
            int idx[64];
            int n = 0;
            char *p = line + 2;
            while (*p && n < 64) {
                while (*p == ' ' || *p == '\t') p++;
                if (!*p || *p == '\n' || *p == '\r') break;
                char *end = NULL;
                long vi = strtol(p, &end, 10);
                if (end == p) break;
                idx[n++] = obj_resolve_index((int)vi, tmp.vert_count);
                p = end;
                while (*p && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r') p++;
            }
            for (int i = 1; i + 1 < n; i++)
                model_add_tri(&tmp, idx[0], idx[i], idx[i + 1], base);
        }
    }
    fclose(f);

    if (tmp.vert_count == 0 || tmp.tri_count == 0) {
        model_clear(&tmp);
        return false;
    }
    snprintf(tmp.name, sizeof(tmp.name), "%s", base_name(path));
    tmp.loaded = true;
    model_compute_bounds(&tmp);
    model_clear(m);
    *m = tmp;
    return true;
}

/* ------------------------------------------------------------------ */
/* Scanner archivi .scs/.zip                                           */
/* Legge gli header locali ZIP (PK\x03\x04). Gli archivi .scs "hash"   */
/* dei DLC ufficiali non sono ZIP: vengono segnalati, non letti.       */
/* ------------------------------------------------------------------ */
static uint16_t rd16(const unsigned char *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}
static uint32_t rd32(const unsigned char *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int scan_archive(App *app, const char *path)
{
    app->entry_count = 0;
    snprintf(app->archive_name, sizeof(app->archive_name), "%s", base_name(path));

    FILE *f = fopen(path, "rb");
    if (!f) {
        snprintf(app->archive_status, sizeof(app->archive_status),
                 "Impossibile aprire il file.");
        return 0;
    }
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (size <= 0 || size > 512L * 1024 * 1024) {
        fclose(f);
        snprintf(app->archive_status, sizeof(app->archive_status),
                 "File vuoto o troppo grande per lo scanner (>512 MB).");
        return 0;
    }
    unsigned char *buf = malloc((size_t)size);
    if (!buf) {
        fclose(f);
        snprintf(app->archive_status, sizeof(app->archive_status), "Memoria insufficiente.");
        return 0;
    }
    size_t read = fread(buf, 1, (size_t)size, f);
    fclose(f);

    if (read < 4 || buf[0] != 'P' || buf[1] != 'K') {
        free(buf);
        snprintf(app->archive_status, sizeof(app->archive_status),
                 "Non e' un archivio ZIP: probabile .scs hash (DLC ufficiale), non supportato.");
        return 0;
    }

    size_t pos = 0;
    while (pos + 30 <= read && app->entry_count < MAX_ARCHIVE_ENTRIES) {
        if (!(buf[pos] == 'P' && buf[pos + 1] == 'K' && buf[pos + 2] == 3 && buf[pos + 3] == 4))
            break;
        uint16_t flags = rd16(buf + pos + 6);
        uint32_t comp_size = rd32(buf + pos + 18);
        uint32_t raw_size = rd32(buf + pos + 22);
        uint16_t name_len = rd16(buf + pos + 26);
        uint16_t extra_len = rd16(buf + pos + 28);
        if (pos + 30 + name_len > read) break;

        ArchiveEntry *e = &app->entries[app->entry_count];
        size_t copy = name_len < sizeof(e->name) - 1 ? name_len : sizeof(e->name) - 1;
        memcpy(e->name, buf + pos + 30, copy);
        e->name[copy] = '\0';
        e->size = raw_size;
        app->entry_count++;

        /* Se i flag indicano data descriptor, le dimensioni possono essere 0:
           in quel caso lo scanner si ferma (limite dichiarato). */
        if (flags & 0x08) {
            snprintf(app->archive_status, sizeof(app->archive_status),
                     "Archivio con data descriptor: elenco parziale (%d voci).",
                     app->entry_count);
            free(buf);
            return app->entry_count;
        }
        pos += 30 + name_len + extra_len + comp_size;
    }
    free(buf);
    snprintf(app->archive_status, sizeof(app->archive_status),
             "%d voci lette dagli header ZIP.", app->entry_count);
    return app->entry_count;
}

static void scan_mod_folder(App *app)
{
    app->mod_file_count = 0;
    const char *patterns[] = { "*.scs", "*.zip" };
    for (int i = 0; i < 2; i++) {
        int count = 0;
        char **files = SDL_GlobDirectory("mod", patterns[i], 0, &count);
        if (!files) continue;
        for (int j = 0; j < count && app->mod_file_count < MAX_MOD_FILES; j++) {
            snprintf(app->mod_files[app->mod_file_count],
                     sizeof(app->mod_files[0]), "%s", files[j]);
            app->mod_file_count++;
        }
        SDL_free(files);
    }
}

/* ------------------------------------------------------------------ */
/* Rendering 3D software                                               */
/* ------------------------------------------------------------------ */
typedef struct {
    SDL_FPoint p[3];
    float depth;
    SDL_Color color;
} ProjTri;

static ProjTri *g_proj = NULL;
static int g_proj_cap = 0;

static int proj_cmp(const void *a, const void *b)
{
    float da = ((const ProjTri *)a)->depth;
    float db = ((const ProjTri *)b)->depth;
    return (da < db) ? 1 : (da > db) ? -1 : 0; /* lontani prima */
}

static Vec3 rotate_yaw_pitch(Vec3 v, float yaw, float pitch)
{
    float cy = cosf(yaw), sy = sinf(yaw);
    float cp = cosf(pitch), sp = sinf(pitch);
    Vec3 r = { v.x * cy + v.z * sy, v.y, -v.x * sy + v.z * cy };
    return (Vec3){ r.x, r.y * cp - r.z * sp, r.y * sp + r.z * cp };
}

static SDL_FPoint project_point(App *app, Vec3 v, int w, int h, float *out_depth)
{
    Vec3 rel = vec_sub(v, app->model.center);
    Vec3 r = rotate_yaw_pitch(rel, app->yaw, app->pitch);
    float cam_z = app->distance + r.z;
    if (cam_z < 0.1f) cam_z = 0.1f;
    float focal = (float)h * 0.9f;
    SDL_FPoint p = {
        w * 0.5f + r.x * focal / cam_z,
        (h + TOPBAR_H) * 0.5f - r.y * focal / cam_z
    };
    if (out_depth) *out_depth = cam_z;
    return p;
}

static void draw_grid(App *app, int w, int h)
{
    SDL_SetRenderDrawColor(app->renderer, 45, 52, 64, 255);
    float ext = app->model.radius * 1.6f;
    float ground = app->model.center.y - app->model.radius * 0.55f;
    int steps = 16;
    for (int i = 0; i <= steps; i++) {
        float t = -ext + (2.0f * ext * i) / steps;
        Vec3 a = { app->model.center.x + t, ground, app->model.center.z - ext };
        Vec3 b = { app->model.center.x + t, ground, app->model.center.z + ext };
        Vec3 c = { app->model.center.x - ext, ground, app->model.center.z + t };
        Vec3 d = { app->model.center.x + ext, ground, app->model.center.z + t };
        SDL_FPoint pa = project_point(app, a, w, h, NULL);
        SDL_FPoint pb = project_point(app, b, w, h, NULL);
        SDL_FPoint pc = project_point(app, c, w, h, NULL);
        SDL_FPoint pd = project_point(app, d, w, h, NULL);
        SDL_RenderLine(app->renderer, pa.x, pa.y, pb.x, pb.y);
        SDL_RenderLine(app->renderer, pc.x, pc.y, pd.x, pd.y);
    }
}

static void draw_model(App *app, int w, int h)
{
    Model *m = &app->model;
    if (m->tri_count > g_proj_cap) {
        int cap = m->tri_count;
        ProjTri *np = realloc(g_proj, (size_t)cap * sizeof(ProjTri));
        if (!np) return;
        g_proj = np;
        g_proj_cap = cap;
    }
    Vec3 light = vec_norm((Vec3){ 0.5f, 0.8f, 0.6f });
    int n = 0;
    for (int i = 0; i < m->tri_count; i++) {
        Triangle *t = &m->tris[i];
        Vec3 a = m->verts[t->v[0]];
        Vec3 b = m->verts[t->v[1]];
        Vec3 c = m->verts[t->v[2]];
        Vec3 normal = vec_norm(vec_cross(vec_sub(b, a), vec_sub(c, a)));
        float diffuse = fabsf(normal.x * light.x + normal.y * light.y + normal.z * light.z);
        float shade = 0.35f + 0.65f * diffuse;

        ProjTri *pt = &g_proj[n];
        float d0, d1, d2;
        pt->p[0] = project_point(app, a, w, h, &d0);
        pt->p[1] = project_point(app, b, w, h, &d1);
        pt->p[2] = project_point(app, c, w, h, &d2);
        pt->depth = (d0 + d1 + d2) / 3.0f;
        pt->color = (SDL_Color){
            (Uint8)clampf(t->color.r * shade, 0, 255),
            (Uint8)clampf(t->color.g * shade, 0, 255),
            (Uint8)clampf(t->color.b * shade, 0, 255),
            255
        };
        n++;
    }
    qsort(g_proj, (size_t)n, sizeof(ProjTri), proj_cmp);

    for (int i = 0; i < n; i++) {
        ProjTri *pt = &g_proj[i];
        SDL_Vertex verts[3];
        for (int k = 0; k < 3; k++) {
            verts[k].position = pt->p[k];
            verts[k].color = (SDL_FColor){
                pt->color.r / 255.0f, pt->color.g / 255.0f,
                pt->color.b / 255.0f, 1.0f
            };
            verts[k].tex_coord = (SDL_FPoint){ 0, 0 };
        }
        if (!app->wireframe)
            SDL_RenderGeometry(app->renderer, NULL, verts, 3, NULL, 0);
        SDL_SetRenderDrawColor(app->renderer, 15, 18, 24, 160);
        SDL_RenderLine(app->renderer, pt->p[0].x, pt->p[0].y, pt->p[1].x, pt->p[1].y);
        SDL_RenderLine(app->renderer, pt->p[1].x, pt->p[1].y, pt->p[2].x, pt->p[2].y);
        SDL_RenderLine(app->renderer, pt->p[2].x, pt->p[2].y, pt->p[0].x, pt->p[0].y);
    }
}

/* ------------------------------------------------------------------ */
/* Mappa 2D                                                            */
/* ------------------------------------------------------------------ */
static double haversine_km(double lat1, double lon1, double lat2, double lon2)
{
    double dlat = (lat2 - lat1) * M_PI / 180.0;
    double dlon = (lon2 - lon1) * M_PI / 180.0;
    double a = sin(dlat / 2) * sin(dlat / 2) +
               cos(lat1 * M_PI / 180.0) * cos(lat2 * M_PI / 180.0) *
               sin(dlon / 2) * sin(dlon / 2);
    return 6371.0 * 2.0 * atan2(sqrt(a), sqrt(1.0 - a));
}

static SDL_FPoint city_to_screen(App *app, int idx, int w, int h)
{
    /* Proiezione equirettangolare semplice centrata sull'Europa centrale. */
    double cx = 10.0, cy = 48.5;
    SDL_FPoint p = {
        w * 0.5f + app->map_pan_x + (float)((kCities[idx].lon - cx) * app->map_scale),
        (h + TOPBAR_H) * 0.5f + app->map_pan_y -
            (float)((kCities[idx].lat - cy) * app->map_scale * 1.35)
    };
    return p;
}

static int nearest_city(App *app, float mx, float my, int w, int h)
{
    int best = -1;
    float best_d = 24.0f * 24.0f;
    for (int i = 0; i < CITY_COUNT; i++) {
        SDL_FPoint p = city_to_screen(app, i, w, h);
        float dx = p.x - mx, dy = p.y - my;
        float d = dx * dx + dy * dy;
        if (d < best_d) {
            best_d = d;
            best = i;
        }
    }
    return best;
}

static void draw_map(App *app, int w, int h)
{
    SDL_Renderer *r = app->renderer;

    /* Sfondo con griglia geografica leggera */
    SDL_SetRenderDrawColor(r, 32, 38, 48, 255);
    for (int lon = -10; lon <= 30; lon += 5) {
        float x = w * 0.5f + app->map_pan_x + (float)((lon - 10.0) * app->map_scale);
        SDL_RenderLine(r, x, TOPBAR_H, x, (float)h);
    }
    for (int lat = 35; lat <= 60; lat += 5) {
        float y = (h + TOPBAR_H) * 0.5f + app->map_pan_y -
                  (float)((lat - 48.5) * app->map_scale * 1.35);
        SDL_RenderLine(r, 0, y, (float)w, y);
    }

    /* Rotte */
    SDL_SetRenderDrawColor(r, 90, 110, 140, 255);
    for (int i = 0; i < ROUTE_COUNT; i++) {
        SDL_FPoint a = city_to_screen(app, kRoutes[i][0], w, h);
        SDL_FPoint b = city_to_screen(app, kRoutes[i][1], w, h);
        SDL_RenderLine(r, a.x, a.y, b.x, b.y);
    }

    /* Rotta selezionata */
    if (app->city_from >= 0 && app->city_to >= 0) {
        SDL_FPoint a = city_to_screen(app, app->city_from, w, h);
        SDL_FPoint b = city_to_screen(app, app->city_to, w, h);
        SDL_SetRenderDrawColor(r, 240, 140, 20, 255);
        SDL_RenderLine(r, a.x, a.y, b.x, b.y);
        SDL_RenderLine(r, a.x, a.y + 1, b.x, b.y + 1);
    }

    /* Citta' */
    for (int i = 0; i < CITY_COUNT; i++) {
        SDL_FPoint p = city_to_screen(app, i, w, h);
        bool selected = (i == app->city_from || i == app->city_to);
        if (selected) SDL_SetRenderDrawColor(r, 240, 140, 20, 255);
        else SDL_SetRenderDrawColor(r, 230, 235, 245, 255);
        SDL_FRect dot = { p.x - 4, p.y - 4, 8, 8 };
        SDL_RenderFillRect(r, &dot);
        SDL_SetRenderDrawColor(r, 220, 226, 238, 255);
        SDL_RenderDebugText(r, p.x + 8, p.y - 4, kCities[i].name);
    }

    /* Pannello info */
    SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(r, 10, 13, 18, 220);
    SDL_FRect panel = { 16, TOPBAR_H + 16, 430, 118 };
    SDL_RenderFillRect(r, &panel);
    SDL_SetRenderDrawColor(r, 240, 240, 245, 255);
    SDL_RenderDebugText(r, 28, TOPBAR_H + 28,
                        "MAPPA EUROPA - click sx: partenza, click dx: destinazione");
    char buf[256];
    if (app->city_from >= 0) {
        snprintf(buf, sizeof(buf), "Partenza:     %s (%s)",
                 kCities[app->city_from].name, kCities[app->city_from].country);
        SDL_RenderDebugText(r, 28, TOPBAR_H + 52, buf);
    }
    if (app->city_to >= 0) {
        snprintf(buf, sizeof(buf), "Destinazione: %s (%s)",
                 kCities[app->city_to].name, kCities[app->city_to].country);
        SDL_RenderDebugText(r, 28, TOPBAR_H + 70, buf);
    }
    if (app->city_from >= 0 && app->city_to >= 0) {
        double km = haversine_km(kCities[app->city_from].lat, kCities[app->city_from].lon,
                                 kCities[app->city_to].lat, kCities[app->city_to].lon);
        double road_km = km * 1.25; /* stima stradale dichiarata */
        snprintf(buf, sizeof(buf),
                 "Distanza aria: %.0f km | strada stimata: %.0f km | guida ~%.1f h",
                 km, road_km, road_km / 80.0);
        SDL_SetRenderDrawColor(r, 240, 180, 90, 255);
        SDL_RenderDebugText(r, 28, TOPBAR_H + 92, buf);
    }
    /* Elenco citta' cliccabile sul lato destro */
    SDL_SetRenderDrawColor(r, 10, 13, 18, 220);
    SDL_FRect list = { w - 216.0f, TOPBAR_H + 16, 200, 40 + CITY_COUNT * 20.0f };
    SDL_RenderFillRect(r, &list);
    SDL_SetRenderDrawColor(r, 240, 240, 245, 255);
    SDL_RenderDebugText(r, w - 200.0f, TOPBAR_H + 28, "CITTA' (click sx/dx)");
    for (int i = 0; i < CITY_COUNT; i++) {
        float y = TOPBAR_H + 52 + i * 20.0f;
        if (i == app->city_from || i == app->city_to)
            SDL_SetRenderDrawColor(r, 240, 180, 90, 255);
        else
            SDL_SetRenderDrawColor(r, 205, 212, 226, 255);
        char row[128];
        snprintf(row, sizeof(row), "%s%s", kCities[i].name,
                 i == app->city_from ? "  [partenza]" :
                 i == app->city_to ? "  [arrivo]" : "");
        SDL_RenderDebugText(r, w - 200.0f, y, row);
    }
    SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_NONE);
}

/* ------------------------------------------------------------------ */
/* Pannello mod                                                        */
/* ------------------------------------------------------------------ */
static void format_size(uint32_t bytes, char *out, size_t out_size)
{
    if (bytes < 1024) snprintf(out, out_size, "%u B", bytes);
    else if (bytes < 1024 * 1024) snprintf(out, out_size, "%.1f KB", bytes / 1024.0);
    else snprintf(out, out_size, "%.1f MB", bytes / (1024.0 * 1024.0));
}

static void draw_mod_panel(App *app, int w, int h)
{
    SDL_Renderer *r = app->renderer;
    char buf[640];

    SDL_SetRenderDrawColor(r, 235, 238, 245, 255);
    SDL_RenderDebugText(r, 24, TOPBAR_H + 20,
                        "SCANNER MOD - trascina un .scs/.zip nella finestra");
    SDL_SetRenderDrawColor(r, 160, 170, 190, 255);
    snprintf(buf, sizeof(buf), "Cartella mod/: %d archivi trovati", app->mod_file_count);
    SDL_RenderDebugText(r, 24, TOPBAR_H + 40, buf);
    for (int i = 0; i < app->mod_file_count && i < 8; i++) {
        snprintf(buf, sizeof(buf), "  - %s", app->mod_files[i]);
        SDL_RenderDebugText(r, 24, TOPBAR_H + 58 + i * 16, buf);
    }

    int list_y = TOPBAR_H + 58 + 9 * 16;
    SDL_SetRenderDrawColor(r, 235, 238, 245, 255);
    if (app->archive_name[0]) {
        snprintf(buf, sizeof(buf), "Archivio: %s", app->archive_name);
        SDL_RenderDebugText(r, 24, list_y, buf);
    }
    SDL_SetRenderDrawColor(r, 160, 170, 190, 255);
    SDL_RenderDebugText(r, 24, list_y + 18, app->archive_status);

    /* Statistiche per tipo di file: utile per capire la struttura mod */
    if (app->entry_count > 0) {
        static const char *exts[] = { ".sii", ".def", ".pmd", ".pmg",
                                      ".dds", ".mat", ".tobj", ".sui" };
        char stats[512] = "Tipi: ";
        for (size_t k = 0; k < sizeof(exts) / sizeof(exts[0]); k++) {
            int count = 0;
            for (int i = 0; i < app->entry_count; i++)
                if (has_suffix_ci(app->entries[i].name, exts[k])) count++;
            if (count > 0) {
                char piece[64];
                snprintf(piece, sizeof(piece), "%s=%d  ", exts[k], count);
                strncat(stats, piece, sizeof(stats) - strlen(stats) - 1);
            }
        }
        SDL_SetRenderDrawColor(r, 150, 200, 160, 255);
        SDL_RenderDebugText(r, 24, list_y + 34, stats);
    }

    int visible = (h - list_y - 84) / 16;
    if (visible < 1) visible = 1;
    int max_scroll = app->entry_count - visible;
    if (max_scroll < 0) max_scroll = 0;
    if (app->mod_scroll > max_scroll) app->mod_scroll = max_scroll;
    if (app->mod_scroll < 0) app->mod_scroll = 0;

    for (int i = 0; i < visible; i++) {
        int idx = app->mod_scroll + i;
        if (idx >= app->entry_count) break;
        char sz[32];
        format_size(app->entries[idx].size, sz, sizeof(sz));
        bool is_dir = app->entries[idx].name[0] &&
                      app->entries[idx].name[strlen(app->entries[idx].name) - 1] == '/';
        if (is_dir) SDL_SetRenderDrawColor(r, 120, 180, 255, 255);
        else SDL_SetRenderDrawColor(r, 215, 220, 232, 255);
        snprintf(buf, sizeof(buf), "%-70.70s %10s", app->entries[idx].name, sz);
        SDL_RenderDebugText(r, 24, list_y + 56 + i * 16, buf);
    }
    (void)w;
}

/* ------------------------------------------------------------------ */
/* UI comune                                                           */
/* ------------------------------------------------------------------ */
static void draw_topbar(App *app, int w)
{
    SDL_Renderer *r = app->renderer;
    SDL_SetRenderDrawColor(r, 12, 14, 18, 255);
    SDL_FRect bar = { 0, 0, (float)w, TOPBAR_H };
    SDL_RenderFillRect(r, &bar);
    SDL_SetRenderDrawColor(r, 240, 140, 20, 255);
    SDL_FRect accent = { 0, TOPBAR_H - 2, (float)w, 2 };
    SDL_RenderFillRect(r, &accent);

    SDL_SetRenderDrawColor(r, 245, 245, 248, 255);
    SDL_RenderDebugText(r, 16, 16, "HTOOL  ETS2 MODDING TOOLKIT");

    static const char *tabs[3] = { "[1] VIEWER 3D", "[2] MAPPA", "[3] MOD" };
    for (int i = 0; i < 3; i++) {
        float x = 330.0f + i * 170.0f;
        if ((int)app->mode == i) {
            SDL_SetRenderDrawColor(r, 240, 140, 20, 255);
            SDL_FRect sel = { x - 8, 8, 150, 28 };
            SDL_RenderFillRect(r, &sel);
            SDL_SetRenderDrawColor(r, 10, 10, 12, 255);
        } else {
            SDL_SetRenderDrawColor(r, 200, 206, 220, 255);
        }
        SDL_RenderDebugText(r, x, 16, tabs[i]);
    }
    SDL_SetRenderDrawColor(r, 150, 158, 175, 255);
    SDL_RenderDebugText(r, w - 190.0f, 16, "[H] AIUTO   [ESC] ESCI");
}

static void draw_status(App *app, int w, int h)
{
    SDL_Renderer *r = app->renderer;
    SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(r, 10, 13, 18, 215);
    SDL_FRect bar = { 0, h - 30.0f, (float)w, 30 };
    SDL_RenderFillRect(r, &bar);
    SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_NONE);
    SDL_SetRenderDrawColor(r, 210, 216, 230, 255);
    SDL_RenderDebugText(r, 16, h - 21.0f, app->status);
}

static void draw_help(App *app, int w, int h)
{
    SDL_Renderer *r = app->renderer;
    SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(r, 5, 7, 10, 225);
    SDL_FRect bg = { 0, 0, (float)w, (float)h };
    SDL_RenderFillRect(r, &bg);
    SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_NONE);

    static const char *lines[] = {
        "HTOOL - AIUTO",
        "",
        "1 / 2 / 3 .......... Viewer 3D / Mappa / Scanner mod",
        "Trascina mouse ..... Ruota camera (viewer) o sposta mappa",
        "Rotella ............ Zoom",
        "Drag & drop ........ Carica .obj, ispeziona .scs/.zip",
        "Click sx/dx mappa .. Partenza / destinazione",
        "R .................. Reset camera o mappa",
        "F .................. Wireframe on/off (viewer)",
        "TAB ................ Cambia modalita', frecce: ruota/sposta",
        "H .................. Mostra/nascondi questo aiuto",
        "ESC ................ Esci",
        "",
        "Formati nativi ETS2 (PMD/PMG, settori mappa, .scs hash):",
        "non ancora supportati, vedi roadmap nel README.",
    };
    SDL_SetRenderDrawColor(r, 240, 240, 245, 255);
    for (size_t i = 0; i < sizeof(lines) / sizeof(lines[0]); i++)
        SDL_RenderDebugText(r, w * 0.5f - 260, h * 0.5f - 120 + (float)i * 22, lines[i]);
}

/* ------------------------------------------------------------------ */
/* Caricamento file (argomento CLI o drag & drop)                      */
/* ------------------------------------------------------------------ */
static void app_open_file(App *app, const char *path)
{
    if (has_suffix_ci(path, ".obj")) {
        if (model_load_obj(&app->model, path)) {
            app->distance = app->model.radius * 3.2f;
            app->mode = MODE_VIEWER;
            snprintf(app->status, sizeof(app->status),
                     "Modello caricato: %s (%d vertici, %d triangoli)",
                     app->model.name, app->model.vert_count, app->model.tri_count);
        } else {
            snprintf(app->status, sizeof(app->status),
                     "Errore: OBJ non valido o vuoto: %s", base_name(path));
        }
    } else if (has_suffix_ci(path, ".scs") || has_suffix_ci(path, ".zip")) {
        scan_archive(app, path);
        app->mod_scroll = 0;
        app->mode = MODE_MOD;
        snprintf(app->status, sizeof(app->status), "Archivio: %s - %s",
                 app->archive_name, app->archive_status);
    } else {
        snprintf(app->status, sizeof(app->status),
                 "Formato non supportato: %s (usa .obj, .scs o .zip)",
                 base_name(path));
    }
}

static void app_reset_view(App *app)
{
    app->yaw = 0.7f;
    app->pitch = 0.45f;
    app->distance = app->model.radius * 3.2f;
    app->map_scale = 26.0f;
    app->map_pan_x = 0;
    app->map_pan_y = 0;
}

/* ------------------------------------------------------------------ */
/* Eventi                                                              */
/* ------------------------------------------------------------------ */
static void app_handle_event(App *app, const SDL_Event *e, int w, int h)
{
    switch (e->type) {
    case SDL_EVENT_QUIT:
        app->running = false;
        break;

    case SDL_EVENT_DROP_FILE:
        if (e->drop.data) app_open_file(app, e->drop.data);
        break;

    case SDL_EVENT_KEY_DOWN:
        switch (e->key.key) {
        case SDLK_ESCAPE: app->running = false; break;
        case SDLK_1: app->mode = MODE_VIEWER; break;
        case SDLK_2: app->mode = MODE_MAP; break;
        case SDLK_3:
            app->mode = MODE_MOD;
            scan_mod_folder(app);
            break;
        case SDLK_H: app->show_help = !app->show_help; break;
        case SDLK_R: app_reset_view(app); break;
        case SDLK_F:
            app->wireframe = !app->wireframe;
            snprintf(app->status, sizeof(app->status), "Wireframe: %s",
                     app->wireframe ? "attivo" : "disattivo");
            break;
        case SDLK_TAB:
            app->mode = (Mode)(((int)app->mode + 1) % 3);
            if (app->mode == MODE_MOD) scan_mod_folder(app);
            break;
        case SDLK_LEFT:
            if (app->mode == MODE_VIEWER) app->yaw -= 0.12f;
            else if (app->mode == MODE_MAP) app->map_pan_x += 24.0f;
            break;
        case SDLK_RIGHT:
            if (app->mode == MODE_VIEWER) app->yaw += 0.12f;
            else if (app->mode == MODE_MAP) app->map_pan_x -= 24.0f;
            break;
        case SDLK_UP:
            if (app->mode == MODE_VIEWER)
                app->pitch = clampf(app->pitch - 0.08f, -1.4f, 1.4f);
            else if (app->mode == MODE_MAP) app->map_pan_y += 24.0f;
            else if (app->mode == MODE_MOD && app->mod_scroll > 0) app->mod_scroll--;
            break;
        case SDLK_DOWN:
            if (app->mode == MODE_VIEWER)
                app->pitch = clampf(app->pitch + 0.08f, -1.4f, 1.4f);
            else if (app->mode == MODE_MAP) app->map_pan_y -= 24.0f;
            else if (app->mode == MODE_MOD) app->mod_scroll++;
            break;
        default: break;
        }
        break;

    case SDL_EVENT_MOUSE_BUTTON_DOWN: {
        float mx = e->button.x, my = e->button.y;
        if (my < TOPBAR_H && e->button.button == SDL_BUTTON_LEFT) {
            for (int i = 0; i < 3; i++) {
                float x = 330.0f + i * 170.0f;
                if (mx >= x - 8 && mx < x + 142) {
                    app->mode = (Mode)i;
                    if (app->mode == MODE_MOD) scan_mod_folder(app);
                }
            }
            break;
        }
        if (app->mode == MODE_VIEWER && e->button.button == SDL_BUTTON_LEFT) {
            app->dragging = true;
            app->last_mouse_x = mx;
            app->last_mouse_y = my;
        } else if (app->mode == MODE_MAP) {
            int city = -1;
            if (mx >= w - 216.0f && my >= TOPBAR_H + 44) {
                int row = (int)((my - (TOPBAR_H + 44)) / 20.0f);
                if (row >= 0 && row < CITY_COUNT) city = row;
            }
            if (city < 0) city = nearest_city(app, mx, my, w, h);
            if (city >= 0 && e->button.button == SDL_BUTTON_LEFT)
                app->city_from = city;
            else if (city >= 0 && e->button.button == SDL_BUTTON_RIGHT)
                app->city_to = city;
            else if (e->button.button == SDL_BUTTON_LEFT) {
                app->map_dragging = true;
                app->last_mouse_x = mx;
                app->last_mouse_y = my;
            }
        }
        break;
    }

    case SDL_EVENT_MOUSE_BUTTON_UP:
        app->dragging = false;
        app->map_dragging = false;
        break;

    case SDL_EVENT_MOUSE_MOTION:
        if (app->dragging && app->mode == MODE_VIEWER) {
            app->yaw += (e->motion.x - app->last_mouse_x) * 0.01f;
            app->pitch = clampf(app->pitch + (e->motion.y - app->last_mouse_y) * 0.01f,
                                -1.4f, 1.4f);
            app->last_mouse_x = e->motion.x;
            app->last_mouse_y = e->motion.y;
        } else if (app->map_dragging && app->mode == MODE_MAP) {
            app->map_pan_x += e->motion.x - app->last_mouse_x;
            app->map_pan_y += e->motion.y - app->last_mouse_y;
            app->last_mouse_x = e->motion.x;
            app->last_mouse_y = e->motion.y;
        }
        break;

    case SDL_EVENT_MOUSE_WHEEL:
        if (app->mode == MODE_VIEWER) {
            app->distance = clampf(app->distance * (e->wheel.y > 0 ? 0.9f : 1.1f),
                                   app->model.radius * 0.6f, app->model.radius * 12.0f);
        } else if (app->mode == MODE_MAP) {
            app->map_scale = clampf(app->map_scale * (e->wheel.y > 0 ? 1.12f : 0.89f),
                                    8.0f, 140.0f);
        } else if (app->mode == MODE_MOD) {
            app->mod_scroll -= (int)e->wheel.y * 3;
            if (app->mod_scroll < 0) app->mod_scroll = 0;
        }
        break;

    default:
        break;
    }
}

/* ------------------------------------------------------------------ */
/* Frame                                                               */
/* ------------------------------------------------------------------ */
static void app_frame(void *userdata)
{
    App *app = (App *)userdata;
    int w = WINDOW_W, h = WINDOW_H;
    SDL_GetWindowSize(app->window, &w, &h);

    SDL_Event e;
    while (SDL_PollEvent(&e))
        app_handle_event(app, &e, w, h);

    SDL_Renderer *r = app->renderer;
    SDL_SetRenderDrawColor(r, 18, 22, 30, 255);
    SDL_RenderClear(r);

    if (app->mode == MODE_VIEWER) {
        draw_grid(app, w, h);
        draw_model(app, w, h);
        char buf[512];
        SDL_SetRenderDrawColor(r, 235, 238, 245, 255);
        snprintf(buf, sizeof(buf), "%s", app->model.name);
        SDL_RenderDebugText(r, 24, TOPBAR_H + 20, buf);
        SDL_SetRenderDrawColor(r, 160, 170, 190, 255);
        snprintf(buf, sizeof(buf),
                 "%d vertici | %d triangoli | trascina: ruota | rotella: zoom",
                 app->model.vert_count, app->model.tri_count);
        SDL_RenderDebugText(r, 24, TOPBAR_H + 40, buf);
    } else if (app->mode == MODE_MAP) {
        draw_map(app, w, h);
    } else {
        draw_mod_panel(app, w, h);
    }

    draw_topbar(app, w);
    draw_status(app, w, h);
    if (app->show_help) draw_help(app, w, h);

    SDL_RenderPresent(r);
#ifndef __EMSCRIPTEN__
    SDL_Delay(8); /* ~120 fps max, niente busy loop */
#endif
}

int main(int argc, char **argv)
{
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        fprintf(stderr, "SDL_Init fallita: %s\n", SDL_GetError());
        return 1;
    }

    App app;
    memset(&app, 0, sizeof(app));
    app.running = true;
    app.mode = MODE_VIEWER;
    app.city_from = 1;  /* Milano */
    app.city_to = 0;    /* Berlino: rotta esempio all'avvio */
    snprintf(app.archive_status, sizeof(app.archive_status),
             "Nessun archivio caricato.");
    snprintf(app.status, sizeof(app.status),
             "Benvenuto in HTool: trascina un .obj o un .scs, oppure premi 2 per la mappa.");

    app.window = SDL_CreateWindow("HTool - ETS2 Modding Toolkit",
                                  WINDOW_W, WINDOW_H, SDL_WINDOW_RESIZABLE);
    if (!app.window) {
        fprintf(stderr, "SDL_CreateWindow fallita: %s\n", SDL_GetError());
        SDL_Quit();
        return 1;
    }
    app.renderer = SDL_CreateRenderer(app.window, NULL);
    if (!app.renderer) {
        fprintf(stderr, "SDL_CreateRenderer fallita: %s\n", SDL_GetError());
        SDL_DestroyWindow(app.window);
        SDL_Quit();
        return 1;
    }

    model_build_demo_truck(&app.model);
    app_reset_view(&app);
    scan_mod_folder(&app);

    if (argc > 1) app_open_file(&app, argv[1]);

#ifdef __EMSCRIPTEN__
    emscripten_set_main_loop_arg(app_frame, &app, 0, 1);
#else
    while (app.running)
        app_frame(&app);
#endif

    model_clear(&app.model);
    free(g_proj);
    SDL_DestroyRenderer(app.renderer);
    SDL_DestroyWindow(app.window);
    SDL_Quit();
    return 0;
}
