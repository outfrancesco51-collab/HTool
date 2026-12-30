/* HTool core: common helpers, CityHash64, CRC32, SII/MAT text parser,
 * TOBJ, DDS. Original implementation from public format documentation
 * (see docs/FORMATS.md for sources). */
#include "internal.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <set>

#ifdef HT_HAS_ZLIB
#include <zlib.h>
#endif

namespace {
thread_local std::string g_error;
thread_local int g_error_code = HT_OK;
} // namespace

namespace ht {
int set_error(int code, const std::string &msg) {
    g_error = msg;
    g_error_code = code;
    return code;
}
std::string fmt(const char *pattern, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, pattern);
    std::vsnprintf(buf, sizeof(buf), pattern, ap);
    va_end(ap);
    return buf;
}
bool ends_with_ci(const std::string &s, const char *suffix) {
    size_t n = std::strlen(suffix);
    if (s.size() < n) return false;
    for (size_t i = 0; i < n; i++)
        if (std::tolower((unsigned char)s[s.size() - n + i]) !=
            std::tolower((unsigned char)suffix[i]))
            return false;
    return true;
}
std::string lower(std::string s) {
    for (auto &c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}
std::string normalize_path(const std::string &p) {
    std::string out;
    out.reserve(p.size());
    for (char c : p) out += (c == '\\' ? '/' : c);
    while (out.rfind("./", 0) == 0) out.erase(0, 2);
    while (out.size() > 1 && out.back() == '/') out.pop_back();
    return out;
}
bool path_is_safe(const std::string &p) {
    if (p.empty()) return false;
    if (p[0] == '/' || p[0] == '\\') return false;
    if (p.size() > 1 && p[1] == ':' &&
        std::isalpha((unsigned char)p[0]))
        return false; /* drive letter */
    size_t i = 0;
    while (i < p.size()) {
        size_t j = p.find_first_of("/\\", i);
        if (j == std::string::npos) j = p.size();
        std::string comp = p.substr(i, j - i);
        if (comp == "..") return false;
        i = j + 1;
    }
    return true;
}
std::vector<uint8_t> read_whole_file(const char *path, int &status) {
    status = HT_OK;
    std::FILE *f = std::fopen(path, "rb");
    if (!f) {
        status = set_error(HT_ERR_IO, fmt("cannot open '%s'", path));
        return {};
    }
    std::fseek(f, 0, SEEK_END);
    long size = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    if (size < 0 || (size_t)size > kMaxFileBytes) {
        std::fclose(f);
        status = set_error(HT_ERR_LIMIT,
                           fmt("%s: file size %ld outside limit %zu", path,
                               size, kMaxFileBytes));
        return {};
    }
    std::vector<uint8_t> buf((size_t)size);
    size_t rd = size ? std::fread(buf.data(), 1, (size_t)size, f) : 0;
    std::fclose(f);
    if (rd != (size_t)size) {
        status = set_error(HT_ERR_IO, fmt("%s: short read (%zu of %ld)", path,
                                          rd, size));
        return {};
    }
    return buf;
}
int inflate_data(const uint8_t *in, size_t in_len, size_t expected,
                 std::vector<uint8_t> &out, bool raw_deflate) {
    if (expected > kMaxEntryBytes)
        return set_error(HT_ERR_LIMIT, fmt("inflated size %zu over limit %zu",
                                           expected, kMaxEntryBytes));
    if (in_len > 0 && expected / (in_len ? in_len : 1) > kMaxRatio &&
        expected > 1024 * 1024)
        return set_error(HT_ERR_LIMIT,
                         fmt("decompression ratio guard: %zu -> %zu bytes",
                             in_len, expected));
#ifndef HT_HAS_ZLIB
    (void)in; (void)raw_deflate; (void)out;
    return set_error(HT_ERR_UNSUPPORTED,
                     "DEFLATE entry but HTool was built without zlib "
                     "(declared fallback: STORE entries still work)");
#else
    out.assign(expected, 0);
    z_stream zs{};
    zs.next_in = const_cast<Bytef *>(in);
    zs.avail_in = (uInt)in_len;
    zs.next_out = out.data();
    zs.avail_out = (uInt)expected;
    int rc = inflateInit2(&zs, raw_deflate ? -15 : 15);
    if (rc != Z_OK) return set_error(HT_ERR_FORMAT, "zlib inflateInit failed");
    rc = inflate(&zs, Z_FINISH);
    size_t produced = zs.total_out;
    inflateEnd(&zs);
    if ((rc != Z_STREAM_END && rc != Z_OK && rc != Z_BUF_ERROR) ||
        produced != expected) {
        out.clear();
        return set_error(HT_ERR_FORMAT,
                         fmt("inflate failed: rc=%d produced %zu of %zu bytes",
                             rc, produced, expected));
    }
    return HT_OK;
#endif
}
int inflate_any(const uint8_t *in, size_t in_len, size_t expected,
                std::vector<uint8_t> &out) {
    int rc = inflate_data(in, in_len, expected, out, false);
    if (rc == HT_OK) return rc;
    return inflate_data(in, in_len, expected, out, true);
}
} // namespace ht

extern "C" {

const char *ht_version(void) { return "htool_core 1.1.0 (fase 1)"; }
int ht_has_zlib(void) {
#ifdef HT_HAS_ZLIB
    return 1;
#else
    return 0;
#endif
}
const char *ht_last_error(void) { return g_error.c_str(); }
int ht_last_error_code(void) { return g_error_code; }
void ht_clear_error(void) { g_error.clear(); g_error_code = HT_OK; }
void ht_buffer_free(ht_buffer *buf) {
    if (!buf) return;
    std::free(buf->data);
    buf->data = nullptr;
    buf->len = 0;
}

/* ---- CityHash64: original implementation of the public algorithm
 * (Google CityHash, MIT; constants and mixing as published). ---- */
namespace {
constexpr uint64_t k0 = 0xc3a5c85c97cb3127ULL;
constexpr uint64_t k1 = 0xb492b66fbe98f273ULL;
constexpr uint64_t k2 = 0x9ae16a3b2f90404fULL;
uint64_t fetch64(const uint8_t *p) { return ht::rd64(p); }
uint32_t fetch32(const uint8_t *p) { return ht::rd32(p); }
uint64_t rotate(uint64_t v, int shift) {
    return shift == 0 ? v : ((v >> shift) | (v << (64 - shift)));
}
uint64_t shift_mix(uint64_t v) { return v ^ (v >> 47); }
uint64_t hash_len16(uint64_t u, uint64_t v, uint64_t mul = k2) {
    uint64_t a = (u ^ v) * mul;
    a ^= (a >> 47);
    uint64_t b = (v ^ a) * mul;
    b ^= (b >> 47);
    b *= mul;
    return b;
}
uint64_t hash_len0to16(const uint8_t *s, size_t len) {
    if (len > 8) {
        uint64_t mul = k2 + len * 2;
        uint64_t a = fetch64(s) + k2;
        uint64_t b = fetch64(s + len - 8);
        uint64_t c = rotate(b, 37) * mul + a;
        uint64_t d = (rotate(a, 25) + b) * mul;
        return hash_len16(c, d, mul);
    }
    if (len >= 4) {
        uint64_t mul = k2 + len * 2;
        uint64_t a = fetch32(s);
        return hash_len16(len + (a << 3), fetch32(s + len - 4), mul);
    }
    if (len > 0) {
        uint8_t a = s[0], b = s[len >> 1], c = s[len - 1];
        uint32_t y = (uint32_t)a + ((uint32_t)b << 8);
        uint32_t z = len + ((uint32_t)c << 2);
        return shift_mix(y * k2 ^ z * k0) * k2;
    }
    return k2;
}
uint64_t hash_len17to32(const uint8_t *s, size_t len) {
    uint64_t mul = k2 + len * 2;
    uint64_t a = fetch64(s) * k1;
    uint64_t b = fetch64(s + 8);
    uint64_t c = fetch64(s + len - 8) * mul;
    uint64_t d = fetch64(s + len - 16) * k2;
    return hash_len16(rotate(a + b, 43) + rotate(c, 30) + d,
                      a + rotate(b + k2, 18) + c, mul);
}
uint64_t hash_len33to64(const uint8_t *s, size_t len) {
    uint64_t mul = k2 + len * 2;
    uint64_t a = fetch64(s) * k2;
    uint64_t b = fetch64(s + 8);
    uint64_t c = fetch64(s + len - 24);
    uint64_t d = fetch64(s + len - 32);
    uint64_t e = fetch64(s + 16) * k2;
    uint64_t f = fetch64(s + 24) * 9;
    uint64_t g = fetch64(s + len - 8);
    uint64_t h = fetch64(s + len - 16) * mul;
    return hash_len16(rotate(a + g, 43) + (rotate(b, 30) + c) * 9,
                      hash_len16(d + h, e + f, mul) + a, mul) ^
           hash_len16(rotate(c + a, 43) + rotate(d, 30) + e,
                      rotate(b + g, 43) + rotate(f, 30) + h, mul);
}
struct Pair64 { uint64_t first, second; };
Pair64 weak_hash_len32_with_seeds(const uint8_t *s, uint64_t a, uint64_t b) {
    a += fetch64(s);
    b = rotate(b + a + fetch64(s + 24), 21);
    uint64_t c = a;
    a += fetch64(s + 8);
    a += fetch64(s + 16);
    b += rotate(a, 44);
    return {a + fetch64(s + 24), b + c};
}
} // namespace

uint64_t ht_cityhash64(const void *data, size_t len) {
    const uint8_t *s = (const uint8_t *)data;
    if (len <= 32) {
        if (len <= 16) return hash_len0to16(s, len);
        return hash_len17to32(s, len);
    }
    if (len <= 64) return hash_len33to64(s, len);
    uint64_t x = fetch64(s + len - 40);
    uint64_t y = fetch64(s + len - 16) + fetch64(s + len - 56);
    uint64_t z = hash_len16(fetch64(s + len - 48) + len,
                            fetch64(s + len - 24), k2);
    Pair64 v = weak_hash_len32_with_seeds(s + len - 64, len, z);
    Pair64 w = weak_hash_len32_with_seeds(s + len - 32, y + k1, x);
    x = x * k1 + fetch64(s);
    size_t done = 0;
    size_t remaining = len - 64;
    do {
        x = rotate(x + y + v.first + fetch64(s + done + 8), 37) * k1;
        y = rotate(y + v.second + fetch64(s + done + 48), 42) * k1;
        x ^= w.second;
        y += v.first + fetch64(s + done + 40);
        z = rotate(z + w.first, 33) * k1;
        v = weak_hash_len32_with_seeds(s + done, v.second * k1, x + w.first);
        w = weak_hash_len32_with_seeds(s + done + 32, z + w.second,
                                       y + fetch64(s + done + 16));
        std::swap(z, x);
        done += 64;
        remaining -= 64;
    } while (remaining >= 64);
    (void)done;
    return hash_len16(hash_len16(v.first, w.first) + shift_mix(y) * k1 + z,
                      hash_len16(v.second, w.second) + x);
}

uint32_t ht_crc32(const void *data, size_t len) {
    static uint32_t table[256];
    static bool ready = false;
    if (!ready) {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int k = 0; k < 8; k++)
                c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            table[i] = c;
        }
        ready = true;
    }
    const uint8_t *p = (const uint8_t *)data;
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; i++) crc = table[(crc ^ p[i]) & 0xFF] ^ (crc >> 8);
    return crc ^ 0xFFFFFFFFu;
}
} // extern "C"

/* ================= SII / MAT text parser ================= */
namespace {
struct Lexer {
    const char *p;
    const char *end;
    const char *start;
    std::string source;
    int line = 1;
    bool failed = false;
    Lexer(const char *text, size_t len, std::string src)
        : p(text), end(text + len), start(text), source(std::move(src)) {}
    size_t offset() const { return (size_t)(p - start); }
    bool fail(const std::string &what) {
        if (!failed)
            ht::set_error(HT_ERR_FORMAT,
                          ht::fmt("%s: %s at line %d, offset %zu",
                                  source.c_str(), what.c_str(), line, offset()));
        failed = true;
        return false;
    }
    void skip_ws_comments() {
        for (;;) {
            while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' ||
                               *p == '\n')) {
                if (*p == '\n') line++;
                p++;
            }
            if (p < end && *p == '#') {
                while (p < end && *p != '\n') p++;
                continue;
            }
            if (p + 1 < end && p[0] == '/' && p[1] == '/') {
                while (p < end && *p != '\n') p++;
                continue;
            }
            break;
        }
    }
    bool eof() { skip_ws_comments(); return p >= end; }
    bool peek(char c) { skip_ws_comments(); return p < end && *p == c; }
    bool eat(char c) {
        if (!peek(c)) return false;
        p++;
        return true;
    }
    bool expect(char c, const char *what) {
        if (eat(c)) return true;
        return fail(ht::fmt("expected '%c' (%s)", c, what));
    }
    /* Quoted string with \" \\ \n escapes; raw bytes otherwise. */
    bool parse_string(std::string &out) {
        skip_ws_comments();
        if (p >= end || *p != '"') return fail("expected quoted string");
        p++;
        out.clear();
        while (p < end && *p != '"') {
            if (*p == '\\' && p + 1 < end) {
                p++;
                switch (*p) {
                case 'n': out += '\n'; break;
                case 't': out += '\t'; break;
                case 'r': out += '\r'; break;
                default: out += *p; break;
                }
                p++;
            } else {
                if (*p == '\n') line++;
                out += *p++;
            }
            if (out.size() > 1024 * 1024) return fail("string over 1 MiB limit");
        }
        if (p >= end) return fail("unterminated string");
        p++; /* closing quote */
        return true;
    }
    /* Bare token: identifiers, unit names (city.milano), paths, numbers.
     * Stops at whitespace and structural punctuation. A '.' is part of a
     * token unless it starts a unit name like ".package" (kept too). */
    bool parse_token(std::string &out) {
        skip_ws_comments();
        const char *begin = p;
        while (p < end) {
            char c = *p;
            if (std::isalnum((unsigned char)c) || c == '_' || c == '.' ||
                c == '-' || c == '+' || c == '/' || c == '@')
                p++;
            else
                break;
        }
        if (p == begin) return fail("expected token");
        out.assign(begin, (size_t)(p - begin));
        return true;
    }
};

bool looks_like_number(const std::string &t, bool &is_float) {
    if (t.empty()) return false;
    size_t i = (t[0] == '-' || t[0] == '+') ? 1 : 0;
    if (i >= t.size()) return false;
    is_float = false;
    bool digit = false;
    for (; i < t.size(); i++) {
        char c = t[i];
        if (std::isdigit((unsigned char)c)) digit = true;
        else if (c == '.' || c == 'e' || c == 'E') is_float = true;
        else if ((c == '-' || c == '+') && i > 0 &&
                 (t[i - 1] == 'e' || t[i - 1] == 'E')) {}
        else return false;
    }
    return digit;
}

struct SiiParser {
    ht_sii_doc *doc;
    ht_include_fn include_fn;
    void *include_ctx;
    std::set<std::string> *visited; /* include anti-cycle, shared */
    int depth;

    bool parse_value(Lexer &lx, ht::SiiValue &val, ht::SiiUnit *block_unit);
    bool parse_attrs(Lexer &lx, ht::SiiUnit &unit);
    bool parse_units(Lexer &lx, bool top_level);
};

bool SiiParser::parse_value(Lexer &lx, ht::SiiValue &val,
                            ht::SiiUnit *block_unit) {
    lx.skip_ws_comments();
    if (lx.p >= lx.end) return lx.fail("expected value, found EOF");
    char c = *lx.p;
    if (c == '"') {
        val.kind = HT_VAL_STRING;
        return lx.parse_string(val.text);
    }
    if (c == '(') { /* tuple: (x, y, z) */
        lx.p++;
        val.kind = HT_VAL_TUPLE;
        std::string joined = "(";
        bool first = true;
        for (;;) {
            lx.skip_ws_comments();
            if (lx.eat(')')) break;
            if (!first && !lx.expect(',', "tuple separator")) return false;
            first = false;
            ht::SiiValue elem;
            if (!parse_value(lx, elem, nullptr)) return false;
            if (joined.size() > 1) joined += ", ";
            joined += elem.text;
            if (joined.size() > 65536) return lx.fail("tuple over limit");
        }
        joined += ")";
        val.text = joined;
        return true;
    }
    if (c == '{') { /* nested block: attr block or scalar list {1, 1, 1} */
        lx.p++;
        val.kind = HT_VAL_BLOCK;
        val.text = "{...}";
        Lexer trial = lx;
        std::string joined = "{";
        bool list_ok = true, first = true;
        for (;;) {
            trial.skip_ws_comments();
            if (trial.eat('}')) break;
            if (!first && !trial.eat(',')) { list_ok = false; break; }
            first = false;
            ht::SiiValue elem;
            if (!parse_value(trial, elem, nullptr) ||
                elem.kind == HT_VAL_BLOCK) { list_ok = false; break; }
            if (joined.size() > 1) joined += ", ";
            joined += elem.text;
            if (joined.size() > 65536) { list_ok = false; break; }
        }
        if (list_ok && !first) {
            lx = trial;
            val.text = joined + "}";
            return true;
        }
        if (block_unit) return parse_attrs(lx, *block_unit);
        ht::SiiUnit scratch;
        return parse_attrs(lx, scratch);
    }
    std::string tok;
    if (!lx.parse_token(tok)) return false;
    if (tok == "true" || tok == "false") {
        val.kind = HT_VAL_BOOL;
        val.text = tok;
        val.number = tok == "true" ? 1 : 0;
        return true;
    }
    bool is_float = false;
    if (looks_like_number(tok, is_float)) {
        val.kind = is_float ? HT_VAL_FLOAT : HT_VAL_INT;
        val.text = tok;
        val.number = std::strtod(tok.c_str(), nullptr);
        return true;
    }
    /* Hex integer token, e.g. 0x1F */
    if (tok.size() > 2 && tok[0] == '0' && (tok[1] == 'x' || tok[1] == 'X')) {
        val.kind = HT_VAL_INT;
        val.text = tok;
        val.number = (double)std::strtoull(tok.c_str(), nullptr, 16);
        return true;
    }
    val.kind = HT_VAL_TOKEN;
    val.text = tok;
    return true;
}

bool SiiParser::parse_attrs(Lexer &lx, ht::SiiUnit &unit) {
    for (;;) {
        lx.skip_ws_comments();
        if (lx.eat('}')) return true;
        if (lx.p >= lx.end) return lx.fail("expected attribute or '}', found EOF");
        if (unit.attrs.size() > ht::kMaxAttrsPerUnit)
            return lx.fail("too many attributes (limit)");
        std::string name;
        if (!lx.parse_token(name)) return false;
        /* Optional array subscript: [] append, [i] indexed. */
        bool is_array = false;
        long index = -1;
        if (lx.eat('[')) {
            is_array = true;
            lx.skip_ws_comments();
            if (!lx.eat(']')) {
                std::string num;
                if (!lx.parse_token(num)) return false;
                index = std::strtol(num.c_str(), nullptr, 10);
                if (index < 0 || index > 1000000)
                    return lx.fail("array index out of range");
                if (!lx.expect(']', "array subscript")) return false;
            }
        }
        if (!lx.expect(':', "attribute value")) return false;
        ht::SiiValue val;
        ht::SiiUnit block;
        if (!parse_value(lx, val, &block)) return false;
        if (val.kind == HT_VAL_BLOCK && !block.attrs.empty()) {
            /* Keep nested block attrs visible as name.sub entries. */
            for (auto &sub : block.attrs) {
                ht::SiiAttr a;
                a.name = name + "." + sub.name;
                a.elems = sub.elems;
                a.is_array = sub.is_array;
                unit.attrs.push_back(std::move(a));
            }
            continue;
        }
        /* Merge into an existing attr of the same name (array building). */
        ht::SiiAttr *target = nullptr;
        for (auto &a : unit.attrs)
            if (a.name == name && (a.is_array || is_array)) { target = &a; break; }
        if (!target) {
            unit.attrs.push_back(ht::SiiAttr{});
            target = &unit.attrs.back();
            target->name = name;
        }
        target->is_array = target->is_array || is_array;
        if (index >= 0) {
            if ((size_t)index >= target->elems.size())
                target->elems.resize((size_t)index + 1);
            target->elems[(size_t)index] = val;
        } else {
            target->elems.push_back(val);
        }
        lx.eat(';'); /* optional separator */
    }
}

bool SiiParser::parse_units(Lexer &lx, bool top_level) {
    for (;;) {
        lx.skip_ws_comments();
        if (lx.p >= lx.end) {
            if (top_level) return true;
            return lx.fail("expected unit or '}', found EOF");
        }
        if (!top_level && lx.eat('}')) return true;
        /* @include "path" */
        if (lx.p + 8 <= lx.end && std::strncmp(lx.p, "@include", 8) == 0) {
            lx.p += 8;
            std::string path;
            if (!lx.parse_string(path)) return false;
            if (!include_fn) {
                ht::set_error(HT_ERR_UNSUPPORTED,
                              ht::fmt("%s: @include \"%s\" but no include "
                                      "resolver was provided",
                                      lx.source.c_str(), path.c_str()));
                lx.failed = true;
                return false;
            }
            if (depth >= ht::kMaxIncludeDepth) {
                ht::set_error(HT_ERR_LIMIT,
                              ht::fmt("%s: @include depth over %d (cycle?)",
                                      lx.source.c_str(), ht::kMaxIncludeDepth));
                lx.failed = true;
                return false;
            }
            std::string key = ht::normalize_path(path);
            if (visited->count(key)) {
                ht::set_error(HT_ERR_FORMAT,
                              ht::fmt("%s: @include cycle detected at \"%s\"",
                                      lx.source.c_str(), path.c_str()));
                lx.failed = true;
                return false;
            }
            char *inc_text = nullptr;
            size_t inc_len = 0;
            int rc = include_fn(include_ctx, path.c_str(), &inc_text, &inc_len);
            if (rc != HT_OK || !inc_text) {
                if (ht_last_error_code() == HT_OK)
                    ht::set_error(HT_ERR_NOT_FOUND,
                                  ht::fmt("%s: @include \"%s\" not resolved",
                                          lx.source.c_str(), path.c_str()));
                lx.failed = true;
                std::free(inc_text);
                return false;
            }
            visited->insert(key);
            Lexer sub(inc_text, inc_len, path);
            SiiParser child{doc, include_fn, include_ctx, visited, depth + 1};
            /* Included files may themselves carry a SiiNunit wrapper. */
            sub.skip_ws_comments();
            bool wrapped = false;
            if (sub.p + 8 <= sub.end &&
                std::strncmp(sub.p, "SiiNunit", 8) == 0) {
                sub.p += 8;
                wrapped = sub.expect('{', "SiiNunit body");
                if (!wrapped) { std::free(inc_text); lx.failed = true; return false; }
            }
            bool ok = child.parse_units(sub, !wrapped);
            visited->erase(key);
            std::free(inc_text);
            if (!ok) { lx.failed = true; return false; }
            continue;
        }
        if (doc->units.size() > ht::kMaxUnits)
            return lx.fail("too many units (limit)");
        ht::SiiUnit unit;
        if (!lx.parse_token(unit.klass)) return false;
        if (!lx.expect(':', "unit class separator")) return false;
        lx.skip_ws_comments();
        if (lx.p < lx.end && *lx.p == '"') {
            if (!lx.parse_string(unit.name)) return false;
        } else {
            if (!lx.parse_token(unit.name)) return false;
        }
        if (!lx.expect('{', "unit body")) return false;
        if (!parse_attrs(lx, unit)) return false;
        doc->units.push_back(std::move(unit));
    }
}
} // namespace

extern "C" {
ht_sii_doc *ht_sii_parse(const char *text, size_t len, const char *source_name,
                         ht_include_fn include_fn, void *include_ctx) {
    ht_clear_error();
    if (!text) {
        ht::set_error(HT_ERR_INVALID, "ht_sii_parse: NULL text");
        return nullptr;
    }
    if (len > ht::kMaxTextBytes) {
        ht::set_error(HT_ERR_LIMIT,
                      ht::fmt("%s: text size %zu over limit %zu",
                              source_name ? source_name : "?", len,
                              ht::kMaxTextBytes));
        return nullptr;
    }
    /* Binary / encrypted SII: detected, refused, never bypassed. */
    if (len >= 4 && (std::memcmp(text, "ScsC", 4) == 0 ||
                     std::memcmp(text, "BSII", 4) == 0)) {
        ht::set_error(HT_ERR_UNSUPPORTED,
                      ht::fmt("%s: binary/encrypted SII detected at offset 0; "
                              "not supported (no bypass). Decode it with "
                              "official/community tools you own, then open "
                              "the text form.",
                              source_name ? source_name : "?"));
        return nullptr;
    }
    /* Strip UTF-8 BOM. */
    if (len >= 3 && (uint8_t)text[0] == 0xEF && (uint8_t)text[1] == 0xBB &&
        (uint8_t)text[2] == 0xBF) {
        text += 3;
        len -= 3;
    }
    auto *doc = new ht_sii_doc();
    Lexer lx(text, len, source_name ? source_name : "<sii>");
    lx.skip_ws_comments();
    bool wrapped = false;
    if (lx.p + 8 <= lx.end && std::strncmp(lx.p, "SiiNunit", 8) == 0) {
        lx.p += 8;
        if (!lx.expect('{', "SiiNunit body")) { delete doc; return nullptr; }
        wrapped = true;
    }
    std::set<std::string> visited;
    SiiParser parser{doc, include_fn, include_ctx, &visited, 0};
    if (!parser.parse_units(lx, !wrapped)) {
        delete doc;
        return nullptr;
    }
    return doc;
}
void ht_sii_free(ht_sii_doc *doc) { delete doc; }
int ht_sii_unit_count(const ht_sii_doc *doc) {
    return doc ? (int)doc->units.size() : 0;
}
static const ht::SiiUnit *unit_at(const ht_sii_doc *doc, int i) {
    if (!doc || i < 0 || (size_t)i >= doc->units.size()) return nullptr;
    return &doc->units[(size_t)i];
}
const char *ht_sii_unit_class(const ht_sii_doc *doc, int unit) {
    auto *u = unit_at(doc, unit);
    return u ? u->klass.c_str() : nullptr;
}
const char *ht_sii_unit_name(const ht_sii_doc *doc, int unit) {
    auto *u = unit_at(doc, unit);
    return u ? u->name.c_str() : nullptr;
}
int ht_sii_find_unit(const ht_sii_doc *doc, const char *unit_name) {
    if (!doc || !unit_name) return -1;
    for (size_t i = 0; i < doc->units.size(); i++)
        if (doc->units[i].name == unit_name) return (int)i;
    return -1;
}
int ht_sii_attr_count(const ht_sii_doc *doc, int unit) {
    auto *u = unit_at(doc, unit);
    return u ? (int)u->attrs.size() : 0;
}
const char *ht_sii_attr_name(const ht_sii_doc *doc, int unit, int attr) {
    auto *u = unit_at(doc, unit);
    if (!u || attr < 0 || (size_t)attr >= u->attrs.size()) return nullptr;
    return u->attrs[(size_t)attr].name.c_str();
}
int ht_sii_attr_elem_count(const ht_sii_doc *doc, int unit, int attr) {
    auto *u = unit_at(doc, unit);
    if (!u || attr < 0 || (size_t)attr >= u->attrs.size()) return 0;
    return (int)u->attrs[(size_t)attr].elems.size();
}
int ht_sii_attr_value(const ht_sii_doc *doc, int unit, int attr, int elem,
                      const char **out_text, double *out_number) {
    auto *u = unit_at(doc, unit);
    if (!u || attr < 0 || (size_t)attr >= u->attrs.size()) return -1;
    const auto &a = u->attrs[(size_t)attr];
    if (elem < 0 || (size_t)elem >= a.elems.size()) return -1;
    const auto &v = a.elems[(size_t)elem];
    if (out_text) *out_text = v.text.c_str();
    if (out_number) *out_number = v.number;
    return v.kind;
}
const char *ht_sii_get(const ht_sii_doc *doc, int unit, const char *attr_name) {
    auto *u = unit_at(doc, unit);
    if (!u || !attr_name) return nullptr;
    for (auto &a : u->attrs)
        if (a.name == attr_name && !a.elems.empty())
            return a.elems[0].text.c_str();
    return nullptr;
}
const char *ht_mat_effect(const ht_sii_doc *doc) {
    auto *u = unit_at(doc, 0);
    return u ? u->name.c_str() : nullptr; /* material : "eut2.xxx" */
}
int ht_mat_texture_count(const ht_sii_doc *doc) {
    auto *u = unit_at(doc, 0);
    if (!u) return 0;
    for (auto &a : u->attrs)
        if (a.name == "texture") return (int)a.elems.size();
    return 0;
}
const char *ht_mat_texture_path(const ht_sii_doc *doc, int index) {
    auto *u = unit_at(doc, 0);
    if (!u) return nullptr;
    for (auto &a : u->attrs)
        if (a.name == "texture" && index >= 0 &&
            (size_t)index < a.elems.size())
            return a.elems[(size_t)index].text.c_str();
    return nullptr;
}
} // extern "C"

/* ================= TOBJ ================= */
namespace {
/* Scan for printable ASCII strings; used only as a declared heuristic for
 * binary TOBJ / PMD material references. */
std::vector<std::string> scan_strings(const uint8_t *data, size_t len,
                                      size_t min_len = 4) {
    std::vector<std::string> out;
    std::string cur;
    for (size_t i = 0; i <= len; i++) {
        uint8_t c = i < len ? data[i] : 0;
        if (c >= 0x20 && c < 0x7F) {
            cur += (char)c;
        } else {
            if (cur.size() >= min_len) out.push_back(cur);
            cur.clear();
            if (out.size() > 10000) break;
        }
    }
    return out;
}
} // namespace

extern "C" int ht_tobj_parse(const uint8_t *data, size_t len, ht_tobj_info *out) {
    ht_clear_error();
    if (!data || !out) return ht::set_error(HT_ERR_INVALID, "ht_tobj_parse: NULL");
    std::memset(out, 0, sizeof(*out));
    /* Text form: starts with "map" (after optional BOM/space). */
    size_t i = 0;
    if (len >= 3 && data[0] == 0xEF && data[1] == 0xBB && data[2] == 0xBF) i = 3;
    while (i < len && (data[i] == ' ' || data[i] == '\t' || data[i] == '\r' ||
                       data[i] == '\n'))
        i++;
    bool is_text = len - i >= 3 && std::memcmp(data + i, "map", 3) == 0 &&
                   (i + 3 == len || data[i + 3] == ' ' || data[i + 3] == '\t');
    if (is_text) {
        std::string text((const char *)data, len);
        /* Tokenise lines generically: map <type> / path / addr ... */
        std::vector<std::string> toks;
        std::string cur;
        for (char c : text) {
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                if (!cur.empty()) { toks.push_back(cur); cur.clear(); }
            } else cur += c;
        }
        if (!cur.empty()) toks.push_back(cur);
        out->is_binary = 0;
        out->confidence = 2;
        for (size_t t = 0; t < toks.size(); t++) {
            if (toks[t] == "map" && t + 1 < toks.size())
                std::snprintf(out->map_type, sizeof(out->map_type), "%s",
                              toks[t + 1].c_str());
            else if (ht::ends_with_ci(toks[t], ".dds") &&
                     out->texture_path[0] == 0)
                std::snprintf(out->texture_path, sizeof(out->texture_path),
                              "%s", toks[t].c_str());
            else if (toks[t] == "addr") {
                std::string a;
                for (size_t k = t + 1; k < toks.size() && k < t + 4; k++) {
                    if (!a.empty()) a += " ";
                    a += toks[k];
                }
                std::snprintf(out->addr, sizeof(out->addr), "%s", a.c_str());
            }
        }
        if (!out->texture_path[0])
            return ht::set_error(HT_ERR_FORMAT,
                                 "tobj text: no .dds path found (expected a "
                                 "texture path line)");
        std::snprintf(out->detail, sizeof(out->detail),
                      "TOBJ testuale: map %.24s -> %.180s", out->map_type,
                      out->texture_path);
        return HT_OK;
    }
    /* Binary form: declared low-confidence heuristic only. */
    out->is_binary = 1;
    out->confidence = 1;
    for (auto &s : scan_strings(data, len)) {
        /* A path string may be embedded in a longer printable run. */
        size_t pos = ht::lower(s).find(".dds");
        if (pos != std::string::npos) {
            size_t begin = s.rfind('/', pos);
            begin = begin == std::string::npos ? 0 : begin;
            /* walk back over path characters */
            while (begin > 0 && (std::isalnum((unsigned char)s[begin - 1]) ||
                                 s[begin - 1] == '/' || s[begin - 1] == '_' ||
                                 s[begin - 1] == '.' || s[begin - 1] == '-'))
                begin--;
            std::string path = s.substr(begin, pos + 4 - begin);
            std::snprintf(out->texture_path, sizeof(out->texture_path), "%s",
                          path.c_str());
            break;
        }
    }
    std::snprintf(out->detail, sizeof(out->detail),
                  "TOBJ binario: euristica stringhe (bassa confidenza)%s%.150s",
                  out->texture_path[0] ? ", percorso .dds candidato: " : "",
                  out->texture_path);
    return HT_OK;
}

/* ================= DDS ================= */
namespace {
struct DdsLayout {
    ht_dds_info info;
    uint32_t rgb_bit_count = 0;
    uint32_t r_mask = 0, g_mask = 0, b_mask = 0, a_mask = 0;
};
int dds_layout(const uint8_t *data, size_t len, DdsLayout &L) {
    ht::Reader r(data, len, "dds");
    char magic[4];
    if (!r.bytes(magic, 4, "DDS magic")) return HT_ERR_FORMAT;
    if (std::memcmp(magic, "DDS ", 4) != 0)
        return ht::set_error(HT_ERR_FORMAT,
                             "dds: bad magic at offset 0 (expected 'DDS ')");
    uint32_t size, flags, height, width, pitch, depth, mips;
    if (!r.u32(size, "header size") || !r.u32(flags, "flags") ||
        !r.u32(height, "height") || !r.u32(width, "width") ||
        !r.u32(pitch, "pitch/linear size") || !r.u32(depth, "depth") ||
        !r.u32(mips, "mip count"))
        return HT_ERR_FORMAT;
    (void)flags; (void)pitch;
    if (size != 124)
        return ht::set_error(HT_ERR_FORMAT,
                             ht::fmt("dds: header size %u at offset 4 "
                                     "(expected 124)", size));
    if (width == 0 || height == 0 || width > 32768 || height > 32768)
        return ht::set_error(HT_ERR_FORMAT,
                             ht::fmt("dds: implausible dimensions %ux%u at "
                                     "offset 12", width, height));
    if (!r.skip(11 * 4, "reserved")) return HT_ERR_FORMAT;
    /* DDS_PIXELFORMAT at offset 76, size 32 */
    uint32_t pf_size, pf_flags, fourcc, bit_count;
    if (!r.u32(pf_size, "pixelformat size") ||
        !r.u32(pf_flags, "pixelformat flags") || !r.u32(fourcc, "fourcc") ||
        !r.u32(bit_count, "rgb bit count") || !r.u32(L.r_mask, "r mask") ||
        !r.u32(L.g_mask, "g mask") || !r.u32(L.b_mask, "b mask") ||
        !r.u32(L.a_mask, "a mask"))
        return HT_ERR_FORMAT;
    if (pf_size != 32)
        return ht::set_error(HT_ERR_FORMAT,
                             ht::fmt("dds: pixelformat size %u at offset 76 "
                                     "(expected 32)", pf_size));
    uint32_t caps, caps2, caps3, caps4, reserved2;
    if (!r.u32(caps, "caps") || !r.u32(caps2, "caps2") ||
        !r.u32(caps3, "caps3") || !r.u32(caps4, "caps4") ||
        !r.u32(reserved2, "reserved2"))
        return HT_ERR_FORMAT;
    (void)caps; (void)caps2; (void)caps3; (void)caps4; (void)reserved2;
    std::memset(&L.info, 0, sizeof(L.info));
    L.info.width = width;
    L.info.height = height;
    L.info.depth = depth ? depth : 1;
    L.info.mip_count = mips ? mips : 1;
    if (L.info.mip_count > 16)
        return ht::set_error(HT_ERR_FORMAT,
                             ht::fmt("dds: mip count %u over limit 16 at "
                                     "offset 28", mips));
    L.info.header_size = 128;
    L.rgb_bit_count = bit_count;
    char fc[5] = {(char)(fourcc & 0xFF), (char)((fourcc >> 8) & 0xFF),
                  (char)((fourcc >> 16) & 0xFF), (char)((fourcc >> 24) & 0xFF),
                  0};
    std::snprintf(L.info.fourcc, sizeof(L.info.fourcc), "%s", fc);
    const bool has_fourcc = (pf_flags & 0x4) != 0; /* DDPF_FOURCC */
    if (has_fourcc && std::strcmp(fc, "DX10") == 0) {
        uint32_t dxgi, resource_dim, misc, array_size, misc2;
        if (!r.u32(dxgi, "dxgi format") || !r.u32(resource_dim, "dimension") ||
            !r.u32(misc, "misc flag") || !r.u32(array_size, "array size") ||
            !r.u32(misc2, "misc flags2"))
            return HT_ERR_FORMAT;
        (void)resource_dim; (void)misc; (void)array_size; (void)misc2;
        L.info.is_dx10 = 1;
        L.info.dxgi_format = dxgi;
        L.info.header_size = 148;
        /* DXGI_FORMAT values for BC formats (Microsoft documentation). */
        switch (dxgi) {
        case 71: case 72: L.info.format = HT_DDS_BC1; break;
        case 74: case 75: L.info.format = HT_DDS_BC2; break;
        case 77: case 78: L.info.format = HT_DDS_BC3; break;
        case 80: case 81: L.info.format = HT_DDS_BC4; break;
        case 83: case 84: L.info.format = HT_DDS_BC5; break;
        case 95: case 96: L.info.format = HT_DDS_BC6; break;
        case 98: case 99: L.info.format = HT_DDS_BC7; break;
        case 28: case 29: case 87: L.info.format = HT_DDS_UNCOMPRESSED;
            L.rgb_bit_count = 32; break;
        default: L.info.format = HT_DDS_UNKNOWN; break;
        }
    } else if (has_fourcc) {
        if (std::strcmp(fc, "DXT1") == 0) L.info.format = HT_DDS_BC1;
        else if (std::strcmp(fc, "DXT2") == 0 || std::strcmp(fc, "DXT3") == 0)
            L.info.format = HT_DDS_BC2;
        else if (std::strcmp(fc, "DXT4") == 0 || std::strcmp(fc, "DXT5") == 0)
            L.info.format = HT_DDS_BC3;
        else if (std::strcmp(fc, "ATI1") == 0 || std::strcmp(fc, "BC4U") == 0)
            L.info.format = HT_DDS_BC4;
        else if (std::strcmp(fc, "ATI2") == 0 || std::strcmp(fc, "BC5U") == 0)
            L.info.format = HT_DDS_BC5;
        else L.info.format = HT_DDS_UNKNOWN;
    } else {
        L.info.format = HT_DDS_UNCOMPRESSED;
    }
    uint64_t total = 0;
    for (uint32_t m = 0; m < L.info.mip_count; m++)
        total += ht_dds_mip_size(&L.info, m, nullptr, nullptr);
    L.info.data_size = total;
    const char *fname = "?";
    switch (L.info.format) {
    case HT_DDS_BC1: fname = "BC1/DXT1"; break;
    case HT_DDS_BC2: fname = "BC2/DXT3"; break;
    case HT_DDS_BC3: fname = "BC3/DXT5"; break;
    case HT_DDS_BC4: fname = "BC4"; break;
    case HT_DDS_BC5: fname = "BC5"; break;
    case HT_DDS_BC6: fname = "BC6"; break;
    case HT_DDS_BC7: fname = "BC7"; break;
    case HT_DDS_UNCOMPRESSED: fname = "non compresso"; break;
    default: fname = "sconosciuto"; break;
    }
    std::snprintf(L.info.detail, sizeof(L.info.detail),
                  "DDS %s %ux%u, %u mip, %s, dati attesi %llu B",
                  L.info.is_dx10 ? "DX10" : "legacy", width, height,
                  L.info.mip_count, fname,
                  (unsigned long long)total);
    return HT_OK;
}
void bc_color(uint16_t c, uint8_t rgb[3]) {
    rgb[0] = (uint8_t)(((c >> 11) & 31) * 255 / 31);
    rgb[1] = (uint8_t)(((c >> 5) & 63) * 255 / 63);
    rgb[2] = (uint8_t)((c & 31) * 255 / 31);
}
} // namespace

extern "C" {
int ht_dds_parse(const uint8_t *data, size_t len, ht_dds_info *out) {
    ht_clear_error();
    if (!data || !out) return ht::set_error(HT_ERR_INVALID, "ht_dds_parse: NULL");
    DdsLayout L;
    int rc = dds_layout(data, len, L);
    if (rc == HT_OK) *out = L.info;
    return rc;
}
uint64_t ht_dds_mip_size(const ht_dds_info *info, uint32_t mip,
                         uint32_t *out_w, uint32_t *out_h) {
    if (!info) return 0;
    uint32_t w = std::max(1u, info->width >> mip);
    uint32_t h = std::max(1u, info->height >> mip);
    if (out_w) *out_w = w;
    if (out_h) *out_h = h;
    uint64_t blocks = (uint64_t)((w + 3) / 4) * ((h + 3) / 4);
    switch (info->format) {
    case HT_DDS_BC1: case HT_DDS_BC4: return blocks * 8;
    case HT_DDS_BC2: case HT_DDS_BC3: case HT_DDS_BC5:
    case HT_DDS_BC6: case HT_DDS_BC7: return blocks * 16;
    case HT_DDS_UNCOMPRESSED: return (uint64_t)w * h * 4;
    default: return 0;
    }
}
int ht_dds_decode_rgba(const uint8_t *data, size_t len, uint32_t mip,
                       ht_buffer *out_rgba, uint32_t *out_w, uint32_t *out_h) {
    ht_clear_error();
    if (!data || !out_rgba)
        return ht::set_error(HT_ERR_INVALID, "ht_dds_decode_rgba: NULL");
    out_rgba->data = nullptr;
    out_rgba->len = 0;
    DdsLayout L;
    int rc = dds_layout(data, len, L);
    if (rc != HT_OK) return rc;
    if (mip >= L.info.mip_count)
        return ht::set_error(HT_ERR_INVALID,
                             ht::fmt("dds: mip %u outside count %u", mip,
                                     L.info.mip_count));
    if (L.info.format != HT_DDS_BC1 && L.info.format != HT_DDS_BC3 &&
        L.info.format != HT_DDS_UNCOMPRESSED)
        return ht::set_error(HT_ERR_UNSUPPORTED,
                             "dds: CPU decode implemented for BC1/BC3/"
                             "uncompressed only (declared)");
    uint64_t offset = L.info.header_size;
    for (uint32_t m = 0; m < mip; m++)
        offset += ht_dds_mip_size(&L.info, m, nullptr, nullptr);
    uint32_t w = 0, h = 0;
    uint64_t need = ht_dds_mip_size(&L.info, mip, &w, &h);
    if (L.info.format == HT_DDS_UNCOMPRESSED && L.rgb_bit_count)
        need = (uint64_t)w * h * (L.rgb_bit_count / 8);
    if (offset > len || need > len - offset)
        return ht::set_error(HT_ERR_FORMAT,
                             ht::fmt("dds: mip %u truncated at offset %llu "
                                     "(expected %llu bytes, actual %zu)",
                                     mip, (unsigned long long)offset,
                                     (unsigned long long)need,
                                     offset <= len ? len - (size_t)offset : 0));
    const uint8_t *src = data + offset;
    size_t out_len = (size_t)w * h * 4;
    uint8_t *dst = (uint8_t *)std::malloc(out_len ? out_len : 1);
    if (!dst) return ht::set_error(HT_ERR_LIMIT, "dds: allocation failed");
    if (L.info.format == HT_DDS_UNCOMPRESSED) {
        uint32_t bpp = L.rgb_bit_count / 8;
        if (bpp != 3 && bpp != 4) {
            std::free(dst);
            return ht::set_error(HT_ERR_UNSUPPORTED,
                                 ht::fmt("dds: uncompressed %u bpp not "
                                         "supported (24/32 only)",
                                         L.rgb_bit_count));
        }
        /* Legacy masks decide channel order; default BGRA. */
        bool rgba_order = L.r_mask == 0x000000FFu;
        for (size_t i = 0; i < (size_t)w * h; i++) {
            const uint8_t *s = src + i * bpp;
            uint8_t *d = dst + i * 4;
            if (rgba_order) { d[0] = s[0]; d[1] = s[1]; d[2] = s[2]; }
            else { d[0] = s[2]; d[1] = s[1]; d[2] = s[0]; }
            d[3] = bpp == 4 ? s[3] : 255;
        }
    } else {
        const size_t block_bytes = L.info.format == HT_DDS_BC1 ? 8 : 16;
        for (uint32_t by = 0; by < (h + 3) / 4; by++) {
            for (uint32_t bx = 0; bx < (w + 3) / 4; bx++) {
                const uint8_t *blk =
                    src + ((size_t)by * ((w + 3) / 4) + bx) * block_bytes;
                uint8_t alpha[16];
                for (int i = 0; i < 16; i++) alpha[i] = 255;
                const uint8_t *color_blk = blk;
                if (L.info.format == HT_DDS_BC3) {
                    uint8_t a0 = blk[0], a1 = blk[1];
                    uint8_t table[8];
                    table[0] = a0; table[1] = a1;
                    if (a0 > a1) {
                        for (int i = 1; i < 7; i++)
                            table[1 + i] = (uint8_t)(((7 - i) * a0 + i * a1) / 7);
                    } else {
                        for (int i = 1; i < 5; i++)
                            table[1 + i] = (uint8_t)(((5 - i) * a0 + i * a1) / 5);
                        table[6] = 0; table[7] = 255;
                    }
                    uint64_t bits = 0;
                    for (int i = 0; i < 6; i++) bits |= (uint64_t)blk[2 + i] << (8 * i);
                    for (int i = 0; i < 16; i++)
                        alpha[i] = table[(bits >> (3 * i)) & 7];
                    color_blk = blk + 8;
                }
                uint16_t c0 = ht::rd16(color_blk), c1 = ht::rd16(color_blk + 2);
                uint32_t idx = ht::rd32(color_blk + 4);
                uint8_t pal[4][4];
                bc_color(c0, pal[0]); pal[0][3] = 255;
                bc_color(c1, pal[1]); pal[1][3] = 255;
                if (c0 > c1 || L.info.format == HT_DDS_BC3) {
                    for (int k = 0; k < 3; k++) {
                        pal[2][k] = (uint8_t)((2 * pal[0][k] + pal[1][k]) / 3);
                        pal[3][k] = (uint8_t)((pal[0][k] + 2 * pal[1][k]) / 3);
                    }
                    pal[2][3] = pal[3][3] = 255;
                } else {
                    for (int k = 0; k < 3; k++)
                        pal[2][k] = (uint8_t)((pal[0][k] + pal[1][k]) / 2);
                    pal[2][3] = 255;
                    pal[3][0] = pal[3][1] = pal[3][2] = pal[3][3] = 0;
                }
                for (int py = 0; py < 4; py++) {
                    for (int px = 0; px < 4; px++) {
                        uint32_t x = bx * 4 + px, y = by * 4 + py;
                        if (x >= w || y >= h) continue;
                        int i = py * 4 + px;
                        const uint8_t *c = pal[(idx >> (2 * i)) & 3];
                        uint8_t *d = dst + ((size_t)y * w + x) * 4;
                        d[0] = c[0]; d[1] = c[1]; d[2] = c[2];
                        d[3] = L.info.format == HT_DDS_BC3 ? alpha[i] : c[3];
                    }
                }
            }
        }
    }
    out_rgba->data = dst;
    out_rgba->len = out_len;
    if (out_w) *out_w = w;
    if (out_h) *out_h = h;
    return HT_OK;
}
} // extern "C"
