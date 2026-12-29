/*
 * HTool - ETS2 Modding Toolkit v1.0
 * Real 3D in SDL3 + OpenGL 3.3 core (declared: not SDL_GPU), procedural
 * truck + workshop, 3D Europe map visualizer, mod manager, ETS2 tools
 * suite, paintjob editor. No proprietary SCS assets: everything original.
 * PMD/PMG, map sectors and hashed .scs remain unsupported (see README).
 *
 * Uso: htool [modello.obj|archivio.scs] [--selftest]
 *      htool --screenshot-dir DIR   (QA: renderizza ogni vista e salva PNG)
 */
#include <SDL3/SDL.h>
#include "gl3d.h"
#include "tools.h"

#include <ctype.h>
#include <math.h>
#include <stdbool.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define WINDOW_W 1600
#define WINDOW_H 900
#define TOPBAR_H 52
#define MAX_ARCHIVE_ENTRIES 4096
#define MAX_MOD_FILES 256
#define PAINT_W 512
#define PAINT_H 256

typedef enum { MODE_VIEWER, MODE_MAP, MODE_MOD, MODE_TOOLS, MODE_PAINT } Mode;

static const MapCity kCities[] = {
    {"Berlino","Germania",52.520,13.405},{"Milano","Italia",45.464,9.190},
    {"Monaco","Germania",48.137,11.575},{"Vienna","Austria",48.208,16.374},
    {"Praga","Cechia",50.075,14.438},{"Parigi","Francia",48.857,2.352},
    {"Amsterdam","Paesi Bassi",52.368,4.904},{"Varsavia","Polonia",52.230,21.011},
    {"Roma","Italia",41.903,12.496},{"Madrid","Spagna",40.417,-3.704},
    {"Amburgo","Germania",53.551,9.993},{"Zurigo","Svizzera",47.376,8.542},
    {"Budapest","Ungheria",47.498,19.040},{"Bruxelles","Belgio",50.847,4.357},
    {"Copenaghen","Danimarca",55.676,12.568},{"Lione","Francia",45.764,4.836},
    {"Napoli","Italia",40.852,14.268},{"Torino","Italia",45.070,7.687},
    {"Venezia","Italia",45.440,12.315},{"Stoccarda","Germania",48.775,9.182},
};
#define CITY_COUNT ((int)(sizeof(kCities)/sizeof(kCities[0])))
static const int kRoutes[][2] = {
    {0,2},{0,4},{0,7},{0,10},{0,14},{0,6},{1,2},{1,11},{1,15},{1,8},
    {1,17},{1,18},{2,3},{2,4},{2,11},{2,19},{3,4},{3,12},{4,7},{4,12},
    {5,6},{5,13},{5,15},{5,9},{6,13},{6,10},{8,16},{10,14},{15,9},{15,11},
    {17,19},{18,3},{16,8},{5,17}};
#define ROUTE_COUNT ((int)(sizeof(kRoutes)/sizeof(kRoutes[0])))

typedef struct { char name[512]; uint32_t size; } ArchiveEntry;

typedef struct {
    SDL_Window *window;
    SDL_Renderer *renderer;
    bool running;
    Mode mode;
    bool show_help;
    float time_s;
    /* 3D scene / configurator */
    SceneParams scene;
    CameraParams cam;
    float drive_speed;
    bool keys[512];
    /* OBJ model */
    float *obj_verts; int obj_vert_count, obj_vert_cap;
    int *obj_tris; int obj_tri_count, obj_tri_cap;
    float obj_center[3], obj_radius;
    char obj_name[256];
    /* map */
    MapParams map;
    int city_from, city_to;
    double fuel_price, consumption, cargo_tonnes;
    /* mods */
    ArchiveEntry entries[MAX_ARCHIVE_ENTRIES];
    int entry_count;
    char archive_name[512], archive_status[256], archive_path[1024];
    int mod_scroll;
    ModEntry mods[MAX_MOD_FILES];
    int mod_count, mod_selected;
    char conflicts[4096];
    /* tools */
    Telemetry telemetry;
    CargoJob jobs[10];
    int job_count, job_selected;
    SaveInfo save_info;
    SoundInfo sound_info;
    int bench_selected;
    char search[128];
    bool search_active;
    /* paint */
    unsigned char paint[PAINT_W * PAINT_H * 4];
    float paint_color[3];
    int brush;
    bool painting;
    /* ui */
    char status[512];
    float mouse_x, mouse_y;
    bool dragging;
    float last_mx, last_my;
    int theme; /* 0 Noir, 1 Paper */
} App;

static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }
static bool suffix_ci(const char *p, const char *s)
{
    size_t lp = strlen(p), ls = strlen(s);
    if (lp < ls) return false;
    for (size_t i = 0; i < ls; i++)
        if (tolower((unsigned char)p[lp-ls+i]) != tolower((unsigned char)s[i])) return false;
    return true;
}
static const char *base_name(const char *p)
{
    const char *a = strrchr(p, '/'), *b = strrchr(p, '\\');
    const char *s = a > b ? a : b;
    return s ? s + 1 : p;
}
static double haversine_km(double la1, double lo1, double la2, double lo2)
{
    double dla = (la2-la1)*M_PI/180, dlo = (lo2-lo1)*M_PI/180;
    double a = sin(dla/2)*sin(dla/2) +
               cos(la1*M_PI/180)*cos(la2*M_PI/180)*sin(dlo/2)*sin(dlo/2);
    return 6371.0 * 2 * atan2(sqrt(a), sqrt(1-a));
}

/* ---------- OBJ loader ---------- */
static bool load_obj(App *app, const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f) return false;
    app->obj_vert_count = 0; app->obj_tri_count = 0;
    char line[4096];
    while (fgets(line, sizeof(line), f)) {
        if (line[0] == 'v' && line[1] == ' ') {
            float x, y, z;
            if (sscanf(line+2, "%f %f %f", &x, &y, &z) == 3) {
                if (app->obj_vert_count >= app->obj_vert_cap) {
                    int cap = app->obj_vert_cap ? app->obj_vert_cap*2 : 4096;
                    float *nv = realloc(app->obj_verts, (size_t)cap*3*sizeof(float));
                    if (!nv) break;
                    app->obj_verts = nv; app->obj_vert_cap = cap;
                }
                float *d = app->obj_verts + app->obj_vert_count*3;
                d[0]=x; d[1]=y; d[2]=z;
                app->obj_vert_count++;
            }
        } else if (line[0] == 'f' && line[1] == ' ') {
            int idx[64], n = 0;
            char *p = line + 2;
            while (*p && n < 64) {
                while (*p==' '||*p=='\t') p++;
                if (!*p || *p=='\n' || *p=='\r') break;
                char *end = NULL;
                long vi = strtol(p, &end, 10);
                if (end == p) break;
                idx[n++] = vi > 0 ? (int)vi-1 : app->obj_vert_count + (int)vi;
                p = end;
                while (*p && *p!=' ' && *p!='\t' && *p!='\n' && *p!='\r') p++;
            }
            for (int i = 1; i+1 < n; i++) {
                if (app->obj_tri_count >= app->obj_tri_cap) {
                    int cap = app->obj_tri_cap ? app->obj_tri_cap*2 : 4096;
                    int *nt = realloc(app->obj_tris, (size_t)cap*3*sizeof(int));
                    if (!nt) break;
                    app->obj_tris = nt; app->obj_tri_cap = cap;
                }
                int *d = app->obj_tris + app->obj_tri_count*3;
                d[0]=idx[0]; d[1]=idx[i]; d[2]=idx[i+1];
                app->obj_tri_count++;
            }
        }
    }
    fclose(f);
    if (!app->obj_vert_count || !app->obj_tri_count) return false;
    float mn[3] = {1e30f,1e30f,1e30f}, mx[3] = {-1e30f,-1e30f,-1e30f};
    for (int i = 0; i < app->obj_vert_count; i++)
        for (int k = 0; k < 3; k++) {
            float v = app->obj_verts[i*3+k];
            if (v < mn[k]) mn[k] = v;
            if (v > mx[k]) mx[k] = v;
        }
    float dx=mx[0]-mn[0], dy=mx[1]-mn[1], dz=mx[2]-mn[2];
    app->obj_center[0]=(mn[0]+mx[0])/2; app->obj_center[1]=(mn[1]+mx[1])/2;
    app->obj_center[2]=(mn[2]+mx[2])/2;
    app->obj_radius = fmaxf(0.5f, sqrtf(dx*dx+dy*dy+dz*dz)/2);
    snprintf(app->obj_name, sizeof(app->obj_name), "%s", base_name(path));
    return true;
}

/* ---------- archive scanner ---------- */
static uint16_t rd16(const unsigned char *p){return (uint16_t)(p[0]|(p[1]<<8));}
static uint32_t rd32(const unsigned char *p){
    return (uint32_t)p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24);}
static void scan_archive(App *app, const char *path)
{
    app->entry_count = 0;
    snprintf(app->archive_name, sizeof(app->archive_name), "%s", base_name(path));
    snprintf(app->archive_path, sizeof(app->archive_path), "%s", path);
    FILE *f = fopen(path, "rb");
    if (!f) { snprintf(app->archive_status, sizeof(app->archive_status), "Impossibile aprire."); return; }
    fseek(f, 0, SEEK_END); long size = ftell(f); fseek(f, 0, SEEK_SET);
    if (size <= 0 || size > 512L*1024*1024) {
        fclose(f);
        snprintf(app->archive_status, sizeof(app->archive_status), "Vuoto o >512 MB.");
        return;
    }
    unsigned char *buf = malloc((size_t)size);
    if (!buf) { fclose(f); return; }
    size_t rd = fread(buf, 1, (size_t)size, f);
    fclose(f);
    if (rd < 4 || buf[0] != 'P' || buf[1] != 'K') {
        free(buf);
        snprintf(app->archive_status, sizeof(app->archive_status),
                 "Non ZIP: probabile .scs hash (DLC ufficiale), non supportato.");
        return;
    }
    size_t pos = 0;
    while (pos + 30 <= rd && app->entry_count < MAX_ARCHIVE_ENTRIES) {
        if (!(buf[pos]=='P'&&buf[pos+1]=='K'&&buf[pos+2]==3&&buf[pos+3]==4)) break;
        uint16_t flags = rd16(buf+pos+6);
        uint32_t comp = rd32(buf+pos+18), raw = rd32(buf+pos+22);
        uint16_t nlen = rd16(buf+pos+26), elen = rd16(buf+pos+28);
        if (pos + 30 + nlen > rd) break;
        ArchiveEntry *e = &app->entries[app->entry_count];
        size_t cn = nlen < sizeof(e->name)-1 ? nlen : sizeof(e->name)-1;
        memcpy(e->name, buf+pos+30, cn); e->name[cn] = 0;
        e->size = raw;
        app->entry_count++;
        if (flags & 0x08) {
            snprintf(app->archive_status, sizeof(app->archive_status),
                     "Data descriptor: elenco parziale (%d voci).", app->entry_count);
            free(buf); return;
        }
        pos += 30 + nlen + elen + comp;
    }
    free(buf);
    snprintf(app->archive_status, sizeof(app->archive_status),
             "%d voci lette dagli header ZIP.", app->entry_count);
}
static void scan_mod_folder(App *app)
{
    /* keep enabled/priority across rescans by name */
    ModEntry old[MAX_MOD_FILES];
    int old_count = app->mod_count;
    memcpy(old, app->mods, sizeof(old));
    app->mod_count = 0;
    const char *patterns[] = {"*.scs", "*.zip"};
    for (int i = 0; i < 2; i++) {
        int count = 0;
        char **files = SDL_GlobDirectory("mod", patterns[i], 0, &count);
        if (!files) continue;
        for (int j = 0; j < count && app->mod_count < MAX_MOD_FILES; j++) {
            ModEntry *me = &app->mods[app->mod_count];
            memset(me, 0, sizeof(*me));
            snprintf(me->name, sizeof(me->name), "%s", files[j]);
            me->enabled = true;
            me->priority = app->mod_count;
            for (int k = 0; k < old_count; k++)
                if (strcmp(old[k].name, me->name) == 0) {
                    me->enabled = old[k].enabled;
                    me->priority = old[k].priority;
                }
            char path[1024];
            snprintf(path, sizeof(path), "mod/%s", files[j]);
            bool deflated = false;
            tools_manifest_from_archive(path, &me->manifest, &deflated);
            app->mod_count++;
        }
        SDL_free(files);
    }
    tools_mod_conflicts(app->mods, app->mod_count, app->conflicts, sizeof(app->conflicts));
}
static void open_file(App *app, const char *path)
{
    if (suffix_ci(path, ".obj")) {
        if (load_obj(app, path)) {
            app->mode = MODE_VIEWER;
            snprintf(app->status, sizeof(app->status),
                     "OBJ caricato sul turntable: %s (%d vertici, %d triangoli)",
                     app->obj_name, app->obj_vert_count, app->obj_tri_count);
        } else snprintf(app->status, sizeof(app->status), "OBJ non valido: %s", base_name(path));
    } else if (suffix_ci(path, ".scs") || suffix_ci(path, ".zip")) {
        scan_archive(app, path);
        tools_sound_inspect(path, &app->sound_info);
        app->mod_scroll = 0;
        app->mode = MODE_MOD;
        snprintf(app->status, sizeof(app->status), "Archivio %s - %s",
                 app->archive_name, app->archive_status);
    } else {
        snprintf(app->status, sizeof(app->status),
                 "Formato non supportato: %s (.obj/.scs/.zip)", base_name(path));
    }
}

/* ---------- UI primitives (B/N premium) ---------- */
typedef struct { Uint8 r, g, b, a; } Col;
static Col col_bg(App *a){ return a->theme ? (Col){246,246,247,255} : (Col){10,10,10,255}; }
static Col col_panel(App *a){ return a->theme ? (Col){255,255,255,242} : (Col){18,18,19,242}; }
static Col col_border(App *a){ return a->theme ? (Col){220,220,224,255} : (Col){42,42,46,255}; }
static Col col_text(App *a){ return a->theme ? (Col){17,17,19,255} : (Col){242,242,244,255}; }
static Col col_muted(App *a){ return a->theme ? (Col){110,110,118,255} : (Col){163,163,171,255}; }
static void set_col(App *app, Col c){ SDL_SetRenderDrawColor(app->renderer, c.r, c.g, c.b, c.a); }
static void panel(App *app, float x, float y, float w, float h)
{
    SDL_SetRenderDrawBlendMode(app->renderer, SDL_BLENDMODE_BLEND);
    set_col(app, col_panel(app));
    SDL_FRect r = {x, y, w, h};
    SDL_RenderFillRect(app->renderer, &r);
    set_col(app, col_border(app));
    SDL_RenderRect(app->renderer, &r);
    SDL_SetRenderDrawBlendMode(app->renderer, SDL_BLENDMODE_NONE);
}
static void text(App *app, float x, float y, Col c, const char *s)
{
    set_col(app, c);
    SDL_RenderDebugText(app->renderer, x, y, s);
}
static void textf(App *app, float x, float y, Col c, const char *fmt, ...)
{
    char buf[640];
    va_list ap; va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    text(app, x, y, c, buf);
}
static bool button(App *app, float x, float y, float w, float h, const char *label,
                   bool primary, bool clicked)
{
    bool hover = app->mouse_x >= x && app->mouse_x < x+w &&
                 app->mouse_y >= y && app->mouse_y < y+h;
    SDL_FRect r = {x, y, w, h};
    if (primary) set_col(app, app->theme ? (Col){17,17,19,255} : (Col){245,245,247,255});
    else set_col(app, hover ? col_border(app) : col_panel(app));
    SDL_RenderFillRect(app->renderer, &r);
    set_col(app, col_border(app));
    SDL_RenderRect(app->renderer, &r);
    Col tc = primary ? (app->theme ? (Col){255,255,255,255} : (Col){10,10,11,255})
                     : col_text(app);
    float tw = (float)strlen(label) * 8.0f;
    text(app, x + (w-tw)/2, y + h/2 - 4, tc, label);
    return hover && clicked;
}
static void bar_gauge(App *app, float x, float y, float w, float frac, const char *label)
{
    text(app, x, y, col_muted(app), label);
    SDL_FRect bg = {x, y+14, w, 10};
    set_col(app, col_border(app));
    SDL_RenderFillRect(app->renderer, &bg);
    SDL_FRect fg = {x, y+14, w * clampf(frac, 0, 1), 10};
    set_col(app, col_text(app));
    SDL_RenderFillRect(app->renderer, &fg);
}

/* ---------- views ---------- */
static void blit_surface(App *app, SDL_Surface *surf, int w, int h)
{
    if (!surf) {
        set_col(app, col_bg(app));
        SDL_RenderClear(app->renderer);
        text(app, 40, TOPBAR_H + 40, col_text(app),
             "Renderer 3D non disponibile: serve OpenGL 3.3.");
        return;
    }
    SDL_Texture *tex = SDL_CreateTextureFromSurface(app->renderer, surf);
    SDL_DestroySurface(surf);
    if (tex) {
        SDL_FRect dst = {0, TOPBAR_H, (float)w, (float)(h - TOPBAR_H)};
        SDL_RenderTexture(app->renderer, tex, NULL, &dst);
        SDL_DestroyTexture(tex);
    }
}

static const float kCabColors[][3] = {
    {0.92f,0.92f,0.94f},{0.08f,0.08f,0.09f},{0.75f,0.10f,0.12f},
    {0.10f,0.28f,0.72f},{0.10f,0.48f,0.28f},{0.95f,0.55f,0.08f},
    {0.45f,0.47f,0.52f},{0.55f,0.12f,0.45f}};
static const char *kTrailerNames[] = {"Box", "Cisterna", "Pianale", "Centinato"};
static const char *kQualityNames[] = {"Bassa", "Media", "Alta", "Ultra"};
static const char *kCamNames[] = {"Orbitale", "Guida/inseguimento", "Cabina"};

static void draw_viewer(App *app, int w, int h, bool clicked)
{
    app->scene.obj_verts = app->obj_verts;
    app->scene.obj_tris = app->obj_tris;
    app->scene.obj_vert_count = app->obj_vert_count;
    app->scene.obj_tri_count = app->obj_tri_count;
    memcpy(app->scene.obj_center, app->obj_center, sizeof(app->obj_center));
    app->scene.obj_radius = app->obj_radius;
    app->scene.time_s = app->time_s;
    app->scene.speed_kmh = app->telemetry.speed_kmh;
    SDL_Surface *surf = gl3d_render_viewer(w, h - TOPBAR_H, &app->scene, &app->cam);
    blit_surface(app, surf, w, h);

    panel(app, 20, TOPBAR_H + 18, 430, 86);
    text(app, 36, TOPBAR_H + 32, col_text(app), "CAMION 3D - configuratore");
    textf(app, 36, TOPBAR_H + 52, col_muted(app), "%s", gl3d_renderer_name());
    textf(app, 36, TOPBAR_H + 70, col_muted(app),
          "Camera: %s | trascina ruota, rotella zoom, WASD guida, C camera",
          kCamNames[app->cam.mode]);
    if (app->obj_name[0])
        textf(app, 36, TOPBAR_H + 88, col_muted(app), "OBJ sul turntable: %s", app->obj_name);

    float px = w - 330.0f, py = TOPBAR_H + 18;
    panel(app, px, py, 310, 560);
    text(app, px+18, py+16, col_text(app), "CONFIGURATORE");
    text(app, px+18, py+42, col_muted(app), "Colore cabina");
    for (int i = 0; i < 8; i++) {
        float x = px + 18 + i * 34;
        SDL_FRect sw = {x, py+62, 28, 28};
        SDL_SetRenderDrawColor(app->renderer,
            (Uint8)(kCabColors[i][0]*255), (Uint8)(kCabColors[i][1]*255),
            (Uint8)(kCabColors[i][2]*255), 255);
        SDL_RenderFillRect(app->renderer, &sw);
        set_col(app, col_border(app));
        SDL_RenderRect(app->renderer, &sw);
        if (clicked && app->mouse_x >= x && app->mouse_x < x+28 &&
            app->mouse_y >= py+62 && app->mouse_y < py+90) {
            memcpy(app->scene.cab_color, kCabColors[i], sizeof(app->scene.cab_color));
            snprintf(app->status, sizeof(app->status), "Colore cabina aggiornato.");
        }
    }
    char buf[256];
    snprintf(buf, sizeof(buf), "Rimorchio: %s >", kTrailerNames[app->scene.trailer_type]);
    if (button(app, px+18, py+106, 274, 34, buf, false, clicked))
        app->scene.trailer_type = (app->scene.trailer_type + 1) % 4;
    struct { const char *label; bool *flag; } toggles[] = {
        {"Spoiler tetto", &app->scene.spoiler},
        {"Bullbar", &app->scene.bullbar},
        {"Luci tetto", &app->scene.roof_lights},
        {"Minigonne laterali", &app->scene.side_skirts},
        {"Scarico verticale", &app->scene.exhaust_stack},
        {"Fari accesi", &app->scene.headlights},
        {"Ombre", &app->scene.shadows},
        {"Nebbia", &app->scene.fog},
    };
    for (int i = 0; i < 8; i++) {
        snprintf(buf, sizeof(buf), "%s %s", *toggles[i].flag ? "[x]" : "[ ]",
                 toggles[i].label);
        if (button(app, px+18, py+150+i*38, 274, 32, buf, false, clicked))
            *toggles[i].flag = !*toggles[i].flag;
    }
    snprintf(buf, sizeof(buf), "Qualita': %s >", kQualityNames[app->scene.quality]);
    if (button(app, px+18, py+462, 274, 34, buf, false, clicked))
        app->scene.quality = (app->scene.quality + 1) % 4;
    snprintf(buf, sizeof(buf), "Camera: %s >", kCamNames[app->cam.mode]);
    if (button(app, px+18, py+504, 274, 34, buf, true, clicked))
        app->cam.mode = (app->cam.mode + 1) % 3;
    /* stats */
    float power = 450 + (app->scene.spoiler ? 15 : 0) + (app->scene.exhaust_stack ? 10 : 0);
    float weight = 8.2f + app->scene.trailer_type * 0.7f;
    textf(app, 36, h - 108, col_text(app),
          "Statistiche stimate: %.0f CV | tara %.1f t | velocita' %.0f km/h | marcia %d",
          power, weight, app->telemetry.speed_kmh, app->telemetry.gear);
}

static void draw_map(App *app, int w, int h, bool clicked)
{
    app->map.from = app->city_from;
    app->map.to = app->city_to;
    app->map.time_s = app->time_s;
    app->map.anim_t = fmodf(app->time_s * 0.06f, 1.0f);
    SDL_Surface *surf = gl3d_render_map(w, h - TOPBAR_H, kCities, CITY_COUNT,
                                        kRoutes, ROUTE_COUNT, &app->map);
    blit_surface(app, surf, w, h);
    for (int i = 0; i < CITY_COUNT; i++) {
        float x, y;
        if (gl3d_map_project(w, h - TOPBAR_H, &app->map, kCities[i].lat, kCities[i].lon, &x, &y)) {
            bool sel = i == app->city_from || i == app->city_to;
            text(app, x + 10, y + TOPBAR_H - 4,
                 sel ? (Col){255,170,60,255} : (Col){240,242,246,255}, kCities[i].name);
            if (clicked && fabsf(app->mouse_x - x) < 18 && fabsf(app->mouse_y - (y+TOPBAR_H)) < 18) {
                if (SDL_GetModState() & SDL_KMOD_SHIFT) app->city_to = i;
                else app->city_from = i;
            }
        }
    }
    double air = haversine_km(kCities[app->city_from].lat, kCities[app->city_from].lon,
                              kCities[app->city_to].lat, kCities[app->city_to].lon);
    RoutePlan rp = tools_plan_route(air, app->consumption, app->fuel_price,
                                    app->cargo_tonnes, 0.06);
    panel(app, 20, TOPBAR_H + 18, 470, 300);
    text(app, 36, TOPBAR_H + 32, col_text(app), "MAPPA EUROPA 3D + ROUTE PLANNER");
    textf(app, 36, TOPBAR_H + 58, col_muted(app), "Da %s a %s (click: partenza, Shift+click: arrivo)",
          kCities[app->city_from].name, kCities[app->city_to].name);
    textf(app, 36, TOPBAR_H + 84, col_text(app), "Distanza aria %.0f km | strada stimata %.0f km",
          rp.air_km, rp.road_km);
    textf(app, 36, TOPBAR_H + 106, col_text(app), "Tempo guida ~%.1f h | carburante %.0f L (%.0f EUR)",
          rp.hours, rp.fuel_l, rp.fuel_cost);
    textf(app, 36, TOPBAR_H + 128, col_text(app), "Pedaggi stimati %.0f EUR | usura %.0f EUR",
          rp.toll_est, rp.wear_cost);
    textf(app, 36, TOPBAR_H + 150, col_text(app), "Ricavo stimato %.0f EUR | profitto %.0f EUR",
          rp.revenue, rp.profit);
    text(app, 36, TOPBAR_H + 176, col_muted(app),
         "Stime dichiarate, non dati economia ETS2 reali.");
    char buf[256];
    snprintf(buf, sizeof(buf), "Carico: %.0f t  [+/-]", app->cargo_tonnes);
    if (button(app, 36, TOPBAR_H + 200, 210, 32, buf, false, clicked))
        app->cargo_tonnes = app->cargo_tonnes >= 25 ? 5 : app->cargo_tonnes + 5;
    snprintf(buf, sizeof(buf), "Consumo: %.0f L/100km", app->consumption);
    if (button(app, 256, TOPBAR_H + 200, 218, 32, buf, false, clicked))
        app->consumption = app->consumption >= 40 ? 24 : app->consumption + 4;
    snprintf(buf, sizeof(buf), "Gasolio: %.2f EUR/L", app->fuel_price);
    if (button(app, 36, TOPBAR_H + 242, 210, 32, buf, false, clicked))
        app->fuel_price = app->fuel_price >= 2.2 ? 1.4 : app->fuel_price + 0.2;
    if (button(app, 256, TOPBAR_H + 242, 218, 32, "Inverti rotta", true, clicked)) {
        int t = app->city_from; app->city_from = app->city_to; app->city_to = t;
    }
    panel(app, w - 280.0f, TOPBAR_H + 18, 260, 44 + CITY_COUNT * 19.0f);
    text(app, w - 262.0f, TOPBAR_H + 32, col_text(app), "CITTA' / POI");
    for (int i = 0; i < CITY_COUNT; i++) {
        float y = TOPBAR_H + 56 + i * 19.0f;
        bool sel = i == app->city_from || i == app->city_to;
        textf(app, w - 262.0f, y, sel ? (Col){255,170,60,255} : col_muted(app),
              "%s (%s)%s", kCities[i].name, kCities[i].country,
              i == app->city_from ? " [da]" : i == app->city_to ? " [a]" : "");
        if (clicked && app->mouse_x >= w - 280 && app->mouse_y >= y - 3 &&
            app->mouse_y < y + 16) {
            if (SDL_GetModState() & SDL_KMOD_SHIFT) app->city_to = i;
            else app->city_from = i;
        }
    }
}

static void draw_mod(App *app, int w, int h, bool clicked)
{
    set_col(app, col_bg(app));
    SDL_RenderClear(app->renderer);
    panel(app, 20, TOPBAR_H + 18, 560, h - TOPBAR_H - 90);
    text(app, 36, TOPBAR_H + 32, col_text(app), "MOD MANAGER - cartella mod/");
    textf(app, 36, TOPBAR_H + 54, col_muted(app),
          "%d archivi | trascina .scs/.zip | ordine: priorita' crescente", app->mod_count);
    if (app->mod_count == 0)
        text(app, 36, TOPBAR_H + 84, col_muted(app),
             "Nessuna mod in mod/: crea la cartella e metti .scs/.zip.");
    for (int i = 0; i < app->mod_count && i < 22; i++) {
        float y = TOPBAR_H + 84 + i * 30.0f;
        ModEntry *me = &app->mods[i];
        if (i == app->mod_selected) {
            set_col(app, col_border(app));
            SDL_FRect sel = {28, y - 4, 544, 28};
            SDL_RenderFillRect(app->renderer, &sel);
        }
        textf(app, 36, y, me->enabled ? col_text(app) : col_muted(app),
              "%s #%d %s", me->enabled ? "[x]" : "[ ]", me->priority, me->name);
        if (me->manifest.parsed)
            textf(app, 330, y, col_muted(app), "%s", me->manifest.category);
        if (clicked && app->mouse_x >= 28 && app->mouse_x < 572 &&
            app->mouse_y >= y - 4 && app->mouse_y < y + 24)
            app->mod_selected = i;
    }
    float bx = 600;
    panel(app, bx, TOPBAR_H + 18, w - bx - 20, 300);
    text(app, bx+16, TOPBAR_H + 32, col_text(app), "DETTAGLIO MOD SELEZIONATA");
    if (app->mod_count > 0) {
        ModEntry *me = &app->mods[app->mod_selected];
        textf(app, bx+16, TOPBAR_H + 58, col_text(app), "%s", me->name);
        if (me->manifest.parsed) {
            textf(app, bx+16, TOPBAR_H + 82, col_muted(app), "Nome: %s", me->manifest.display_name);
            textf(app, bx+16, TOPBAR_H + 102, col_muted(app), "Autore: %s", me->manifest.author);
            textf(app, bx+16, TOPBAR_H + 122, col_muted(app), "Categoria: %s", me->manifest.category);
            textf(app, bx+16, TOPBAR_H + 142, col_muted(app), "Versione: %s", me->manifest.version);
        } else {
            text(app, bx+16, TOPBAR_H + 82, col_muted(app),
                 "manifest.sii non letto (assente o deflate: limite dichiarato).");
        }
        if (button(app, bx+16, TOPBAR_H + 170, 200, 34,
                   me->enabled ? "Disattiva" : "Attiva", true, clicked)) {
            me->enabled = !me->enabled;
            tools_mod_conflicts(app->mods, app->mod_count, app->conflicts, sizeof(app->conflicts));
        }
        if (button(app, bx+228, TOPBAR_H + 170, 150, 34, "Priorita' +", false, clicked))
            me->priority++;
        if (button(app, bx+390, TOPBAR_H + 170, 150, 34, "Priorita' -", false, clicked))
            me->priority--;
    }
    if (button(app, bx+16, TOPBAR_H + 218, 260, 34, "Salva profilo mod", false, clicked)) {
        bool ok = tools_profile_save("htool-mod-profile.txt", app->mods, app->mod_count);
        snprintf(app->status, sizeof(app->status), ok ?
                 "Profilo salvato: htool-mod-profile.txt" : "Errore salvataggio profilo.");
    }
    if (button(app, bx+288, TOPBAR_H + 218, 260, 34, "Carica profilo mod", false, clicked)) {
        int n = tools_profile_load("htool-mod-profile.txt", app->mods, app->mod_count);
        tools_mod_conflicts(app->mods, app->mod_count, app->conflicts, sizeof(app->conflicts));
        snprintf(app->status, sizeof(app->status), "Profilo caricato: %d mod applicate.", n);
    }
    if (button(app, bx+16, TOPBAR_H + 262, 260, 34, "Riscansiona mod/", false, clicked))
        scan_mod_folder(app);
    panel(app, bx, TOPBAR_H + 336, w - bx - 20, 190);
    text(app, bx+16, TOPBAR_H + 350, col_text(app), "CONFLITTI RILEVATI");
    if (app->conflicts[0]) {
        float y = TOPBAR_H + 376;
        const char *p = app->conflicts;
        while (*p && y < TOPBAR_H + 510) {
            const char *eol = strchr(p, '\n');
            char line[512];
            size_t n = eol ? (size_t)(eol - p) : strlen(p);
            if (n >= sizeof(line)) n = sizeof(line) - 1;
            memcpy(line, p, n);
            line[n] = 0;
            text(app, bx+16, y, (Col){255,170,60,255}, line);
            y += 20;
            if (!eol) break;
            p = eol + 1;
        }
    } else {
        text(app, bx+16, TOPBAR_H + 376, col_muted(app),
             "Nessun conflitto evidente (stessa categoria/nome).");
    }
    panel(app, bx, TOPBAR_H + 542, w - bx - 20, h - TOPBAR_H - 614);
    textf(app, bx+16, TOPBAR_H + 556, col_text(app), "ARCHIVIO: %s",
          app->archive_name[0] ? app->archive_name : "-");
    text(app, bx+16, TOPBAR_H + 578, col_muted(app), app->archive_status);
    text(app, bx+16, TOPBAR_H + 598, col_muted(app), app->sound_info.status);
    int visible = (h - TOPBAR_H - 660) / 17;
    for (int i = 0; i < visible; i++) {
        int idx = app->mod_scroll + i;
        if (idx >= app->entry_count) break;
        textf(app, bx+16, TOPBAR_H + 622 + i * 17.0f, col_muted(app),
              "%-64.64s %8u B", app->entries[idx].name, app->entries[idx].size);
    }
}

static void draw_tools(App *app, int w, int h, bool clicked)
{
    set_col(app, col_bg(app));
    SDL_RenderClear(app->renderer);
    float cw = (w - 80) / 3.0f;
    /* telemetry */
    panel(app, 20, TOPBAR_H + 18, cw, 330);
    text(app, 36, TOPBAR_H + 32, col_text(app), "TELEMETRIA SIMULATA");
    textf(app, 36, TOPBAR_H + 58, col_muted(app), "Motore %s | W/S gas/freno, E avvia",
          app->telemetry.engine_on ? "acceso" : "spento");
    bar_gauge(app, 36, TOPBAR_H + 88, cw - 32, app->telemetry.speed_kmh / 125.0f, "Velocita'");
    textf(app, 36, TOPBAR_H + 126, col_text(app), "%.0f km/h", app->telemetry.speed_kmh);
    bar_gauge(app, 36, TOPBAR_H + 152, cw - 32, app->telemetry.rpm / 2400.0f, "Giri motore");
    textf(app, 36, TOPBAR_H + 190, col_text(app), "%.0f rpm | marcia %d",
          app->telemetry.rpm, app->telemetry.gear);
    bar_gauge(app, 36, TOPBAR_H + 216, cw - 32, app->telemetry.fuel_l / 600.0f, "Carburante");
    textf(app, 36, TOPBAR_H + 254, col_text(app), "%.0f L | danni %.1f%% | %.1f km",
          app->telemetry.fuel_l, app->telemetry.damage_pct, app->telemetry.odometer_km);
    if (button(app, 36, TOPBAR_H + 284, 200, 34,
               app->telemetry.engine_on ? "Spegni motore" : "Avvia motore", true, clicked))
        app->telemetry.engine_on = !app->telemetry.engine_on;
    if (button(app, 248, TOPBAR_H + 284, 170, 34, "Ripara + pieno", false, clicked)) {
        app->telemetry.damage_pct = 0;
        app->telemetry.fuel_l = 600;
    }
    /* cargo market */
    float x2 = 40 + cw;
    panel(app, x2, TOPBAR_H + 18, cw, 330);
    text(app, x2+16, TOPBAR_H + 32, col_text(app), "MERCATO CARICHI SIMULATO");
    for (int i = 0; i < app->job_count; i++) {
        float y = TOPBAR_H + 58 + i * 25.0f;
        if (i == app->job_selected) {
            set_col(app, col_border(app));
            SDL_FRect sel = {x2+8, y-3, cw-16, 24};
            SDL_RenderFillRect(app->renderer, &sel);
        }
        textf(app, x2+16, y, col_text(app), "%s %s>%s %.0ft %.0fEUR",
              app->jobs[i].cargo, app->jobs[i].from, app->jobs[i].to,
              app->jobs[i].tonnes, app->jobs[i].payout);
        if (clicked && app->mouse_x >= x2 && app->mouse_x < x2+cw &&
            app->mouse_y >= y-3 && app->mouse_y < y+21)
            app->job_selected = i;
    }
    if (button(app, x2+16, TOPBAR_H + 284, 220, 34, "Accetta carico", true, clicked) &&
        app->job_count > 0) {
        CargoJob *j = &app->jobs[app->job_selected];
        app->cargo_tonnes = j->tonnes;
        for (int i = 0; i < CITY_COUNT; i++) {
            if (strcmp(kCities[i].name, j->from) == 0) app->city_from = i;
            if (strcmp(kCities[i].name, j->to) == 0) app->city_to = i;
        }
        app->mode = MODE_MAP;
        snprintf(app->status, sizeof(app->status),
                 "Carico accettato: %s, rotta impostata in mappa.", j->cargo);
    }
    /* benchmark */
    float x3 = 60 + cw * 2;
    panel(app, x3, TOPBAR_H + 18, cw, 330);
    text(app, x3+16, TOPBAR_H + 32, col_text(app), "BENCHMARK RTX 4060 LAPTOP");
    text(app, x3+16, TOPBAR_H + 54, col_muted(app), "FPS stimati, non misurati su ETS2.");
    for (int i = 0; i < kBenchProfileCount; i++) {
        float y = TOPBAR_H + 82 + i * 27.0f;
        if (i == app->bench_selected) {
            set_col(app, col_border(app));
            SDL_FRect sel = {x3+8, y-3, cw-16, 25};
            SDL_RenderFillRect(app->renderer, &sel);
        }
        textf(app, x3+16, y, col_text(app), "%s %dx%d MSAA%d %s ~%d FPS",
              kBenchProfiles[i].name, kBenchProfiles[i].width,
              kBenchProfiles[i].height, kBenchProfiles[i].msaa,
              kBenchProfiles[i].scaling, kBenchProfiles[i].est_fps_4060);
        if (clicked && app->mouse_x >= x3 && app->mouse_x < x3+cw &&
            app->mouse_y >= y-3 && app->mouse_y < y+22)
            app->bench_selected = i;
    }
    if (button(app, x3+16, TOPBAR_H + 284, 260, 34, "Applica qualita' HTool", false, clicked)) {
        app->scene.quality = app->bench_selected < 2 ? 1 : app->bench_selected < 4 ? 2 : 3;
        snprintf(app->status, sizeof(app->status), "Profilo %s applicato alla qualita' HTool.",
                 kBenchProfiles[app->bench_selected].name);
    }
    /* save inspector + sound + project */
    panel(app, 20, TOPBAR_H + 366, cw, 250);
    text(app, 36, TOPBAR_H + 380, col_text(app), "SAVE / PROFILE INSPECTOR");
    text(app, 36, TOPBAR_H + 406, col_muted(app),
         app->save_info.status[0] ? app->save_info.status : "Non ancora scansionato.");
    if (app->save_info.newest[0])
        textf(app, 36, TOPBAR_H + 428, col_muted(app), "Piu' recente: %.52s", app->save_info.newest);
    if (button(app, 36, TOPBAR_H + 458, 250, 34, "Scansiona profiles/", false, clicked)) {
        tools_inspect_saves("profiles", &app->save_info);
        snprintf(app->status, sizeof(app->status), "%s", app->save_info.status);
    }
    if (button(app, 36, TOPBAR_H + 502, 250, 34, "Backup profiles/", true, clicked)) {
        char st[256];
        tools_backup_folder("profiles", "profiles-backup-htool", st, sizeof(st));
        snprintf(app->status, sizeof(app->status), "%s", st);
    }
    text(app, 36, TOPBAR_H + 552, col_muted(app),
         "Sola lettura; backup copia file <64MB, tetto 512MB.");
    panel(app, x2, TOPBAR_H + 366, cw, 250);
    text(app, x2+16, TOPBAR_H + 380, col_text(app), "SOUND MOD INSPECTOR");
    text(app, x2+16, TOPBAR_H + 406, col_muted(app),
         app->sound_info.status[0] ? app->sound_info.status :
         "Trascina una mod audio .scs/.zip per contare wav/ogg/mp3.");
    textf(app, x2+16, TOPBAR_H + 436, col_text(app), "WAV %d | OGG %d | MP3 %d",
          app->sound_info.wav, app->sound_info.ogg, app->sound_info.mp3);
    text(app, x2+16, TOPBAR_H + 470, col_muted(app),
         "Nessuna riproduzione: ispezione struttura archivio.");
    panel(app, x3, TOPBAR_H + 366, cw, 250);
    text(app, x3+16, TOPBAR_H + 380, col_text(app), "PROGETTO HTOOL");
    if (button(app, x3+16, TOPBAR_H + 410, 260, 34, "Esporta progetto JSON", true, clicked)) {
        ProjectState p = {{app->scene.cab_color[0], app->scene.cab_color[1],
                           app->scene.cab_color[2]},
                          app->scene.trailer_type, app->scene.spoiler, app->scene.bullbar,
                          app->scene.roof_lights, app->scene.side_skirts,
                          app->city_from, app->city_to, app->scene.quality, "Noir"};
        snprintf(p.theme, sizeof(p.theme), "%s", app->theme ? "Paper" : "Noir");
        bool ok = tools_project_export("htool-project.json", &p);
        snprintf(app->status, sizeof(app->status), ok ?
                 "Progetto esportato: htool-project.json" : "Errore export progetto.");
    }
    if (button(app, x3+16, TOPBAR_H + 454, 260, 34, "Importa progetto JSON", false, clicked)) {
        ProjectState p;
        memset(&p, 0, sizeof(p));
        if (tools_project_import("htool-project.json", &p)) {
            memcpy(app->scene.cab_color, p.cab_color, sizeof(p.cab_color));
            app->scene.trailer_type = p.trailer_type % 4;
            app->scene.spoiler = p.spoiler; app->scene.bullbar = p.bullbar;
            app->scene.roof_lights = p.roof_lights; app->scene.side_skirts = p.side_skirts;
            if (p.city_from >= 0 && p.city_from < CITY_COUNT) app->city_from = p.city_from;
            if (p.city_to >= 0 && p.city_to < CITY_COUNT) app->city_to = p.city_to;
            app->scene.quality = p.quality % 4;
            app->theme = strcmp(p.theme, "Paper") == 0 ? 1 : 0;
            snprintf(app->status, sizeof(app->status), "Progetto importato.");
        } else snprintf(app->status, sizeof(app->status), "htool-project.json non trovato/valido.");
    }
    if (button(app, x3+16, TOPBAR_H + 498, 260, 34,
               app->theme ? "Tema: Paper" : "Tema: Noir", false, clicked))
        app->theme = !app->theme;
    /* global search */
    panel(app, 20, TOPBAR_H + 634, w - 40, h - TOPBAR_H - 706);
    textf(app, 36, TOPBAR_H + 648, col_text(app),
          "RICERCA GLOBALE (Ctrl+K): %s%s", app->search, app->search_active ? "|" : "");
    if (app->search[0]) {
        float y = TOPBAR_H + 676;
        for (int i = 0; i < CITY_COUNT && y < h - 90; i++)
            if (SDL_strcasestr(kCities[i].name, app->search)) {
                textf(app, 36, y, col_muted(app), "Citta': %s (%s) - click imposta partenza",
                      kCities[i].name, kCities[i].country);
                if (clicked && app->mouse_y >= y-3 && app->mouse_y < y+16 &&
                    app->mouse_x < 700) {
                    app->city_from = i;
                    app->mode = MODE_MAP;
                }
                y += 20;
            }
        static const char *tool_names[] = {
            "Configuratore camion 3D", "Route planner", "Mod manager",
            "Telemetria", "Mercato carichi", "Benchmark RTX 4060",
            "Save inspector", "Sound inspector", "Paintjob editor", "Mappa Europa 3D"};
        for (int i = 0; i < 10 && y < h - 90; i++)
            if (SDL_strcasestr(tool_names[i], app->search)) {
                textf(app, 36, y, col_muted(app), "Tool: %s", tool_names[i]);
                y += 20;
            }
        for (int i = 0; i < app->mod_count && y < h - 90; i++)
            if (SDL_strcasestr(app->mods[i].name, app->search)) {
                textf(app, 36, y, col_muted(app), "Mod: %s", app->mods[i].name);
                y += 20;
            }
    }
}

static void paint_stamp(App *app, int cx, int cy)
{
    for (int y = -app->brush; y <= app->brush; y++)
        for (int x = -app->brush; x <= app->brush; x++) {
            int px = cx + x, py = cy + y;
            if (px < 0 || py < 0 || px >= PAINT_W || py >= PAINT_H) continue;
            unsigned char *d = app->paint + (py * PAINT_W + px) * 4;
            d[0] = (unsigned char)(app->paint_color[0] * 255);
            d[1] = (unsigned char)(app->paint_color[1] * 255);
            d[2] = (unsigned char)(app->paint_color[2] * 255);
            d[3] = 255;
        }
}
static void draw_paint(App *app, int w, int h, bool clicked)
{
    set_col(app, col_bg(app));
    SDL_RenderClear(app->renderer);
    float cw = w - 420.0f, ch = cw * PAINT_H / PAINT_W;
    if (ch > h - TOPBAR_H - 150) { ch = h - TOPBAR_H - 150; cw = ch * PAINT_W / PAINT_H; }
    float ox = 24, oy = TOPBAR_H + 70;
    SDL_Surface *surf = SDL_CreateSurfaceFrom(PAINT_W, PAINT_H, SDL_PIXELFORMAT_RGBA32,
                                              app->paint, PAINT_W * 4);
    if (surf) {
        SDL_Texture *tex = SDL_CreateTextureFromSurface(app->renderer, surf);
        SDL_DestroySurface(surf);
        if (tex) {
            SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_NEAREST);
            SDL_FRect dst = {ox, oy, cw, ch};
            SDL_RenderTexture(app->renderer, tex, NULL, &dst);
            SDL_DestroyTexture(tex);
        }
    }
    set_col(app, col_border(app));
    SDL_FRect frame = {ox, oy, cw, ch};
    SDL_RenderRect(app->renderer, &frame);
    text(app, 24, TOPBAR_H + 24, col_text(app),
         "PAINTJOB EDITOR - dipingi la fiancata rimorchio (512x256)");
    text(app, 24, TOPBAR_H + 46, col_muted(app),
         "Trascina sul canvas. Export PNG/DDS non compresso per mod.");
    if (app->painting && app->mouse_x >= ox && app->mouse_x < ox+cw &&
        app->mouse_y >= oy && app->mouse_y < oy+ch) {
        int px = (int)((app->mouse_x - ox) / cw * PAINT_W);
        int py = (int)((app->mouse_y - oy) / ch * PAINT_H);
        paint_stamp(app, px, py);
    }
    float px2 = ox + cw + 24;
    panel(app, px2, TOPBAR_H + 70, 340, 520);
    text(app, px2+18, TOPBAR_H + 86, col_text(app), "STRUMENTI PAINTJOB");
    for (int i = 0; i < 8; i++) {
        float x = px2 + 18 + i * 38;
        SDL_FRect sw = {x, TOPBAR_H + 116, 32, 32};
        SDL_SetRenderDrawColor(app->renderer, (Uint8)(kCabColors[i][0]*255),
                               (Uint8)(kCabColors[i][1]*255),
                               (Uint8)(kCabColors[i][2]*255), 255);
        SDL_RenderFillRect(app->renderer, &sw);
        if (clicked && app->mouse_x >= x && app->mouse_x < x+32 &&
            app->mouse_y >= TOPBAR_H+116 && app->mouse_y < TOPBAR_H+148)
            memcpy(app->paint_color, kCabColors[i], sizeof(app->paint_color));
    }
    char buf[128];
    snprintf(buf, sizeof(buf), "Pennello: %d px >", app->brush * 2 + 1);
    if (button(app, px2+18, TOPBAR_H + 166, 304, 34, buf, false, clicked))
        app->brush = app->brush >= 16 ? 2 : app->brush * 2;
    if (button(app, px2+18, TOPBAR_H + 210, 304, 34, "Striscia decal", false, clicked)) {
        float saved[3];
        memcpy(saved, app->paint_color, sizeof(saved));
        for (int x = 0; x < PAINT_W; x++)
            for (int y = 100; y < 150; y++) {
                unsigned char *d = app->paint + (y * PAINT_W + x) * 4;
                d[0]=(unsigned char)(saved[0]*255); d[1]=(unsigned char)(saved[1]*255);
                d[2]=(unsigned char)(saved[2]*255); d[3]=255;
            }
    }
    if (button(app, px2+18, TOPBAR_H + 254, 304, 34, "Testo HTOOL decal", false, clicked)) {
        /* block letters H T O O L from rectangles */
        static const int letters[5][7] = {
            {1,1,1,1,1,1,1},{7,2,2,2,2,2,2},{7,5,5,5,5,5,7},
            {7,5,5,5,5,5,7},{4,4,4,4,4,4,7}};
        for (int li = 0; li < 5; li++)
            for (int row = 0; row < 7; row++)
                for (int col = 0; col < 3; col++)
                    if (letters[li][row] & (4 >> col))
                        for (int yy = 0; yy < 10; yy++)
                            for (int xx = 0; xx < 10; xx++) {
                                int X = 120 + li * 52 + col * 12 + xx;
                                int Y = 36 + row * 12 + yy;
                                if (X < PAINT_W && Y < PAINT_H) {
                                    unsigned char *d = app->paint + (Y*PAINT_W+X)*4;
                                    d[0]=(unsigned char)(app->paint_color[0]*255);
                                    d[1]=(unsigned char)(app->paint_color[1]*255);
                                    d[2]=(unsigned char)(app->paint_color[2]*255);
                                    d[3]=255;
                                }
                            }
    }
    if (button(app, px2+18, TOPBAR_H + 298, 304, 34, "Pulisci canvas", false, clicked)) {
        for (int i = 0; i < PAINT_W * PAINT_H; i++) {
            app->paint[i*4] = 235; app->paint[i*4+1] = 236;
            app->paint[i*4+2] = 238; app->paint[i*4+3] = 255;
        }
    }
    if (button(app, px2+18, TOPBAR_H + 352, 304, 36, "Esporta PNG", true, clicked)) {
        bool ok = tools_write_png("htool-paintjob.png", app->paint, PAINT_W, PAINT_H);
        snprintf(app->status, sizeof(app->status), ok ?
                 "Paintjob esportato: htool-paintjob.png" : "Errore export PNG.");
    }
    if (button(app, px2+18, TOPBAR_H + 398, 304, 36, "Esporta DDS", false, clicked)) {
        bool ok = tools_write_dds("htool-paintjob.dds", app->paint, PAINT_W, PAINT_H);
        snprintf(app->status, sizeof(app->status), ok ?
                 "Paintjob esportato: htool-paintjob.dds (BGRA non compresso)" :
                 "Errore export DDS.");
    }
    if (button(app, px2+18, TOPBAR_H + 444, 304, 36, "Applica colore a rimorchio", false, clicked)) {
        memcpy(app->scene.trailer_color, app->paint_color, sizeof(app->paint_color));
        app->mode = MODE_VIEWER;
        snprintf(app->status, sizeof(app->status), "Colore paintjob applicato al rimorchio 3D.");
    }
    text(app, px2+18, TOPBAR_H + 500, col_muted(app),
         "DDS non compresso: converti in BC7 per");
    text(app, px2+18, TOPBAR_H + 520, col_muted(app),
         "la mod finale con i tool SCS/Blender.");
}

static void draw_topbar(App *app, int w, bool clicked)
{
    set_col(app, col_bg(app));
    SDL_FRect bar = {0, 0, (float)w, TOPBAR_H};
    SDL_RenderFillRect(app->renderer, &bar);
    set_col(app, col_border(app));
    SDL_FRect line = {0, TOPBAR_H - 1, (float)w, 1};
    SDL_RenderFillRect(app->renderer, &line);
    text(app, 20, 20, col_text(app), "HTOOL");
    text(app, 76, 20, col_muted(app), "ETS2 MODDING TOOLKIT");
    static const char *tabs[5] = {"1 Camion 3D", "2 Mappa 3D", "3 Mod",
                                  "4 Tools", "5 Paintjob"};
    for (int i = 0; i < 5; i++) {
        float x = 330.0f + i * 168.0f;
        if (button(app, x, 10, 156, 32, tabs[i], (int)app->mode == i, clicked)) {
            app->mode = (Mode)i;
            if (app->mode == MODE_MOD) scan_mod_folder(app);
        }
    }
    text(app, w - 250.0f, 20, col_muted(app), "Ctrl+K cerca  H aiuto  ESC esci");
}
static void draw_status(App *app, int w, int h)
{
    set_col(app, col_bg(app));
    SDL_FRect bar = {0, h - 34.0f, (float)w, 34};
    SDL_RenderFillRect(app->renderer, &bar);
    set_col(app, col_border(app));
    SDL_FRect line = {0, h - 34.0f, (float)w, 1};
    SDL_RenderFillRect(app->renderer, &line);
    text(app, 20, h - 22.0f, col_muted(app), app->status);
}
static void draw_help(App *app, int w, int h)
{
    SDL_SetRenderDrawBlendMode(app->renderer, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(app->renderer, 5, 5, 6, 232);
    SDL_FRect bg = {0, 0, (float)w, (float)h};
    SDL_RenderFillRect(app->renderer, &bg);
    SDL_SetRenderDrawBlendMode(app->renderer, SDL_BLENDMODE_NONE);
    static const char *lines[] = {
        "HTOOL - AIUTO", "",
        "1..5 .............. Camion 3D / Mappa 3D / Mod / Tools / Paintjob",
        "Trascina ........... Ruota camera o mappa, dipingi in Paintjob",
        "Rotella ............ Zoom camera/mappa, scorri elenco mod",
        "W A S D ............ Guida camion (modalita' Guida) / gas-freno telemetria",
        "C .................. Camera orbitale/guida/cabina",
        "E .................. Avvia/spegni motore telemetria",
        "L .................. Fari on/off",
        "Shift+click mappa .. Imposta destinazione",
        "Ctrl+K ............. Ricerca globale (Tools)",
        "Drag & drop ........ .obj sul turntable, .scs/.zip nello scanner",
        "H / ESC ............ Aiuto / esci", "",
        "Formati nativi ETS2 PMD/PMG, settori mappa, .scs hash: non supportati.",
        "Stime economia/benchmark/telemetria: simulate e dichiarate.",
    };
    for (size_t i = 0; i < sizeof(lines)/sizeof(lines[0]); i++)
        text(app, w*0.5f - 320, h*0.5f - 170 + (float)i * 24,
             i == 0 ? (Col){255,255,255,255} : (Col){220,220,226,255}, lines[i]);
}

static void update(App *app, float dt)
{
    app->time_s += dt;
    float throttle = app->keys[SDL_SCANCODE_W] ? 1.0f : 0.0f;
    float brake = app->keys[SDL_SCANCODE_S] ? 1.0f : 0.0f;
    tools_telemetry_step(&app->telemetry, dt, throttle, brake);
    if (app->cam.mode == 1) {
        float steer_target = 0;
        if (app->keys[SDL_SCANCODE_A]) steer_target = 0.45f;
        if (app->keys[SDL_SCANCODE_D]) steer_target = -0.45f;
        app->scene.steer += (steer_target - app->scene.steer) * fminf(1, dt * 6);
        float v = app->telemetry.speed_kmh / 3.6f;
        if (app->keys[SDL_SCANCODE_S] && app->telemetry.speed_kmh < 1) v = -2.5f;
        app->scene.truck_yaw += app->scene.steer * v * dt / 4.2f;
        app->scene.truck_x += sinf(app->scene.truck_yaw) * v * dt;
        app->scene.truck_z += cosf(app->scene.truck_yaw) * v * dt;
        app->scene.truck_x = clampf(app->scene.truck_x, -60, 60);
        app->scene.truck_z = clampf(app->scene.truck_z, -60, 60);
        app->scene.wheel_rot += v * dt / 0.52f;
    } else {
        app->scene.steer *= fmaxf(0, 1 - dt * 3);
    }
}

static void handle_event(App *app, const SDL_Event *e, int w, int h, bool *clicked)
{
    switch (e->type) {
    case SDL_EVENT_QUIT: app->running = false; break;
    case SDL_EVENT_DROP_FILE:
        if (e->drop.data) open_file(app, e->drop.data);
        break;
    case SDL_EVENT_TEXT_INPUT:
        if (app->search_active) {
            size_t used = strlen(app->search);
            snprintf(app->search + used, sizeof(app->search) - used, "%s", e->text.text);
        }
        break;
    case SDL_EVENT_KEY_DOWN: {
        SDL_Scancode sc = e->key.scancode;
        if (sc < 512) app->keys[sc] = true;
        if ((e->key.mod & SDL_KMOD_CTRL) && e->key.key == SDLK_K) {
            app->mode = MODE_TOOLS;
            app->search_active = true;
            SDL_StartTextInput(app->window);
            break;
        }
        if (app->search_active) {
            if (e->key.key == SDLK_BACKSPACE) {
                size_t n = strlen(app->search);
                if (n) app->search[n-1] = 0;
            } else if (e->key.key == SDLK_RETURN || e->key.key == SDLK_ESCAPE) {
                app->search_active = false;
                SDL_StopTextInput(app->window);
            }
            break;
        }
        switch (e->key.key) {
        case SDLK_ESCAPE: app->running = false; break;
        case SDLK_1: app->mode = MODE_VIEWER; break;
        case SDLK_2: app->mode = MODE_MAP; break;
        case SDLK_3: app->mode = MODE_MOD; scan_mod_folder(app); break;
        case SDLK_4: app->mode = MODE_TOOLS; break;
        case SDLK_5: app->mode = MODE_PAINT; break;
        case SDLK_H: app->show_help = !app->show_help; break;
        case SDLK_C: app->cam.mode = (app->cam.mode + 1) % 3; break;
        case SDLK_L: app->scene.headlights = !app->scene.headlights; break;
        case SDLK_E: app->telemetry.engine_on = !app->telemetry.engine_on; break;
        case SDLK_R:
            app->cam.yaw = 0.75f; app->cam.pitch = 0.42f; app->cam.distance = 17;
            app->map.yaw = 0; app->map.pitch = 0.95f; app->map.distance = 115;
            app->map.pan_x = 0; app->map.pan_z = 0;
            app->scene.truck_x = 0; app->scene.truck_z = 0; app->scene.truck_yaw = 0.35f;
            break;
        case SDLK_TAB: app->mode = (Mode)(((int)app->mode + 1) % 5); break;
        default: break;
        }
        break;
    }
    case SDL_EVENT_KEY_UP:
        if (e->key.scancode < 512) app->keys[e->key.scancode] = false;
        break;
    case SDL_EVENT_MOUSE_MOTION:
        app->mouse_x = e->motion.x;
        app->mouse_y = e->motion.y;
        if (app->dragging) {
            float dx = e->motion.x - app->last_mx;
            float dy = e->motion.y - app->last_my;
            if (app->mode == MODE_VIEWER) {
                app->cam.yaw -= dx * 0.008f;
                app->cam.pitch = clampf(app->cam.pitch + dy * 0.006f, -0.2f, 1.35f);
            } else if (app->mode == MODE_MAP) {
                if (SDL_GetModState() & SDL_KMOD_CTRL) {
                    app->map.yaw -= dx * 0.008f;
                    app->map.pitch = clampf(app->map.pitch + dy * 0.006f, 0.25f, 1.45f);
                } else {
                    app->map.pan_x -= dx * app->map.distance / 900.0f;
                    app->map.pan_z -= dy * app->map.distance / 900.0f;
                }
            }
            app->last_mx = e->motion.x;
            app->last_my = e->motion.y;
        }
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
        app->mouse_x = e->button.x;
        app->mouse_y = e->button.y;
        if (e->button.button == SDL_BUTTON_LEFT) {
            *clicked = true;
            if (app->mode == MODE_PAINT) app->painting = true;
            if ((app->mode == MODE_VIEWER && app->mouse_x < w - 340) ||
                app->mode == MODE_MAP) {
                app->dragging = true;
                app->last_mx = e->button.x;
                app->last_my = e->button.y;
            }
        }
        break;
    case SDL_EVENT_MOUSE_BUTTON_UP:
        app->dragging = false;
        app->painting = false;
        break;
    case SDL_EVENT_MOUSE_WHEEL:
        if (app->mode == MODE_VIEWER)
            app->cam.distance = clampf(app->cam.distance * (e->wheel.y > 0 ? 0.9f : 1.1f), 6, 45);
        else if (app->mode == MODE_MAP)
            app->map.distance = clampf(app->map.distance * (e->wheel.y > 0 ? 0.9f : 1.1f), 35, 220);
        else if (app->mode == MODE_MOD) {
            app->mod_scroll -= (int)e->wheel.y * 3;
            if (app->mod_scroll < 0) app->mod_scroll = 0;
        }
        break;
    default: break;
    }
    (void)h;
}

static void frame_draw(App *app, bool clicked)
{
    int w = WINDOW_W, h = WINDOW_H;
    SDL_GetWindowSize(app->window, &w, &h);
    switch (app->mode) {
    case MODE_VIEWER: draw_viewer(app, w, h, clicked); break;
    case MODE_MAP: draw_map(app, w, h, clicked); break;
    case MODE_MOD: draw_mod(app, w, h, clicked); break;
    case MODE_TOOLS: draw_tools(app, w, h, clicked); break;
    case MODE_PAINT: draw_paint(app, w, h, clicked); break;
    }
    draw_topbar(app, w, clicked);
    draw_status(app, w, h);
    if (app->show_help) draw_help(app, w, h);
}
static void frame(App *app, bool clicked)
{
    frame_draw(app, clicked);
    SDL_RenderPresent(app->renderer);
}

static void app_init_state(App *app)
{
    memset(app, 0, sizeof(*app));
    app->running = true;
    app->mode = MODE_VIEWER;
    app->city_from = 1; app->city_to = 0;
    app->fuel_price = 1.75; app->consumption = 32; app->cargo_tonnes = 20;
    app->scene.cab_color[0] = 0.75f; app->scene.cab_color[1] = 0.10f;
    app->scene.cab_color[2] = 0.12f;
    app->scene.trailer_color[0] = 0.93f; app->scene.trailer_color[1] = 0.94f;
    app->scene.trailer_color[2] = 0.96f;
    app->scene.trailer_type = 0;
    app->scene.spoiler = true; app->scene.roof_lights = true;
    app->scene.side_skirts = true; app->scene.headlights = true;
    app->scene.quality = 2; app->scene.shadows = true; app->scene.fog = true;
    app->scene.truck_yaw = 0.35f;
    app->cam.yaw = 0.75f; app->cam.pitch = 0.42f; app->cam.distance = 17;
    app->map.yaw = 0; app->map.pitch = 0.95f; app->map.distance = 115;
    app->map.fog = true;
    app->telemetry.fuel_l = 520;
    app->telemetry.rpm = 650;
    app->paint_color[0] = 0.08f; app->paint_color[1] = 0.08f; app->paint_color[2] = 0.09f;
    app->brush = 4;
    for (int i = 0; i < PAINT_W * PAINT_H; i++) {
        app->paint[i*4] = 235; app->paint[i*4+1] = 236;
        app->paint[i*4+2] = 238; app->paint[i*4+3] = 255;
    }
    const char *names[CITY_COUNT];
    for (int i = 0; i < CITY_COUNT; i++) names[i] = kCities[i].name;
    app->job_count = tools_cargo_market(20261229, names, CITY_COUNT, app->jobs, 10);
    snprintf(app->archive_status, sizeof(app->archive_status), "Nessun archivio caricato.");
    snprintf(app->status, sizeof(app->status),
             "HTool 3D: trascina .obj/.scs, 1-5 cambia tool, C camera, WASD guida.");
}

int main(int argc, char **argv)
{
    const char *screenshot_dir = NULL;
    const char *open_path = NULL;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--selftest") == 0) return tools_selftest() ? 1 : 0;
        else if (strcmp(argv[i], "--screenshot-dir") == 0 && i + 1 < argc)
            screenshot_dir = argv[++i];
        else open_path = argv[i];
    }
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    App app;
    app_init_state(&app);
    app.window = SDL_CreateWindow("HTool - ETS2 Modding Toolkit 3D",
                                  WINDOW_W, WINDOW_H,
                                  SDL_WINDOW_RESIZABLE | SDL_WINDOW_OPENGL);
    if (!app.window) {
        /* Fallback OpenGL ES 3.0 (es. SDL compilata senza GL desktop) */
        SDL_ClearError();
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
        gl3d_set_es(true);
        app.window = SDL_CreateWindow("HTool - ETS2 Modding Toolkit 3D",
                                      WINDOW_W, WINDOW_H,
                                      SDL_WINDOW_RESIZABLE | SDL_WINDOW_OPENGL);
    }
    if (!app.window) {
        fprintf(stderr, "SDL_CreateWindow: %s\n", SDL_GetError());
        return 1;
    }
    bool gl_ok = gl3d_init(app.window);
    /* Software renderer for UI: the GL context belongs to the 3D scene,
     * sharing it with an OpenGL SDL_Renderer corrupts state. */
    app.renderer = SDL_CreateRenderer(app.window, "software");
    if (!app.renderer) app.renderer = SDL_CreateRenderer(app.window, NULL);
    if (!app.renderer) {
        fprintf(stderr, "SDL_CreateRenderer: %s\n", SDL_GetError());
        return 1;
    }
    if (!gl_ok)
        snprintf(app.status, sizeof(app.status),
                 "OpenGL 3.3 non disponibile: viste 3D disattivate, tools attivi.");
    scan_mod_folder(&app);
    if (open_path) open_file(&app, open_path);

    if (screenshot_dir) {
        static const char *names[5] = {"viewer", "map", "mod", "tools", "paint"};
        app.telemetry.engine_on = true;
        for (int i = 0; i < 90; i++) update(&app, 1.0f / 30.0f);
        app.keys[SDL_SCANCODE_W] = true;
        for (int mode = 0; mode < 5; mode++) {
            app.mode = (Mode)mode;
            app.time_s = 2.5f + mode;
            frame_draw(&app, false);
            SDL_Surface *shot = SDL_RenderReadPixels(app.renderer, NULL);
            char path[1024];
            snprintf(path, sizeof(path), "%s/htool-%s.png", screenshot_dir, names[mode]);
            if (shot) {
                /* convert via tools PNG writer for a real PNG file */
                SDL_Surface *conv = SDL_ConvertSurface(shot, SDL_PIXELFORMAT_RGBA32);
                if (conv) {
                    /* strip pitch padding if any */
                    if (conv->pitch == conv->w * 4) {
                        tools_write_png(path, (const unsigned char *)conv->pixels,
                                        conv->w, conv->h);
                    } else {
                        unsigned char *flat = malloc((size_t)conv->w * conv->h * 4);
                        for (int y = 0; y < conv->h; y++)
                            memcpy(flat + (size_t)y * conv->w * 4,
                                   (unsigned char *)conv->pixels + (size_t)y * conv->pitch,
                                   (size_t)conv->w * 4);
                        tools_write_png(path, flat, conv->w, conv->h);
                        free(flat);
                    }
                    SDL_DestroySurface(conv);
                }
                SDL_DestroySurface(shot);
                printf("screenshot %s\n", path);
            } else {
                fprintf(stderr, "screenshot failed %s: %s\n", path, SDL_GetError());
            }
        }
        gl3d_shutdown();
        SDL_DestroyRenderer(app.renderer);
        SDL_DestroyWindow(app.window);
        SDL_Quit();
        return 0;
    }

    Uint64 last = SDL_GetTicks();
    while (app.running) {
        Uint64 now = SDL_GetTicks();
        float dt = clampf((now - last) / 1000.0f, 0.001f, 0.05f);
        last = now;
        bool clicked = false;
        SDL_Event e;
        int w = WINDOW_W, h = WINDOW_H;
        SDL_GetWindowSize(app.window, &w, &h);
        while (SDL_PollEvent(&e)) handle_event(&app, &e, w, h, &clicked);
        update(&app, dt);
        frame(&app, clicked);
        SDL_Delay(4);
    }
    free(app.obj_verts);
    free(app.obj_tris);
    gl3d_shutdown();
    SDL_DestroyRenderer(app.renderer);
    SDL_DestroyWindow(app.window);
    SDL_Quit();
    return 0;
}
