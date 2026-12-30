/* HTool telemetry shared-memory layout (original protocol).
 * Producer: htool_telemetry plugin inside ETS2/ATS (SCS SDK C/C++).
 * Consumers: HTool app and external C# client (never inside the game).
 * Windows: file mapping "Local\HToolTelemetry".
 * POSIX: shm "/htool-telemetry". Fallback/debug: file path from
 * HTOOL_TELEMETRY_FILE env (used by tests and the C# mock client).
 * Readers must check magic/version and read sequence twice (seqlock:
 * odd = write in progress). */
#ifndef HTOOL_TELEMETRY_SHARED_H
#define HTOOL_TELEMETRY_SHARED_H

#include <stdint.h>

#define HTOOL_TELEMETRY_MAGIC 0x48544C4Du /* "HTLM" */
#define HTOOL_TELEMETRY_VERSION 1u
#define HTOOL_TELEMETRY_SHM_NAME "/htool-telemetry"
#define HTOOL_TELEMETRY_WIN_NAME "Local\\HToolTelemetry"

typedef struct {
    uint32_t magic;
    uint32_t version;
    volatile uint32_t sequence; /* seqlock */
    uint32_t flags;             /* bit0 running, bit1 paused, bit2 job */
    uint64_t timestamp_us;
    uint64_t frame;
    char game_id[32];           /* "eut2" / "ats" */
    char truck_brand[64];
    char truck_name[64];
    char trailer_name[64];
    char cargo[64];
    char job_source[64];
    char job_target[64];
    double placement_x, placement_y, placement_z; /* world, meters */
    float heading, pitch, roll;                   /* unit range turns */
    float speed_ms;
    float engine_rpm;
    int32_t gear;
    int32_t displayed_gear;
    float fuel_l;
    float fuel_capacity_l;
    float adblue_l;
    float navigation_distance_m;
    float navigation_time_s;
    float navigation_speed_limit_ms;
    float steering, throttle, brake, clutch;
    uint32_t input_buttons; /* virtual input device state (Input API) */
    float input_axes[4];
    char last_gameplay_event[64];
} HToolTelemetryShared;

#endif
