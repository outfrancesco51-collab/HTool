/* HTool core: ZIP .scs, HashFS v1 (read-only), virtual FS overlay with
 * LRU cache + thread-pool folder scan, def index.
 * Layouts and limits are documented in docs/FORMATS.md. */
#include "internal.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <list>
#include <map>
#include <mutex>
#include <thread>
#include <unordered_map>

namespace fs = std::filesystem;

namespace {

/* Random-access byte source: memory copy or on-disk file (large game
 * archives are not loaded whole; only headers/tables/entries are read). */
struct Source {
    std::vector<uint8_t> mem;
    std::string path;
    uint64_t size = 0;
    bool from_file = false;
    bool read_range(uint64_t offset, size_t len, std::vector<uint8_t> &out,
                    const char *what) const {
        if (offset > size || len > size - offset) {
            ht::set_error(HT_ERR_FORMAT,
                          ht::fmt("%s: %s out of range at offset %llu "
                                  "(expected %zu bytes, actual %llu)",
                                  path.c_str(), what,
                                  (unsigned long long)offset, len,
                                  offset <= size
                                      ? (unsigned long long)(size - offset)
                                      : 0ULL));
            return false;
        }
        out.resize(len);
        if (!from_file) {
            if (len) std::memcpy(out.data(), mem.data() + offset, len);
            return true;
        }
        std::FILE *f = std::fopen(path.c_str(), "rb");
        if (!f) {
            ht::set_error(HT_ERR_IO, ht::fmt("cannot open '%s'", path.c_str()));
            return false;
        }
        bool ok = true;
#ifdef _WIN32
        ok = _fseeki64(f, (long long)offset, SEEK_SET) == 0;
#else
        ok = fseeko(f, (off_t)offset, SEEK_SET) == 0;
#endif
        if (ok && len) ok = std::fread(out.data(), 1, len, f) == len;
        std::fclose(f);
        if (!ok)
            ht::set_error(HT_ERR_IO,
                          ht::fmt("%s: short read of %s at offset %llu",
                                  path.c_str(), what,
                                  (unsigned long long)offset));
        return ok;
    }
};

struct ArcEntry {
    ht_entry_info info{};
    uint64_t data_offset = 0; /* ZIP: local header; HashFS: payload */
};

} // namespace

struct ht_archive {
    Source src;
    std::string kind; /* zip | hashfs1 */
    std::vector<ArcEntry> entries;
};

namespace {

bool check_entry_limits(const ht_entry_info &e, const std::string &arc_name) {
    if (e.size > ht::kMaxEntryBytes || e.zsize > ht::kMaxEntryBytes) {
        ht::set_error(HT_ERR_LIMIT,
                      ht::fmt("%s: entry '%s' size %llu/%llu over limit %zu",
                              arc_name.c_str(), e.name,
                              (unsigned long long)e.size,
                              (unsigned long long)e.zsize,
                              ht::kMaxEntryBytes));
        return false;
    }
    return true;
}

/* ---------------- ZIP ---------------- */
bool parse_zip(ht_archive *arc) {
    const uint64_t fsize = arc->src.size;
    if (fsize < 22) {
        ht::set_error(HT_ERR_FORMAT, "zip: file smaller than EOCD (22 bytes)");
        return false;
    }
    size_t tail_len = (size_t)std::min<uint64_t>(fsize, 65557);
    std::vector<uint8_t> tail;
    if (!arc->src.read_range(fsize - tail_len, tail_len, tail, "EOCD search"))
        return false;
    int64_t eocd = -1;
    for (int64_t i = (int64_t)tail_len - 22; i >= 0; i--) {
        if (tail[i] == 'P' && tail[i + 1] == 'K' && tail[i + 2] == 5 &&
            tail[i + 3] == 6) {
            uint16_t comment = ht::rd16(&tail[i + 20]);
            if ((size_t)i + 22 + comment == tail_len) { eocd = i; break; }
        }
    }
    if (eocd < 0) {
        ht::set_error(HT_ERR_FORMAT,
                      ht::fmt("%s: ZIP end-of-central-directory not found "
                              "(searched last %zu bytes)",
                              arc->src.path.c_str(), tail_len));
        return false;
    }
    const uint8_t *e = &tail[(size_t)eocd];
    uint64_t count = ht::rd16(e + 10);
    uint64_t cd_size = ht::rd32(e + 12);
    uint64_t cd_offset = ht::rd32(e + 16);
    /* ZIP64 EOCD locator/record when sentinel values are present. */
    if (count == 0xFFFF || cd_size == 0xFFFFFFFFu ||
        cd_offset == 0xFFFFFFFFu) {
        uint64_t eocd_abs = fsize - tail_len + (uint64_t)eocd;
        std::vector<uint8_t> loc;
        if (eocd_abs < 20 ||
            !arc->src.read_range(eocd_abs - 20, 20, loc, "zip64 locator") ||
            ht::rd32(loc.data()) != 0x07064b50u) {
            ht::set_error(HT_ERR_FORMAT,
                          "zip64: locator missing before EOCD");
            return false;
        }
        uint64_t rec_off = ht::rd64(loc.data() + 8);
        std::vector<uint8_t> rec;
        if (!arc->src.read_range(rec_off, 56, rec, "zip64 EOCD record") ||
            ht::rd32(rec.data()) != 0x06064b50u) {
            ht::set_error(HT_ERR_FORMAT, "zip64: bad EOCD record signature");
            return false;
        }
        count = ht::rd64(rec.data() + 32);
        cd_size = ht::rd64(rec.data() + 40);
        cd_offset = ht::rd64(rec.data() + 48);
    }
    if (count > ht::kMaxEntries) {
        ht::set_error(HT_ERR_LIMIT,
                      ht::fmt("%s: %llu entries over limit %zu",
                              arc->src.path.c_str(),
                              (unsigned long long)count, ht::kMaxEntries));
        return false;
    }
    if (cd_offset > fsize || cd_size > fsize - cd_offset) {
        ht::set_error(HT_ERR_FORMAT,
                      ht::fmt("%s: central directory at offset %llu size "
                              "%llu outside file size %llu",
                              arc->src.path.c_str(),
                              (unsigned long long)cd_offset,
                              (unsigned long long)cd_size,
                              (unsigned long long)fsize));
        return false;
    }
    std::vector<uint8_t> cd;
    if (!arc->src.read_range(cd_offset, (size_t)cd_size, cd, "central directory"))
        return false;
    size_t pos = 0;
    for (uint64_t i = 0; i < count; i++) {
        if (pos + 46 > cd.size() || ht::rd32(&cd[pos]) != 0x02014b50u) {
            ht::set_error(HT_ERR_FORMAT,
                          ht::fmt("%s: bad central directory entry %llu at "
                                  "offset %llu (expected PK\\x01\\x02)",
                                  arc->src.path.c_str(),
                                  (unsigned long long)i,
                                  (unsigned long long)(cd_offset + pos)));
            return false;
        }
        const uint8_t *c = &cd[pos];
        ArcEntry entry;
        entry.info.method = ht::rd16(c + 10);
        entry.info.crc32 = ht::rd32(c + 16);
        entry.info.zsize = ht::rd32(c + 20);
        entry.info.size = ht::rd32(c + 24);
        uint16_t nlen = ht::rd16(c + 28), elen = ht::rd16(c + 30),
                 clen = ht::rd16(c + 32);
        entry.data_offset = ht::rd32(c + 42);
        if (pos + 46 + nlen + elen + clen > cd.size()) {
            ht::set_error(HT_ERR_FORMAT,
                          ht::fmt("%s: central entry %llu name/extra overruns "
                                  "directory at offset %llu",
                                  arc->src.path.c_str(),
                                  (unsigned long long)i,
                                  (unsigned long long)(cd_offset + pos)));
            return false;
        }
        std::string name((const char *)&cd[pos + 46], nlen);
        /* ZIP64 extra field (0x0001): 8-byte values in fixed order for
         * each sentinel field. */
        size_t xpos = pos + 46 + nlen;
        size_t xend = xpos + elen;
        while (xpos + 4 <= xend) {
            uint16_t tag = ht::rd16(&cd[xpos]);
            uint16_t xlen = ht::rd16(&cd[xpos + 2]);
            if (xpos + 4 + xlen > xend) break;
            if (tag == 0x0001) {
                size_t p = xpos + 4;
                auto take64 = [&](uint64_t &field, bool sentinel) {
                    if (sentinel && p + 8 <= xpos + 4 + xlen) {
                        field = ht::rd64(&cd[p]);
                        p += 8;
                    }
                };
                take64(entry.info.size, entry.info.size == 0xFFFFFFFFu);
                take64(entry.info.zsize, entry.info.zsize == 0xFFFFFFFFu);
                take64(entry.data_offset,
                       entry.data_offset == 0xFFFFFFFFu);
            }
            xpos += 4 + xlen;
        }
        name = ht::normalize_path(name);
        if (!name.empty() && name.back() == '/') name.pop_back();
        entry.info.is_dir =
            (!name.empty() && cd[pos + 46 + nlen - 1] == '/') ? 1 : 0;
        if (!entry.info.is_dir && !ht::path_is_safe(name)) {
            ht::set_error(HT_ERR_INVALID,
                          ht::fmt("%s: unsafe entry path '%s' rejected "
                                  "(zip-slip guard)",
                                  arc->src.path.c_str(), name.c_str()));
            return false;
        }
        std::snprintf(entry.info.name, sizeof(entry.info.name), "%s",
                      name.c_str());
        entry.info.path_known = 1;
        if (!check_entry_limits(entry.info, arc->src.path)) return false;
        arc->entries.push_back(entry);
        pos += 46 + nlen + elen + clen;
    }
    arc->kind = "zip";
    return true;
}

int read_zip_entry(ht_archive *arc, const ArcEntry &entry,
                   std::vector<uint8_t> &out) {
    std::vector<uint8_t> head;
    if (!arc->src.read_range(entry.data_offset, 30, head, "local header"))
        return HT_ERR_FORMAT;
    if (ht::rd32(head.data()) != 0x04034b50u)
        return ht::set_error(HT_ERR_FORMAT,
                             ht::fmt("%s: bad local header for '%s' at "
                                     "offset %llu (expected PK\\x03\\x04)",
                                     arc->src.path.c_str(), entry.info.name,
                                     (unsigned long long)entry.data_offset));
    uint16_t nlen = ht::rd16(head.data() + 26);
    uint16_t elen = ht::rd16(head.data() + 28);
    std::vector<uint8_t> local_name;
    if (!arc->src.read_range(entry.data_offset + 30, nlen, local_name,
                             "local name"))
        return HT_ERR_FORMAT;
    if (ht::normalize_path(std::string(local_name.begin(), local_name.end())) !=
        entry.info.name)
        return ht::set_error(HT_ERR_FORMAT,
                             ht::fmt("%s: local/central name mismatch for "
                                     "'%s' at offset %llu",
                                     arc->src.path.c_str(), entry.info.name,
                                     (unsigned long long)entry.data_offset));
    uint64_t data_at = entry.data_offset + 30 + nlen + elen;
    std::vector<uint8_t> comp;
    if (!arc->src.read_range(data_at, (size_t)entry.info.zsize, comp,
                             "entry data"))
        return HT_ERR_FORMAT;
    if (entry.info.method == 0) {
        if (entry.info.zsize != entry.info.size)
            return ht::set_error(HT_ERR_FORMAT,
                                 ht::fmt("%s: STORE entry '%s' size mismatch "
                                         "(stored %llu, expected %llu)",
                                         arc->src.path.c_str(),
                                         entry.info.name,
                                         (unsigned long long)entry.info.zsize,
                                         (unsigned long long)entry.info.size));
        out = std::move(comp);
    } else if (entry.info.method == 8) {
        int rc = ht::inflate_data(comp.data(), comp.size(),
                                  (size_t)entry.info.size, out, true);
        if (rc != HT_OK) return rc;
    } else {
        return ht::set_error(HT_ERR_UNSUPPORTED,
                             ht::fmt("%s: entry '%s' compression method %u "
                                     "not supported (STORE/DEFLATE only)",
                                     arc->src.path.c_str(), entry.info.name,
                                     entry.info.method));
    }
    uint32_t crc = ht_crc32(out.data(), out.size());
    if (crc != entry.info.crc32)
        return ht::set_error(HT_ERR_FORMAT,
                             ht::fmt("%s: CRC mismatch for '%s' (expected "
                                     "%08x, actual %08x)",
                                     arc->src.path.c_str(), entry.info.name,
                                     entry.info.crc32, crc));
    return HT_OK;
}

/* ---------------- HashFS v1 ----------------
 * Community-documented layout implemented here (docs/FORMATS.md):
 * header 24 B: "SCS#" | u16 version=1 | u16 flags | "CITY" |
 *              u32 entry_count | u32 entry_table_offset | u32 reserved
 * entry 32 B:  u64 hash (CityHash64 of path) | u64 offset | u32 flags
 *              (bit0 directory, bit1 compressed) | u32 crc32 |
 *              u32 size | u32 zsize
 * Directory payloads are text listings, one child per line, directories
 * prefixed with '*'. Paths are recovered by walking listings from the
 * root (hash of ""); unreached entries stay as declared orphans. */
constexpr uint32_t kHashFsDir = 1;
constexpr uint32_t kHashFsCompressed = 2;

int read_hashfs_entry(ht_archive *arc, const ArcEntry &entry,
                      std::vector<uint8_t> &out);

bool parse_hashfs1(ht_archive *arc, const std::vector<uint8_t> &head) {
    if (head.size() < 24) {
        ht::set_error(HT_ERR_FORMAT, "hashfs: header truncated (expected 24)");
        return false;
    }
    uint16_t version = ht::rd16(head.data() + 4);
    if (std::memcmp(head.data() + 8, "CITY", 4) != 0) {
        ht::set_error(HT_ERR_UNSUPPORTED,
                      ht::fmt("%s: HashFS hash method '%.4s' at offset 8 not "
                              "supported (expected CITY)",
                              arc->src.path.c_str(), head.data() + 8));
        return false;
    }
    uint32_t count = ht::rd32(head.data() + 12);
    uint32_t table_at = ht::rd32(head.data() + 16);
    if (table_at == 0) table_at = 24;
    if (count > ht::kMaxEntries) {
        ht::set_error(HT_ERR_LIMIT,
                      ht::fmt("%s: HashFS %u entries over limit %zu",
                              arc->src.path.c_str(), count, ht::kMaxEntries));
        return false;
    }
    std::vector<uint8_t> table;
    if (!arc->src.read_range(table_at, (size_t)count * 32, table,
                             "HashFS entry table"))
        return false;
    (void)version;
    std::unordered_map<uint64_t, size_t> by_hash;
    for (uint32_t i = 0; i < count; i++) {
        const uint8_t *e = &table[(size_t)i * 32];
        ArcEntry entry;
        entry.info.hash = ht::rd64(e);
        entry.data_offset = ht::rd64(e + 8);
        entry.info.flags = ht::rd32(e + 16);
        entry.info.crc32 = ht::rd32(e + 20);
        entry.info.size = ht::rd32(e + 24);
        entry.info.zsize = ht::rd32(e + 28);
        entry.info.is_dir = (entry.info.flags & kHashFsDir) ? 1 : 0;
        entry.info.method = (entry.info.flags & kHashFsCompressed) ? 1 : 0;
        entry.info.path_known = 0;
        std::snprintf(entry.info.name, sizeof(entry.info.name),
                      "<hash:%016llx>",
                      (unsigned long long)entry.info.hash);
        if (!check_entry_limits(entry.info, arc->src.path)) return false;
        if (entry.info.zsize > 0 &&
            (entry.data_offset > arc->src.size ||
             entry.info.zsize > arc->src.size - entry.data_offset)) {
            ht::set_error(HT_ERR_FORMAT,
                          ht::fmt("%s: HashFS entry %u payload at offset "
                                  "%llu size %llu outside file %llu",
                                  arc->src.path.c_str(), i,
                                  (unsigned long long)entry.data_offset,
                                  (unsigned long long)entry.info.zsize,
                                  (unsigned long long)arc->src.size));
            return false;
        }
        by_hash[entry.info.hash] = arc->entries.size();
        arc->entries.push_back(entry);
    }
    arc->kind = "hashfs1";
    /* Recover paths from directory listings (BFS from root). */
    auto root_it = by_hash.find(ht_cityhash64("", 0));
    if (root_it == by_hash.end())
        root_it = by_hash.find(ht_cityhash64("/", 1));
    if (root_it != by_hash.end()) {
        std::vector<std::pair<size_t, std::string>> queue;
        queue.push_back({root_it->second, ""});
        arc->entries[root_it->second].info.path_known = 1;
        std::snprintf(arc->entries[root_it->second].info.name,
                      sizeof(arc->entries[0].info.name), "%s", "");
        arc->entries[root_it->second].info.is_dir = 1;
        size_t visited_dirs = 0;
        for (size_t q = 0; q < queue.size(); q++) {
            if (++visited_dirs > ht::kMaxEntries) break;
            auto [idx, dir_path] = queue[q];
            std::vector<uint8_t> listing;
            if (read_hashfs_entry(arc, arc->entries[idx], listing) != HT_OK)
                continue; /* keep orphans; error stays in ht_last_error */
            std::string text(listing.begin(), listing.end());
            size_t pos = 0;
            while (pos < text.size()) {
                size_t eol = text.find('\n', pos);
                if (eol == std::string::npos) eol = text.size();
                std::string line = text.substr(pos, eol - pos);
                pos = eol + 1;
                while (!line.empty() &&
                       (line.back() == '\r' || line.back() == ' '))
                    line.pop_back();
                if (line.empty()) continue;
                bool is_dir = line[0] == '*';
                std::string child = is_dir ? line.substr(1) : line;
                if (child.empty() || !ht::path_is_safe(child)) continue;
                std::string full =
                    dir_path.empty() ? child : dir_path + "/" + child;
                uint64_t h = ht_cityhash64(full.data(), full.size());
                auto it = by_hash.find(h);
                if (it == by_hash.end()) continue;
                ArcEntry &ce = arc->entries[it->second];
                if (!ce.info.path_known) {
                    ce.info.path_known = 1;
                    ce.info.is_dir = is_dir ? 1 : ce.info.is_dir;
                    std::snprintf(ce.info.name, sizeof(ce.info.name), "%s",
                                  full.c_str());
                    if (is_dir) queue.push_back({it->second, full});
                }
            }
        }
        ht_clear_error();
    }
    return true;
}

int read_hashfs_entry(ht_archive *arc, const ArcEntry &entry,
                      std::vector<uint8_t> &out) {
    std::vector<uint8_t> raw;
    if (!arc->src.read_range(entry.data_offset, (size_t)entry.info.zsize,
                             raw, "HashFS payload"))
        return HT_ERR_FORMAT;
    if (entry.info.flags & kHashFsCompressed) {
        int rc = ht::inflate_any(raw.data(), raw.size(),
                                 (size_t)entry.info.size, out);
        if (rc != HT_OK) return rc;
    } else {
        if (entry.info.zsize != entry.info.size && entry.info.size != 0)
            return ht::set_error(HT_ERR_FORMAT,
                                 ht::fmt("%s: HashFS entry '%s' raw size "
                                         "mismatch (stored %llu, expected %llu)",
                                         arc->src.path.c_str(),
                                         entry.info.name,
                                         (unsigned long long)entry.info.zsize,
                                         (unsigned long long)entry.info.size));
        out = std::move(raw);
        out.resize((size_t)entry.info.size);
    }
    if (entry.info.crc32 != 0) {
        uint32_t crc = ht_crc32(out.data(), out.size());
        if (crc != entry.info.crc32)
            return ht::set_error(HT_ERR_FORMAT,
                                 ht::fmt("%s: HashFS CRC mismatch for '%s' "
                                         "(expected %08x, actual %08x)",
                                         arc->src.path.c_str(),
                                         entry.info.name, entry.info.crc32,
                                         crc));
    }
    return HT_OK;
}

ht_archive *open_archive_common(Source src) {
    ht_clear_error();
    if (src.size < 4) {
        ht::set_error(HT_ERR_FORMAT,
                      ht::fmt("%s: file too small (%llu bytes)",
                              src.path.c_str(),
                              (unsigned long long)src.size));
        return nullptr;
    }
    std::vector<uint8_t> head;
    if (!src.read_range(0, (size_t)std::min<uint64_t>(src.size, 64), head,
                        "header"))
        return nullptr;
    auto *arc = new ht_archive();
    arc->src = std::move(src);
    bool ok = false;
    if (head.size() >= 4 && std::memcmp(head.data(), "SCS#", 4) == 0) {
        uint16_t version = head.size() >= 6 ? ht::rd16(head.data() + 4) : 0;
        if (version == 2) {
            ht::set_error(HT_ERR_UNSUPPORTED,
                          ht::fmt("%s: HashFS v2 detected at offset 4; not "
                                  "supported in fase 1. Use the official "
                                  "scs_packer or an extracted folder.",
                                  arc->src.path.c_str()));
            delete arc;
            return nullptr;
        }
        if (version != 1) {
            ht::set_error(HT_ERR_UNSUPPORTED,
                          ht::fmt("%s: HashFS version %u at offset 4 not "
                                  "supported (only v1)",
                                  arc->src.path.c_str(), version));
            delete arc;
            return nullptr;
        }
        ok = parse_hashfs1(arc, head);
    } else if (head.size() >= 4 && head[0] == 'P' && head[1] == 'K') {
        ok = parse_zip(arc);
    } else {
        ht::set_error(HT_ERR_FORMAT,
                      ht::fmt("%s: not a ZIP .scs nor HashFS archive "
                              "(magic at offset 0: %02x %02x %02x %02x)",
                              arc->src.path.c_str(), head[0], head[1],
                              head[2], head[3]));
    }
    if (!ok) {
        delete arc;
        return nullptr;
    }
    return arc;
}
} // namespace

extern "C" {
ht_archive *ht_archive_open_path(const char *path) {
    if (!path) {
        ht::set_error(HT_ERR_INVALID, "ht_archive_open_path: NULL");
        return nullptr;
    }
    std::error_code ec;
    uint64_t size = fs::file_size(path, ec);
    if (ec) {
        ht::set_error(HT_ERR_IO, ht::fmt("cannot stat '%s'", path));
        return nullptr;
    }
    Source src;
    src.path = path;
    src.size = size;
    src.from_file = true;
    return open_archive_common(std::move(src));
}
ht_archive *ht_archive_open_memory(const uint8_t *data, size_t len,
                                   const char *name_hint) {
    if (!data) {
        ht::set_error(HT_ERR_INVALID, "ht_archive_open_memory: NULL");
        return nullptr;
    }
    Source src;
    src.mem.assign(data, data + len);
    src.path = name_hint ? name_hint : "<memory>";
    src.size = len;
    src.from_file = false;
    return open_archive_common(std::move(src));
}
void ht_archive_close(ht_archive *arc) { delete arc; }
const char *ht_archive_kind(const ht_archive *arc) {
    return arc ? arc->kind.c_str() : nullptr;
}
int ht_archive_entry_count(const ht_archive *arc) {
    return arc ? (int)arc->entries.size() : 0;
}
int ht_archive_entry(const ht_archive *arc, int index, ht_entry_info *out) {
    if (!arc || !out || index < 0 || (size_t)index >= arc->entries.size())
        return ht::set_error(HT_ERR_INVALID, "ht_archive_entry: bad index");
    *out = arc->entries[(size_t)index].info;
    return HT_OK;
}
int ht_archive_find(const ht_archive *arc, const char *path) {
    if (!arc || !path) return -1;
    std::string want = ht::normalize_path(path);
    for (size_t i = 0; i < arc->entries.size(); i++)
        if (want == arc->entries[i].info.name) return (int)i;
    return -1;
}
int ht_archive_read(const ht_archive *arc, int index, ht_buffer *out) {
    ht_clear_error();
    if (!arc || !out || index < 0 || (size_t)index >= arc->entries.size())
        return ht::set_error(HT_ERR_INVALID, "ht_archive_read: bad index");
    out->data = nullptr;
    out->len = 0;
    auto *mutable_arc = const_cast<ht_archive *>(arc);
    std::vector<uint8_t> data;
    int rc = arc->kind == "zip"
                 ? read_zip_entry(mutable_arc, arc->entries[(size_t)index], data)
                 : read_hashfs_entry(mutable_arc,
                                     arc->entries[(size_t)index], data);
    if (rc != HT_OK) return rc;
    out->data = (uint8_t *)std::malloc(data.size() ? data.size() : 1);
    if (!out->data) return ht::set_error(HT_ERR_LIMIT, "allocation failed");
    if (!data.empty()) std::memcpy(out->data, data.data(), data.size());
    out->len = data.size();
    return HT_OK;
}
int ht_archive_read_path(const ht_archive *arc, const char *path,
                         ht_buffer *out) {
    int idx = ht_archive_find(arc, path);
    if (idx < 0)
        return ht::set_error(HT_ERR_NOT_FOUND,
                             ht::fmt("'%s' not in archive", path ? path : "?"));
    return ht_archive_read(arc, idx, out);
}
} // extern "C"

/* ================= Virtual FS ================= */
namespace {
struct VfsEntry {
    ht_entry_info info{};
    std::string source;    /* folder path or archive path */
    std::string disk_path; /* folder entries */
    ht_archive *archive = nullptr;
    int archive_index = -1;
};
} // namespace

struct ht_vfs {
    std::vector<ht_archive *> archives; /* owned */
    std::map<std::string, VfsEntry> merged; /* overlay: later wins */
    std::vector<std::string> order;         /* sorted keys snapshot */
    /* LRU read cache */
    std::list<std::string> lru;
    std::unordered_map<std::string,
                       std::pair<std::vector<uint8_t>,
                                 std::list<std::string>::iterator>>
        cache;
    uint64_t cache_bytes = 0, cache_hits = 0, cache_misses = 0;
    static constexpr uint64_t kCacheCap = 64ull * 1024 * 1024;
    void clear_cache() {
        cache.clear();
        lru.clear();
        cache_bytes = 0;
    }
    void rebuild_order() {
        order.clear();
        for (auto &kv : merged) order.push_back(kv.first);
    }
    void cache_put(const std::string &key, const std::vector<uint8_t> &data) {
        if (data.size() > 16ull * 1024 * 1024) return;
        auto it = cache.find(key);
        if (it != cache.end()) {
            cache_bytes -= it->second.first.size();
            lru.erase(it->second.second);
            cache.erase(it);
        }
        while (cache_bytes + data.size() > kCacheCap && !lru.empty()) {
            const std::string victim = lru.back();
            auto vit = cache.find(victim);
            if (vit != cache.end()) {
                cache_bytes -= vit->second.first.size();
                cache.erase(vit);
            }
            lru.pop_back();
        }
        lru.push_front(key);
        cache[key] = {data, lru.begin()};
        cache_bytes += data.size();
    }
};

extern "C" {
ht_vfs *ht_vfs_create(void) { return new ht_vfs(); }
void ht_vfs_free(ht_vfs *vfs) {
    if (!vfs) return;
    for (auto *a : vfs->archives) ht_archive_close(a);
    delete vfs;
}
int ht_vfs_add_folder(ht_vfs *vfs, const char *path, int workers) {
    ht_clear_error();
    if (!vfs || !path) return ht::set_error(HT_ERR_INVALID, "add_folder: NULL");
    std::error_code ec;
    if (!fs::is_directory(path, ec))
        return ht::set_error(HT_ERR_IO,
                             ht::fmt("'%s' is not a folder", path));
    struct Found { std::string rel, disk; uint64_t size = 0; };
    std::vector<Found> found;
    for (auto it = fs::recursive_directory_iterator(
             path, fs::directory_options::skip_permission_denied, ec);
         !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        if (found.size() > ht::kMaxEntries)
            return ht::set_error(HT_ERR_LIMIT,
                                 ht::fmt("%s: over %zu files (limit)", path,
                                         ht::kMaxEntries));
        std::error_code ec2;
        if (!it->is_regular_file(ec2)) continue;
        fs::path rel = fs::relative(it->path(), path, ec2);
        if (ec2) continue;
        std::string rel_s = ht::normalize_path(rel.generic_string());
        if (!ht::path_is_safe(rel_s)) continue;
        found.push_back({rel_s, it->path().string(), 0});
    }
    /* Thread-pool stat pass (simple atomic work queue). */
    int nworkers = std::max(1, std::min(workers, 16));
    if (nworkers > 1 && found.size() > 64) {
        std::atomic<size_t> next{0};
        std::vector<std::thread> pool;
        for (int i = 0; i < nworkers; i++) {
            pool.emplace_back([&]() {
                for (;;) {
                    size_t idx = next.fetch_add(1);
                    if (idx >= found.size()) break;
                    std::error_code ec3;
                    found[idx].size = fs::file_size(found[idx].disk, ec3);
                    if (ec3) found[idx].size = 0;
                }
            });
        }
        for (auto &t : pool) t.join();
    } else {
        for (auto &f : found) {
            std::error_code ec3;
            f.size = fs::file_size(f.disk, ec3);
            if (ec3) f.size = 0;
        }
    }
    vfs->clear_cache();
    for (auto &f : found) {
        VfsEntry e;
        std::snprintf(e.info.name, sizeof(e.info.name), "%s", f.rel.c_str());
        e.info.size = f.size;
        e.info.zsize = f.size;
        e.info.path_known = 1;
        e.source = path;
        e.disk_path = f.disk;
        vfs->merged[f.rel] = std::move(e); /* overlay wins */
    }
    vfs->rebuild_order();
    return HT_OK;
}
int ht_vfs_add_archive(ht_vfs *vfs, const char *path) {
    ht_clear_error();
    if (!vfs || !path) return ht::set_error(HT_ERR_INVALID, "add_archive: NULL");
    ht_archive *arc = ht_archive_open_path(path);
    if (!arc) return ht_last_error_code();
    vfs->archives.push_back(arc);
    vfs->clear_cache();
    for (int i = 0; i < ht_archive_entry_count(arc); i++) {
        ht_entry_info info;
        if (ht_archive_entry(arc, i, &info) != HT_OK) continue;
        if (info.is_dir || !info.path_known || info.name[0] == 0) continue;
        VfsEntry e;
        e.info = info;
        e.source = path;
        e.archive = arc;
        e.archive_index = i;
        vfs->merged[info.name] = std::move(e);
    }
    vfs->rebuild_order();
    return HT_OK;
}
int ht_vfs_entry_count(const ht_vfs *vfs) {
    return vfs ? (int)vfs->order.size() : 0;
}
int ht_vfs_entry(const ht_vfs *vfs, int index, ht_entry_info *out,
                 char *source, size_t source_cap) {
    if (!vfs || !out || index < 0 || (size_t)index >= vfs->order.size())
        return ht::set_error(HT_ERR_INVALID, "ht_vfs_entry: bad index");
    const VfsEntry &e = vfs->merged.at(vfs->order[(size_t)index]);
    *out = e.info;
    if (source && source_cap)
        std::snprintf(source, source_cap, "%s", e.source.c_str());
    return HT_OK;
}
int ht_vfs_exists(const ht_vfs *vfs, const char *path) {
    if (!vfs || !path) return 0;
    return vfs->merged.count(ht::normalize_path(path)) ? 1 : 0;
}
int ht_vfs_read(const ht_vfs *vfs, const char *path, ht_buffer *out) {
    ht_clear_error();
    if (!vfs || !path || !out)
        return ht::set_error(HT_ERR_INVALID, "ht_vfs_read: NULL");
    out->data = nullptr;
    out->len = 0;
    std::string key = ht::normalize_path(path);
    auto *mv = const_cast<ht_vfs *>(vfs);
    auto cit = mv->cache.find(key);
    if (cit != mv->cache.end()) {
        mv->cache_hits++;
        mv->lru.erase(cit->second.second);
        mv->lru.push_front(key);
        cit->second.second = mv->lru.begin();
        const auto &data = cit->second.first;
        out->data = (uint8_t *)std::malloc(data.size() ? data.size() : 1);
        if (!out->data) return ht::set_error(HT_ERR_LIMIT, "allocation failed");
        if (!data.empty()) std::memcpy(out->data, data.data(), data.size());
        out->len = data.size();
        return HT_OK;
    }
    mv->cache_misses++;
    auto it = vfs->merged.find(key);
    if (it == vfs->merged.end())
        return ht::set_error(HT_ERR_NOT_FOUND,
                             ht::fmt("'%s' not in virtual FS", key.c_str()));
    const VfsEntry &e = it->second;
    std::vector<uint8_t> data;
    if (e.archive) {
        ht_buffer buf{nullptr, 0};
        int rc = ht_archive_read(e.archive, e.archive_index, &buf);
        if (rc != HT_OK) return rc;
        data.assign(buf.data, buf.data + buf.len);
        ht_buffer_free(&buf);
    } else {
        int status = HT_OK;
        data = ht::read_whole_file(e.disk_path.c_str(), status);
        if (status != HT_OK) return status;
        if (data.size() > ht::kMaxEntryBytes)
            return ht::set_error(HT_ERR_LIMIT,
                                 ht::fmt("%s: %zu bytes over entry limit",
                                         key.c_str(), data.size()));
    }
    mv->cache_put(key, data);
    out->data = (uint8_t *)std::malloc(data.size() ? data.size() : 1);
    if (!out->data) return ht::set_error(HT_ERR_LIMIT, "allocation failed");
    if (!data.empty()) std::memcpy(out->data, data.data(), data.size());
    out->len = data.size();
    return HT_OK;
}
void ht_vfs_cache_stats(const ht_vfs *vfs, uint64_t *hits, uint64_t *misses,
                        uint64_t *bytes) {
    if (!vfs) return;
    if (hits) *hits = vfs->cache_hits;
    if (misses) *misses = vfs->cache_misses;
    if (bytes) *bytes = vfs->cache_bytes;
}
} // extern "C"

/* ================= def index ================= */
struct ht_def_index {
    std::vector<ht_def_entry> entries;
};
namespace {
struct IncludeCtx {
    ht_vfs *vfs;
    std::string current_dir;
};
int def_include(void *ctx, const char *path, char **out_text, size_t *out_len) {
    auto *ic = (IncludeCtx *)ctx;
    std::string p = ht::normalize_path(path);
    if (!p.empty() && p[0] == '/') p.erase(0, 1);
    std::vector<std::string> candidates = {p};
    if (!ic->current_dir.empty())
        candidates.push_back(ic->current_dir + "/" + p);
    for (auto &cand : candidates) {
        ht_buffer buf{nullptr, 0};
        if (ht_vfs_read(ic->vfs, cand.c_str(), &buf) == HT_OK) {
            *out_text = (char *)std::malloc(buf.len + 1);
            if (!*out_text) { ht_buffer_free(&buf); return HT_ERR_LIMIT; }
            std::memcpy(*out_text, buf.data, buf.len);
            (*out_text)[buf.len] = 0;
            *out_len = buf.len;
            ht_buffer_free(&buf);
            return HT_OK;
        }
    }
    return ht::set_error(HT_ERR_NOT_FOUND,
                         ht::fmt("@include \"%s\" not found in virtual FS", path));
}
} // namespace

extern "C" {
ht_def_index *ht_def_index_build(ht_vfs *vfs, int *out_errors) {
    ht_clear_error();
    if (out_errors) *out_errors = 0;
    if (!vfs) {
        ht::set_error(HT_ERR_INVALID, "ht_def_index_build: NULL vfs");
        return nullptr;
    }
    auto *idx = new ht_def_index();
    int errors = 0;
    for (int i = 0; i < ht_vfs_entry_count(vfs); i++) {
        ht_entry_info info;
        if (ht_vfs_entry(vfs, i, &info, nullptr, 0) != HT_OK) continue;
        std::string path = info.name;
        /* def ricorsivo .sii including multi-file def/<base>.<mod>.sii */
        if (path.rfind("def/", 0) != 0 || !ht::ends_with_ci(path, ".sii"))
            continue;
        if (info.size > ht::kMaxTextBytes) { errors++; continue; }
        ht_buffer buf{nullptr, 0};
        if (ht_vfs_read(vfs, path.c_str(), &buf) != HT_OK) { errors++; continue; }
        IncludeCtx ic{vfs, ""};
        size_t slash = path.rfind('/');
        if (slash != std::string::npos) ic.current_dir = path.substr(0, slash);
        ht_sii_doc *doc = ht_sii_parse((const char *)buf.data, buf.len,
                                       path.c_str(), def_include, &ic);
        ht_buffer_free(&buf);
        if (!doc) { errors++; continue; }
        for (int u = 0; u < ht_sii_unit_count(doc); u++) {
            if (idx->entries.size() > ht::kMaxUnits) break;
            ht_def_entry e{};
            std::snprintf(e.klass, sizeof(e.klass), "%s",
                          ht_sii_unit_class(doc, u));
            std::snprintf(e.unit, sizeof(e.unit), "%s",
                          ht_sii_unit_name(doc, u));
            std::snprintf(e.source, sizeof(e.source), "%s", path.c_str());
            const char *name = ht_sii_get(doc, u, "name");
            if (!name) name = ht_sii_get(doc, u, "city_name");
            if (name) std::snprintf(e.name, sizeof(e.name), "%s", name);
            const char *ref = nullptr;
            for (const char *key :
                 {"model", "prefab", "country", "look", "variant", "data_path"})
                if (!ref) ref = ht_sii_get(doc, u, key);
            if (ref) std::snprintf(e.ref, sizeof(e.ref), "%s", ref);
            idx->entries.push_back(e);
        }
        ht_sii_free(doc);
    }
    if (out_errors) *out_errors = errors;
    ht_clear_error();
    return idx;
}
void ht_def_index_free(ht_def_index *idx) { delete idx; }
int ht_def_index_count(const ht_def_index *idx) {
    return idx ? (int)idx->entries.size() : 0;
}
int ht_def_index_entry(const ht_def_index *idx, int index, ht_def_entry *out) {
    if (!idx || !out || index < 0 || (size_t)index >= idx->entries.size())
        return ht::set_error(HT_ERR_INVALID, "ht_def_index_entry: bad index");
    *out = idx->entries[(size_t)index];
    return HT_OK;
}
int ht_def_index_count_class(const ht_def_index *idx, const char *klass) {
    if (!idx || !klass) return 0;
    int n = 0;
    for (auto &e : idx->entries)
        if (std::strcmp(e.klass, klass) == 0) n++;
    return n;
}
} // extern "C"
