/* HTool core: format detection, map sectors, PMD/PMG/PPD diagnostics,
 * generic inspection report, core self-test.
 * Sector layout (docs/FORMATS.md): header 16 B (u32 version, u32 flags,
 * u64 reserved), u32 item_count, items, u32 node_count, nodes.
 * Item: u32 type, u64 uid, 57 B kdop bounds, type-specific tail.
 * Unknown versions/item types are hard errors with the exact offset. */
#include "internal.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace {
constexpr uint32_t kSectorVersion = 1; /* only supported layout version */
constexpr size_t kKdopBytes = 57;
constexpr size_t kMaxSectorItems = 1000000;
constexpr size_t kMaxSectorNodes = 1000000;

std::vector<std::string> scan_strings(const uint8_t *data, size_t len,
                                      size_t min_len = 4) {
    std::vector<std::string> out;
    std::string cur;
    for (size_t i = 0; i <= len; i++) {
        uint8_t c = i < len ? data[i] : 0;
        if (c >= 0x20 && c < 0x7F) cur += (char)c;
        else {
            if (cur.size() >= min_len) out.push_back(cur);
            cur.clear();
            if (out.size() > 10000) break;
        }
    }
    return out;
}
std::vector<std::string> strings_with_suffix(const uint8_t *data, size_t len,
                                             const char *suffix) {
    std::vector<std::string> out;
    for (auto &s : scan_strings(data, len)) {
        std::string low = ht::lower(s);
        size_t pos = 0;
        while ((pos = low.find(suffix, pos)) != std::string::npos) {
            size_t begin = pos;
            while (begin > 0 &&
                   (std::isalnum((unsigned char)s[begin - 1]) ||
                    s[begin - 1] == '/' || s[begin - 1] == '_' ||
                    s[begin - 1] == '.' || s[begin - 1] == '-'))
                begin--;
            out.push_back(s.substr(begin, pos + std::strlen(suffix) - begin));
            pos += std::strlen(suffix);
        }
    }
    return out;
}
bool starts_with_text(const uint8_t *data, size_t len, const char *prefix) {
    size_t i = 0;
    if (len >= 3 && data[0] == 0xEF && data[1] == 0xBB && data[2] == 0xBF) i = 3;
    while (i < len && (data[i] == ' ' || data[i] == '\t' || data[i] == '\r' ||
                       data[i] == '\n'))
        i++;
    size_t n = std::strlen(prefix);
    return len - i >= n && std::memcmp(data + i, prefix, n) == 0;
}
bool mostly_printable(const uint8_t *data, size_t len) {
    if (!len) return false;
    size_t n = std::min(len, (size_t)4096), good = 0;
    for (size_t i = 0; i < n; i++)
        if ((data[i] >= 0x20 && data[i] < 0x7F) || data[i] == '\n' ||
            data[i] == '\r' || data[i] == '\t' || data[i] >= 0x80)
            good++;
    return good * 100 / n >= 95;
}
} // namespace

extern "C" {
const char *ht_format_name(int format) {
    switch (format) {
    case HT_FMT_ZIP_SCS: return "ZIP .scs";
    case HT_FMT_HASHFS1: return "HashFS v1";
    case HT_FMT_HASHFS2: return "HashFS v2";
    case HT_FMT_SII_TEXT: return "SII testuale";
    case HT_FMT_SII_BINARY: return "SII binario/cifrato";
    case HT_FMT_MAT: return "materiale .mat";
    case HT_FMT_TOBJ_TEXT: return "TOBJ testuale";
    case HT_FMT_TOBJ_BINARY: return "TOBJ binario";
    case HT_FMT_DDS: return "DDS";
    case HT_FMT_PMD: return "PMD";
    case HT_FMT_PMG: return "PMG";
    case HT_FMT_PPD: return "PPD";
    case HT_FMT_MAP_BASE: return "settore mappa .base";
    case HT_FMT_MAP_AUX: return "settore mappa .aux";
    case HT_FMT_MAP_MBD: return "settore mappa .mbd";
    case HT_FMT_TEXT: return "testo";
    default: return "sconosciuto";
    }
}
int ht_detect_format(const uint8_t *data, size_t len, const char *name_hint,
                     ht_format_info *out) {
    ht_clear_error();
    if (!out) return ht::set_error(HT_ERR_INVALID, "ht_detect_format: NULL out");
    std::memset(out, 0, sizeof(*out));
    out->format = HT_FMT_UNKNOWN;
    out->support_level = 0;
    std::string name = name_hint ? ht::lower(name_hint) : "";
    auto set = [&](int fmt, int support, uint32_t version, const char *detail) {
        out->format = fmt;
        out->support_level = support;
        out->version = version;
        std::snprintf(out->detail, sizeof(out->detail), "%s", detail);
        return HT_OK;
    };
    if (!data || len == 0)
        return set(HT_FMT_UNKNOWN, 0, 0, "file vuoto");
    if (len >= 4 && std::memcmp(data, "SCS#", 4) == 0) {
        uint32_t v = len >= 6 ? ht::rd16(data + 4) : 0;
        if (v == 1)
            return set(HT_FMT_HASHFS1, 1, 1,
                       "HashFS v1 sola lettura (layout community, CITY)");
        if (v == 2)
            return set(HT_FMT_HASHFS2, 0, 2,
                       "HashFS v2 rilevato: non supportato, usa scs_packer "
                       "ufficiale o cartella estratta");
        return set(HT_FMT_HASHFS1, 0, v, "HashFS versione sconosciuta");
    }
    if (len >= 4 && data[0] == 'P' && data[1] == 'K' && data[2] == 3 &&
        data[3] == 4)
        return set(HT_FMT_ZIP_SCS, 2, 0, "archivio ZIP (STORE/DEFLATE)");
    if (len >= 4 && (std::memcmp(data, "ScsC", 4) == 0 ||
                     std::memcmp(data, "BSII", 4) == 0))
        return set(HT_FMT_SII_BINARY, 0, 0,
                   "SII binario/cifrato rilevato: non supportato, nessun bypass");
    if (len >= 4 && std::memcmp(data, "DDS ", 4) == 0)
        return set(HT_FMT_DDS, 2, 0, "texture DDS legacy/DX10");
    if (len >= 4) {
        uint32_t magic = ht::rd32(data);
        if (magic == 0x506d6713u || magic == 0x506d6714u ||
            magic == 0x506d6715u)
            return set(HT_FMT_PMG, 1, magic & 0xFF,
                       "PMG: rilevamento/diagnostica, geometria non decodificata");
    }
    if (starts_with_text(data, len, "SiiNunit"))
        return set(HT_FMT_SII_TEXT, 2, 0, "SII testuale completo");
    if (ht::ends_with_ci(name, ".mat") && mostly_printable(data, len))
        return set(HT_FMT_MAT, 2, 0, "materiale .mat testuale");
    if (ht::ends_with_ci(name, ".tobj")) {
        if (starts_with_text(data, len, "map"))
            return set(HT_FMT_TOBJ_TEXT, 2, 0, "TOBJ testuale completo");
        return set(HT_FMT_TOBJ_BINARY, 1, 0,
                   "TOBJ binario: solo euristica percorsi .dds (bassa confidenza)");
    }
    if (ht::ends_with_ci(name, ".pmd") && len >= 4) {
        uint32_t v = ht::rd32(data);
        return set(HT_FMT_PMD, v == 4 ? 1 : 0, v,
                   v == 4 ? "PMD v4: diagnostica + euristica .mat"
                          : "PMD versione non supportata (solo v4 diagnostica)");
    }
    if (ht::ends_with_ci(name, ".ppd") && len >= 4) {
        uint32_t v = ht::rd32(data);
        bool ok = v >= 21 && v <= 24;
        return set(HT_FMT_PPD, ok ? 1 : 0, v,
                   ok ? "PPD v21-24: rilevamento/metadati def"
                      : "PPD versione fuori da v21-24: non supportata");
    }
    if (ht::ends_with_ci(name, ".base"))
        return set(HT_FMT_MAP_BASE, 1, len >= 4 ? ht::rd32(data) : 0,
                   "settore .base (layout documentato, versione esplicita)");
    if (ht::ends_with_ci(name, ".aux"))
        return set(HT_FMT_MAP_AUX, 1, len >= 4 ? ht::rd32(data) : 0,
                   "settore .aux (layout documentato, versione esplicita)");
    if (ht::ends_with_ci(name, ".mbd"))
        return set(HT_FMT_MAP_MBD, 1, len >= 4 ? ht::rd32(data) : 0,
                   "settore .mbd (header/conteggi)");
    if (ht::ends_with_ci(name, ".sii") || ht::ends_with_ci(name, ".sui") ||
        ht::ends_with_ci(name, ".def"))
        return set(mostly_printable(data, len) ? HT_FMT_SII_TEXT
                                              : HT_FMT_SII_BINARY,
                   mostly_printable(data, len) ? 2 : 0, 0,
                   mostly_printable(data, len) ? "SII testuale"
                                               : "SII non testuale");
    if (mostly_printable(data, len))
        return set(HT_FMT_TEXT, 2, 0, "testo generico");
    return set(HT_FMT_UNKNOWN, 0, 0, "formato non riconosciuto");
}
} // extern "C"

/* ================= map sectors ================= */
struct ht_map_sector {
    uint32_t version = 0;
    bool is_mbd = false;
    uint32_t mbd_items = 0, mbd_nodes = 0;
    std::vector<ht_map_item> items;
    std::vector<ht_map_node> nodes;
};

extern "C" {
ht_map_sector *ht_map_sector_parse(const uint8_t *data, size_t len,
                                   const char *name_hint) {
    ht_clear_error();
    std::string name = name_hint ? name_hint : "<sector>";
    if (!data) {
        ht::set_error(HT_ERR_INVALID, "ht_map_sector_parse: NULL");
        return nullptr;
    }
    ht::Reader r(data, len, name);
    uint32_t version = 0, flags = 0;
    uint64_t reserved = 0;
    if (!r.u32(version, "sector version") || !r.u32(flags, "sector flags") ||
        !r.u64(reserved, "sector reserved")) {
        return nullptr; /* header is 16 bytes */
    }
    (void)flags; (void)reserved;
    if (version != kSectorVersion) {
        ht::set_error(HT_ERR_UNSUPPORTED,
                      ht::fmt("%s: sector version %u at offset 0 not "
                              "supported (supported: %u only, layout in "
                              "docs/FORMATS.md)",
                              name.c_str(), version, kSectorVersion));
        return nullptr;
    }
    auto *sec = new ht_map_sector();
    sec->version = version;
    sec->is_mbd = ht::ends_with_ci(ht::lower(name), ".mbd");
    uint32_t item_count = 0;
    if (!r.u32(item_count, "item_count")) { delete sec; return nullptr; }
    if (item_count > kMaxSectorItems) {
        ht::set_error(HT_ERR_LIMIT,
                      ht::fmt("%s: item_count %u at offset 16 over limit %zu",
                              name.c_str(), item_count, kMaxSectorItems));
        delete sec;
        return nullptr;
    }
    if (sec->is_mbd) {
        uint32_t node_count = 0;
        if (!r.u32(node_count, "mbd node_count")) { delete sec; return nullptr; }
        sec->mbd_items = item_count;
        sec->mbd_nodes = node_count;
        return sec;
    }
    for (uint32_t i = 0; i < item_count; i++) {
        size_t item_at = r.pos;
        ht_map_item item{};
        if (!r.u32(item.type, "item type") || !r.u64(item.uid, "item uid") ||
            !r.skip(kKdopBytes, "item kdop bounds (57 B)")) {
            delete sec;
            return nullptr;
        }
        bool ok = true;
        switch (item.type) {
        case HT_MAP_ITEM_ROAD: {
            float length = 0;
            ok = r.u64(item.token, "road look token") &&
                 r.u64(item.node_uid[0], "road node 0") &&
                 r.u64(item.node_uid[1], "road node 1") &&
                 r.u32(item.flags, "road flags") &&
                 r.f32(length, "road length");
            break;
        }
        case HT_MAP_ITEM_PREFAB: {
            float yaw = 0;
            ok = r.u64(item.token, "prefab token") &&
                 r.u64(item.node_uid[0], "prefab node") &&
                 r.f32(item.x, "prefab x") && r.f32(item.y, "prefab y") &&
                 r.f32(item.z, "prefab z") && r.f32(yaw, "prefab yaw") &&
                 r.u32(item.flags, "prefab flags");
            break;
        }
        case HT_MAP_ITEM_MODEL: {
            float yaw = 0, scale = 0;
            ok = r.u64(item.token, "model token") &&
                 r.f32(item.x, "model x") && r.f32(item.y, "model y") &&
                 r.f32(item.z, "model z") && r.f32(yaw, "model yaw") &&
                 r.f32(scale, "model scale") &&
                 r.u32(item.flags, "model flags");
            break;
        }
        case HT_MAP_ITEM_CITY: {
            float radius = 0;
            ok = r.u64(item.token, "city token") &&
                 r.f32(item.x, "city x") && r.f32(item.y, "city y") &&
                 r.f32(item.z, "city z") &&
                 r.u32(item.flags, "city flags/population") &&
                 r.f32(radius, "city radius");
            break;
        }
        default:
            ht::set_error(HT_ERR_UNSUPPORTED,
                          ht::fmt("%s: unknown map item type 0x%02x at "
                                  "offset %zu (item %u of %u); refusing to "
                                  "guess a skip size",
                                  name.c_str(), item.type, item_at, i,
                                  item_count));
            delete sec;
            return nullptr;
        }
        if (!ok) { delete sec; return nullptr; }
        if (!std::isfinite(item.x) || !std::isfinite(item.y) ||
            !std::isfinite(item.z)) {
            ht::set_error(HT_ERR_FORMAT,
                          ht::fmt("%s: non-finite item position at offset %zu",
                                  name.c_str(), item_at));
            delete sec;
            return nullptr;
        }
        sec->items.push_back(item);
    }
    size_t node_count_at = r.pos;
    uint32_t node_count = 0;
    if (!r.u32(node_count, "node_count")) { delete sec; return nullptr; }
    if (node_count > kMaxSectorNodes) {
        ht::set_error(HT_ERR_LIMIT,
                      ht::fmt("%s: node_count %u at offset %zu over limit %zu",
                              name.c_str(), node_count, node_count_at,
                              kMaxSectorNodes));
        delete sec;
        return nullptr;
    }
    for (uint32_t i = 0; i < node_count; i++) {
        ht_map_node node{};
        if (!r.u64(node.uid, "node uid") || !r.f32(node.x, "node x") ||
            !r.f32(node.y, "node y") || !r.f32(node.z, "node z") ||
            !r.u32(node.flags, "node flags") ||
            !r.u64(node.forward_item, "node forward item") ||
            !r.u64(node.backward_item, "node backward item")) {
            delete sec;
            return nullptr;
        }
        if (!std::isfinite(node.x) || !std::isfinite(node.y) ||
            !std::isfinite(node.z)) {
            ht::set_error(HT_ERR_FORMAT,
                          ht::fmt("%s: non-finite node position (node %u)",
                                  name.c_str(), i));
            delete sec;
            return nullptr;
        }
        sec->nodes.push_back(node);
    }
    if (r.pos != len) {
        ht::set_error(HT_ERR_FORMAT,
                      ht::fmt("%s: %zu trailing bytes at offset %zu after "
                              "nodes (expected EOF at %zu)",
                              name.c_str(), len - r.pos, r.pos, len));
        delete sec;
        return nullptr;
    }
    return sec;
}
void ht_map_sector_free(ht_map_sector *sec) { delete sec; }
uint32_t ht_map_sector_version(const ht_map_sector *sec) {
    return sec ? sec->version : 0;
}
int ht_map_sector_item_count(const ht_map_sector *sec) {
    return sec ? (int)sec->items.size() : 0;
}
int ht_map_sector_item(const ht_map_sector *sec, int index, ht_map_item *out) {
    if (!sec || !out || index < 0 || (size_t)index >= sec->items.size())
        return ht::set_error(HT_ERR_INVALID, "ht_map_sector_item: bad index");
    *out = sec->items[(size_t)index];
    return HT_OK;
}
int ht_map_sector_node_count(const ht_map_sector *sec) {
    return sec ? (int)sec->nodes.size() : 0;
}
int ht_map_sector_node(const ht_map_sector *sec, int index, ht_map_node *out) {
    if (!sec || !out || index < 0 || (size_t)index >= sec->nodes.size())
        return ht::set_error(HT_ERR_INVALID, "ht_map_sector_node: bad index");
    *out = sec->nodes[(size_t)index];
    return HT_OK;
}
int ht_map_sector_count_type(const ht_map_sector *sec, uint32_t type) {
    if (!sec) return 0;
    int n = 0;
    for (auto &i : sec->items)
        if (i.type == type) n++;
    return n;
}

/* ================= model diagnostics ================= */
int ht_model_diagnose(const uint8_t *data, size_t len, const char *name_hint,
                      ht_model_diag *out) {
    ht_clear_error();
    if (!data || !out)
        return ht::set_error(HT_ERR_INVALID, "ht_model_diagnose: NULL");
    std::memset(out, 0, sizeof(*out));
    ht_format_info fi;
    ht_detect_format(data, len, name_hint, &fi);
    out->format = fi.format;
    out->version = fi.version;
    out->support_level = fi.support_level;
    if (fi.format == HT_FMT_PMD) {
        auto mats = strings_with_suffix(data, len, ".mat");
        out->mat_ref_count = (int)mats.size();
        if (!mats.empty())
            std::snprintf(out->first_mat, sizeof(out->first_mat), "%s",
                          mats[0].c_str());
        std::snprintf(out->detail, sizeof(out->detail),
                      "PMD v%u: diagnostica, %d riferimenti .mat da euristica "
                      "stringhe dichiarata%s%s. Geometria nel .pmg compagno, "
                      "non decodificata in fase 1.",
                      fi.version, out->mat_ref_count,
                      mats.empty() ? "" : ", primo: ",
                      mats.empty() ? "" : mats[0].c_str());
        return fi.support_level ? HT_OK : HT_ERR_UNSUPPORTED;
    }
    if (fi.format == HT_FMT_PMG) {
        auto mats = strings_with_suffix(data, len, ".mat");
        out->mat_ref_count = (int)mats.size();
        if (!mats.empty())
            std::snprintf(out->first_mat, sizeof(out->first_mat), "%s",
                          mats[0].c_str());
        std::snprintf(out->detail, sizeof(out->detail),
                      "PMG magic 0x506d67%02x: versione rilevata, parser "
                      "geometria NON validato su fixture reali, quindi "
                      "sperimentale/dichiarato: nessun offset inventato, "
                      "viewer usa fallback procedurale. Stringhe .mat "
                      "euristiche: %d.",
                      fi.version, out->mat_ref_count);
        return HT_OK;
    }
    if (fi.format == HT_FMT_PPD) {
        auto refs = strings_with_suffix(data, len, ".sii");
        auto pmgs = strings_with_suffix(data, len, ".pmg");
        std::snprintf(out->detail, sizeof(out->detail),
                      "PPD v%u: rilevamento/metadati, riferimenti def .sii "
                      "euristici %zu, .pmg %zu. Geometria prefab non "
                      "decodificata in fase 1.",
                      fi.version, refs.size(), pmgs.size());
        return fi.support_level ? HT_OK : HT_ERR_UNSUPPORTED;
    }
    std::snprintf(out->detail, sizeof(out->detail), "%s", fi.detail);
    return HT_ERR_UNSUPPORTED;
}

/* ================= inspection report ================= */
size_t ht_inspect_bytes(const uint8_t *data, size_t len, const char *name_hint,
                        char *out, size_t out_cap) {
    if (!out || out_cap == 0) return 0;
    out[0] = 0;
    std::string report;
    auto line = [&](const std::string &s) { report += s; report += "\n"; };
    ht_format_info fi;
    ht_detect_format(data, len, name_hint, &fi);
    line(ht::fmt("File: %s (%zu byte)", name_hint ? name_hint : "?", len));
    line(ht::fmt("Formato: %s, supporto %s, versione %u",
                 ht_format_name(fi.format),
                 fi.support_level == 2 ? "completo"
                 : fi.support_level == 1 ? "parziale/diagnostica"
                                         : "rilevato/non supportato",
                 fi.version));
    line(fi.detail);
    if (!data || len == 0) {
        std::snprintf(out, out_cap, "%s", report.c_str());
        return std::min(report.size(), out_cap - 1);
    }
    switch (fi.format) {
    case HT_FMT_SII_TEXT:
    case HT_FMT_MAT: {
        ht_sii_doc *doc = ht_sii_parse((const char *)data, len, name_hint,
                                       nullptr, nullptr);
        if (!doc) {
            line(std::string("Errore parser: ") + ht_last_error());
            break;
        }
        line(ht::fmt("Unita': %d", ht_sii_unit_count(doc)));
        for (int u = 0; u < ht_sii_unit_count(doc) && u < 40; u++) {
            line(ht::fmt("  %s : %s (%d attributi)", ht_sii_unit_class(doc, u),
                         ht_sii_unit_name(doc, u), ht_sii_attr_count(doc, u)));
            for (int a = 0; a < ht_sii_attr_count(doc, u) && a < 24; a++) {
                const char *text = nullptr;
                ht_sii_attr_value(doc, u, a, 0, &text, nullptr);
                int elems = ht_sii_attr_elem_count(doc, u, a);
                line(ht::fmt("    %s%s: %s", ht_sii_attr_name(doc, u, a),
                             elems > 1 ? ht::fmt("[%d]", elems).c_str() : "",
                             text ? text : ""));
            }
        }
        if (fi.format == HT_FMT_MAT) {
            line(ht::fmt("Effetto: %s", ht_mat_effect(doc) ? ht_mat_effect(doc) : "?"));
            for (int i = 0; i < ht_mat_texture_count(doc); i++)
                line(ht::fmt("  texture[%d]: %s", i, ht_mat_texture_path(doc, i)));
        }
        ht_sii_free(doc);
        break;
    }
    case HT_FMT_TOBJ_TEXT:
    case HT_FMT_TOBJ_BINARY: {
        ht_tobj_info ti;
        if (ht_tobj_parse(data, len, &ti) == HT_OK) {
            line(ti.detail);
            if (ti.addr[0]) line(std::string("addr: ") + ti.addr);
            line(ht::fmt("Confidenza: %s",
                         ti.confidence == 2 ? "parser testuale" : "euristica bassa"));
        } else line(std::string("Errore: ") + ht_last_error());
        break;
    }
    case HT_FMT_DDS: {
        ht_dds_info di;
        if (ht_dds_parse(data, len, &di) == HT_OK) {
            line(di.detail);
            for (uint32_t m = 0; m < di.mip_count; m++) {
                uint32_t w, h;
                uint64_t sz = ht_dds_mip_size(&di, m, &w, &h);
                line(ht::fmt("  mip %u: %ux%u, %llu B", m, w, h,
                             (unsigned long long)sz));
            }
            ht_buffer rgba{nullptr, 0};
            uint32_t w, h;
            if (ht_dds_decode_rgba(data, len, 0, &rgba, &w, &h) == HT_OK) {
                uint64_t sum = 0;
                for (size_t i = 0; i < rgba.len; i += 4)
                    sum += rgba.data[i] + rgba.data[i + 1] + rgba.data[i + 2];
                line(ht::fmt("Anteprima CPU mip0 decodificata: %ux%u RGBA, "
                             "luminosita' media %.1f",
                             w, h, rgba.len ? (double)sum / (rgba.len / 4 * 3) : 0));
                ht_buffer_free(&rgba);
            } else {
                line(std::string("Decode CPU: ") + ht_last_error());
            }
        } else line(std::string("Errore: ") + ht_last_error());
        break;
    }
    case HT_FMT_ZIP_SCS:
    case HT_FMT_HASHFS1:
    case HT_FMT_HASHFS2: {
        ht_archive *arc = ht_archive_open_memory(data, len, name_hint);
        if (!arc) {
            line(std::string("Errore archivio: ") + ht_last_error());
            break;
        }
        line(ht::fmt("Archivio %s: %d voci", ht_archive_kind(arc),
                     ht_archive_entry_count(arc)));
        int orphans = 0;
        for (int i = 0; i < ht_archive_entry_count(arc); i++) {
            ht_entry_info e;
            ht_archive_entry(arc, i, &e);
            if (!e.path_known) orphans++;
            if (i < 60)
                line(ht::fmt("  %-64.64s %10llu B%s", e.name,
                             (unsigned long long)e.size,
                             e.is_dir ? " [dir]" : ""));
        }
        if (orphans)
            line(ht::fmt("Voci HashFS orfane (percorso non recuperato): %d",
                         orphans));
        ht_archive_close(arc);
        break;
    }
    case HT_FMT_MAP_BASE:
    case HT_FMT_MAP_AUX:
    case HT_FMT_MAP_MBD: {
        ht_map_sector *sec = ht_map_sector_parse(data, len, name_hint);
        if (!sec) {
            line(std::string("Errore settore: ") + ht_last_error());
            break;
        }
        line(ht::fmt("Settore v%u: %d item (road %d, prefab %d, model %d, "
                     "city %d), %d nodi",
                     ht_map_sector_version(sec), ht_map_sector_item_count(sec),
                     ht_map_sector_count_type(sec, HT_MAP_ITEM_ROAD),
                     ht_map_sector_count_type(sec, HT_MAP_ITEM_PREFAB),
                     ht_map_sector_count_type(sec, HT_MAP_ITEM_MODEL),
                     ht_map_sector_count_type(sec, HT_MAP_ITEM_CITY),
                     ht_map_sector_node_count(sec)));
        for (int i = 0; i < ht_map_sector_item_count(sec) && i < 40; i++) {
            ht_map_item it;
            ht_map_sector_item(sec, i, &it);
            line(ht::fmt("  item 0x%02x uid %llu token %016llx pos %.1f,%.1f,%.1f",
                         it.type, (unsigned long long)it.uid,
                         (unsigned long long)it.token, it.x, it.y, it.z));
        }
        ht_map_sector_free(sec);
        break;
    }
    case HT_FMT_PMD:
    case HT_FMT_PMG:
    case HT_FMT_PPD: {
        ht_model_diag diag;
        ht_model_diagnose(data, len, name_hint, &diag);
        line(diag.detail);
        break;
    }
    case HT_FMT_TEXT: {
        std::string text((const char *)data, std::min(len, (size_t)4096));
        line("--- anteprima testo ---");
        size_t pos = 0;
        int lines = 0;
        while (pos < text.size() && lines < 40) {
            size_t eol = text.find('\n', pos);
            if (eol == std::string::npos) eol = text.size();
            line(text.substr(pos, std::min(eol - pos, (size_t)160)));
            pos = eol + 1;
            lines++;
        }
        break;
    }
    default:
        break;
    }
    /* Hex head with offsets, always available in the inspector. */
    line("--- hex (primi 256 byte) ---");
    for (size_t off = 0; off < std::min(len, (size_t)256); off += 16) {
        std::string row = ht::fmt("%08zx  ", off);
        std::string ascii;
        for (size_t i = 0; i < 16; i++) {
            if (off + i < len) {
                row += ht::fmt("%02x ", data[off + i]);
                ascii += (data[off + i] >= 0x20 && data[off + i] < 0x7F)
                             ? (char)data[off + i]
                             : '.';
            } else row += "   ";
        }
        line(row + " " + ascii);
    }
    std::snprintf(out, out_cap, "%s", report.c_str());
    return std::min(report.size(), out_cap - 1);
}

/* ================= self-test ================= */
int ht_selftest(void) {
    int fails = 0;
    auto check = [&](const char *name, bool cond) {
        std::printf("%s core: %s\n", cond ? "OK  " : "FAIL", name);
        if (!cond) fails++;
    };
    check("cityhash64 empty vector",
          ht_cityhash64("", 0) == 0x9ae16a3b2f90404fULL);
    check("cityhash64 path differs",
          ht_cityhash64("def/city.sii", 12) != ht_cityhash64("def/country.sii", 15));
    check("crc32 check value", ht_crc32("123456789", 9) == 0xCBF43926u);
    check("zlib presence declared", ht_has_zlib() == 0 || ht_has_zlib() == 1);
    const char *sii =
        "SiiNunit\n{\ncity_data : city.milano {\n name: \"Milano\"\n"
        " country: country.italy\n population: 1400000\n"
        " map_x: 12.5\n capital: false\n pos: (1, 2, 3)\n"
        " links[]: city.roma\n links[1]: city.torino\n}\n}\n";
    ht_sii_doc *doc = ht_sii_parse(sii, std::strlen(sii), "selftest.sii",
                                   nullptr, nullptr);
    check("sii parse", doc && ht_sii_unit_count(doc) == 1);
    check("sii attrs", doc && ht_sii_get(doc, 0, "name") &&
                           std::strcmp(ht_sii_get(doc, 0, "name"), "Milano") == 0);
    if (doc) ht_sii_free(doc);
    const char *binary_sii = "ScsC....";
    check("binary sii refused",
          ht_sii_parse(binary_sii, 8, "x.sii", nullptr, nullptr) == nullptr &&
              ht_last_error_code() == HT_ERR_UNSUPPORTED);
    /* Synthetic sector: 1 road + 1 city + 2 nodes. */
    std::vector<uint8_t> sec;
    auto put32 = [&](uint32_t v) {
        for (int i = 0; i < 4; i++) sec.push_back((uint8_t)(v >> (8 * i)));
    };
    auto put64 = [&](uint64_t v) {
        for (int i = 0; i < 8; i++) sec.push_back((uint8_t)(v >> (8 * i)));
    };
    auto putf = [&](float f) {
        uint32_t v;
        std::memcpy(&v, &f, 4);
        put32(v);
    };
    put32(1); put32(0); put64(0); /* header 16 */
    put32(2);                     /* items */
    put32(HT_MAP_ITEM_ROAD); put64(100);
    for (int i = 0; i < 57; i++) sec.push_back(0);
    put64(0xABC); put64(1); put64(2); put32(0); putf(120.0f);
    put32(HT_MAP_ITEM_CITY); put64(101);
    for (int i = 0; i < 57; i++) sec.push_back(0);
    put64(0xDEF); putf(10); putf(0); putf(20); put32(1000); putf(5);
    put32(2); /* nodes */
    put64(1); putf(0); putf(0); putf(0); put32(0); put64(100); put64(0);
    put64(2); putf(100); putf(0); putf(50); put32(0); put64(0); put64(100);
    ht_map_sector *parsed =
        ht_map_sector_parse(sec.data(), sec.size(), "selftest.base");
    check("sector synthetic parse",
          parsed && ht_map_sector_item_count(parsed) == 2 &&
              ht_map_sector_node_count(parsed) == 2 &&
              ht_map_sector_count_type(parsed, HT_MAP_ITEM_CITY) == 1);
    if (parsed) ht_map_sector_free(parsed);
    sec[20] = 0x7F; /* corrupt first item type */
    check("sector unknown item refused with offset",
          ht_map_sector_parse(sec.data(), sec.size(), "selftest.base") ==
                  nullptr &&
              std::strstr(ht_last_error(), "offset 20") != nullptr);
    std::printf("core selftest: %d failures\n", fails);
    return fails;
}
} // extern "C"
