/* HTool ETS2 tools suite: original implementations, no SCS assets/data.
 * Estimates (tolls, prices, telemetry) are simulations and are labelled
 * as such in the UI and README. */
#ifndef HTOOL_TOOLS_H
#define HTOOL_TOOLS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    char display_name[128];
    char author[128];
    char category[64];
    char version[64];
    bool parsed;
} ManifestInfo;

/* Parse manifest.sii content (SiiNunit text) for common fields. */
bool tools_parse_manifest(const char *text, ManifestInfo *out);
/* Find and parse manifest.sii inside a ZIP-based .scs/.zip (stored entries
 * only; deflated entries are reported via *deflated when non-NULL). */
bool tools_manifest_from_archive(const char *path, ManifestInfo *out, bool *deflated);

typedef struct {
    char name[256];
    ManifestInfo manifest;
    int priority;      /* load order, higher loads later */
    bool enabled;
} ModEntry;

/* Detect likely conflicts: same category + overlapping display tokens.
 * Writes human-readable lines into out (NUL separated count returned). */
int tools_mod_conflicts(const ModEntry *mods, int count, char *out, size_t out_size);
/* Save/load a mod profile (enabled + priority) as simple text. */
bool tools_profile_save(const char *path, const ModEntry *mods, int count);
int tools_profile_load(const char *path, ModEntry *mods, int count);

typedef struct {
    int profile_dirs;
    int save_slots;
    long long total_bytes;
    char newest[256];
    char status[256];
} SaveInfo;
/* Inspect an ETS2-style profile folder structure (read-only). */
bool tools_inspect_saves(const char *root, SaveInfo *out);
/* Copy a folder tree to backup dir (small files only, capped). */
bool tools_backup_folder(const char *src, const char *dst, char *status, size_t status_size);

typedef struct {
    double air_km, road_km, hours, fuel_l, fuel_cost, toll_est, wear_cost;
    double revenue, profit;
} RoutePlan;
/* Economy planner: declared estimates, not real ETS2 economy data. */
RoutePlan tools_plan_route(double air_km, double consumption_l_100km,
                           double fuel_price, double cargo_tonnes,
                           double rate_per_tonne_km);

typedef struct {
    char cargo[48];
    char from[48], to[48];
    double tonnes, payout, distance_km;
    int urgency; /* 0..2 */
} CargoJob;
/* Deterministic market simulator seeded by day. */
int tools_cargo_market(int seed, const char *const *city_names, int city_count,
                       CargoJob *jobs, int max_jobs);

typedef struct {
    int wav, ogg, mp3, total;
    char status[256];
} SoundInfo;
bool tools_sound_inspect(const char *archive_path, SoundInfo *out);

typedef struct {
    const char *name;
    int width, height, msaa;
    const char *scaling;
    int est_fps_4060; /* estimate, labelled in UI */
} BenchProfile;
extern const BenchProfile kBenchProfiles[];
extern const int kBenchProfileCount;

/* Project export/import: HTool settings as JSON text. */
typedef struct {
    float cab_color[3];
    int trailer_type;
    bool spoiler, bullbar, roof_lights, side_skirts;
    int city_from, city_to;
    int quality;
    char theme[32];
} ProjectState;
bool tools_project_export(const char *path, const ProjectState *p);
bool tools_project_import(const char *path, ProjectState *p);

/* Paintjob export: RGBA pixels to PNG (stored-deflate) and DDS (BGRA). */
bool tools_write_png(const char *path, const unsigned char *rgba, int w, int h);
bool tools_write_dds(const char *path, const unsigned char *rgba, int w, int h);

/* Telemetry simulator state. */
typedef struct {
    float speed_kmh, rpm, fuel_l, damage_pct, odometer_km;
    int gear;
    bool engine_on;
} Telemetry;
void tools_telemetry_step(Telemetry *t, float dt, float throttle, float brake);

int tools_selftest(void); /* returns failures, prints results */

#endif
