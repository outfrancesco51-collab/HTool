/* Internal shared helpers for htool_core implementation units. */
#pragma once
#include "htool_core.h"
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace ht {

/* Safety limits (declared in docs/FORMATS.md). */
constexpr size_t kMaxFileBytes = 2ull * 1024 * 1024 * 1024;   /* 2 GiB */
constexpr size_t kMaxEntryBytes = 512ull * 1024 * 1024;       /* per entry */
constexpr size_t kMaxEntries = 200000;
constexpr size_t kMaxTextBytes = 64ull * 1024 * 1024;         /* SII/MAT */
constexpr size_t kMaxUnits = 100000;
constexpr size_t kMaxAttrsPerUnit = 100000;
constexpr int kMaxIncludeDepth = 16;
constexpr uint64_t kMaxRatio = 1000; /* decompression-bomb guard */

int set_error(int code, const std::string &msg);
std::string fmt(const char *pattern, ...);
bool ends_with_ci(const std::string &s, const char *suffix);
std::string lower(std::string s);
std::string normalize_path(const std::string &p); /* \ -> /, strip ./ */
/* Reject absolute paths, drive letters and .. components (zip-slip). */
bool path_is_safe(const std::string &p);
std::vector<uint8_t> read_whole_file(const char *path, int &status);
int inflate_data(const uint8_t *in, size_t in_len, size_t expected,
                 std::vector<uint8_t> &out, bool raw_deflate);
int inflate_any(const uint8_t *in, size_t in_len, size_t expected,
                std::vector<uint8_t> &out); /* zlib stream, then raw */

/* Bounds-checked little-endian reader: every read validates the range and
 * records file/offset/expected/actual in the error message. */
struct Reader {
    const uint8_t *data;
    size_t len;
    size_t pos = 0;
    std::string name;
    bool ok = true;
    Reader(const uint8_t *d, size_t n, std::string nm)
        : data(d), len(n), name(std::move(nm)) {}
    bool need(size_t n, const char *what) {
        if (pos > len || n > len - pos) {
            set_error(HT_ERR_FORMAT,
                      fmt("%s: truncated %s at offset %zu (expected %zu bytes, "
                          "actual %zu remaining)",
                          name.c_str(), what, pos, n,
                          pos <= len ? len - pos : (size_t)0));
            ok = false;
            return false;
        }
        return true;
    }
    bool bytes(void *dst, size_t n, const char *what) {
        if (!need(n, what)) return false;
        std::memcpy(dst, data + pos, n);
        pos += n;
        return true;
    }
    bool skip(size_t n, const char *what) {
        if (!need(n, what)) return false;
        pos += n;
        return true;
    }
    bool u8(uint8_t &v, const char *w = "u8") { return bytes(&v, 1, w); }
    bool u16(uint16_t &v, const char *w = "u16") {
        uint8_t b[2];
        if (!bytes(b, 2, w)) return false;
        v = (uint16_t)(b[0] | (b[1] << 8));
        return true;
    }
    bool u32(uint32_t &v, const char *w = "u32") {
        uint8_t b[4];
        if (!bytes(b, 4, w)) return false;
        v = (uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) |
            ((uint32_t)b[3] << 24);
        return true;
    }
    bool u64(uint64_t &v, const char *w = "u64") {
        uint8_t b[8];
        if (!bytes(b, 8, w)) return false;
        v = 0;
        for (int i = 7; i >= 0; i--) v = (v << 8) | b[i];
        return true;
    }
    bool f32(float &v, const char *w = "f32") {
        uint32_t bits;
        if (!u32(bits, w)) return false;
        std::memcpy(&v, &bits, 4);
        return true;
    }
    /* Random-access peeks (bounds checked, do not move pos). */
    bool peek_u32(size_t at, uint32_t &v) const {
        if (at > len || len - at < 4) return false;
        const uint8_t *b = data + at;
        v = (uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) |
            ((uint32_t)b[3] << 24);
        return true;
    }
};

inline uint16_t rd16(const uint8_t *b) { return (uint16_t)(b[0] | (b[1] << 8)); }
inline uint32_t rd32(const uint8_t *b) {
    return (uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) |
           ((uint32_t)b[3] << 24);
}
inline uint64_t rd64(const uint8_t *b) {
    uint64_t v = 0;
    for (int i = 7; i >= 0; i--) v = (v << 8) | b[i];
    return v;
}

/* SII document model shared between translation units. */
struct SiiValue {
    int kind = HT_VAL_TOKEN;
    std::string text;
    double number = 0;
};
struct SiiAttr {
    std::string name;
    std::vector<SiiValue> elems; /* 1 = scalar, >1 = array */
    bool is_array = false;
};
struct SiiUnit {
    std::string klass;
    std::string name;
    std::vector<SiiAttr> attrs;
};

} // namespace ht

struct ht_sii_doc {
    std::vector<ht::SiiUnit> units;
};
