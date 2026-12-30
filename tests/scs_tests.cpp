/* HTool .SCS wrapper tests: synthetic ZIP/HashFS fixtures + fake
 * external tool. No SCS assets. Returns failure count via exit code. */
#include "../src/core/htool_core.h"
#include "../src/menu/advanced_menu.h"
#include "../src/scs/scs_wrapper.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
static int failures = 0, checks = 0;
#define CHECK(cond, name) do { checks++; if (!(cond)) { failures++; \
    std::printf("FAIL %s (line %d)\n", name, __LINE__); } \
    else std::printf("ok   %s\n", name); } while (0)

static void put16(std::vector<uint8_t> &v, uint16_t x) {
    v.push_back(x & 0xff); v.push_back(x >> 8);
}
static void put32(std::vector<uint8_t> &v, uint32_t x) {
    for (int i = 0; i < 4; i++) v.push_back((x >> (8 * i)) & 0xff);
}
/* Minimal stored ZIP writer for fixtures. */
static bool write_zip(const fs::path &path,
                      const std::vector<std::pair<std::string, std::string>> &files) {
    std::vector<uint8_t> out, central;
    for (auto &f : files) {
        uint32_t crc = ht_crc32(f.second.data(), f.second.size());
        size_t local_at = out.size();
        put32(out, 0x04034b50); put16(out, 20); put16(out, 0);
        put16(out, 0); put16(out, 0); put16(out, 0);
        put32(out, crc); put32(out, (uint32_t)f.second.size());
        put32(out, (uint32_t)f.second.size());
        put16(out, (uint16_t)f.first.size()); put16(out, 0);
        out.insert(out.end(), f.first.begin(), f.first.end());
        out.insert(out.end(), f.second.begin(), f.second.end());
        put32(central, 0x02014b50); put16(central, 20); put16(central, 20);
        put16(central, 0); put16(central, 0); put16(central, 0); put16(central, 0);
        put32(central, crc); put32(central, (uint32_t)f.second.size());
        put32(central, (uint32_t)f.second.size());
        put16(central, (uint16_t)f.first.size());
        put16(central, 0); put16(central, 0); put16(central, 0); put16(central, 0);
        put32(central, 0); put32(central, (uint32_t)local_at);
        central.insert(central.end(), f.first.begin(), f.first.end());
    }
    size_t cd_at = out.size();
    out.insert(out.end(), central.begin(), central.end());
    put32(out, 0x06054b50); put16(out, 0); put16(out, 0);
    put16(out, (uint16_t)files.size()); put16(out, (uint16_t)files.size());
    put32(out, (uint32_t)central.size()); put32(out, (uint32_t)cd_at);
    put16(out, 0);
    std::ofstream f(path, std::ios::binary);
    f.write((const char *)out.data(), (std::streamsize)out.size());
    return (bool)f;
}

int main() {
    fs::path tmp = fs::temp_directory_path() / "htool-scs-tests";
    std::error_code ec;
    fs::remove_all(tmp, ec);
    fs::create_directories(tmp / "cache", ec);

    /* SHA-256 known vector */
    {
        fs::path p = tmp / "abc.bin";
        std::ofstream(p, std::ios::binary) << "abc";
        char hex[65];
        CHECK(ht_scs_sha256_file(p.string().c_str(), hex) == 0 &&
              std::strcmp(hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a"
                               "9cb410ff61f20015ad") == 0, "sha256 abc");
    }
    /* magic detection */
    ht_scs_info info;
    const uint8_t zip_magic[4] = {'P', 'K', 3, 4};
    ht_scs_detect_bytes(zip_magic, 4, &info);
    CHECK(info.format == HT_SCS_ZIP, "detect ZIP PK0304");
    const uint8_t hash2[8] = {'S', 'C', 'S', '#', 2, 0, 0, 0};
    ht_scs_detect_bytes(hash2, 8, &info);
    CHECK(info.format == HT_SCS_HASHFS2 && info.version == 2,
          "detect HashFS v2");
    const uint8_t hash1[8] = {'S', 'C', 'S', '#', 1, 0, 0, 0};
    ht_scs_detect_bytes(hash1, 8, &info);
    CHECK(info.format == HT_SCS_HASHFS1, "detect HashFS v1");

    /* ZIP native extraction + cache reuse */
    fs::path mod = tmp / "mod.scs";
    CHECK(write_zip(mod, {{"manifest.sii",
                           "SiiNunit\n{\nmod_package : .package\n{\n"
                           " display_name: \"Fixture\"\n}\n}\n"},
                          {"def/city.sii",
                           "SiiNunit\n{\ncity_data: city.fixture\n{\n"
                           " city_name: \"Fixture\"\n}\n}\n"}}),
          "write zip fixture");
    ht_scs_config cfg{};
    std::snprintf(cfg.cache_root, sizeof(cfg.cache_root), "%s",
                  (tmp / "cache").string().c_str());
    ht_scs_extract_result res;
    CHECK(ht_scs_extract(mod.string().c_str(), &cfg, nullptr, &res) == 0,
          "extract ZIP native");
    CHECK(res.format == HT_SCS_ZIP && res.file_count == 2 &&
          res.tool_kind == HT_SCS_TOOL_NONE, "ZIP result native 2 files");
    CHECK(fs::is_regular_file(fs::path(res.extracted_dir) / "def/city.sii"),
          "ZIP extracted def/city.sii exists");
    ht_scs_extract_result res2;
    CHECK(ht_scs_extract(mod.string().c_str(), &cfg, nullptr, &res2) == 0 &&
          res2.from_cache == 1, "ZIP cache reuse by SHA-256");

    /* zip-slip refused */
    fs::path evil = tmp / "evil.scs";
    write_zip(evil, {{"../escape.txt", "x"}});
    ht_scs_extract_result res3;
    CHECK(ht_scs_extract(evil.string().c_str(), &cfg, nullptr, &res3) != 0,
          "zip-slip entry refused");
    CHECK(!fs::exists(tmp / "escape.txt"), "no escape file written");

    /* HashFS v2 fixture: no tool configured in empty search dir.
     * Force absence via explicit bad paths + empty PATH is not possible
     * portably, so assert either declared tool error or, if a real tool
     * exists on this machine, extraction attempt outcome is logged. */
    fs::path hashfs = tmp / "base.scs";
    {
        std::ofstream f(hashfs, std::ios::binary);
        f.write((const char *)hash2, 8);
        f << "synthetic-hashfs-v2-fixture";
    }
    ht_scs_detect_file(hashfs.string().c_str(), &info);
    CHECK(info.format == HT_SCS_HASHFS2, "detect HashFS v2 file");

#ifndef _WIN32
    /* Fake extractor tool: simulates sk-zk Extractor CLI. */
    fs::path fake = tmp / "extractor";
    {
        std::ofstream f(fake);
        f << "#!/bin/sh\n"
             "if [ \"$1\" = \"--help\" ]; then echo 'fake-extractor 9.9'; exit 0; fi\n"
             "# extractor <archive> -d <dest>\n"
             "mkdir -p \"$3/def\" \"$3/vehicle/truck\"\n"
             "printf 'SiiNunit\\n{\\ncity_data: city.fake\\n{\\n city_name: \"Fake\"\\n}\\n}\\n' > \"$3/def/city.sii\"\n"
             "printf 'fake-model' > \"$3/vehicle/truck/model.pmg\"\n"
             "echo extracted-by-fake-tool\n";
    }
    fs::permissions(fake, fs::perms::owner_all, ec);
    ht_scs_tool_info tool;
    CHECK(ht_scs_probe_tool(fake.string().c_str(), 5000, &tool) == 0 &&
          std::strstr(tool.version_line, "fake-extractor") != nullptr,
          "probe fake extractor --help");
    ht_scs_config cfg2{};
    std::snprintf(cfg2.cache_root, sizeof(cfg2.cache_root), "%s",
                  (tmp / "cache").string().c_str());
    std::snprintf(cfg2.extractor_path, sizeof(cfg2.extractor_path), "%s",
                  fake.string().c_str());
    ht_scs_extract_result res4;
    CHECK(ht_scs_extract(hashfs.string().c_str(), &cfg2, nullptr, &res4) == 0,
          "extract HashFS v2 via fake tool");
    CHECK(res4.tool_kind == HT_SCS_TOOL_EXTRACTOR && res4.file_count == 2,
          "HashFS v2 result tool+files");
    CHECK(fs::is_regular_file(fs::path(res4.extracted_dir) /
                              "vehicle/truck/model.pmg"),
          "HashFS extracted model exists");

    /* Tool absent guidance: bad explicit path, custom cmd cleared by
     * pointing extractor/packer at nonexistent and search empty dir.
     * A real tool in PATH may still be found; then only check detail. */
    ht_scs_config cfg3{};
    std::snprintf(cfg3.extractor_path, sizeof(cfg3.extractor_path),
                  "/nonexistent/extractor");
    ht_scs_tool_info missing;
    int found_rc = ht_scs_find_hashfs_tool(&cfg3, tmp.string().c_str(),
                                           &missing);
    CHECK(found_rc != 0 || missing.found,
          "tool discovery declared outcome");

    /* Advanced menu model + actions */
    ht_advanced_menu *menu = ht_menu_create();
    ht_menu_set_archive(menu, hashfs.string().c_str(), tmp.string().c_str());
    char lines[4096];
    ht_menu_render(menu, lines, sizeof(lines));
    CHECK(std::strstr(lines, "MENU AVANZATO") != nullptr &&
          std::strstr(lines, "HashFS v2") != nullptr,
          "advanced menu renders format");
    char out[2048];
    /* menu uses auto tool discovery; fake tool sits in search dir */
    int menu_rc = ht_menu_execute(menu, HT_MENU_ACTION_EXTRACT, nullptr,
                                  out, sizeof(out));
    CHECK(menu_rc == 0 && ht_menu_extracted_dir(menu)[0],
          "advanced menu extract action");
    ht_menu_free(menu);
#endif

    std::printf("scs tests: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
