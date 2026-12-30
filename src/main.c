/*
 * HTool - ETS2 Modding Toolkit v2.0
 * Real 3D in SDL3 + OpenGL 3.3 core e, su Windows, Direct3D 12 nativo
 * (src/render/, offscreen+readback dichiarato; --renderer=auto|gl|dx12),
 * procedural
 * truck + workshop, 3D Europe map visualizer, mod manager, ETS2 tools
 * suite, paintjob editor. No proprietary SCS assets: everything original.
 * .SCS ZIP/HashFS v1 native, HashFS v2 via external tool; SDK plugin
 * C/C++ telemetry/input + external C# scripting (see docs).
 *
 * Uso: htool [modello.obj|archivio.scs|cartella gioco] [--selftest]
 *      htool --renderer=auto|gl|dx12   (auto: DX12 su Windows, poi OpenGL)
 *      htool --screenshot-dir DIR   (QA: 5 viste classiche)
 *      htool --screenshot-fixture DIR (QA: browser/ispettore/mappa fixture)
 *      htool --demo-fixture         (browser con fixture sintetica originale)
 */
#define SDL_MAIN_HANDLED 1
#include <SDL3/SDL.h>
#include "gl3d.h"
#include "render/renderer_dx12.hpp"
#include "tools.h"
#include "core/htool_core.h"
#include "scs/scs_wrapper.h"
#include "menu/advanced_menu.h"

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

typedef enum { MODE_VIEWER, MODE_MAP, MODE_MOD, MODE_TOOLS, MODE_PAINT,
               MODE_BROWSER } Mode;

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
    /* browser / ispettore (htool_core) */
    ht_vfs *vfs;
    ht_advanced_menu *adv_menu;
    char adv_menu_text[4096];
    ht_def_index *def_index;
    int def_errors;
    struct BrowserEntry { char name[1024]; uint64_t size; char source[512]; }
        *b_entries;
    int b_count, b_cap, b_selected, b_scroll;
    char b_search[128];
    bool b_search_active;
    char *b_preview;
    char b_log[4096];
    char b_root[1024];
    int renderer_choice; /* HtRendererChoice: 0 auto, 1 OpenGL, 2 DX12 */
    bool dx12_active;
    char renderer_status[512];
    char model_diag[1024];
    bool has_model_diag;
    /* settori mappa caricati (overlay approssimato dichiarato) */
    struct SectorNode { uint64_t uid; float x, z; } sec_nodes[4096];
    int sec_node_count;
    struct SectorItem { uint32_t type; float x, z; uint64_t n0, n1, token; }
        sec_items[4096];
    int sec_item_count, sec_sector_count, sec_errors;
    /* ui */
    char status[512];
    float mouse_x, mouse_y;
    bool dragging;
    float last_mx, last_my;
    int theme; /* 0 Noir, 1 Paper */
} App;

/* ---------- selezione renderer: DX12 (Windows) / OpenGL, fallback dichiarato ---------- */
static void renderer_apply(App *app, int choice)
{
    app->renderer_choice = choice;
    app->dx12_active = false;
    if (choice == HT_RENDERER_GL) {
        snprintf(app->renderer_status, sizeof(app->renderer_status),
                 "OpenGL 3.3 selezionato (dichiarato, non SDL_GPU).");
        snprintf(app->status, sizeof(app->status), "%s", app->renderer_status);
        return;
    }
    if (dx12_init(app->window, false)) {
        app->dx12_active = true;
        snprintf(app->renderer_status, sizeof(app->renderer_status), "%s",
                 dx12_status());
    } else {
        snprintf(app->renderer_status, sizeof(app->renderer_status),
                 "%s; attivo OpenGL 3.3.", dx12_status());
    }
    snprintf(app->status, sizeof(app->status), "%s", app->renderer_status);
}
static SDL_Surface *render_viewer_surface(App *app, int w, int h)
{
    if (app->dx12_active) {
        SDL_Surface *surf = dx12_render_viewer(w, h, &app->scene, &app->cam);
        if (surf) return surf;
        app->dx12_active = false;
        snprintf(app->renderer_status, sizeof(app->renderer_status),
                 "DX12 render fallito a runtime: fallback OpenGL dichiarato.");
        snprintf(app->status, sizeof(app->status), "%s",
                 app->renderer_status);
    }
    return gl3d_render_viewer(w, h, &app->scene, &app->cam);
}
static SDL_Surface *render_map_surface(App *app, int w, int h)
{
    if (app->dx12_active) {
        SDL_Surface *surf = dx12_render_map(w, h, kCities, CITY_COUNT,
                                            kRoutes, ROUTE_COUNT, &app->map);
        if (surf) return surf;
        app->dx12_active = false;
        snprintf(app->renderer_status, sizeof(app->renderer_status),
                 "DX12 render mappa fallito: fallback OpenGL dichiarato.");
        snprintf(app->status, sizeof(app->status), "%s",
                 app->renderer_status);
    }
    return gl3d_render_map(w, h, kCities, CITY_COUNT, kRoutes, ROUTE_COUNT,
                           &app->map);
}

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

static bool browser_open_path(App *app, const char *path);
static bool browser_open_single(App *app, const char *path);
static void demo_fixture(App *app);
static void browser_select(App *app, int index);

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
                 "Non ZIP: HashFS (v1 nel Browser, v2 non supportato).");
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
        browser_open_path(app, path); /* ZIP/HashFS v1 via htool_core */
    } else {
        SDL_PathInfo info;
        if (SDL_GetPathInfo(path, &info) &&
            info.type == SDL_PATHTYPE_DIRECTORY)
            browser_open_path(app, path); /* cartella gioco/mod estratta */
        else if (!browser_open_single(app, path))
            snprintf(app->status, sizeof(app->status),
                     "Impossibile aprire: %s", base_name(path));
    }
}


/* ---------- browser / ispettore (htool_core) ---------- */
static void browser_log(App *app, const char *fmt, ...)
{
    char line[512];
    va_list ap; va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    size_t used = strlen(app->b_log);
    if (used + strlen(line) + 2 >= sizeof(app->b_log)) {
        /* keep the tail */
        memmove(app->b_log, app->b_log + sizeof(app->b_log) / 2,
                sizeof(app->b_log) / 2);
        app->b_log[sizeof(app->b_log) / 2] = 0;
        used = strlen(app->b_log);
    }
    snprintf(app->b_log + used, sizeof(app->b_log) - used, "%s\n", line);
}
static void browser_set_preview(App *app, const char *name,
                                const unsigned char *data, size_t len)
{
    free(app->b_preview);
    app->b_preview = malloc(65536);
    if (!app->b_preview) return;
    ht_inspect_bytes(data, len, name, app->b_preview, 65536);
}
static void browser_select(App *app, int index)
{
    if (index < 0 || index >= app->b_count) return;
    app->b_selected = index;
    const char *name = app->b_entries[index].name;
    if (!app->vfs) return;
    if (app->b_entries[index].size > 16ull * 1024 * 1024) {
        free(app->b_preview);
        app->b_preview = malloc(1024);
        if (app->b_preview)
            snprintf(app->b_preview, 1024,
                     "File: %.900s (%llu byte)\nTroppo grande per anteprima "
                     "in memoria (limite dichiarato 16 MiB).",
                     name, (unsigned long long)app->b_entries[index].size);
        return;
    }
    ht_buffer buf = {NULL, 0};
    if (ht_vfs_read(app->vfs, name, &buf) == HT_OK) {
        browser_set_preview(app, name, buf.data, buf.len);
        ht_format_info fi;
        ht_detect_format(buf.data, buf.len, name, &fi);
        if (fi.format == HT_FMT_PMD || fi.format == HT_FMT_PMG ||
            fi.format == HT_FMT_PPD) {
            ht_model_diag diag;
            ht_model_diagnose(buf.data, buf.len, name, &diag);
            snprintf(app->model_diag, sizeof(app->model_diag), "%.400s: %.600s",
                     name, diag.detail);
            app->has_model_diag = true;
        }
        ht_buffer_free(&buf);
    } else {
        free(app->b_preview);
        app->b_preview = malloc(1024);
        if (app->b_preview)
            snprintf(app->b_preview, 1024, "Errore lettura %.400s:\n%.500s",
                     name, ht_last_error());
        browser_log(app, "lettura %s: %s", name, ht_last_error());
    }
}
static void browser_refresh(App *app)
{
    app->b_count = 0;
    app->b_selected = -1;
    app->b_scroll = 0;
    if (!app->vfs) return;
    int n = ht_vfs_entry_count(app->vfs);
    for (int i = 0; i < n; i++) {
        if (app->b_count >= app->b_cap) {
            int cap = app->b_cap ? app->b_cap * 2 : 1024;
            void *nv = realloc(app->b_entries,
                               (size_t)cap * sizeof(*app->b_entries));
            if (!nv) break;
            app->b_entries = nv;
            app->b_cap = cap;
        }
        ht_entry_info info;
        char source[512] = "";
        if (ht_vfs_entry(app->vfs, i, &info, source, sizeof(source)) != HT_OK)
            continue;
        struct BrowserEntry *e = &app->b_entries[app->b_count++];
        snprintf(e->name, sizeof(e->name), "%s", info.name);
        e->size = info.size;
        snprintf(e->source, sizeof(e->source), "%s", source);
    }
}
static void browser_load_sectors(App *app)
{
    app->sec_node_count = 0;
    app->sec_item_count = 0;
    app->sec_sector_count = 0;
    app->sec_errors = 0;
    if (!app->vfs) return;
    for (int i = 0; i < app->b_count && app->sec_sector_count < 64; i++) {
        const char *name = app->b_entries[i].name;
        if (!suffix_ci(name, ".base") && !suffix_ci(name, ".aux")) continue;
        ht_buffer buf = {NULL, 0};
        if (ht_vfs_read(app->vfs, name, &buf) != HT_OK) { app->sec_errors++; continue; }
        ht_map_sector *sec = ht_map_sector_parse(buf.data, buf.len, name);
        if (!sec) {
            app->sec_errors++;
            browser_log(app, "settore %s: %s", name, ht_last_error());
            ht_buffer_free(&buf);
            continue;
        }
        app->sec_sector_count++;
        for (int k = 0; k < ht_map_sector_node_count(sec) &&
                        app->sec_node_count < 4096; k++) {
            ht_map_node node;
            ht_map_sector_node(sec, k, &node);
            app->sec_nodes[app->sec_node_count].uid = node.uid;
            app->sec_nodes[app->sec_node_count].x = node.x;
            app->sec_nodes[app->sec_node_count].z = node.z;
            app->sec_node_count++;
        }
        for (int k = 0; k < ht_map_sector_item_count(sec) &&
                        app->sec_item_count < 4096; k++) {
            ht_map_item item;
            ht_map_sector_item(sec, k, &item);
            struct SectorItem *dst = &app->sec_items[app->sec_item_count++];
            dst->type = item.type; dst->x = item.x; dst->z = item.z;
            dst->n0 = item.node_uid[0]; dst->n1 = item.node_uid[1];
            dst->token = item.token;
        }
        ht_map_sector_free(sec);
        ht_buffer_free(&buf);
    }
    if (app->sec_sector_count || app->sec_errors)
        browser_log(app, "settori %d, nodi %d, item %d, err %d",
                    app->sec_sector_count, app->sec_node_count,
                    app->sec_item_count, app->sec_errors);
}
static void browser_after_open(App *app, const char *what)
{
    (void)what;
    browser_refresh(app);
    if (app->def_index) { ht_def_index_free(app->def_index); app->def_index = NULL; }
    app->def_errors = 0;
    app->def_index = ht_def_index_build(app->vfs, &app->def_errors);
    browser_load_sectors(app);
    browser_log(app, "aperto: %d file, def %d unita', %d errori",
                app->b_count,
                app->def_index ? ht_def_index_count(app->def_index) : 0,
                app->def_errors);
    /* preselect manifest or first def file for a useful inspector */
    int pick = -1;
    for (int i = 0; i < app->b_count; i++)
        if (strcmp(app->b_entries[i].name, "manifest.sii") == 0) { pick = i; break; }
    if (pick < 0)
        for (int i = 0; i < app->b_count; i++)
            if (suffix_ci(app->b_entries[i].name, ".sii")) { pick = i; break; }
    if (pick < 0 && app->b_count > 0) pick = 0;
    if (pick >= 0) browser_select(app, pick);
}
static bool browser_open_path(App *app, const char *path)
{
    SDL_PathInfo info;
    bool is_dir = SDL_GetPathInfo(path, &info) &&
                  info.type == SDL_PATHTYPE_DIRECTORY;
    if (!app->vfs) app->vfs = ht_vfs_create();
    if (!app->adv_menu) app->adv_menu = ht_menu_create();
    ht_menu_set_archive(app->adv_menu, path, ".");
    int rc;
    if (is_dir) rc = ht_vfs_add_folder(app->vfs, path, 4);
    else {
        /* .SCS wrapper: ZIP/HashFS v1 native extraction to cache,
         * HashFS v2 via external Extractor/scs_packer; overlay the
         * extracted tree in the VFS. Fallback: direct archive reader. */
        ht_scs_config cfg;
        memset(&cfg, 0, sizeof(cfg));
        ht_scs_extract_result res;
        if (ht_scs_extract(path, &cfg, ".", &res) == 0) {
            browser_log(app, "wrapper .SCS: %s", res.log);
            rc = ht_vfs_add_folder(app->vfs, res.extracted_dir, 4);
        } else {
            browser_log(app, "wrapper .SCS: %s", ht_last_error());
            rc = ht_vfs_add_archive(app->vfs, path);
        }
    }
    if (rc != HT_OK) {
        browser_log(app, "apertura %s fallita: %s", path, ht_last_error());
        snprintf(app->status, sizeof(app->status), "Browser: %.480s",
                 ht_last_error());
        /* still show the browser with the log */
        app->mode = MODE_BROWSER;
        return false;
    }
    snprintf(app->b_root, sizeof(app->b_root), "%.1000s", path);
    browser_after_open(app, path);
    app->mode = MODE_BROWSER;
    snprintf(app->status, sizeof(app->status),
             "Browser: %s (%d file, def %d unita', settori %d)",
             base_name(path), app->b_count,
             app->def_index ? ht_def_index_count(app->def_index) : 0,
             app->sec_sector_count);
    return true;
}
static bool browser_open_single(App *app, const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (size < 0 || size > 64L * 1024 * 1024) { fclose(f); return false; }
    unsigned char *data = malloc(size ? (size_t)size : 1);
    size_t rd = size ? fread(data, 1, (size_t)size, f) : 0;
    fclose(f);
    snprintf(app->b_root, sizeof(app->b_root), "%.1000s", path);
    app->b_count = 0;
    if (app->b_cap < 1) {
        app->b_entries = malloc(sizeof(*app->b_entries));
        app->b_cap = 1;
    }
    snprintf(app->b_entries[0].name, sizeof(app->b_entries[0].name), "%s",
             base_name(path));
    app->b_entries[0].size = rd;
    snprintf(app->b_entries[0].source, sizeof(app->b_entries[0].source),
             "%s", path);
    app->b_count = 1;
    app->b_selected = 0;
    browser_set_preview(app, base_name(path), data, rd);
    ht_format_info fi;
    ht_detect_format(data, rd, path, &fi);
    if (fi.format == HT_FMT_PMD || fi.format == HT_FMT_PMG ||
        fi.format == HT_FMT_PPD) {
        ht_model_diag diag;
        ht_model_diagnose(data, rd, path, &diag);
        snprintf(app->model_diag, sizeof(app->model_diag), "%.400s: %.600s",
                 base_name(path), diag.detail);
        app->has_model_diag = true;
    }
    free(data);
    browser_log(app, "file singolo %s: %s", path, fi.detail);
    app->mode = MODE_BROWSER;
    snprintf(app->status, sizeof(app->status), "Ispettore: %s (%s)",
             base_name(path), ht_format_name(fi.format));
    return true;
}
/* Synthetic original fixture (no SCS data) for demo/QA screenshots. */
static bool write_text_file(const char *path, const char *text)
{
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    fwrite(text, 1, strlen(text), f);
    fclose(f);
    return true;
}
static void demo_fixture(App *app)
{
    const char *tmp = getenv("TMPDIR");
    if (!tmp || !tmp[0]) tmp = getenv("TEMP");
#ifdef _WIN32
    if (!tmp || !tmp[0]) tmp = ".";
#else
    if (!tmp || !tmp[0]) tmp = "/tmp";
#endif
    char root[1024];
    snprintf(root, sizeof(root), "%s/htool-demo-fixture", tmp);
    char path[1200];
    const char *dirs[] = {"", "/def", "/def/world", "/material",
                          "/vehicle", "/map"};
    for (size_t i = 0; i < sizeof(dirs)/sizeof(dirs[0]); i++) {
        snprintf(path, sizeof(path), "%s%s", root, dirs[i]);
        SDL_CreateDirectory(path);
    }
    struct { const char *rel; const char *text; } files[] = {
        {"/manifest.sii",
         "SiiNunit\n{\nmod_package : .package {\n"
         " display_name: \"HTool Fixture Sintetica\"\n author: \"HTool\"\n"
         " category: \"map\"\n package_version: \"1.0\"\n}\n}\n"},
        {"/def/city.sii",
         "SiiNunit\n{\ncity_data : city.milano {\n name: \"Milano\"\n"
         " country: country.italy\n population: 1400000\n}\n"
         "city_data : city.roma {\n name: \"Roma\"\n"
         " country: country.italy\n}\n}\n"},
        {"/def/city.demo.sii",
         "SiiNunit\n{\ncity_data : city.torino {\n name: \"Torino\"\n"
         " country: country.italy\n}\n}\n"},
        {"/def/country.sii",
         "SiiNunit\n{\ncountry_data : country.italy {\n name: \"Italia\"\n}\n}\n"},
        {"/def/world/model.sii",
         "SiiNunit\n{\nmodel_data : model.demo {\n"
         " model: \"/vehicle/demo.pmd\"\n}\n"
         "prefab_data : prefab.demo {\n prefab: \"/prefab/demo.ppd\"\n}\n"
         "road_look : look.demo {\n name: \"demo\"\n}\n}\n"},
        {"/material/demo.mat",
         "material : \"eut2.dif.spec\" {\n"
         " texture[0] : \"/material/demo.tobj\"\n"
         " texture_name[0] : \"texture_base\"\n}\n"},
        {"/material/demo.tobj",
         "map 2d\n\t/material/demo.dds\naddr repeat repeat\n"},
    };
    for (size_t i = 0; i < sizeof(files)/sizeof(files[0]); i++) {
        snprintf(path, sizeof(path), "%s%s", root, files[i].rel);
        write_text_file(path, files[i].text);
    }
    /* PMD v4 + PMG magic (diagnostics only, synthetic bytes) */
    snprintf(path, sizeof(path), "%s/vehicle/demo.pmd", root);
    FILE *f = fopen(path, "wb");
    if (f) {
        unsigned char head[8] = {4,0,0,0, 0,0,0,0};
        fwrite(head, 1, 8, f);
        fputs("/material/demo.mat", f);
        fputc(0, f);
        fclose(f);
    }
    snprintf(path, sizeof(path), "%s/vehicle/demo.pmg", root);
    f = fopen(path, "wb");
    if (f) {
        unsigned char head[12] = {0x14,0x67,0x6d,0x50, 0,0,0,0, 0,0,0,0};
        fwrite(head, 1, 12, f);
        fclose(f);
    }
    /* DDS BC1 4x4 red */
    snprintf(path, sizeof(path), "%s/material/demo.dds", root);
    f = fopen(path, "wb");
    if (f) {
        unsigned char dds[136];
        memset(dds, 0, sizeof(dds));
        memcpy(dds, "DDS ", 4);
        dds[4] = 124; dds[12] = 4; dds[16] = 4; dds[28] = 1;
        dds[76] = 32; dds[80] = 0x04; memcpy(dds + 84, "DXT1", 4);
        dds[128] = 0x00; dds[129] = 0xF8; /* c0 red */
        fwrite(dds, 1, sizeof(dds), f);
        fclose(f);
    }
    /* Synthetic map sector: grid of nodes, roads, 2 cities, prefab, model */
    snprintf(path, sizeof(path), "%s/map/sec+0000+0000.base", root);
    f = fopen(path, "wb");
    if (f) {
        /* build in memory with tiny LE writers */
        unsigned char buf[8192];
        size_t n = 0;
        #define P32(v) do { uint32_t _v = (uint32_t)(v); \
            buf[n++] = _v & 255; buf[n++] = (_v >> 8) & 255; \
            buf[n++] = (_v >> 16) & 255; buf[n++] = (_v >> 24) & 255; } while (0)
        #define P64(v) do { uint64_t _v = (uint64_t)(v); \
            for (int _i = 0; _i < 8; _i++) buf[n++] = (_v >> (8*_i)) & 255; } while (0)
        #define PF(v) do { float _f = (v); uint32_t _bits; \
            memcpy(&_bits, &_f, 4); P32(_bits); } while (0)
        #define KDOP() do { memset(buf + n, 0, 57); n += 57; } while (0)
        P32(1); P32(0); P64(0);          /* header 16 */
        P32(7);                          /* items */
        /* 3 roads between node 1-2, 2-3, 1-4 */
        const uint64_t roads[3][2] = {{1,2},{2,3},{1,4}};
        for (int i = 0; i < 3; i++) {
            P32(0x03); P64(100 + i); KDOP();
            P64(0xABC); P64(roads[i][0]); P64(roads[i][1]); P32(0); PF(120);
        }
        P32(0x04); P64(110); KDOP();     /* prefab */
        P64(0x123); P64(2); PF(400); PF(0); PF(100); PF(1.5f); P32(0);
        P32(0x05); P64(111); KDOP();     /* model */
        P64(0x456); PF(200); PF(0); PF(300); PF(0); PF(1); P32(0);
        P32(0x0C); P64(120); KDOP();     /* city Milano (token opaco) */
        P64(0xC17A); PF(0); PF(0); PF(0); P32(1400000); PF(30);
        P32(0x0C); P64(121); KDOP();     /* city Roma */
        P64(0xC17B); PF(800); PF(0); PF(500); P32(2800000); PF(35);
        P32(4);                          /* nodes */
        const float nodes[4][2] = {{0,0},{400,100},{800,500},{100,450}};
        for (int i = 0; i < 4; i++) {
            P64(i + 1); PF(nodes[i][0]); PF(0); PF(nodes[i][1]);
            P32(0); P64(100); P64(0);
        }
        fwrite(buf, 1, n, f);
        fclose(f);
        #undef P32
        #undef P64
        #undef PF
        #undef KDOP
    }
    browser_log(app, "fixture sintetica originale generata");
    (void)root;
    browser_open_path(app, root);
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
        /* Centrato e sotto i pannelli titolo: prima si sovrapponeva
         * al titolo della vista (QA screenshot 2026-12-29). */
        text(app, (w - 560) / 2, h / 2, col_text(app),
             "Renderer 3D non disponibile: serve OpenGL 3.3 o DX12 (Windows).");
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
    SDL_Surface *surf = render_viewer_surface(app, w, h - TOPBAR_H);
    blit_surface(app, surf, w, h);

    panel(app, 20, TOPBAR_H + 18, 430, 86);
    text(app, 36, TOPBAR_H + 32, col_text(app), "CAMION 3D - configuratore");
    textf(app, 36, TOPBAR_H + 52, col_muted(app), "%.52s",
          app->dx12_active ? dx12_status() : gl3d_renderer_name());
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
    if (app->has_model_diag) {
        panel(app, 20, h - 196, 760, 78);
        text(app, 36, h - 182, col_text(app),
             "MODELLO ETS2: diagnostica parser (geometria non decodificata)");
        /* wrap diag at ~92 chars, two lines */
        char line1[96], line2[160];
        snprintf(line1, sizeof(line1), "%.92s", app->model_diag);
        snprintf(line2, sizeof(line2), "%.150s",
                 strlen(app->model_diag) > 92 ? app->model_diag + 92 : "");
        text(app, 36, h - 162, col_muted(app), line1);
        text(app, 36, h - 144, col_muted(app), line2);
        text(app, 36, h - 126, col_muted(app),
             "Fallback procedurale dichiarato: camion originale, nessun asset SCS.");
    }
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
    SDL_Surface *surf = render_map_surface(app, w, h - TOPBAR_H);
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
    if (app->sec_node_count > 0) {
        float ox = 20, oy = h - 356.0f, ow = 560, oh = 300;
        panel(app, ox, oy, ow, oh);
        textf(app, ox + 16, oy + 14, col_text(app),
              "SETTORI MAPPA REALI (%d) - proiezione approssimata dichiarata",
              app->sec_sector_count);
        textf(app, ox + 16, oy + 34, col_muted(app),
              "%d nodi, %d item (road/prefab/model/city), token opachi hex",
              app->sec_node_count, app->sec_item_count);
        float minx = 1e30f, maxx = -1e30f, minz = 1e30f, maxz = -1e30f;
        for (int i = 0; i < app->sec_node_count; i++) {
            minx = fminf(minx, app->sec_nodes[i].x);
            maxx = fmaxf(maxx, app->sec_nodes[i].x);
            minz = fminf(minz, app->sec_nodes[i].z);
            maxz = fmaxf(maxz, app->sec_nodes[i].z);
        }
        for (int i = 0; i < app->sec_item_count; i++) {
            if (app->sec_items[i].type == 0x03) continue;
            minx = fminf(minx, app->sec_items[i].x);
            maxx = fmaxf(maxx, app->sec_items[i].x);
            minz = fminf(minz, app->sec_items[i].z);
            maxz = fmaxf(maxz, app->sec_items[i].z);
        }
        float spanx = fmaxf(1.0f, maxx - minx), spanz = fmaxf(1.0f, maxz - minz);
        float plot_x = ox + 24, plot_y = oy + 58, plot_w = ow - 48,
              plot_h = oh - 86;
        /* roads as lines between node uids */
        set_col(app, col_text(app));
        for (int i = 0; i < app->sec_item_count; i++) {
            if (app->sec_items[i].type != 0x03) continue;
            float ax = 0, ay = 0, bx = 0, by = 0;
            bool fa = false, fb = false;
            for (int k = 0; k < app->sec_node_count; k++) {
                if (app->sec_nodes[k].uid == app->sec_items[i].n0) {
                    ax = plot_x + (app->sec_nodes[k].x - minx) / spanx * plot_w;
                    ay = plot_y + (app->sec_nodes[k].z - minz) / spanz * plot_h;
                    fa = true;
                }
                if (app->sec_nodes[k].uid == app->sec_items[i].n1) {
                    bx = plot_x + (app->sec_nodes[k].x - minx) / spanx * plot_w;
                    by = plot_y + (app->sec_nodes[k].z - minz) / spanz * plot_h;
                    fb = true;
                }
            }
            if (fa && fb) SDL_RenderLine(app->renderer, ax, ay, bx, by);
        }
        for (int i = 0; i < app->sec_node_count; i++) {
            float x = plot_x + (app->sec_nodes[i].x - minx) / spanx * plot_w;
            float y = plot_y + (app->sec_nodes[i].z - minz) / spanz * plot_h;
            SDL_FRect dot = {x - 3, y - 3, 6, 6};
            set_col(app, col_text(app));
            SDL_RenderFillRect(app->renderer, &dot);
        }
        for (int i = 0; i < app->sec_item_count; i++) {
            if (app->sec_items[i].type == 0x03) continue;
            float x = plot_x + (app->sec_items[i].x - minx) / spanx * plot_w;
            float y = plot_y + (app->sec_items[i].z - minz) / spanz * plot_h;
            bool city = app->sec_items[i].type == 0x0C;
            SDL_FRect sq = {x - (city ? 6.0f : 4.0f), y - (city ? 6.0f : 4.0f),
                            city ? 12.0f : 8.0f, city ? 12.0f : 8.0f};
            if (city) set_col(app, (Col){255, 170, 60, 255});
            else set_col(app, col_muted(app));
            SDL_RenderFillRect(app->renderer, &sq);
            if (city)
                textf(app, x + 10, y - 4, col_text(app), "city %llx",
                      (unsigned long long)app->sec_items[i].token);
        }
        text(app, ox + 16, oy + oh - 22, col_muted(app),
             "Linee=strade reali, punti=nodi, arancio=citta' (token), grigio=prefab/model");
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
                 "manifest.sii non letto (assente o archivio non supportato).");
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


static void draw_text_lines(App *app, float x, float y, int max_chars,
                            int max_lines, const char *text_body)
{
    if (!text_body) return;
    const char *p = text_body;
    int lines = 0;
    while (*p && lines < max_lines) {
        const char *eol = strchr(p, '\n');
        size_t n = eol ? (size_t)(eol - p) : strlen(p);
        char line[256];
        if (n > (size_t)max_chars) n = (size_t)max_chars;
        if (n >= sizeof(line)) n = sizeof(line) - 1;
        memcpy(line, p, n);
        line[n] = 0;
        /* debug font is ASCII: replace non-ASCII bytes */
        for (size_t i = 0; i < n; i++)
            if ((unsigned char)line[i] >= 0x80) line[i] = '?';
        text(app, x, y + lines * 16.0f, col_muted(app), line);
        lines++;
        if (!eol) break;
        p = eol + 1;
    }
}
static void draw_browser(App *app, int w, int h, bool clicked)
{
    set_col(app, col_bg(app));
    SDL_RenderClear(app->renderer);
    float top = TOPBAR_H + 18;
    float list_w = 500, insp_w = 400;
    float prev_x = 20 + list_w + 16;
    float prev_w = w - prev_x - insp_w - 36;
    float body_h = h - top - 54;
    /* file list */
    panel(app, 20, top, list_w, body_h);
    text(app, 36, top + 14, col_text(app), "BROWSER FILE ETS2");
    textf(app, 36, top + 34, col_muted(app), "%.58s",
          app->b_root[0] ? app->b_root : "trascina cartella gioco o .scs/.zip");
    /* search box */
    SDL_FRect search_box = {36, top + 56, list_w - 32, 32};
    set_col(app, app->b_search_active ? col_border(app) : col_panel(app));
    SDL_RenderFillRect(app->renderer, &search_box);
    set_col(app, col_border(app));
    SDL_RenderRect(app->renderer, &search_box);
    textf(app, 46, top + 66, col_text(app), "Cerca: %s%s", app->b_search,
          app->b_search_active ? "|" : "  (click per scrivere)");
    if (clicked && app->mouse_x >= 36 && app->mouse_x < 20 + list_w - 16 &&
        app->mouse_y >= top + 56 && app->mouse_y < top + 88) {
        app->b_search_active = true;
        SDL_StartTextInput(app->window);
    }
    int filtered = 0;
    for (int i = 0; i < app->b_count; i++)
        if (!app->b_search[0] ||
            SDL_strcasestr(app->b_entries[i].name, app->b_search))
            filtered++;
    textf(app, 36, top + 98, col_muted(app), "%d/%d file | rotella scorri",
          filtered, app->b_count);
    int visible = (int)((body_h - 150) / 20);
    int row = 0, skipped = 0;
    for (int i = 0; i < app->b_count && row < visible; i++) {
        if (app->b_search[0] &&
            !SDL_strcasestr(app->b_entries[i].name, app->b_search))
            continue;
        if (skipped < app->b_scroll) { skipped++; continue; }
        float y = top + 124 + row * 20.0f;
        if (i == app->b_selected) {
            set_col(app, col_border(app));
            SDL_FRect sel = {28, y - 3, list_w - 16, 19};
            SDL_RenderFillRect(app->renderer, &sel);
        }
        textf(app, 36, y, i == app->b_selected ? col_text(app)
                                               : col_muted(app),
              "%-52.52s %8llu", app->b_entries[i].name,
              (unsigned long long)app->b_entries[i].size);
        if (clicked && app->mouse_x >= 28 && app->mouse_x < 20 + list_w - 8 &&
            app->mouse_y >= y - 3 && app->mouse_y < y + 16)
            browser_select(app, i);
        row++;
    }
    if (app->b_count == 0)
        text(app, 36, top + 140, col_muted(app),
             "Nessun file: trascina cartella gioco, .scs ZIP/HashFS v1,");
    if (app->b_count == 0)
        text(app, 36, top + 160, col_muted(app),
             "oppure apri la fixture sintetica dall'ispettore ->");
    /* preview / inspector text */
    panel(app, prev_x, top, prev_w, body_h);
    text(app, prev_x + 16, top + 14, col_text(app),
         "ISPETTORE - anteprima testo/hex/offset");
    draw_text_lines(app, prev_x + 16, top + 42, (int)((prev_w - 32) / 9),
                    (int)((body_h - 60) / 16),
                    app->b_preview ? app->b_preview
                                   : "Seleziona un file dall'elenco.");
    /* right inspector: metadata, def library, renderer, log */
    float ix = prev_x + prev_w + 16;
    panel(app, ix, top, insp_w, body_h);
    text(app, ix + 16, top + 14, col_text(app), "LIBRERIA / METADATI");
    float y = top + 42;
    if (app->b_selected >= 0 && app->b_selected < app->b_count) {
        textf(app, ix + 16, y, col_text(app), "%.46s",
              app->b_entries[app->b_selected].name);
        y += 20;
        textf(app, ix + 16, y, col_muted(app), "%llu byte",
              (unsigned long long)app->b_entries[app->b_selected].size);
        y += 28;
    }
    int models = 0, textures = 0, mats = 0, sectors = 0;
    for (int i = 0; i < app->b_count; i++) {
        const char *nm = app->b_entries[i].name;
        if (suffix_ci(nm, ".pmd") || suffix_ci(nm, ".pmg") ||
            suffix_ci(nm, ".ppd")) models++;
        if (suffix_ci(nm, ".dds") || suffix_ci(nm, ".tobj")) textures++;
        if (suffix_ci(nm, ".mat")) mats++;
        if (suffix_ci(nm, ".base") || suffix_ci(nm, ".aux")) sectors++;
    }
    textf(app, ix + 16, y, col_muted(app),
          "Modelli PMD/PMG/PPD: %d | texture: %d | .mat: %d", models,
          textures, mats);
    y += 20;
    textf(app, ix + 16, y, col_muted(app),
          "Settori mappa: %d file, %d caricati, %d nodi", sectors,
          app->sec_sector_count, app->sec_node_count);
    y += 28;
    text(app, ix + 16, y, col_text(app), "INDICE DEF");
    y += 20;
    if (app->def_index) {
        struct { const char *label; const char *klass; } rows[] = {
            {"city_data", "city_data"}, {"country_data", "country_data"},
            {"model_data", "model_data"}, {"prefab_data", "prefab_data"},
            {"road_look", "road_look"}};
        for (size_t i = 0; i < sizeof(rows)/sizeof(rows[0]); i++) {
            textf(app, ix + 16, y, col_muted(app), "%-16s %d", rows[i].label,
                  ht_def_index_count_class(app->def_index, rows[i].klass));
            y += 18;
        }
        textf(app, ix + 16, y, col_muted(app), "totale %d unita', %d errori",
              ht_def_index_count(app->def_index), app->def_errors);
        y += 18;
        /* first city entries as real library sample */
        int shown = 0;
        for (int i = 0; i < ht_def_index_count(app->def_index) && shown < 4;
             i++) {
            ht_def_entry e;
            ht_def_index_entry(app->def_index, i, &e);
            if (strcmp(e.klass, "city_data") != 0) continue;
            textf(app, ix + 16, y, col_text(app), "%.24s %s", e.unit, e.name);
            y += 18;
            shown++;
        }
    } else {
        text(app, ix + 16, y, col_muted(app), "Nessun indice def.");
        y += 18;
    }
    y += 10;
    text(app, ix + 16, y, col_text(app), "RENDERER 3D");
    y += 22;
    {
        static const char *names[3] = {"Auto (DX12 Windows, poi OpenGL)",
                                       "OpenGL 3.3",
                                       "Direct3D 12 (solo Windows)"};
        for (int i = 0; i < 3; i++) {
            char label[96];
            snprintf(label, sizeof(label), "%s %s",
                     app->renderer_choice == i ? "[x]" : "[ ]", names[i]);
            if (button(app, ix + 16, y, insp_w - 32, 32, label,
                       app->renderer_choice == i, clicked))
                renderer_apply(app, i);
            y += 40;
        }
    }
    textf(app, ix + 16, y, col_muted(app), "Attivo: %s",
          app->dx12_active ? "Direct3D 12 offscreen+readback"
                           : "OpenGL 3.3 (fallback dichiarato)");
    y += 20;
    textf(app, ix + 16, y, col_muted(app), "%.46s", app->renderer_status);
    y += 18;
    if (strlen(app->renderer_status) > 46)
        textf(app, ix + 16, y, col_muted(app), "%.46s",
              app->renderer_status + 46);
    y += 28;
    if (button(app, ix + 16, y, insp_w - 32, 34,
               "Apri fixture sintetica demo", true, clicked))
        demo_fixture(app);
    y += 42;
    if (button(app, ix + 16, y, insp_w - 32, 34,
               "Viewer (fallback procedurale)", false, clicked))
        app->mode = MODE_VIEWER;
    y += 42;
    if (button(app, ix + 16, y, insp_w - 32, 34,
               "Mappa settori reali", false, clicked))
        app->mode = MODE_MAP;
    y += 50;
    if (!app->adv_menu) app->adv_menu = ht_menu_create();
    ht_menu_render(app->adv_menu, app->adv_menu_text,
                   sizeof(app->adv_menu_text));
    draw_text_lines(app, ix + 16, y, 36, 11, app->adv_menu_text);
    y += 11 * 16 + 8;
    text(app, ix + 16, y, col_text(app), "LOG PARSER");
    y += 20;
    draw_text_lines(app, ix + 16, y, 42,
                    (int)((top + body_h - y - 8) / 16), app->b_log);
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
    static const char *tabs[6] = {"1 Camion 3D", "2 Mappa 3D", "3 Mod",
                                  "4 Tools", "5 Paintjob", "6 Browser"};
    for (int i = 0; i < 6; i++) {
        float x = 300.0f + i * 158.0f;
        if (button(app, x, 10, 148, 32, tabs[i], (int)app->mode == i, clicked)) {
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
        "1..6 .............. Camion / Mappa / Mod / Tools / Paintjob / Browser",
        "Trascina ........... Ruota camera o mappa, dipingi in Paintjob",
        "Rotella ............ Zoom camera/mappa, scorri elenco mod",
        "W A S D ............ Guida camion (modalita' Guida) / gas-freno telemetria",
        "C .................. Camera orbitale/guida/cabina",
        "E .................. Avvia/spegni motore telemetria",
        "L .................. Fari on/off",
        "Shift+click mappa .. Imposta destinazione",
        "Ctrl+K ............. Ricerca globale (Tools)",
        "Drag & drop ........ .obj, .scs/.zip, cartella gioco, file ETS2 singoli",
        "H / ESC ............ Aiuto / esci", "",
        "Browser: .SCS ZIP/HashFS v1 nativi, v2 via Extractor/scs_packer; F2 estrai, F3/F4 C#, F5 tool.",
        "Plugin SDK C/C++ in bin/win_x64/plugins; C# solo esterno. sdk reinit/reload/unload in gioco.",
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
        if (app->b_search_active) {
            size_t used = strlen(app->b_search);
            snprintf(app->b_search + used, sizeof(app->b_search) - used,
                     "%s", e->text.text);
            app->b_scroll = 0;
        } else if (app->search_active) {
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
        if (app->b_search_active) {
            if (e->key.key == SDLK_BACKSPACE) {
                size_t n = strlen(app->b_search);
                if (n) app->b_search[n-1] = 0;
                app->b_scroll = 0;
            } else if (e->key.key == SDLK_RETURN ||
                       e->key.key == SDLK_ESCAPE) {
                app->b_search_active = false;
                SDL_StopTextInput(app->window);
            }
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
        case SDLK_6: app->mode = MODE_BROWSER; break;
        case SDLK_F2: case SDLK_F3: case SDLK_F4: case SDLK_F5:
            if (app->mode == MODE_BROWSER) {
                if (!app->adv_menu) app->adv_menu = ht_menu_create();
                char out[2048];
                int action = e->key.key == SDLK_F2 ? HT_MENU_ACTION_EXTRACT
                           : e->key.key == SDLK_F3 ? HT_MENU_ACTION_RUN_SCRIPT
                           : e->key.key == SDLK_F4 ? HT_MENU_ACTION_TRANSLATE_DEF
                                                   : HT_MENU_ACTION_PROBE_TOOLS;
                const char *arg = NULL;
                char sel_path[1200];
                if (action == HT_MENU_ACTION_TRANSLATE_DEF &&
                    app->b_selected >= 0 && app->b_selected < app->b_count) {
                    snprintf(sel_path, sizeof(sel_path), "%s/%s",
                             ht_menu_extracted_dir(app->adv_menu),
                             app->b_entries[app->b_selected].name);
                    arg = sel_path;
                }
                int rc = ht_menu_execute(app->adv_menu, action, arg,
                                         out, sizeof(out));
                browser_log(app, "menu F%d rc=%d: %s",
                            (int)(e->key.key - SDLK_F1) + 1, rc, out);
                snprintf(app->status, sizeof(app->status), "%.480s", out);
                if (action == HT_MENU_ACTION_EXTRACT && rc == 0 &&
                    ht_menu_extracted_dir(app->adv_menu)[0]) {
                    if (!app->vfs) app->vfs = ht_vfs_create();
                    ht_vfs_add_folder(app->vfs,
                                      ht_menu_extracted_dir(app->adv_menu), 4);
                    browser_after_open(app, app->b_root);
                }
            }
            break;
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
        case SDLK_TAB: app->mode = (Mode)(((int)app->mode + 1) % 6); break;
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
        } else if (app->mode == MODE_BROWSER) {
            app->b_scroll -= (int)e->wheel.y * 3;
            if (app->b_scroll < 0) app->b_scroll = 0;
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
    case MODE_BROWSER: draw_browser(app, w, h, clicked); break;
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
             "HTool: trascina .obj/.scs/cartella gioco, 1-6 cambia vista, 6 Browser ETS2.");
}

int main(int argc, char **argv)
{
    /* Diagnostica loader Windows: output immediato anche se il processo
       muore subito dopo (exit 127 senza output in CI run #4/#5). */
    setvbuf(stdout, NULL, _IONBF, 0);
    setvbuf(stderr, NULL, _IONBF, 0);
    const char *screenshot_dir = NULL;
    const char *screenshot_fixture_dir = NULL;
    bool want_demo = false;
    const char *open_path = NULL;
    int renderer_cli = HT_RENDERER_AUTO;
    const char *renderer_env = getenv("HTOOL_RENDERER");
    if (renderer_env) {
        if (strcmp(renderer_env, "dx12") == 0) renderer_cli = HT_RENDERER_DX12;
        else if (strcmp(renderer_env, "gl") == 0) renderer_cli = HT_RENDERER_GL;
        else if (strcmp(renderer_env, "auto") == 0) renderer_cli = HT_RENDERER_AUTO;
    }
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--selftest") == 0) {
            printf("[htool] selftest start (entry point OK)\n");
            int fails = tools_selftest() + ht_selftest() + dx12_selftest();
            printf("selftest totale: %d failures\n", fails);
            return fails ? 1 : 0;
        } else if (strcmp(argv[i], "--screenshot-dir") == 0 && i + 1 < argc)
            screenshot_dir = argv[++i];
        else if (strcmp(argv[i], "--screenshot-fixture") == 0 && i + 1 < argc)
            screenshot_fixture_dir = argv[++i];
        else if (strcmp(argv[i], "--demo-fixture") == 0)
            want_demo = true;
        else if (strncmp(argv[i], "--renderer=", 11) == 0 ||
                 strcmp(argv[i], "--renderer") == 0) {
            const char *v = argv[i][10] == '=' ? argv[i] + 11
                            : (i + 1 < argc ? argv[++i] : "");
            if (strcmp(v, "dx12") == 0) renderer_cli = HT_RENDERER_DX12;
            else if (strcmp(v, "gl") == 0) renderer_cli = HT_RENDERER_GL;
            else if (strcmp(v, "auto") == 0) renderer_cli = HT_RENDERER_AUTO;
            else {
                fprintf(stderr, "--renderer: valori auto|gl|dx12, non '%s'\n", v);
                return 2;
            }
        } else open_path = argv[i];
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
        /* Last resort: software UI window (browser/inspector/tools work,
         * 3D views declare themselves unavailable). */
        SDL_ClearError();
        app.window = SDL_CreateWindow("HTool - ETS2 Modding Toolkit 3D",
                                      WINDOW_W, WINDOW_H,
                                      SDL_WINDOW_RESIZABLE);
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
    app.renderer_choice = renderer_cli;
    renderer_apply(&app, renderer_cli);
    if (!gl_ok && !app.dx12_active)
        snprintf(app.status, sizeof(app.status),
                 "OpenGL 3.3 e DX12 non disponibili: viste 3D disattivate, tools attivi.");
    scan_mod_folder(&app);
    if (want_demo || (screenshot_fixture_dir && !open_path)) demo_fixture(&app);
    if (open_path) open_file(&app, open_path);

    if (screenshot_fixture_dir) {
        /* Browser / ispettore / mappa settori su fixture sintetica */
        struct { Mode mode; const char *name; const char *select; } shots[3] = {
            {MODE_BROWSER, "browser", "manifest.sii"},
            {MODE_BROWSER, "inspector", "def/city.sii"},
            {MODE_MAP, "map-sector", NULL},
        };
        app.telemetry.engine_on = true;
        for (int i = 0; i < 30; i++) update(&app, 1.0f / 30.0f);
        for (int sidx = 0; sidx < 3; sidx++) {
            app.mode = shots[sidx].mode;
            if (shots[sidx].select) {
                for (int i = 0; i < app.b_count; i++)
                    if (strcmp(app.b_entries[i].name, shots[sidx].select) == 0)
                        browser_select(&app, i);
            }
            app.time_s = 2.5f + sidx;
            frame_draw(&app, false);
            SDL_Surface *shot = SDL_RenderReadPixels(app.renderer, NULL);
            char path[1024];
            snprintf(path, sizeof(path), "%s/htool-%s.png",
                     screenshot_fixture_dir, shots[sidx].name);
            if (shot) {
                SDL_Surface *conv = SDL_ConvertSurface(shot, SDL_PIXELFORMAT_RGBA32);
                if (conv) {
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
                fprintf(stderr, "screenshot failed %s: %s\n", path,
                        SDL_GetError());
            }
        }
        if (app.def_index) ht_def_index_free(app.def_index);
        if (app.vfs) ht_vfs_free(app.vfs);
        free(app.b_entries);
        free(app.b_preview);
        dx12_shutdown();
        gl3d_shutdown();
        SDL_DestroyRenderer(app.renderer);
        SDL_DestroyWindow(app.window);
        SDL_Quit();
        return 0;
    }
    if (screenshot_dir) {
        /* QA gate: senza renderer 3D le viste viewer/mappa sarebbero
         * nere con il messaggio di fallback. Non scrivere PNG
         * fuorvianti (e non sovrascrivere screenshot buoni): esci
         * con errore dichiarato. Le viste browser/ispettore restano
         * disponibili via --screenshot-fixture senza GL. */
        if (!gl_ok && !app.dx12_active) {
            fprintf(stderr,
                    "screenshot-dir rifiutato: renderer 3D non disponibile "
                    "(OpenGL 3.3/DX12 assenti), nessuna PNG scritta.\n");
            dx12_shutdown();
            gl3d_shutdown();
            SDL_DestroyRenderer(app.renderer);
            SDL_DestroyWindow(app.window);
            SDL_Quit();
            return 3;
        }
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
        dx12_shutdown();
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
    if (app.def_index) ht_def_index_free(app.def_index);
    if (app.vfs) ht_vfs_free(app.vfs);
    free(app.b_entries);
    free(app.b_preview);
    dx12_shutdown();
    gl3d_shutdown();
    SDL_DestroyRenderer(app.renderer);
    SDL_DestroyWindow(app.window);
    SDL_Quit();
    return 0;
}
