/* Advanced C++ menu model for .SCS archives + C# scripting status.
 * Rendering is text lines consumed by the SDL B/N panel in main.c;
 * actions call the real wrapper / script host process. */
#include "advanced_menu.h"
#include "../core/htool_core.h"
#include "../scs/scs_wrapper.h"
#include "../sdk/htool_telemetry_shared.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <algorithm>
#include <string>
#include <vector>

namespace fs = std::filesystem;

struct ht_advanced_menu {
    std::string archive;
    std::string search_dir;
    ht_scs_info info{};
    bool has_info = false;
    ht_scs_tool_info hashfs_tool{};
    ht_scs_tool_info zip_tool{};
    std::string extracted_dir;
    std::string last_log = "nessuna azione eseguita";
    std::string script_status;
};

namespace {

bool file_exists(const std::string &p) {
    std::error_code ec;
    return fs::is_regular_file(p, ec);
}

std::string find_script_host(const std::string &search_dir) {
    const char *env = std::getenv("HTOOL_SCRIPT_HOST");
    if (env && env[0] && file_exists(env)) return env;
    const char *names[] = {"HTool.ScriptHost", "HTool.ScriptHost.exe",
                           "scripting/HTool.ScriptHost",
                           "scripting/HTool.ScriptHost.exe"};
    std::string bases[] = {search_dir, ".", "src/scripting"};
    for (auto &b : bases) {
        if (b.empty()) continue;
        for (auto *n : names) {
            fs::path p = fs::path(b) / n;
            if (file_exists(p.string())) return p.string();
        }
    }
    return "";
}

void refresh_script_status(ht_advanced_menu *m) {
    std::string host = find_script_host(m->search_dir);
    if (!host.empty()) {
        m->script_status = "host C# trovato: " + host;
        return;
    }
    /* dotnet runtime alone can run the host dll when shipped */
    ht_scs_tool_info probe;
    if (ht_scs_probe_tool("dotnet", 5000, &probe) == 0)
        m->script_status =
            "dotnet presente, host C# non trovato (build src/scripting)";
    else
        m->script_status =
            "C# non disponibile: installa .NET 8 runtime o build host";
}

void probe_tools(ht_advanced_menu *m) {
    ht_scs_config cfg{};
    ht_scs_find_hashfs_tool(&cfg, m->search_dir.c_str(), &m->hashfs_tool);
    ht_scs_find_zip_tool(&cfg, m->search_dir.c_str(), &m->zip_tool);
    refresh_script_status(m);
}

std::string tool_line(const char *label, const ht_scs_tool_info &t) {
    if (!t.found)
        return std::string(label) + ": NON trovato - " + t.detail;
    return std::string(label) + ": " + t.path +
           (t.version_line[0] ? std::string(" (") + t.version_line + ")" : "");
}

} // namespace

extern "C" {

ht_advanced_menu *ht_menu_create(void) {
    auto *m = new ht_advanced_menu();
    probe_tools(m);
    return m;
}
void ht_menu_free(ht_advanced_menu *menu) { delete menu; }

void ht_menu_set_archive(ht_advanced_menu *menu, const char *path,
                         const char *search_dir) {
    if (!menu) return;
    menu->archive = path ? path : "";
    menu->search_dir = search_dir ? search_dir : "";
    menu->extracted_dir.clear();
    menu->has_info = false;
    if (!menu->archive.empty() &&
        ht_scs_detect_file(menu->archive.c_str(), &menu->info) == 0)
        menu->has_info = true;
    probe_tools(menu);
    menu->last_log = menu->has_info ? menu->info.detail
                                    : "archivio non leggibile";
}

size_t ht_menu_render(const ht_advanced_menu *menu, char *out, size_t cap) {
    if (!menu || !out || !cap) return 0;
    std::string s;
    s += "MENU AVANZATO .SCS / SDK / C#\n";
    if (menu->archive.empty())
        s += "Archivio: nessuno (trascina .scs)\n";
    else {
        s += "Archivio: " + fs::path(menu->archive).filename().string() + "\n";
        if (menu->has_info) {
            char line[512];
            std::snprintf(line, sizeof(line), "Formato: %s | %llu byte\n",
                          ht_scs_format_name(menu->info.format),
                          (unsigned long long)menu->info.file_size);
            s += line;
        }
    }
    s += tool_line("Tool HashFS", menu->hashfs_tool) + "\n";
    s += tool_line("Tool ZIP", menu->zip_tool) + "\n";
    s += "Scripting: " + menu->script_status + "\n";
    {
        std::string plugin;
        const char *names[] = {"htool_telemetry.dll", "htool_telemetry.so",
                               "sdk/htool_telemetry.dll",
                               "sdk/htool_telemetry.so"};
        for (auto *n : names) {
            fs::path cand = menu->search_dir.empty()
                                ? fs::path(n)
                                : fs::path(menu->search_dir) / n;
            if (file_exists(cand.string())) { plugin = cand.string(); break; }
        }
        s += "Plugin SDK C/C++: " +
             (plugin.empty()
                  ? std::string("non trovato accanto a HTool")
                  : fs::path(plugin).filename().string()) +
             "\n";
        const char *shm_env = std::getenv("HTOOL_TELEMETRY_FILE");
        bool live = false;
        if (shm_env && shm_env[0]) {
            FILE *f = std::fopen(shm_env, "rb");
            if (f) {
                HToolTelemetryShared sh{};
                live = std::fread(&sh, 1, sizeof(sh), f) == sizeof(sh) &&
                       sh.magic == HTOOL_TELEMETRY_MAGIC && (sh.flags & 1);
                std::fclose(f);
            }
        }
        s += std::string("Telemetria SDK: ") +
             (live ? "LIVE da shared memory" : "assente dichiarata") +
             "\n";
        s += "Plugin: bin/win_x64/plugins, sdk reload\n";
    }
    s += "Cache estratta: " +
         (menu->extracted_dir.empty() ? std::string("non estratto")
                                      : fs::path(menu->extracted_dir).filename().string()) +
         "\n";
    s += "[F2] Estrai [F3] C# [F4] JSON [F5] Tool\n";
    s += "Log: " + menu->last_log.substr(0,37) + "\n";
    size_t n = std::min(cap - 1, s.size());
    std::memcpy(out, s.data(), n);
    out[n] = 0;
    return n;
}

int ht_menu_execute(ht_advanced_menu *menu, int action, const char *arg,
                    char *out, size_t out_cap) {
    auto finish = [&](int rc, const std::string &msg) {
        menu->last_log = msg;
        if (out && out_cap) std::snprintf(out, out_cap, "%s", msg.c_str());
        return rc;
    };
    if (!menu) return -1;
    switch (action) {
    case HT_MENU_ACTION_PROBE_TOOLS: {
        probe_tools(menu);
        if (menu->hashfs_tool.found)
            ht_scs_probe_tool(menu->hashfs_tool.path, 10000,
                              &menu->hashfs_tool);
        return finish(0, tool_line("Tool HashFS", menu->hashfs_tool));
    }
    case HT_MENU_ACTION_EXTRACT: {
        if (menu->archive.empty())
            return finish(-1, "nessun archivio selezionato");
        ht_scs_config cfg{};
        ht_scs_extract_result res;
        if (ht_scs_extract(menu->archive.c_str(), &cfg,
                           menu->search_dir.c_str(), &res) != 0)
            return finish(-1, ht_last_error());
        menu->extracted_dir = res.extracted_dir;
        return finish(0, res.log);
    }
    case HT_MENU_ACTION_CLEAR_CACHE: {
        if (menu->extracted_dir.empty())
            return finish(-1, "cache non presente per questo archivio");
        std::error_code ec;
        fs::remove_all(menu->extracted_dir, ec);
        std::string dir = menu->extracted_dir;
        menu->extracted_dir.clear();
        return finish(ec ? -1 : 0,
                      ec ? "rimozione cache fallita: " + dir
                         : "cache rimossa: " + dir);
    }
    case HT_MENU_ACTION_RUN_SCRIPT:
    case HT_MENU_ACTION_TRANSLATE_DEF: {
        std::string host = find_script_host(menu->search_dir);
        if (host.empty())
            return finish(-1, menu->script_status +
                                  "; azione C# non eseguita (dichiarato)");
        std::string script = arg ? arg : "";
        std::vector<std::string> cmd;
        if (action == HT_MENU_ACTION_TRANSLATE_DEF) {
            if (script.empty())
                return finish(-1, "seleziona un file .sii da tradurre");
            cmd = {host, "translate", script};
        } else {
            if (script.empty()) script = "examples/ListScs.cs";
            cmd = {host, "run", script};
            if (!menu->archive.empty()) cmd.push_back(menu->archive);
        }
        std::vector<const char *> argv;
        for (auto &a : cmd) argv.push_back(a.c_str());
        argv.push_back(nullptr);
        char buf[4096];
        int rc = ht_scs_run_process(argv.data(), 60000, buf, sizeof(buf));
        return finish(rc == 0 ? 0 : -1,
                      std::string("host C# exit ") + std::to_string(rc) +
                          ": " + buf);
    }
    case HT_MENU_ACTION_INSTALL_PLUGIN: {
        std::string a = arg ? arg : "";
        size_t bar = a.rfind("|confirm");
        if (bar == std::string::npos)
            return finish(-1, "installazione plugin richiede conferma "
                              "esplicita: arg <game_dir>|confirm");
        fs::path game = a.substr(0, bar);
        fs::path plugins = game / "bin" /
#ifdef _WIN32
            "win_x64" / "plugins";
        const char *plugin_name = "htool_telemetry.dll";
#else
            "linux_x64" / "plugins";
        const char *plugin_name = "htool_telemetry.so";
#endif
        fs::path src;
        const char *cands[] = {"htool_telemetry.dll", "htool_telemetry.so",
                               "sdk/htool_telemetry.dll",
                               "sdk/htool_telemetry.so"};
        for (auto *n : cands) {
            fs::path cand = menu->search_dir.empty()
                                ? fs::path(n)
                                : fs::path(menu->search_dir) / n;
            if (file_exists(cand.string())) { src = cand; break; }
        }
        if (src.empty())
            return finish(-1, "plugin SDK non trovato accanto a HTool");
        std::error_code ec;
        fs::create_directories(plugins, ec);
        fs::copy_file(src, plugins / plugin_name,
                      fs::copy_options::overwrite_existing, ec);
        if (ec)
            return finish(-1, "copia plugin fallita: " + ec.message());
        return finish(0, "plugin installato in " +
                             (plugins / plugin_name).string() +
                             "; avvia il gioco e conferma SDK, comandi: "
                             "sdk reinit / sdk reload / sdk unload");
    }
    default:
        return finish(-1, "azione menu sconosciuta");
    }
}

const char *ht_menu_extracted_dir(const ht_advanced_menu *menu) {
    return menu ? menu->extracted_dir.c_str() : "";
}

} // extern "C"
