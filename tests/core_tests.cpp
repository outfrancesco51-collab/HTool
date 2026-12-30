/* HTool core tests: synthetic byte-by-byte fixtures only.
 * No SCS assets, no game files. Run via ctest (htool-core-tests). */
#include "../src/core/htool_core.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

#ifdef HT_HAS_ZLIB
#include <zlib.h>
#endif

namespace fs = std::filesystem;
static int g_fails = 0, g_checks = 0;
#define CHECK(name, cond)                                                      \
    do {                                                                       \
        g_checks++;                                                            \
        bool ok_ = (cond);                                                     \
        std::printf("%s %s\n", ok_ ? "OK  " : "FAIL", name);                   \
        if (!ok_) {                                                            \
            g_fails++;                                                         \
            std::printf("     last_error: %s\n", ht_last_error());             \
        }                                                                      \
    } while (0)

static void put16(std::vector<uint8_t> &v, uint16_t x) {
    v.push_back((uint8_t)x); v.push_back((uint8_t)(x >> 8));
}
static void put32(std::vector<uint8_t> &v, uint32_t x) {
    for (int i = 0; i < 4; i++) v.push_back((uint8_t)(x >> (8 * i)));
}
static void put64(std::vector<uint8_t> &v, uint64_t x) {
    for (int i = 0; i < 8; i++) v.push_back((uint8_t)(x >> (8 * i)));
}
static void putf(std::vector<uint8_t> &v, float f) {
    uint32_t x; std::memcpy(&x, &f, 4); put32(v, x);
}
static void putstr(std::vector<uint8_t> &v, const std::string &s) {
    v.insert(v.end(), s.begin(), s.end());
}
static bool write_file(const fs::path &p, const std::vector<uint8_t> &data) {
    fs::create_directories(p.parent_path());
    std::FILE *f = std::fopen(p.string().c_str(), "wb");
    if (!f) return false;
    if (!data.empty()) std::fwrite(data.data(), 1, data.size(), f);
    std::fclose(f);
    return true;
}
static bool write_text(const fs::path &p, const std::string &s) {
    return write_file(p, std::vector<uint8_t>(s.begin(), s.end()));
}

#ifdef HT_HAS_ZLIB
static std::vector<uint8_t> deflate_raw(const std::string &in) {
    std::vector<uint8_t> out(compressBound((uLong)in.size()) + 64);
    z_stream zs{};
    zs.next_in = (Bytef *)in.data();
    zs.avail_in = (uInt)in.size();
    zs.next_out = out.data();
    zs.avail_out = (uInt)out.size();
    deflateInit2(&zs, 9, Z_DEFLATED, -15, 8, Z_DEFAULT_STRATEGY);
    deflate(&zs, Z_FINISH);
    out.resize(zs.total_out);
    deflateEnd(&zs);
    return out;
}
static std::vector<uint8_t> zlib_stream(const std::string &in) {
    std::vector<uint8_t> out(compressBound((uLong)in.size()) + 64);
    uLongf out_len = (uLongf)out.size();
    compress(out.data(), &out_len, (const Bytef *)in.data(), (uLong)in.size());
    out.resize(out_len);
    return out;
}
#endif

/* Minimal ZIP writer for fixtures (STORE + optional DEFLATE). */
struct ZipEntrySpec { std::string name; std::string data; int method; };
static std::vector<uint8_t> make_zip(const std::vector<ZipEntrySpec> &specs) {
    std::vector<uint8_t> zip;
    struct Central { ZipEntrySpec spec; uint32_t crc, offset, zsize; };
    std::vector<Central> centrals;
    for (auto &s : specs) {
        std::vector<uint8_t> payload;
        if (s.method == 8) {
#ifdef HT_HAS_ZLIB
            payload = deflate_raw(s.data);
#else
            payload.assign(s.data.begin(), s.data.end());
#endif
        } else payload.assign(s.data.begin(), s.data.end());
        Central c{s, ht_crc32(s.data.data(), s.data.size()),
                  (uint32_t)zip.size(), (uint32_t)payload.size()};
        put32(zip, 0x04034b50); put16(zip, 20); put16(zip, 0);
        put16(zip, (uint16_t)s.method); put16(zip, 0); put16(zip, 0);
        put32(zip, c.crc); put32(zip, c.zsize);
        put32(zip, (uint32_t)s.data.size());
        put16(zip, (uint16_t)s.name.size()); put16(zip, 0);
        putstr(zip, s.name);
        zip.insert(zip.end(), payload.begin(), payload.end());
        centrals.push_back(c);
    }
    uint32_t cd_at = (uint32_t)zip.size();
    for (auto &c : centrals) {
        put32(zip, 0x02014b50); put16(zip, 20); put16(zip, 20); put16(zip, 0);
        put16(zip, (uint16_t)c.spec.method); put16(zip, 0); put16(zip, 0);
        put32(zip, c.crc); put32(zip, c.zsize);
        put32(zip, (uint32_t)c.spec.data.size());
        put16(zip, (uint16_t)c.spec.name.size());
        put16(zip, 0); put16(zip, 0); put16(zip, 0); put16(zip, 0);
        put32(zip, 0); put32(zip, c.offset);
        putstr(zip, c.spec.name);
    }
    uint32_t cd_size = (uint32_t)zip.size() - cd_at;
    put32(zip, 0x06054b50); put16(zip, 0); put16(zip, 0);
    put16(zip, (uint16_t)centrals.size()); put16(zip, (uint16_t)centrals.size());
    put32(zip, cd_size); put32(zip, cd_at); put16(zip, 0);
    return zip;
}

/* HashFS v1 fixture per docs/FORMATS.md layout. */
static std::vector<uint8_t> make_hashfs1() {
    struct E { std::string path; std::string data; bool dir; bool comp; };
    std::string city_sii = "SiiNunit\n{\ncity_data : city.milano {\n name: \"Milano\"\n}\n}\n";
    std::vector<E> specs = {
        {"", "*def\nmanifest.sii\n", true, false},
        {"def", "city.sii\n", true, false},
        {"def/city.sii", city_sii, false, true},
        {"manifest.sii", "SiiNunit\n{\nmod_package : .package {\n display_name: \"Fixture\"\n}\n}\n", false, false},
        {"orphan.bin", "orphan-data", false, false}, /* never listed */
    };
    std::vector<uint8_t> file(24, 0); /* header placeholder */
    struct Rec { uint64_t hash, offset; uint32_t flags, crc, size, zsize; };
    std::vector<Rec> recs;
    for (auto &s : specs) {
        std::vector<uint8_t> payload;
        if (s.comp) {
#ifdef HT_HAS_ZLIB
            payload = zlib_stream(s.data);
#else
            payload.assign(s.data.begin(), s.data.end());
#endif
        } else payload.assign(s.data.begin(), s.data.end());
        Rec r;
        /* Orphan path is hashed from a name no listing reveals. */
        std::string hash_path = s.path == "orphan.bin" ? "secret/orphan.bin" : s.path;
        r.hash = ht_cityhash64(hash_path.data(), hash_path.size());
        r.offset = file.size();
        r.flags = (s.dir ? 1u : 0u) | (s.comp ? 2u : 0u);
        r.crc = ht_crc32(s.data.data(), s.data.size());
        r.size = (uint32_t)s.data.size();
        r.zsize = (uint32_t)payload.size();
        file.insert(file.end(), payload.begin(), payload.end());
        recs.push_back(r);
    }
    uint32_t table_at = (uint32_t)file.size();
    for (auto &r : recs) {
        put64(file, r.hash); put64(file, r.offset); put32(file, r.flags);
        put32(file, r.crc); put32(file, r.size); put32(file, r.zsize);
    }
    std::memcpy(file.data(), "SCS#", 4);
    file[4] = 1; file[5] = 0; /* version 1 */
    std::memcpy(file.data() + 8, "CITY", 4);
    uint32_t count = (uint32_t)recs.size();
    for (int i = 0; i < 4; i++) file[12 + i] = (uint8_t)(count >> (8 * i));
    for (int i = 0; i < 4; i++) file[16 + i] = (uint8_t)(table_at >> (8 * i));
    return file;
}

static std::vector<uint8_t> make_dds_bc1() {
    std::vector<uint8_t> d;
    putstr(d, "DDS ");
    put32(d, 124); put32(d, 0x1007); put32(d, 4); put32(d, 4);
    put32(d, 8); put32(d, 0); put32(d, 1); /* pitch, depth, mips */
    for (int i = 0; i < 11; i++) put32(d, 0);
    put32(d, 32); put32(d, 0x4); putstr(d, "DXT1"); /* pf size/flags/fourcc */
    put32(d, 0); put32(d, 0); put32(d, 0); put32(d, 0); put32(d, 0);
    put32(d, 0x1000); put32(d, 0); put32(d, 0); put32(d, 0); put32(d, 0);
    /* BC1 block: c0 pure red, c1 black, all indices 0 */
    put16(d, 0xF800); put16(d, 0x0000); put32(d, 0);
    return d;
}
static std::vector<uint8_t> make_dds_dx10_bc3() {
    std::vector<uint8_t> d;
    putstr(d, "DDS ");
    put32(d, 124); put32(d, 0x1007); put32(d, 8); put32(d, 8);
    put32(d, 64); put32(d, 0); put32(d, 2);
    for (int i = 0; i < 11; i++) put32(d, 0);
    put32(d, 32); put32(d, 0x4); putstr(d, "DX10");
    put32(d, 0); put32(d, 0); put32(d, 0); put32(d, 0); put32(d, 0);
    put32(d, 0x401008); put32(d, 0); put32(d, 0); put32(d, 0); put32(d, 0);
    put32(d, 77); put32(d, 3); put32(d, 0); put32(d, 1); put32(d, 0); /* DX10 */
    /* mip0 8x8 BC3: 4 blocks; alpha 255..0, color green */
    for (int b = 0; b < 4; b++) {
        d.push_back(255); d.push_back(0);
        for (int i = 0; i < 6; i++) d.push_back(0);
        put16(d, 0x07E0); put16(d, 0x0000); put32(d, 0);
    }
    /* mip1 4x4 BC3: 1 block */
    d.push_back(255); d.push_back(0);
    for (int i = 0; i < 6; i++) d.push_back(0);
    put16(d, 0x07E0); put16(d, 0x0000); put32(d, 0);
    return d;
}
static std::vector<uint8_t> make_sector(bool unknown_item = false,
                                        uint32_t version = 1) {
    std::vector<uint8_t> s;
    put32(s, version); put32(s, 0); put64(s, 0);
    put32(s, 4); /* items: road, prefab, model, city */
    auto item_head = [&](uint32_t type, uint64_t uid) {
        put32(s, type); put64(s, uid);
        for (int i = 0; i < 57; i++) s.push_back(0);
    };
    item_head(unknown_item ? 0x7F : 0x03, 100);
    put64(s, 0xABC); put64(s, 1); put64(s, 2); put32(s, 0); putf(s, 120);
    item_head(0x04, 101);
    put64(s, 0x123); put64(s, 2); putf(s, 50); putf(s, 0); putf(s, 25);
    putf(s, 1.5f); put32(s, 0);
    item_head(0x05, 102);
    put64(s, 0x456); putf(s, 10); putf(s, 0); putf(s, 10); putf(s, 0);
    putf(s, 1); put32(s, 0);
    item_head(0x0C, 103);
    put64(s, 0xDEF); putf(s, 80); putf(s, 0); putf(s, 60); put32(s, 5000);
    putf(s, 12);
    put32(s, 2); /* nodes */
    put64(s, 1); putf(s, 0); putf(s, 0); putf(s, 0); put32(s, 0);
    put64(s, 100); put64(s, 0);
    put64(s, 2); putf(s, 100); putf(s, 0); putf(s, 50); put32(s, 0);
    put64(s, 0); put64(s, 100);
    return s;
}

struct IncludeMap { const char *path; const char *text; };
static int include_from_map(void *ctx, const char *path, char **out,
                            size_t *out_len) {
    auto *map = (IncludeMap *)ctx;
    for (int i = 0; map[i].path; i++) {
        if (std::strcmp(map[i].path, path) == 0) {
            *out_len = std::strlen(map[i].text);
            *out = (char *)std::malloc(*out_len + 1);
            std::memcpy(*out, map[i].text, *out_len + 1);
            return HT_OK;
        }
    }
    return HT_ERR_NOT_FOUND;
}

int main() {
    fs::path tmp = fs::temp_directory_path() / "htool-core-tests";
    fs::remove_all(tmp);
    fs::create_directories(tmp);

    /* ---- primitives ---- */
    CHECK("cityhash64 empty vector",
          ht_cityhash64("", 0) == 0x9ae16a3b2f90404fULL);
    CHECK("cityhash64 long input stable",
          ht_cityhash64(std::string(200, 'a').data(), 200) ==
              ht_cityhash64(std::string(200, 'a').data(), 200));
    CHECK("crc32 vector", ht_crc32("123456789", 9) == 0xCBF43926u);

    /* ---- SII ---- */
    const char *sii =
        "# commento\nSiiNunit\n{\n"
        "city_data : city.milano {\n"
        " name: \"Milano \\\"Nord\\\"\"\n country: country.italy\n"
        " population: 1400000\n map_x: -12.5e2\n capital: true\n"
        " pos: (1, 2.5, -3)\n links[]: city.roma\n links[]: city.torino\n"
        " scores[2]: 9\n scores[0]: 7\n // altro commento\n}\n"
        "country_data : country.italy { name: \"Italia\" }\n}\n";
    ht_sii_doc *doc = ht_sii_parse(sii, std::strlen(sii), "city.sii",
                                   nullptr, nullptr);
    CHECK("sii parse units", doc && ht_sii_unit_count(doc) == 2);
    CHECK("sii string escape", doc && ht_sii_get(doc, 0, "name") &&
          std::strstr(ht_sii_get(doc, 0, "name"), "Nord") != nullptr);
    CHECK("sii token/bool/tuple", doc &&
          std::strcmp(ht_sii_get(doc, 0, "country"), "country.italy") == 0 &&
          std::strcmp(ht_sii_get(doc, 0, "capital"), "true") == 0 &&
          std::strstr(ht_sii_get(doc, 0, "pos"), "2.5") != nullptr);
    bool array_ok = false, indexed_ok = false;
    if (doc) {
        for (int a = 0; a < ht_sii_attr_count(doc, 0); a++) {
            if (std::strcmp(ht_sii_attr_name(doc, 0, a), "links") == 0)
                array_ok = ht_sii_attr_elem_count(doc, 0, a) == 2;
            if (std::strcmp(ht_sii_attr_name(doc, 0, a), "scores") == 0) {
                const char *t0 = nullptr, *t2 = nullptr;
                ht_sii_attr_value(doc, 0, a, 0, &t0, nullptr);
                ht_sii_attr_value(doc, 0, a, 2, &t2, nullptr);
                indexed_ok = t0 && t2 && std::strcmp(t0, "7") == 0 &&
                             std::strcmp(t2, "9") == 0;
            }
        }
    }
    CHECK("sii array [] append", array_ok);
    CHECK("sii array [i] indexed", indexed_ok);
    if (doc) ht_sii_free(doc);

    IncludeMap inc[] = {
        {"def/extra.sii",
         "SiiNunit\n{\nmodel_data : model.test { model: \"/vehicle/test.pmd\" }\n}\n"},
        {nullptr, nullptr}};
    const char *with_inc =
        "SiiNunit\n{\n@include \"def/extra.sii\"\n"
        "city_data : city.roma { name: \"Roma\" }\n}\n";
    doc = ht_sii_parse(with_inc, std::strlen(with_inc), "main.sii",
                       include_from_map, inc);
    CHECK("sii @include", doc && ht_sii_unit_count(doc) == 2 &&
          ht_sii_find_unit(doc, "model.test") == 0);
    if (doc) ht_sii_free(doc);
    IncludeMap cycle[] = {
        {"a.sii", "SiiNunit\n{\n@include \"b.sii\"\n}\n"},
        {"b.sii", "SiiNunit\n{\n@include \"a.sii\"\n}\n"},
        {nullptr, nullptr}};
    const char *cycle_main = "SiiNunit\n{\n@include \"a.sii\"\n}\n";
    /* a.sii is visited, b.sii includes a.sii again -> cycle error. Note the
     * top-level include of a.sii marks it visited before parsing it. */
    doc = ht_sii_parse(cycle_main, std::strlen(cycle_main), "main.sii",
                       include_from_map, cycle);
    CHECK("sii @include cycle refused", doc == nullptr &&
          std::strstr(ht_last_error(), "cycle") != nullptr);
    CHECK("sii binary refused",
          ht_sii_parse("ScsCxxxx", 8, "x.sii", nullptr, nullptr) == nullptr &&
          ht_last_error_code() == HT_ERR_UNSUPPORTED);
    CHECK("sii truncated refused",
          ht_sii_parse("SiiNunit\n{\ncity_data : city.x {\n name: \"abc",
                       44, "x.sii", nullptr, nullptr) == nullptr);

    /* ---- MAT / TOBJ ---- */
    const char *mat =
        "material : \"eut2.dif.spec\" {\n"
        " texture[0] : \"/material/test/base.tobj\"\n"
        " texture_name[0] : \"texture_base\"\n"
        " texture[1] : \"/material/test/norm.tobj\"\n"
        " diffuse : { 1, 1, 1 }\n}\n";
    doc = ht_sii_parse(mat, std::strlen(mat), "test.mat", nullptr, nullptr);
    CHECK("mat parse", doc && ht_mat_effect(doc) &&
          std::strcmp(ht_mat_effect(doc), "eut2.dif.spec") == 0 &&
          ht_mat_texture_count(doc) == 2 &&
          std::strstr(ht_mat_texture_path(doc, 1), "norm.tobj") != nullptr);
    if (doc) ht_sii_free(doc);

    const char *tobj = "map 2d\n\t/material/test/base.dds\naddr repeat repeat\n";
    ht_tobj_info ti;
    CHECK("tobj text", ht_tobj_parse((const uint8_t *)tobj, std::strlen(tobj),
                                     &ti) == HT_OK &&
          ti.confidence == 2 && std::strcmp(ti.map_type, "2d") == 0 &&
          std::strstr(ti.texture_path, "base.dds") != nullptr);
    std::vector<uint8_t> tobj_bin = {0x01, 0, 0, 0, 0x20, 0, 0, 0};
    putstr(tobj_bin, "/material/test/binary.dds");
    tobj_bin.push_back(0);
    CHECK("tobj binary heuristic declared",
          ht_tobj_parse(tobj_bin.data(), tobj_bin.size(), &ti) == HT_OK &&
          ti.is_binary && ti.confidence == 1 &&
          std::strstr(ti.texture_path, "binary.dds") != nullptr);

    /* ---- DDS ---- */
    auto dds = make_dds_bc1();
    ht_dds_info di;
    CHECK("dds bc1 header", ht_dds_parse(dds.data(), dds.size(), &di) == HT_OK &&
          di.format == HT_DDS_BC1 && di.width == 4 && di.data_size == 8);
    ht_buffer rgba{nullptr, 0};
    uint32_t w = 0, h = 0;
    CHECK("dds bc1 decode red",
          ht_dds_decode_rgba(dds.data(), dds.size(), 0, &rgba, &w, &h) ==
                  HT_OK &&
              w == 4 && h == 4 && rgba.data[0] == 255 && rgba.data[1] == 0 &&
              rgba.data[3] == 255);
    ht_buffer_free(&rgba);
    auto dx10 = make_dds_dx10_bc3();
    CHECK("dds dx10 bc3 header+mips",
          ht_dds_parse(dx10.data(), dx10.size(), &di) == HT_OK && di.is_dx10 &&
              di.format == HT_DDS_BC3 && di.mip_count == 2 &&
              di.data_size == 64 + 16);
    CHECK("dds bc3 decode green",
          ht_dds_decode_rgba(dx10.data(), dx10.size(), 0, &rgba, &w, &h) ==
                  HT_OK &&
              rgba.data[1] == 255 && rgba.data[3] == 255);
    ht_buffer_free(&rgba);
    CHECK("dds truncated refused",
          ht_dds_decode_rgba(dx10.data(), dx10.size() - 20, 0, &rgba, &w, &h) !=
              HT_OK);
    std::vector<uint8_t> bad_dds = dds;
    bad_dds[4] = 99; /* header size */
    CHECK("dds bad header size refused",
          ht_dds_parse(bad_dds.data(), bad_dds.size(), &di) != HT_OK);

    /* ---- ZIP .scs ---- */
    std::string manifest =
        "SiiNunit\n{\nmod_package : .package {\n display_name: \"Fixture Mod\"\n}\n}\n";
    auto zip = make_zip({
        {"manifest.sii", manifest, 0},
        {"def/city.sii", std::string(5000, 'x'), 8},
        {"material/test.mat", mat, 0},
    });
    ht_archive *arc = ht_archive_open_memory(zip.data(), zip.size(), "mod.scs");
    CHECK("zip open", arc && std::strcmp(ht_archive_kind(arc), "zip") == 0 &&
          ht_archive_entry_count(arc) == 3);
    ht_buffer buf{nullptr, 0};
    CHECK("zip store read", arc &&
          ht_archive_read_path(arc, "manifest.sii", &buf) == HT_OK &&
          buf.len == manifest.size());
    ht_buffer_free(&buf);
    if (ht_has_zlib()) {
        CHECK("zip deflate read", arc &&
              ht_archive_read_path(arc, "def/city.sii", &buf) == HT_OK &&
              buf.len == 5000 && buf.data[4999] == 'x');
        ht_buffer_free(&buf);
    } else {
        std::printf("SKIP zip deflate (no zlib)\n");
    }
    if (arc) ht_archive_close(arc);
    auto slip = make_zip({{"../evil.txt", "x", 0}});
    CHECK("zip-slip rejected",
          ht_archive_open_memory(slip.data(), slip.size(), "evil.scs") ==
              nullptr);
    auto corrupt = zip;
    corrupt[40] ^= 0xFF; /* inside first entry payload -> CRC mismatch */
    arc = ht_archive_open_memory(corrupt.data(), corrupt.size(), "bad.scs");
    CHECK("zip crc mismatch refused", arc &&
          ht_archive_read_path(arc, "manifest.sii", &buf) != HT_OK);
    if (arc) ht_archive_close(arc);

    /* ---- HashFS v1 / v2 ---- */
    auto hashfs = make_hashfs1();
    arc = ht_archive_open_memory(hashfs.data(), hashfs.size(), "base.scs");
    CHECK("hashfs1 open", arc &&
          std::strcmp(ht_archive_kind(arc), "hashfs1") == 0 &&
          ht_archive_entry_count(arc) == 5);
    int orphans = 0;
    if (arc) {
        for (int i = 0; i < ht_archive_entry_count(arc); i++) {
            ht_entry_info e;
            ht_archive_entry(arc, i, &e);
            if (!e.path_known) orphans++;
        }
    }
    CHECK("hashfs1 paths recovered, 1 orphan", arc && orphans == 1 &&
          ht_archive_find(arc, "def/city.sii") >= 0 &&
          ht_archive_find(arc, "manifest.sii") >= 0);
    if (ht_has_zlib()) {
        CHECK("hashfs1 compressed read", arc &&
              ht_archive_read_path(arc, "def/city.sii", &buf) == HT_OK &&
              std::strstr((const char *)buf.data, "city.milano") != nullptr);
        ht_buffer_free(&buf);
    }
    if (arc) ht_archive_close(arc);
    std::vector<uint8_t> hashfs2 = {'S', 'C', 'S', '#', 2, 0, 0, 0,
                                    'C', 'I', 'T', 'Y', 0, 0, 0, 0};
    CHECK("hashfs2 detected/refused",
          ht_archive_open_memory(hashfs2.data(), hashfs2.size(), "dlc.scs") ==
                  nullptr &&
              ht_last_error_code() == HT_ERR_UNSUPPORTED);

    /* ---- map sector ---- */
    auto sector = make_sector();
    ht_map_sector *sec =
        ht_map_sector_parse(sector.data(), sector.size(), "sec+0001+0002.base");
    CHECK("sector parse", sec && ht_map_sector_item_count(sec) == 4 &&
          ht_map_sector_node_count(sec) == 2 &&
          ht_map_sector_count_type(sec, HT_MAP_ITEM_ROAD) == 1 &&
          ht_map_sector_count_type(sec, HT_MAP_ITEM_CITY) == 1);
    ht_map_item item;
    CHECK("sector city token opaque hex value", sec &&
          ht_map_sector_item(sec, 3, &item) == HT_OK && item.token == 0xDEF &&
          item.x == 80.0f);
    if (sec) ht_map_sector_free(sec);
    auto unknown = make_sector(true);
    CHECK("sector unknown item precise offset",
          ht_map_sector_parse(unknown.data(), unknown.size(), "x.base") ==
                  nullptr &&
              std::strstr(ht_last_error(), "offset 20") != nullptr);
    auto badver = make_sector(false, 99);
    CHECK("sector unknown version refused",
          ht_map_sector_parse(badver.data(), badver.size(), "x.base") ==
                  nullptr &&
              ht_last_error_code() == HT_ERR_UNSUPPORTED);
    CHECK("sector truncated refused",
          ht_map_sector_parse(sector.data(), sector.size() - 10, "x.base") ==
              nullptr);

    /* ---- PMD / PMG / PPD diagnostics ---- */
    std::vector<uint8_t> pmd;
    put32(pmd, 4); put32(pmd, 0);
    putstr(pmd, "/vehicle/truck/test/material.mat");
    pmd.push_back(0);
    ht_model_diag diag;
    CHECK("pmd v4 diag + mat heuristic",
          ht_model_diagnose(pmd.data(), pmd.size(), "test.pmd", &diag) ==
                  HT_OK &&
              diag.version == 4 && diag.mat_ref_count == 1);
    for (uint32_t magic : {0x506d6713u, 0x506d6714u, 0x506d6715u}) {
        std::vector<uint8_t> pmg;
        put32(pmg, magic); put32(pmg, 0); put32(pmg, 0);
        CHECK("pmg magic diag", ht_model_diagnose(pmg.data(), pmg.size(),
                                                  "test.pmg", &diag) == HT_OK &&
              diag.format == HT_FMT_PMG);
    }
    for (uint32_t v : {21u, 24u}) {
        std::vector<uint8_t> ppd;
        put32(ppd, v); putstr(ppd, "/def/world/prefab.test.sii");
        ppd.push_back(0);
        CHECK("ppd v21-24 diag",
              ht_model_diagnose(ppd.data(), ppd.size(), "test.ppd", &diag) ==
                      HT_OK &&
                  diag.version == v);
    }
    std::vector<uint8_t> ppd25;
    put32(ppd25, 25);
    CHECK("ppd v25 refused",
          ht_model_diagnose(ppd25.data(), ppd25.size(), "test.ppd", &diag) !=
              HT_OK);

    /* ---- VFS overlay + def index ---- */
    fs::path game = tmp / "game";
    write_text(game / "def/city.sii",
               "SiiNunit\n{\ncity_data : city.milano {\n name: \"Milano\"\n"
               " country: country.italy\n}\n}\n");
    write_text(game / "def/city.mymod.sii",
               "SiiNunit\n{\ncity_data : city.roma {\n name: \"Roma\"\n}\n}\n");
    write_text(game / "def/country.sii",
               "SiiNunit\n{\ncountry_data : country.italy {\n name: \"Italia\"\n}\n}\n");
    write_text(game / "def/world/model.sii",
               "SiiNunit\n{\nmodel_data : model.test {\n"
               " model: \"/vehicle/test.pmd\"\n}\n"
               "prefab_data : prefab.test {\n prefab: \"/prefab/test.ppd\"\n}\n"
               "road_look : look.test {\n name: \"look\"\n}\n}\n");
    write_text(game / "version.txt", "base");
    for (int i = 0; i < 80; i++)
        write_text(game / ("material/f" + std::to_string(i) + ".mat"), mat);
    fs::path overlay = tmp / "overlay";
    write_text(overlay / "version.txt", "overlay-wins");
    write_file(tmp / "mod.scs", zip);

    ht_vfs *vfs = ht_vfs_create();
    CHECK("vfs add folder (thread pool)",
          ht_vfs_add_folder(vfs, game.string().c_str(), 4) == HT_OK &&
              ht_vfs_entry_count(vfs) >= 84);
    CHECK("vfs overlay folder wins",
          ht_vfs_add_folder(vfs, overlay.string().c_str(), 1) == HT_OK &&
              ht_vfs_read(vfs, "version.txt", &buf) == HT_OK &&
              std::string((const char *)buf.data, buf.len) == "overlay-wins");
    ht_buffer_free(&buf);
    uint64_t hits = 0, misses = 0, cbytes = 0;
    ht_vfs_read(vfs, "version.txt", &buf);
    ht_buffer_free(&buf);
    ht_vfs_cache_stats(vfs, &hits, &misses, &cbytes);
    CHECK("vfs cache hit", hits >= 1 && cbytes > 0);
    int def_errors = -1;
    ht_def_index *idx = ht_def_index_build(vfs, &def_errors);
    CHECK("def index multi-file", idx && def_errors == 0 &&
          ht_def_index_count_class(idx, "city_data") == 2 &&
          ht_def_index_count_class(idx, "country_data") == 1 &&
          ht_def_index_count_class(idx, "model_data") == 1 &&
          ht_def_index_count_class(idx, "prefab_data") == 1 &&
          ht_def_index_count_class(idx, "road_look") == 1);
    /* cache invalidation: overlay replacing a cached file must win */
    write_text(overlay / "version.txt", "overlay-v2");
    CHECK("vfs cache invalidated by overlay",
          ht_vfs_add_folder(vfs, overlay.string().c_str(), 1) == HT_OK &&
              ht_vfs_read(vfs, "version.txt", &buf) == HT_OK &&
              std::string((const char *)buf.data, buf.len) == "overlay-v2");
    ht_buffer_free(&buf);
    CHECK("vfs add archive overlay",
          ht_vfs_add_archive(vfs, (tmp / "mod.scs").string().c_str()) == HT_OK &&
              ht_vfs_exists(vfs, "manifest.sii"));
    if (idx) ht_def_index_free(idx);
    ht_vfs_free(vfs);

    /* ---- inspect report + fuzz-lite (no crashes on truncations) ---- */
    char report[8192];
    size_t n = ht_inspect_bytes(dds.data(), dds.size(), "base.dds", report,
                                sizeof(report));
    CHECK("inspect dds report", n > 0 &&
          std::strstr(report, "BC1") != nullptr &&
          std::strstr(report, "hex") != nullptr);
    std::vector<std::vector<uint8_t>> fixtures = {zip, hashfs, sector, dds,
                                                  dx10, pmd, tobj_bin};
    const char *names[] = {"a.scs", "b.scs", "c.base", "d.dds",
                           "e.dds", "f.pmd", "g.tobj"};
    bool fuzz_ok = true;
    uint32_t rng = 12345;
    for (size_t f = 0; f < fixtures.size(); f++) {
        for (size_t cut = 0; cut < fixtures[f].size(); cut += 7) {
            ht_format_info fi;
            ht_detect_format(fixtures[f].data(), cut, names[f], &fi);
            ht_inspect_bytes(fixtures[f].data(), cut, names[f], report,
                             sizeof(report));
            ht_archive *a =
                ht_archive_open_memory(fixtures[f].data(), cut, names[f]);
            if (a) ht_archive_close(a);
            ht_map_sector *s =
                ht_map_sector_parse(fixtures[f].data(), cut, names[f]);
            if (s) ht_map_sector_free(s);
        }
        /* deterministic random mutations */
        for (int i = 0; i < 200; i++) {
            auto mutated = fixtures[f];
            for (int k = 0; k < 8 && !mutated.empty(); k++) {
                rng = rng * 1664525u + 1013904223u;
                mutated[rng % mutated.size()] = (uint8_t)(rng >> 16);
            }
            ht_inspect_bytes(mutated.data(), mutated.size(), names[f], report,
                             sizeof(report));
            ht_archive *a =
                ht_archive_open_memory(mutated.data(), mutated.size(), names[f]);
            if (a) {
                ht_buffer b{nullptr, 0};
                if (ht_archive_entry_count(a) > 0)
                    ht_archive_read(a, 0, &b);
                ht_buffer_free(&b);
                ht_archive_close(a);
            }
        }
    }
    CHECK("fuzz-lite truncations/mutations no crash", fuzz_ok);

    std::printf("core tests: %d checks, %d failures\n", g_checks, g_fails);
    return g_fails ? 1 : 0;
}
