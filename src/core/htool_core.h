/* HTool core: original ETS2 format parsers (C++20 implementation).
 *
 * Stable C API: opaque handles, no exceptions cross this boundary.
 * On failure functions return NULL/0/HT_ERR_* and ht_last_error() holds a
 * message with file/offset/expected/actual where applicable.
 *
 * Honesty contract (see docs/FORMATS.md):
 *  - ZIP .scs (STORE/DEFLATE), textual SII/SUI, textual .mat/.tobj and
 *    DDS headers are fully parsed.
 *  - HashFS v1 is read-only, community-documented layout; HashFS v2 is
 *    detected and refused (use the official scs_packer / extracted folder).
 *  - Binary/encrypted SII is detected and refused (no bypass, no keys).
 *  - PMD v4 / PMG / PPD and binary TOBJ are diagnostics + declared
 *    heuristics, not geometry decoders.
 *  - Map sectors follow the documented layout in docs/FORMATS.md with
 *    explicit supported versions; unknown item types/versions are hard
 *    errors with the exact offset, never guessed skips.
 * No SCS assets are bundled or required.
 */
#ifndef HTOOL_CORE_H
#define HTOOL_CORE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    HT_OK = 0,
    HT_ERR_INVALID = 1,     /* bad argument / path traversal attempt */
    HT_ERR_IO = 2,          /* file could not be read */
    HT_ERR_FORMAT = 3,      /* corrupt / truncated data */
    HT_ERR_UNSUPPORTED = 4, /* recognised but deliberately not supported */
    HT_ERR_LIMIT = 5,       /* safety limit hit (count/alloc/ratio) */
    HT_ERR_NOT_FOUND = 6
} ht_status;

const char *ht_version(void);
int ht_has_zlib(void); /* 1 when DEFLATE entries can be inflated */
const char *ht_last_error(void);
int ht_last_error_code(void);
void ht_clear_error(void);

uint64_t ht_cityhash64(const void *data, size_t len);
uint32_t ht_crc32(const void *data, size_t len);

/* Owned byte buffer returned by read APIs; release with ht_buffer_free. */
typedef struct { uint8_t *data; size_t len; } ht_buffer;
void ht_buffer_free(ht_buffer *buf);

/* ---------------- format detection ---------------- */
typedef enum {
    HT_FMT_UNKNOWN = 0, HT_FMT_ZIP_SCS, HT_FMT_HASHFS1, HT_FMT_HASHFS2,
    HT_FMT_SII_TEXT, HT_FMT_SII_BINARY, HT_FMT_MAT, HT_FMT_TOBJ_TEXT,
    HT_FMT_TOBJ_BINARY, HT_FMT_DDS, HT_FMT_PMD, HT_FMT_PMG, HT_FMT_PPD,
    HT_FMT_MAP_BASE, HT_FMT_MAP_AUX, HT_FMT_MAP_MBD, HT_FMT_TEXT
} ht_format;
/* support level: 2 full, 1 partial/diagnostic, 0 detected-only/refused */
typedef struct {
    int format;
    int support_level;
    uint32_t version; /* format version when known, else 0 */
    char detail[256];
} ht_format_info;
const char *ht_format_name(int format);
int ht_detect_format(const uint8_t *data, size_t len, const char *name_hint,
                     ht_format_info *out);

/* ---------------- SII / SUI / MAT (text) ---------------- */
typedef struct ht_sii_doc ht_sii_doc;
typedef enum {
    HT_VAL_STRING = 0, HT_VAL_TOKEN, HT_VAL_INT, HT_VAL_FLOAT,
    HT_VAL_BOOL, HT_VAL_TUPLE, HT_VAL_BLOCK
} ht_value_kind;
/* Resolver for @include "path": on success return HT_OK and set *out_text
 * to a malloc()-allocated buffer of *out_len bytes (core frees it). */
typedef int (*ht_include_fn)(void *ctx, const char *path, char **out_text,
                             size_t *out_len);
/* Parse textual SII (SiiNunit) or a bare unit list (.mat style).
 * Binary/encrypted SII is refused with HT_ERR_UNSUPPORTED. */
ht_sii_doc *ht_sii_parse(const char *text, size_t len, const char *source_name,
                         ht_include_fn include_fn, void *include_ctx);
void ht_sii_free(ht_sii_doc *doc);
int ht_sii_unit_count(const ht_sii_doc *doc);
const char *ht_sii_unit_class(const ht_sii_doc *doc, int unit);
const char *ht_sii_unit_name(const ht_sii_doc *doc, int unit);
int ht_sii_find_unit(const ht_sii_doc *doc, const char *unit_name); /* -1 */
int ht_sii_attr_count(const ht_sii_doc *doc, int unit);
const char *ht_sii_attr_name(const ht_sii_doc *doc, int unit, int attr);
int ht_sii_attr_elem_count(const ht_sii_doc *doc, int unit, int attr);
/* kind/text of element `elem` (0 for scalar); text points into the doc. */
int ht_sii_attr_value(const ht_sii_doc *doc, int unit, int attr, int elem,
                      const char **out_text, double *out_number);
/* Convenience: first scalar attr `name` of unit as text, or NULL. */
const char *ht_sii_get(const ht_sii_doc *doc, int unit, const char *attr_name);
/* .mat helpers over a parsed doc (unit 0). */
const char *ht_mat_effect(const ht_sii_doc *doc);
int ht_mat_texture_count(const ht_sii_doc *doc);
const char *ht_mat_texture_path(const ht_sii_doc *doc, int index);

/* ---------------- TOBJ ---------------- */
typedef struct {
    int is_binary;
    int confidence; /* 2 parsed text, 1 heuristic (binary), 0 none */
    char map_type[32];       /* 2d / cube / ... (text only) */
    char texture_path[1024]; /* referenced .dds path when found */
    char addr[128];
    char detail[256];
} ht_tobj_info;
int ht_tobj_parse(const uint8_t *data, size_t len, ht_tobj_info *out);

/* ---------------- DDS ---------------- */
typedef enum {
    HT_DDS_UNKNOWN = 0, HT_DDS_BC1, HT_DDS_BC2, HT_DDS_BC3, HT_DDS_BC4,
    HT_DDS_BC5, HT_DDS_BC6, HT_DDS_BC7, HT_DDS_UNCOMPRESSED
} ht_dds_format;
typedef struct {
    uint32_t width, height, mip_count, depth;
    int format;          /* ht_dds_format */
    int is_dx10;
    uint32_t dxgi_format; /* when is_dx10 */
    uint32_t header_size; /* 128 legacy, 148 with DX10 */
    uint64_t data_size;   /* expected bytes for all mips (level 0 chain) */
    char fourcc[8];
    char detail[192];
} ht_dds_info;
int ht_dds_parse(const uint8_t *data, size_t len, ht_dds_info *out);
uint64_t ht_dds_mip_size(const ht_dds_info *info, uint32_t mip,
                         uint32_t *out_w, uint32_t *out_h);
/* CPU decode of one mip to RGBA8. Supported: BC1, BC3, uncompressed
 * 32bpp BGRA/RGBA and 24bpp BGR. Others return HT_ERR_UNSUPPORTED. */
int ht_dds_decode_rgba(const uint8_t *data, size_t len, uint32_t mip,
                       ht_buffer *out_rgba, uint32_t *out_w, uint32_t *out_h);

/* ---------------- archives: ZIP .scs / HashFS v1 ---------------- */
typedef struct ht_archive ht_archive;
typedef struct {
    char name[1024]; /* path, or "<hash:0123...>" for HashFS orphans */
    uint64_t size;   /* uncompressed */
    uint64_t zsize;  /* stored/compressed */
    uint64_t hash;   /* CityHash64 (HashFS), 0 for ZIP */
    uint32_t crc32;
    uint32_t flags;
    uint32_t method; /* ZIP: 0 store, 8 deflate; HashFS: 0 raw, 1 zlib */
    int is_dir;
    int path_known;  /* 0 = orphan HashFS entry, path not recovered */
} ht_entry_info;
ht_archive *ht_archive_open_path(const char *path);
ht_archive *ht_archive_open_memory(const uint8_t *data, size_t len,
                                   const char *name_hint);
void ht_archive_close(ht_archive *arc);
const char *ht_archive_kind(const ht_archive *arc); /* "zip" / "hashfs1" */
int ht_archive_entry_count(const ht_archive *arc);
int ht_archive_entry(const ht_archive *arc, int index, ht_entry_info *out);
int ht_archive_find(const ht_archive *arc, const char *path); /* -1 */
int ht_archive_read(const ht_archive *arc, int index, ht_buffer *out);
int ht_archive_read_path(const ht_archive *arc, const char *path, ht_buffer *out);

/* ---------------- virtual FS: folder + archive overlay ---------------- */
typedef struct ht_vfs ht_vfs;
ht_vfs *ht_vfs_create(void);
void ht_vfs_free(ht_vfs *vfs);
/* Later sources overlay earlier ones (higher priority wins on same path).
 * workers>1 scans folders with a small thread pool. */
int ht_vfs_add_folder(ht_vfs *vfs, const char *path, int workers);
int ht_vfs_add_archive(ht_vfs *vfs, const char *path);
int ht_vfs_entry_count(const ht_vfs *vfs);
int ht_vfs_entry(const ht_vfs *vfs, int index, ht_entry_info *out,
                 char *source, size_t source_cap);
int ht_vfs_read(const ht_vfs *vfs, const char *path, ht_buffer *out);
int ht_vfs_exists(const ht_vfs *vfs, const char *path);
void ht_vfs_cache_stats(const ht_vfs *vfs, uint64_t *hits, uint64_t *misses,
                        uint64_t *bytes);

/* ---------------- def index ---------------- */
typedef struct ht_def_index ht_def_index;
typedef struct {
    char klass[128];  /* city_data, country_data, prefab, ... */
    char unit[256];   /* unit name, e.g. city.milano */
    char source[1024];/* def file it came from */
    char name[256];   /* name:/city_name: attr when present */
    char ref[512];    /* model:/prefab:/country: reference when present */
} ht_def_entry;
/* Scans def ricorsivo .sii (incl. def/<base>.<mod>.sii multi-file defs) in the
 * VFS, resolving @include through the VFS. Parse failures are counted in
 * *out_errors and skipped, never fatal to the whole index. */
ht_def_index *ht_def_index_build(ht_vfs *vfs, int *out_errors);
void ht_def_index_free(ht_def_index *idx);
int ht_def_index_count(const ht_def_index *idx);
int ht_def_index_entry(const ht_def_index *idx, int index, ht_def_entry *out);
int ht_def_index_count_class(const ht_def_index *idx, const char *klass);

/* ---------------- map sectors (.base/.aux/.mbd) ---------------- */
typedef struct ht_map_sector ht_map_sector;
typedef enum {
    HT_MAP_ITEM_ROAD = 0x03, HT_MAP_ITEM_PREFAB = 0x04,
    HT_MAP_ITEM_MODEL = 0x05, HT_MAP_ITEM_CITY = 0x0C
} ht_map_item_type;
typedef struct {
    uint32_t type;
    uint64_t uid;
    uint64_t token; /* opaque token (road_look/prefab/model/city), hex */
    float x, y, z;  /* position when the item type carries one */
    uint64_t node_uid[2]; /* road endpoints / prefab node */
    uint32_t flags;
} ht_map_item;
typedef struct {
    uint64_t uid;
    float x, y, z;
    uint32_t flags;
    uint64_t forward_item, backward_item;
} ht_map_node;
ht_map_sector *ht_map_sector_parse(const uint8_t *data, size_t len,
                                   const char *name_hint);
void ht_map_sector_free(ht_map_sector *sec);
uint32_t ht_map_sector_version(const ht_map_sector *sec);
int ht_map_sector_item_count(const ht_map_sector *sec);
int ht_map_sector_item(const ht_map_sector *sec, int index, ht_map_item *out);
int ht_map_sector_node_count(const ht_map_sector *sec);
int ht_map_sector_node(const ht_map_sector *sec, int index, ht_map_node *out);
int ht_map_sector_count_type(const ht_map_sector *sec, uint32_t type);

/* ---------------- model diagnostics (PMD/PMG/PPD) ---------------- */
typedef struct {
    int format;        /* ht_format */
    uint32_t version;
    int support_level; /* 1 diagnostic, 0 refused */
    int mat_ref_count; /* .mat strings found (declared heuristic) */
    char first_mat[512];
    char detail[512];
} ht_model_diag;
int ht_model_diagnose(const uint8_t *data, size_t len, const char *name_hint,
                      ht_model_diag *out);

/* Human-readable inspection report for any file (UI inspector). Writes a
 * NUL-terminated multi-line report; returns bytes written (excl. NUL). */
size_t ht_inspect_bytes(const uint8_t *data, size_t len, const char *name_hint,
                        char *out, size_t out_cap);

/* Core self-test (synthetic fixtures in memory). Returns failure count. */
int ht_selftest(void);

#ifdef __cplusplus
}
#endif
#endif
