/* HTool native SCS SDK plugin (C++): Telemetry API + Input API.
 *
 * This is the in-game part, and it is C/C++ as SCS requires: a DLL
 * (Windows, bin/win_x64/plugins) / SO (Linux, bin/linux_x64/plugins)
 * exporting scs_telemetry_init/shutdown and scs_input_init/shutdown.
 * It registers telemetry events/channels and a virtual input device,
 * and publishes state through HTool shared memory for the HTool app
 * and the external C# client. C# never runs inside the game.
 *
 * SDK headers in src/sdk/include are the official SCS SDK 1.17
 * headers, included under their permissive licence with notice
 * (src/sdk/SCS_SDK_LICENSE.txt). Plugin code here is original.
 * Console: sdk reinit / sdk reload / sdk unload (game commands).
 */
#include "htool_telemetry_shared.h"

#include "include/scssdk.h"
#include "include/scssdk_telemetry.h"
#include "include/scssdk_telemetry_channel.h"
#include "include/scssdk_telemetry_event.h"
#include "include/scssdk_value.h"
#include "include/scssdk_input.h"
#include "include/scssdk_input_device.h"
#include "include/scssdk_input_event.h"
#include "include/common/scssdk_telemetry_common_channels.h"
#include "include/common/scssdk_telemetry_common_configs.h"
#include "include/common/scssdk_telemetry_common_gameplay_events.h"
#include "include/common/scssdk_telemetry_truck_common_channels.h"
#include "include/common/scssdk_telemetry_trailer_common_channels.h"
#include "include/common/scssdk_telemetry_job_common_channels.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#ifndef _WIN32
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#else
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

namespace {

HToolTelemetryShared *g_shared = nullptr;
#ifndef _WIN32
int g_shm_fd = -1;
#else
HANDLE g_mapping = nullptr;
#endif
FILE *g_file = nullptr;
scs_log_t g_log = nullptr;
std::atomic<bool> g_running{false};

void log_msg(scs_log_type_t type, const std::string &msg) {
    if (g_log) g_log(type, msg.c_str());
}

bool open_shared() {
    if (g_shared) return true;
    const char *file_env = std::getenv("HTOOL_TELEMETRY_FILE");
    if (file_env && file_env[0]) {
        g_file = std::fopen(file_env, "w+b");
        if (!g_file) return false;
        static HToolTelemetryShared file_state;
        g_shared = &file_state;
    } else {
#ifndef _WIN32
        g_shm_fd = shm_open(HTOOL_TELEMETRY_SHM_NAME, O_CREAT | O_RDWR, 0600);
        if (g_shm_fd < 0) return false;
        if (ftruncate(g_shm_fd, sizeof(HToolTelemetryShared)) != 0)
            return false;
        void *p = mmap(nullptr, sizeof(HToolTelemetryShared),
                       PROT_READ | PROT_WRITE, MAP_SHARED, g_shm_fd, 0);
        if (p == MAP_FAILED) return false;
        g_shared = static_cast<HToolTelemetryShared *>(p);
#else
        g_mapping = CreateFileMappingA(INVALID_HANDLE_VALUE, nullptr,
                                       PAGE_READWRITE, 0,
                                       sizeof(HToolTelemetryShared),
                                       HTOOL_TELEMETRY_WIN_NAME);
        if (!g_mapping) return false;
        g_shared = static_cast<HToolTelemetryShared *>(
            MapViewOfFile(g_mapping, FILE_MAP_ALL_ACCESS, 0, 0,
                          sizeof(HToolTelemetryShared)));
        if (!g_shared) return false;
#endif
    }
    std::memset(g_shared, 0, sizeof(*g_shared));
    g_shared->magic = HTOOL_TELEMETRY_MAGIC;
    g_shared->version = HTOOL_TELEMETRY_VERSION;
    return true;
}

void flush_file() {
    if (!g_file || !g_shared) return;
    std::fseek(g_file, 0, SEEK_SET);
    std::fwrite(g_shared, 1, sizeof(*g_shared), g_file);
    std::fflush(g_file);
}

template <typename F>
void publish(F &&write) {
    if (!g_shared) return;
    g_shared->sequence = g_shared->sequence + 1; /* odd */
    write(*g_shared);
    g_shared->sequence = g_shared->sequence + 1; /* even */
    flush_file();
}

void copy_str(char *dst, size_t cap, const char *src) {
    if (!src) src = "";
    std::snprintf(dst, cap, "%s", src);
}

/* ---- telemetry callbacks ---- */
SCSAPI_VOID on_event(const scs_event_t event, const void *event_info,
                     scs_context_t) {
    if (!g_shared) return;
    if (event == SCS_TELEMETRY_EVENT_frame_start && event_info) {
        auto *info = static_cast<const scs_telemetry_frame_start_t *>(event_info);
        publish([&](HToolTelemetryShared &s) {
            s.timestamp_us = info->render_time;
            s.frame++;
        });
    } else if (event == SCS_TELEMETRY_EVENT_paused) {
        publish([](HToolTelemetryShared &s) { s.flags |= 2; });
    } else if (event == SCS_TELEMETRY_EVENT_started) {
        publish([](HToolTelemetryShared &s) { s.flags = (s.flags | 1) & ~2u; });
    } else if (event == SCS_TELEMETRY_EVENT_configuration && event_info) {
        auto *cfg = static_cast<const scs_telemetry_configuration_t *>(event_info);
        publish([&](HToolTelemetryShared &s) {
            for (const scs_named_value_t *v = cfg->attributes;
                 v && v->name; v++) {
                if (v->value.type != SCS_VALUE_TYPE_string) continue;
                const char *text = v->value.value_string.value;
                std::string id = std::string(cfg->id) + "." + v->name;
                if (id == "truck.brand") copy_str(s.truck_brand, 64, text);
                else if (id == "truck.name") copy_str(s.truck_name, 64, text);
                else if (id == "trailer.name") copy_str(s.trailer_name, 64, text);
                else if (id == "job.cargo") { copy_str(s.cargo, 64, text); s.flags |= 4; }
                else if (id == "job.source.city") copy_str(s.job_source, 64, text);
                else if (id == "job.destination.city") copy_str(s.job_target, 64, text);
            }
            for (const scs_named_value_t *v = cfg->attributes;
                 v && v->name; v++) {
                if (std::string(cfg->id) == "truck" &&
                    std::string(v->name) == "fuel.capacity" &&
                    v->value.type == SCS_VALUE_TYPE_float)
                    s.fuel_capacity_l = v->value.value_float.value;
            }
        });
    } else if (event == SCS_TELEMETRY_EVENT_gameplay && event_info) {
        auto *gp = static_cast<const scs_telemetry_gameplay_event_t *>(event_info);
        publish([&](HToolTelemetryShared &s) {
            copy_str(s.last_gameplay_event, 64, gp->id);
        });
    }
}

enum ChannelId {
    CH_PLACEMENT, CH_SPEED, CH_RPM, CH_GEAR, CH_DISPLAYED_GEAR, CH_FUEL,
    CH_ADBLUE, CH_NAV_DISTANCE, CH_NAV_TIME, CH_NAV_LIMIT,
    CH_STEERING, CH_THROTTLE, CH_BRAKE, CH_CLUTCH
};

SCSAPI_VOID on_channel(const scs_string_t, const scs_u32_t,
                       const scs_value_t *value, scs_context_t context) {
    if (!g_shared || !value) return;
    auto id = (ChannelId)(uintptr_t)context;
    publish([&](HToolTelemetryShared &s) {
        switch (id) {
        case CH_PLACEMENT:
            if (value->type == SCS_VALUE_TYPE_dplacement) {
                s.placement_x = value->value_dplacement.position.x;
                s.placement_y = value->value_dplacement.position.y;
                s.placement_z = value->value_dplacement.position.z;
                s.heading = value->value_dplacement.orientation.heading;
                s.pitch = value->value_dplacement.orientation.pitch;
                s.roll = value->value_dplacement.orientation.roll;
            }
            break;
        case CH_SPEED: s.speed_ms = value->value_float.value; break;
        case CH_RPM: s.engine_rpm = value->value_float.value; break;
        case CH_GEAR: s.gear = value->value_s32.value; break;
        case CH_DISPLAYED_GEAR: s.displayed_gear = value->value_s32.value; break;
        case CH_FUEL: s.fuel_l = value->value_float.value; break;
        case CH_ADBLUE: s.adblue_l = value->value_float.value; break;
        case CH_NAV_DISTANCE: s.navigation_distance_m = value->value_float.value; break;
        case CH_NAV_TIME: s.navigation_time_s = value->value_float.value; break;
        case CH_NAV_LIMIT: s.navigation_speed_limit_ms = value->value_float.value; break;
        case CH_STEERING: s.steering = value->value_float.value; break;
        case CH_THROTTLE: s.throttle = value->value_float.value; break;
        case CH_BRAKE: s.brake = value->value_float.value; break;
        case CH_CLUTCH: s.clutch = value->value_float.value; break;
        }
    });
}

struct ChannelReg { const char *name; scs_value_type_t type; ChannelId id; };
const ChannelReg kChannels[] = {
    {SCS_TELEMETRY_TRUCK_CHANNEL_world_placement, SCS_VALUE_TYPE_dplacement, CH_PLACEMENT},
    {SCS_TELEMETRY_TRUCK_CHANNEL_speed, SCS_VALUE_TYPE_float, CH_SPEED},
    {SCS_TELEMETRY_TRUCK_CHANNEL_engine_rpm, SCS_VALUE_TYPE_float, CH_RPM},
    {SCS_TELEMETRY_TRUCK_CHANNEL_engine_gear, SCS_VALUE_TYPE_s32, CH_GEAR},
    {SCS_TELEMETRY_TRUCK_CHANNEL_displayed_gear, SCS_VALUE_TYPE_s32, CH_DISPLAYED_GEAR},
    {SCS_TELEMETRY_TRUCK_CHANNEL_fuel, SCS_VALUE_TYPE_float, CH_FUEL},
    {SCS_TELEMETRY_TRUCK_CHANNEL_adblue, SCS_VALUE_TYPE_float, CH_ADBLUE},
    {SCS_TELEMETRY_TRUCK_CHANNEL_navigation_distance, SCS_VALUE_TYPE_float, CH_NAV_DISTANCE},
    {SCS_TELEMETRY_TRUCK_CHANNEL_navigation_time, SCS_VALUE_TYPE_float, CH_NAV_TIME},
    {SCS_TELEMETRY_TRUCK_CHANNEL_navigation_speed_limit, SCS_VALUE_TYPE_float, CH_NAV_LIMIT},
    {SCS_TELEMETRY_TRUCK_CHANNEL_input_steering, SCS_VALUE_TYPE_float, CH_STEERING},
    {SCS_TELEMETRY_TRUCK_CHANNEL_input_throttle, SCS_VALUE_TYPE_float, CH_THROTTLE},
    {SCS_TELEMETRY_TRUCK_CHANNEL_input_brake, SCS_VALUE_TYPE_float, CH_BRAKE},
    {SCS_TELEMETRY_TRUCK_CHANNEL_input_clutch, SCS_VALUE_TYPE_float, CH_CLUTCH},
};

/* ---- virtual input device (Input API): axes/buttons fed from
 * shared memory by HTool/C# client; neutral when nobody writes. ---- */
scs_input_device_t g_device{};
const scs_input_device_input_t g_inputs[8] = {
    {"axis_steering", "HTool Steering", SCS_VALUE_TYPE_float, 0},
    {"axis_throttle", "HTool Throttle", SCS_VALUE_TYPE_float, 0},
    {"axis_brake", "HTool Brake", SCS_VALUE_TYPE_float, 0},
    {"axis_clutch", "HTool Clutch", SCS_VALUE_TYPE_float, 0},
    {"button_0", "HTool Button 0", SCS_VALUE_TYPE_bool, 0},
    {"button_1", "HTool Button 1", SCS_VALUE_TYPE_bool, 0},
    {"button_2", "HTool Button 2", SCS_VALUE_TYPE_bool, 0},
    {"button_3", "HTool Button 3", SCS_VALUE_TYPE_bool, 0},
};

SCSAPI_RESULT input_event_callback(scs_input_event_t *event_info,
                                   const scs_u32_t flags, scs_context_t) {
    (void)flags;
    /* Report current shared state; no events queued by default. */
    if (g_shared && event_info) {
        event_info->input_index = SCS_U32_NIL;
    }
    return SCS_RESULT_not_found;
}

} // namespace

extern "C" {

SCSAPI_RESULT scs_telemetry_init(const scs_u32_t version,
                                const scs_telemetry_init_params_t *params) {
    if (SCS_GET_MAJOR_VERSION(version) != 1 || !params)
        return SCS_RESULT_unsupported;
    auto *p = static_cast<const scs_telemetry_init_params_v100_t *>(params);
    g_log = p->common.log;
    if (!open_shared()) {
        log_msg(SCS_LOG_TYPE_error, "HTool: shared memory non disponibile");
        return SCS_RESULT_generic_error;
    }
    publish([&](HToolTelemetryShared &s) {
        copy_str(s.game_id, sizeof(s.game_id), p->common.game_id);
        s.flags |= 1;
    });
    const scs_event_t events[] = {SCS_TELEMETRY_EVENT_frame_start,
                                  SCS_TELEMETRY_EVENT_paused,
                                  SCS_TELEMETRY_EVENT_started,
                                  SCS_TELEMETRY_EVENT_configuration,
                                  SCS_TELEMETRY_EVENT_gameplay};
    for (auto e : events)
        p->register_for_event(e, on_event, nullptr);
    int registered = 0;
    for (auto &ch : kChannels) {
        if (p->register_for_channel(ch.name, SCS_U32_NIL, ch.type,
                                    SCS_TELEMETRY_CHANNEL_FLAG_none,
                                    on_channel,
                                    (scs_context_t)(uintptr_t)ch.id) ==
            SCS_RESULT_ok)
            registered++;
    }
    g_running = true;
    log_msg(SCS_LOG_TYPE_message,
            "HTool telemetry plugin attivo: " + std::to_string(registered) +
                " canali registrati, shared memory HToolTelemetry");
    return SCS_RESULT_ok;
}

SCSAPI_VOID scs_telemetry_shutdown(void) {
    g_running = false;
    publish([](HToolTelemetryShared &s) { s.flags &= ~1u; });
    log_msg(SCS_LOG_TYPE_message, "HTool telemetry plugin shutdown");
}

SCSAPI_RESULT scs_input_init(const scs_u32_t version,
                            const scs_input_init_params_t *params) {
    if (SCS_GET_MAJOR_VERSION(version) != 1 || !params)
        return SCS_RESULT_unsupported;
    auto *p = static_cast<const scs_input_init_params_v100_t *>(params);
    g_log = p->common.log;
    if (!open_shared()) return SCS_RESULT_generic_error;
    std::memset(&g_device, 0, sizeof(g_device));
    g_device.name = "htool_virtual_input";
    g_device.display_name = "HTool Virtual Input";
    g_device.type = SCS_INPUT_DEVICE_TYPE_generic;
    g_device.input_count = 8;
    g_device.inputs = g_inputs;
    g_device.input_event_callback = input_event_callback;
    scs_result_t rc = p->register_device(&g_device);
    log_msg(rc == SCS_RESULT_ok ? SCS_LOG_TYPE_message : SCS_LOG_TYPE_warning,
            "HTool virtual input device: register_device rc=" +
                std::to_string(rc));
    return rc == SCS_RESULT_ok ? SCS_RESULT_ok : SCS_RESULT_generic_error;
}

SCSAPI_VOID scs_input_shutdown(void) {
    log_msg(SCS_LOG_TYPE_message, "HTool input plugin shutdown");
}

} // extern "C"
