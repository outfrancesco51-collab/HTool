/* Mock SCS host: dlopen the HTool telemetry plugin, call init with
 * fake registration functions, fire config/channel callbacks, verify
 * shared-memory file output, shutdown. Usage: sdk_mock_host <plugin.so> */
#include "../src/sdk/htool_telemetry_shared.h"
#include "../src/sdk/include/scssdk.h"
#include "../src/sdk/include/scssdk_telemetry.h"
#include "../src/sdk/include/scssdk_telemetry_channel.h"
#include "../src/sdk/include/scssdk_telemetry_event.h"
#include "../src/sdk/include/scssdk_value.h"
#include "../src/sdk/include/scssdk_input.h"
#include "../src/sdk/include/scssdk_input_device.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#ifndef _WIN32
#include <dlfcn.h>
#endif

static int failures = 0, checks = 0;
#define CHECK(c, n) do { checks++; if (!(c)) { failures++; \
    std::printf("FAIL %s\n", n); } else std::printf("ok   %s\n", n); } while (0)

static std::map<scs_event_t, scs_telemetry_event_callback_t> g_events;
struct Chan { scs_telemetry_channel_callback_t cb; scs_context_t ctx; };
static std::map<std::string, Chan> g_channels;
static bool g_device_registered = false;

static SCSAPI_VOID mock_log(scs_log_type_t, const scs_string_t msg) {
    std::printf("[plugin log] %s\n", msg);
}
static SCSAPI_RESULT mock_reg_event(scs_event_t e,
                                    scs_telemetry_event_callback_t cb,
                                    scs_context_t) {
    g_events[e] = cb;
    return SCS_RESULT_ok;
}
static SCSAPI_RESULT mock_unreg_event(scs_event_t e) {
    g_events.erase(e);
    return SCS_RESULT_ok;
}
static SCSAPI_RESULT mock_reg_channel(scs_string_t name, scs_u32_t,
                                      scs_value_type_t, scs_u32_t,
                                      scs_telemetry_channel_callback_t cb,
                                      scs_context_t ctx) {
    g_channels[name] = {cb, ctx};
    return SCS_RESULT_ok;
}
static SCSAPI_RESULT mock_unreg_channel(scs_string_t name, scs_u32_t,
                                        scs_value_type_t) {
    g_channels.erase(name);
    return SCS_RESULT_ok;
}
static SCSAPI_RESULT mock_reg_device(const scs_input_device_t *dev) {
    g_device_registered = dev && dev->input_count == 8 && dev->inputs &&
                          dev->input_event_callback;
    std::printf("[mock] input device %s inputs=%u\n", dev->name,
                dev->input_count);
    return SCS_RESULT_ok;
}

int main(int argc, char **argv) {
    if (argc < 2) { std::printf("usage: %s <plugin>\n", argv[0]); return 2; }
    std::string shm_file = "/tmp/htool-telemetry-mock.bin";
#ifdef _WIN32
    _putenv_s("HTOOL_TELEMETRY_FILE", shm_file.c_str());
#else
    setenv("HTOOL_TELEMETRY_FILE", shm_file.c_str(), 1);
#endif
#ifndef _WIN32
    void *lib = dlopen(argv[1], RTLD_NOW);
    if (!lib) { std::printf("dlopen: %s\n", dlerror()); return 1; }
    auto telemetry_init = (scs_result_t (*)(scs_u32_t,
        const scs_telemetry_init_params_t *))dlsym(lib, "scs_telemetry_init");
    auto telemetry_shutdown =
        (void (*)())dlsym(lib, "scs_telemetry_shutdown");
    auto input_init = (scs_result_t (*)(scs_u32_t,
        const scs_input_init_params_t *))dlsym(lib, "scs_input_init");
    auto input_shutdown = (void (*)())dlsym(lib, "scs_input_shutdown");
    CHECK(telemetry_init && telemetry_shutdown, "export telemetry init/shutdown");
    CHECK(input_init && input_shutdown, "export input init/shutdown");
    if (!telemetry_init || !input_init) return 1;

    scs_telemetry_init_params_v100_t tp{};
    tp.common.game_name = "Euro Truck Simulator 2 (mock)";
    tp.common.game_id = "eut2";
    tp.common.game_version = SCS_MAKE_VERSION(1, 0);
    tp.common.log = mock_log;
    tp.register_for_event = mock_reg_event;
    tp.unregister_from_event = mock_unreg_event;
    tp.register_for_channel = mock_reg_channel;
    tp.unregister_from_channel = mock_unreg_channel;
    CHECK(telemetry_init(SCS_MAKE_VERSION(1, 1), &tp) == SCS_RESULT_ok,
          "telemetry init ok");
    CHECK(g_events.size() == 5, "5 events registered");
    CHECK(g_channels.size() >= 14, ">=14 channels registered");
    CHECK(g_channels.count("truck.speed") &&
          g_channels.count("truck.world.placement") &&
          g_channels.count("truck.navigation.distance"),
          "speed/placement/navigation channels");

    /* configuration event: truck + job */
    scs_named_value_t attrs[5]{};
    attrs[0].name = "brand"; attrs[0].value.type = SCS_VALUE_TYPE_string;
    attrs[0].value.value_string.value = "FixtureBrand";
    attrs[1].name = "name"; attrs[1].value.type = SCS_VALUE_TYPE_string;
    attrs[1].value.value_string.value = "FixtureTruck";
    attrs[2].name = "fuel.capacity"; attrs[2].value.type = SCS_VALUE_TYPE_float;
    attrs[2].value.value_float.value = 400.0f;
    attrs[3].name = nullptr;
    scs_telemetry_configuration_t cfg{};
    cfg.id = "truck"; cfg.attributes = attrs;
    g_events[SCS_TELEMETRY_EVENT_configuration](
        SCS_TELEMETRY_EVENT_configuration, &cfg, nullptr);

    /* channel callbacks */
    scs_value_t v{};
    v.type = SCS_VALUE_TYPE_float; v.value_float.value = 22.2f;
    auto &speed = g_channels["truck.speed"];
    speed.cb("truck.speed", SCS_U32_NIL, &v, speed.ctx);
    v.type = SCS_VALUE_TYPE_dplacement;
    v.value_dplacement.position = {1000.0, 50.0, -2000.0};
    v.value_dplacement.orientation = {0.25f, 0.0f, 0.0f};
    auto &place = g_channels["truck.world.placement"];
    place.cb("truck.world.placement", SCS_U32_NIL, &v, place.ctx);
    scs_telemetry_frame_start_t frame{};
    frame.render_time = 123456;
    g_events[SCS_TELEMETRY_EVENT_frame_start](
        SCS_TELEMETRY_EVENT_frame_start, &frame, nullptr);

    scs_input_init_params_v100_t ip{};
    ip.common.game_name = tp.common.game_name;
    ip.common.game_id = "eut2";
    ip.common.game_version = SCS_MAKE_VERSION(1, 0);
    ip.common.log = mock_log;
    ip.register_device = mock_reg_device;
    CHECK(input_init(SCS_MAKE_VERSION(1, 0), &ip) == SCS_RESULT_ok,
          "input init ok");
    CHECK(g_device_registered, "virtual input device registered");

    telemetry_shutdown();
    input_shutdown();

    FILE *f = std::fopen(shm_file.c_str(), "rb");
    CHECK(f != nullptr, "shared memory file written");
    HToolTelemetryShared s{};
    if (f) {
        size_t rd = std::fread(&s, 1, sizeof(s), f);
        std::fclose(f);
        CHECK(rd == sizeof(s) && s.magic == HTOOL_TELEMETRY_MAGIC &&
              s.version == HTOOL_TELEMETRY_VERSION, "shared header magic/version");
        CHECK(std::strcmp(s.truck_brand, "FixtureBrand") == 0 &&
              std::strcmp(s.truck_name, "FixtureTruck") == 0,
              "config truck in shared memory");
        CHECK(s.speed_ms > 22.0f && s.speed_ms < 22.4f, "speed channel shared");
        CHECK(s.placement_x == 1000.0 && s.placement_z == -2000.0 &&
              s.heading == 0.25f, "placement/rotation shared");
        CHECK(s.fuel_capacity_l == 400.0f, "fuel capacity shared");
        CHECK((s.sequence % 2) == 0, "seqlock even after writes");
    }
    std::printf("sdk mock host: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
#else
    (void)argc; (void)argv;
    std::printf("mock host: POSIX dlopen only in this test\n");
    return 0;
#endif
}
