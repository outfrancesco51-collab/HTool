/* HTool .SCS wrapper: magic detection + safe extraction (C API).
 *
 * ZIP mod archives (PK\x03\x04) are read natively by htool_core and
 * extracted into a sandbox cache; 7z/unzip/tar are optional external
 * fallbacks. HashFS official archives (SCS# v1/v2): v1 is read
 * natively, v2 (and v1 fallback) uses a user-supplied external tool:
 * sk-zk Extractor / scs-extract (open source) or the official
 * scs_packer. HTool bundles no external tool and no SCS assets, and
 * never bypasses archive protection: if no tool is configured the
 * error says exactly where to put it.
 *
 * External processes are spawned without a shell (argv arrays), with
 * timeout, captured output and validated extraction trees
 * (zip-slip / symlink / anti-bomb checks after extraction too).
 */
#ifndef HTOOL_SCS_WRAPPER_H
#define HTOOL_SCS_WRAPPER_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    HT_SCS_UNKNOWN = 0,
    HT_SCS_ZIP = 1,      /* PK\x03\x04 (also PK\x05\x06 empty, PK\x07\x08) */
    HT_SCS_HASHFS1 = 2,  /* SCS# version 1 */
    HT_SCS_HASHFS2 = 3   /* SCS# version 2 (ETS2/ATS 1.50+) */
} ht_scs_format;

typedef struct {
    int format;          /* ht_scs_format */
    uint32_t version;    /* HashFS version, 0 for ZIP/unknown */
    uint8_t magic[4];
    uint64_t file_size;
    char detail[256];
} ht_scs_info;

/* Detect by first 4 magic bytes. Returns 0 ok, <0 error (ht_last_error). */
int ht_scs_detect_file(const char *path, ht_scs_info *out);
int ht_scs_detect_bytes(const uint8_t *data, size_t len, ht_scs_info *out);
const char *ht_scs_format_name(int format);

typedef enum {
    HT_SCS_TOOL_NONE = 0,
    HT_SCS_TOOL_EXTRACTOR,  /* sk-zk Extractor: extractor <arc> -d <dest> */
    HT_SCS_TOOL_SCS_EXTRACT,/* scs-extract variants (see docs) */
    HT_SCS_TOOL_SCS_PACKER, /* official: scs_packer extract <arc> -root <dest> */
    HT_SCS_TOOL_7Z,
    HT_SCS_TOOL_UNZIP,
    HT_SCS_TOOL_TAR,
    HT_SCS_TOOL_CUSTOM      /* HTOOL_SCS_TOOL_CMD template with {archive} {dest} */
} ht_scs_tool_kind;

typedef struct {
    /* Explicit tool paths (empty = auto-detect). Env overrides:
     * HTOOL_SCS_EXTRACTOR, HTOOL_SCS_PACKER, HTOOL_SCS_7Z,
     * HTOOL_SCS_TOOL_CMD (template, {archive} and {dest} placeholders,
     * split on spaces, no shell). */
    char extractor_path[1024];
    char packer_path[1024];
    char sevenzip_path[1024];
    char cache_root[1024]; /* empty = <tmp>/htool-scs-cache */
    int timeout_ms;        /* 0 = 120000 default */
    int prefer_external;   /* 1 = external tool before native reader */
} ht_scs_config;

typedef struct {
    int found;
    int kind;              /* ht_scs_tool_kind */
    char path[1024];
    char version_line[256];/* first --help/version line when probed */
    char detail[512];
} ht_scs_tool_info;

/* Find HashFS tool (extractor/packer/custom) and ZIP fallback tool.
 * search_dir: extra folder to look in (e.g. next to htool exe), may be NULL. */
int ht_scs_find_hashfs_tool(const ht_scs_config *cfg, const char *search_dir,
                            ht_scs_tool_info *out);
int ht_scs_find_zip_tool(const ht_scs_config *cfg, const char *search_dir,
                         ht_scs_tool_info *out);
/* Probe a tool binary with --help (timeout, captured). Fills version_line. */
int ht_scs_probe_tool(const char *path, int timeout_ms, ht_scs_tool_info *out);

typedef struct {
    int format;
    int tool_kind;         /* tool actually used, NONE = native reader */
    int from_cache;
    int file_count;
    uint64_t total_bytes;
    char extracted_dir[1024];
    char archive_sha256[65];
    char log[2048];
} ht_scs_extract_result;

/* Extract archive into cache sandbox keyed by SHA-256 of the archive.
 * Reuses a valid cache entry (marker verified), invalidates on change.
 * Returns 0 ok, <0 error with ht_last_error() guidance. */
int ht_scs_extract(const char *archive_path, const ht_scs_config *cfg,
                   const char *search_dir, ht_scs_extract_result *out);

/* Run a process without shell; capture combined output (truncated).
 * argv is NULL-terminated, argv[0] is the program path. Returns exit
 * code, -1 spawn error, -2 timeout (process killed). */
int ht_scs_run_process(const char *const *argv, int timeout_ms,
                       char *out, size_t out_cap);

/* SHA-256 hex of a file (streaming). Returns 0 ok. */
int ht_scs_sha256_file(const char *path, char out_hex[65]);

/* Wrapper self-test with synthetic fixtures + fake tool. Failures count. */
int ht_scs_selftest(void);

#ifdef __cplusplus
}
#endif
#endif
