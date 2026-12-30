/* HTool tools suite implementation. Original code; estimates declared. */
#include "tools.h"
#include "core/htool_core.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#ifdef _WIN32
#include <direct.h>
#define MKDIR(p) _mkdir(p)
#else
#include <dirent.h>
#define MKDIR(p) mkdir(p, 0777)
#endif

static void copy_str(char *dst, size_t cap, const char *src)
{
    if (!cap) return;
    size_t n = strlen(src);
    if (n >= cap) n = cap - 1;
    memcpy(dst, src, n);
    dst[n] = 0;
}
static bool suffix_ci(const char *s, const char *suf)
{
    size_t a = strlen(s), b = strlen(suf);
    if (a < b) return false;
    for (size_t i = 0; i < b; i++)
        if (tolower((unsigned char)s[a-b+i]) != tolower((unsigned char)suf[i]))
            return false;
    return true;
}

/* ---------------- manifest.sii ---------------- */
static bool manifest_field(const char *text, const char *key, char *out, size_t cap)
{
    const char *p = text;
    size_t klen = strlen(key);
    while ((p = strstr(p, key)) != NULL) {
        const char *q = p + klen;
        while (*q == ' ' || *q == '\t') q++;
        if (*q == ':') {
            q++;
            while (*q == ' ' || *q == '\t') q++;
            if (*q == '"') {
                q++;
                const char *e = strchr(q, '"');
                if (!e) return false;
                size_t n = (size_t)(e - q);
                if (n >= cap) n = cap - 1;
                memcpy(out, q, n);
                out[n] = 0;
                return true;
            }
            const char *e = q;
            while (*e && *e != '\n' && *e != '\r' && *e != '#') e++;
            while (e > q && (e[-1] == ' ' || e[-1] == '\t')) e--;
            size_t n = (size_t)(e - q);
            if (n >= cap) n = cap - 1;
            memcpy(out, q, n);
            out[n] = 0;
            return n > 0;
        }
        p += klen;
    }
    return false;
}
bool tools_parse_manifest(const char *text, ManifestInfo *out)
{
    memset(out, 0, sizeof(*out));
    if (!text) return false;
    bool any = false;
    any |= manifest_field(text, "display_name", out->display_name, sizeof(out->display_name));
    any |= manifest_field(text, "author", out->author, sizeof(out->author));
    any |= manifest_field(text, "category", out->category, sizeof(out->category));
    any |= manifest_field(text, "package_version", out->version, sizeof(out->version));
    if (!out->version[0])
        any |= manifest_field(text, "version", out->version, sizeof(out->version));
    out->parsed = any;
    return any;
}

static uint16_t rd16(const unsigned char *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t rd32(const unsigned char *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}
static unsigned char *read_file(const char *path, long *out_size)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (size <= 0 || size > 512L * 1024 * 1024) { fclose(f); return NULL; }
    unsigned char *buf = malloc((size_t)size + 1);
    if (!buf) { fclose(f); return NULL; }
    size_t rd = fread(buf, 1, (size_t)size, f);
    fclose(f);
    buf[rd] = 0;
    if (out_size) *out_size = (long)rd;
    return buf;
}
bool tools_manifest_from_archive(const char *path, ManifestInfo *out, bool *deflated)
{
    /* Via htool_core: ZIP STORE/DEFLATE and HashFS v1, real SII parser. */
    memset(out, 0, sizeof(*out));
    if (deflated) *deflated = false; /* deflate now supported via core */
    ht_archive *arc = ht_archive_open_path(path);
    if (!arc) return false;
    ht_buffer buf = {NULL, 0};
    bool found = false;
    if (ht_archive_read_path(arc, "manifest.sii", &buf) == HT_OK) {
        ht_sii_doc *doc = ht_sii_parse((const char *)buf.data, buf.len,
                                       "manifest.sii", NULL, NULL);
        if (doc) {
            for (int u = 0; u < ht_sii_unit_count(doc); u++) {
                const char *v;
                if ((v = ht_sii_get(doc, u, "display_name")))
                    copy_str(out->display_name, sizeof(out->display_name), v);
                if ((v = ht_sii_get(doc, u, "author")))
                    copy_str(out->author, sizeof(out->author), v);
                if ((v = ht_sii_get(doc, u, "category")))
                    copy_str(out->category, sizeof(out->category), v);
                if ((v = ht_sii_get(doc, u, "package_version")) ||
                    (v = ht_sii_get(doc, u, "version")))
                    copy_str(out->version, sizeof(out->version), v);
            }
            out->parsed = out->display_name[0] || out->author[0] ||
                          out->category[0] || out->version[0];
            found = out->parsed;
            ht_sii_free(doc);
        }
        ht_buffer_free(&buf);
    }
    ht_archive_close(arc);
    return found;
}

/* ---------------- mod conflicts / profiles ---------------- */
int tools_mod_conflicts(const ModEntry *mods, int count, char *out, size_t out_size)
{
    int lines = 0;
    if (out_size) out[0] = 0;
    for (int i = 0; i < count; i++) {
        if (!mods[i].enabled) continue;
        for (int j = i + 1; j < count; j++) {
            if (!mods[j].enabled) continue;
            bool same_cat = mods[i].manifest.category[0] &&
                strcmp(mods[i].manifest.category, mods[j].manifest.category) == 0;
            bool same_name = mods[i].manifest.display_name[0] &&
                strcmp(mods[i].manifest.display_name, mods[j].manifest.display_name) == 0;
            if (same_cat || same_name) {
                char line[512];
                snprintf(line, sizeof(line),
                         "Possibile conflitto: %s <-> %s (%s)\n",
                         mods[i].name, mods[j].name,
                         same_name ? "stesso nome" : mods[i].manifest.category);
                size_t used = strlen(out);
                if (used + strlen(line) < out_size) strcat(out, line);
                lines++;
            }
        }
    }
    return lines;
}
bool tools_profile_save(const char *path, const ModEntry *mods, int count)
{
    FILE *f = fopen(path, "w");
    if (!f) return false;
    fprintf(f, "# HTool mod profile v1\n");
    for (int i = 0; i < count; i++)
        fprintf(f, "%d\t%d\t%s\n", mods[i].enabled ? 1 : 0, mods[i].priority, mods[i].name);
    fclose(f);
    return true;
}
int tools_profile_load(const char *path, ModEntry *mods, int count)
{
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    char line[640];
    int applied = 0;
    while (fgets(line, sizeof(line), f)) {
        int en, pr;
        char name[256];
        if (sscanf(line, "%d\t%d\t%255[^\n]", &en, &pr, name) == 3) {
            for (int i = 0; i < count; i++)
                if (strcmp(mods[i].name, name) == 0) {
                    mods[i].enabled = en != 0;
                    mods[i].priority = pr;
                    applied++;
                }
        }
    }
    fclose(f);
    return applied;
}

/* ---------------- save inspector / backup ---------------- */
#ifndef _WIN32
static void scan_dir(const char *root, int depth, SaveInfo *out, long long *newest_t)
{
    DIR *d = opendir(root);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.') continue;
        char path[1024];
        snprintf(path, sizeof(path), "%s/%s", root, e->d_name);
        struct stat st;
        if (stat(path, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            if (depth == 0) out->profile_dirs++;
            if (strstr(e->d_name, "save") || depth == 1) out->save_slots++;
            if (depth < 4) scan_dir(path, depth + 1, out, newest_t);
        } else {
            out->total_bytes += st.st_size;
            if ((long long)st.st_mtime > *newest_t) {
                *newest_t = (long long)st.st_mtime;
                copy_str(out->newest, sizeof(out->newest), path);
            }
        }
    }
    closedir(d);
}
#endif
bool tools_inspect_saves(const char *root, SaveInfo *out)
{
    memset(out, 0, sizeof(*out));
#ifdef _WIN32
    snprintf(out->status, sizeof(out->status),
             "Inspector salvataggi: scansione completa disponibile su Linux; "
             "su Windows indica la cartella profili ETS2.");
    (void)root;
    return false;
#else
    long long newest = 0;
    scan_dir(root, 0, out, &newest);
    if (out->profile_dirs == 0 && out->total_bytes == 0) {
        snprintf(out->status, sizeof(out->status),
                 "Nessuna struttura profili trovata in %s", root);
        return false;
    }
    snprintf(out->status, sizeof(out->status),
             "%d cartelle profilo, %d slot/cartelle save, %.1f MB totali",
             out->profile_dirs, out->save_slots, out->total_bytes / 1048576.0);
    return true;
#endif
}
#ifndef _WIN32
static bool copy_tree(const char *src, const char *dst, int depth, long long *budget)
{
    MKDIR(dst);
    DIR *d = opendir(src);
    if (!d) return false;
    struct dirent *e;
    bool ok = true;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.') continue;
        char sp[1024], dp[1024];
        snprintf(sp, sizeof(sp), "%s/%s", src, e->d_name);
        snprintf(dp, sizeof(dp), "%s/%s", dst, e->d_name);
        struct stat st;
        if (stat(sp, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            if (depth < 5) ok &= copy_tree(sp, dp, depth + 1, budget);
        } else if (st.st_size < 64LL * 1024 * 1024 && *budget > st.st_size) {
            *budget -= st.st_size;
            long sz = 0;
            unsigned char *buf = read_file(sp, &sz);
            if (!buf) { ok = false; continue; }
            FILE *f = fopen(dp, "wb");
            if (!f) { ok = false; free(buf); continue; }
            fwrite(buf, 1, (size_t)sz, f);
            fclose(f);
            free(buf);
        }
    }
    closedir(d);
    return ok;
}
#endif
bool tools_backup_folder(const char *src, const char *dst, char *status, size_t status_size)
{
#ifdef _WIN32
    snprintf(status, status_size, "Backup: usa Esplora file su Windows (limite dichiarato).");
    (void)src; (void)dst;
    return false;
#else
    long long budget = 512LL * 1024 * 1024;
    bool ok = copy_tree(src, dst, 0, &budget);
    snprintf(status, status_size, ok ? "Backup creato in %s" :
             "Backup parziale o sorgente non trovata: %s", ok ? dst : src);
    return ok;
#endif
}

/* ---------------- economy / cargo ---------------- */
RoutePlan tools_plan_route(double air_km, double consumption, double fuel_price,
                           double tonnes, double rate)
{
    RoutePlan p;
    memset(&p, 0, sizeof(p));
    p.air_km = air_km;
    p.road_km = air_km * 1.25;                 /* declared road factor */
    p.hours = p.road_km / 72.0;                /* avg incl. pauses */
    p.fuel_l = p.road_km * consumption / 100.0;
    p.fuel_cost = p.fuel_l * fuel_price;
    p.toll_est = p.road_km * 0.16;             /* declared estimate EUR/km */
    p.wear_cost = p.road_km * 0.09;
    p.revenue = tonnes * p.road_km * rate;
    p.profit = p.revenue - p.fuel_cost - p.toll_est - p.wear_cost;
    return p;
}
static unsigned rng_next(unsigned *s)
{
    *s = *s * 1664525u + 1013904223u;
    return (*s >> 16) & 0x7fff;
}
int tools_cargo_market(int seed, const char *const *cities, int city_count,
                       CargoJob *jobs, int max_jobs)
{
    static const char *cargo[] = {
        "Auto nuove", "Macchinari", "Alimentari refrigerati", "Legname",
        "Elettronica", "Materiali edili", "Carburante", "Container",
        "Mobili", "Prodotti chimici", "Carta", "Vetro"};
    if (city_count < 2 || max_jobs <= 0) return 0;
    unsigned s = (unsigned)(seed * 2654435761u + 12345u);
    int n = max_jobs < 10 ? max_jobs : 10;
    for (int i = 0; i < n; i++) {
        int a = rng_next(&s) % city_count;
        int b = rng_next(&s) % city_count;
        if (b == a) b = (b + 1) % city_count;
        copy_str(jobs[i].cargo, sizeof(jobs[i].cargo), cargo[rng_next(&s) % 12]);
        copy_str(jobs[i].from, sizeof(jobs[i].from), cities[a]);
        copy_str(jobs[i].to, sizeof(jobs[i].to), cities[b]);
        jobs[i].tonnes = 4 + rng_next(&s) % 22;
        jobs[i].distance_km = 180 + rng_next(&s) % 1400;
        jobs[i].urgency = rng_next(&s) % 3;
        double rate = 0.055 + jobs[i].urgency * 0.02;
        jobs[i].payout = jobs[i].tonnes * jobs[i].distance_km * rate;
    }
    return n;
}

/* ---------------- sound inspector ---------------- */
bool tools_sound_inspect(const char *archive_path, SoundInfo *out)
{
    memset(out, 0, sizeof(*out));
    long size = 0;
    unsigned char *buf = read_file(archive_path, &size);
    if (!buf) {
        snprintf(out->status, sizeof(out->status), "Archivio non leggibile.");
        return false;
    }
    size_t pos = 0;
    while (pos + 30 <= (size_t)size) {
        if (!(buf[pos] == 'P' && buf[pos+1] == 'K' && buf[pos+2] == 3 && buf[pos+3] == 4))
            break;
        uint32_t comp = rd32(buf + pos + 18);
        uint16_t nlen = rd16(buf + pos + 26);
        uint16_t elen = rd16(buf + pos + 28);
        if (pos + 30 + nlen > (size_t)size) break;
        char name[512];
        size_t cn = nlen < sizeof(name) - 1 ? nlen : sizeof(name) - 1;
        memcpy(name, buf + pos + 30, cn);
        name[cn] = 0;
        if (suffix_ci(name, ".wav")) out->wav++;
        else if (suffix_ci(name, ".ogg")) out->ogg++;
        else if (suffix_ci(name, ".mp3")) out->mp3++;
        out->total++;
        if (comp == 0 && rd16(buf + pos + 6) & 0x08) break;
        pos += 30 + nlen + elen + comp;
    }
    free(buf);
    snprintf(out->status, sizeof(out->status),
             "Audio in archivio: %d wav, %d ogg, %d mp3 (su %d voci)",
             out->wav, out->ogg, out->mp3, out->total);
    return out->total > 0;
}

/* ---------------- benchmark profiles (RTX 4060 Laptop estimates) ---------------- */
const BenchProfile kBenchProfiles[] = {
    {"Bassa 1080p",        1920, 1080, 0, "100%",  120},
    {"Media 1080p",        1920, 1080, 2, "100%",   95},
    {"Alta 1080p",         1920, 1080, 4, "125%",   72},
    {"Ultra 1080p",        1920, 1080, 4, "150%",   55},
    {"Alta 1440p",         2560, 1440, 2, "100%",   58},
    {"Ultra 1440p",        2560, 1440, 4, "125%",   41},
    {"4K Media",           3840, 2160, 0, "75%",    44},
};
const int kBenchProfileCount = (int)(sizeof(kBenchProfiles) / sizeof(kBenchProfiles[0]));

/* ---------------- project export/import ---------------- */
bool tools_project_export(const char *path, const ProjectState *p)
{
    FILE *f = fopen(path, "w");
    if (!f) return false;
    fprintf(f,
        "{\n  \"htool_project\": 1,\n"
        "  \"cab_color\": [%.3f, %.3f, %.3f],\n"
        "  \"trailer_type\": %d,\n"
        "  \"spoiler\": %s, \"bullbar\": %s, \"roof_lights\": %s, \"side_skirts\": %s,\n"
        "  \"city_from\": %d, \"city_to\": %d,\n"
        "  \"quality\": %d,\n  \"theme\": \"%s\"\n}\n",
        p->cab_color[0], p->cab_color[1], p->cab_color[2], p->trailer_type,
        p->spoiler ? "true" : "false", p->bullbar ? "true" : "false",
        p->roof_lights ? "true" : "false", p->side_skirts ? "true" : "false",
        p->city_from, p->city_to, p->quality, p->theme);
    fclose(f);
    return true;
}
static bool json_bool(const char *text, const char *key, bool *out)
{
    const char *p = strstr(text, key);
    if (!p) return false;
    p = strchr(p, ':');
    if (!p) return false;
    while (*++p == ' ') {}
    if (strncmp(p, "true", 4) == 0) { *out = true; return true; }
    if (strncmp(p, "false", 5) == 0) { *out = false; return true; }
    return false;
}
static bool json_int(const char *text, const char *key, int *out)
{
    const char *p = strstr(text, key);
    if (!p) return false;
    p = strchr(p, ':');
    if (!p) return false;
    *out = atoi(p + 1);
    return true;
}
bool tools_project_import(const char *path, ProjectState *p)
{
    long size = 0;
    unsigned char *buf = read_file(path, &size);
    if (!buf) return false;
    char *text = (char *)buf;
    if (!strstr(text, "htool_project")) { free(buf); return false; }
    const char *cc = strstr(text, "cab_color");
    if (cc) sscanf(cc, "cab_color\": [%f, %f, %f]",
                   &p->cab_color[0], &p->cab_color[1], &p->cab_color[2]);
    json_int(text, "trailer_type", &p->trailer_type);
    json_bool(text, "spoiler", &p->spoiler);
    json_bool(text, "bullbar", &p->bullbar);
    json_bool(text, "roof_lights", &p->roof_lights);
    json_bool(text, "side_skirts", &p->side_skirts);
    json_int(text, "city_from", &p->city_from);
    json_int(text, "city_to", &p->city_to);
    json_int(text, "quality", &p->quality);
    const char *th = strstr(text, "\"theme\"");
    if (th) {
        th = strchr(th + 7, '"');
        if (th) {
            th = strchr(th + 1, '"');
            if (th) {
                const char *e = strchr(th + 1, '"');
                if (e) {
                    size_t n = (size_t)(e - th - 1);
                    if (n >= sizeof(p->theme)) n = sizeof(p->theme) - 1;
                    memcpy(p->theme, th + 1, n);
                    p->theme[n] = 0;
                }
            }
        }
    }
    free(buf);
    return true;
}

/* ---------------- PNG / DDS export ---------------- */
static uint32_t crc_table[256];
static bool crc_ready = false;
static uint32_t png_crc(const unsigned char *buf, size_t len)
{
    if (!crc_ready) {
        for (int n = 0; n < 256; n++) {
            uint32_t c = (uint32_t)n;
            for (int k = 0; k < 8; k++) c = c & 1 ? 0xedb88320u ^ (c >> 1) : c >> 1;
            crc_table[n] = c;
        }
        crc_ready = true;
    }
    uint32_t c = 0xffffffffu;
    for (size_t i = 0; i < len; i++) c = crc_table[(c ^ buf[i]) & 0xff] ^ (c >> 8);
    return c ^ 0xffffffffu;
}
static void put32be(FILE *f, uint32_t v)
{
    unsigned char b[4] = {(unsigned char)(v >> 24), (unsigned char)(v >> 16),
                          (unsigned char)(v >> 8), (unsigned char)v};
    fwrite(b, 1, 4, f);
}
static void png_chunk(FILE *f, const char *type, const unsigned char *data, size_t len)
{
    put32be(f, (uint32_t)len);
    fwrite(type, 1, 4, f);
    if (len) fwrite(data, 1, len, f);
    unsigned char *tmp = malloc(len + 4);
    memcpy(tmp, type, 4);
    if (len) memcpy(tmp + 4, data, len);
    put32be(f, png_crc(tmp, len + 4));
    free(tmp);
}
bool tools_write_png(const char *path, const unsigned char *rgba, int w, int h)
{
    /* raw scanlines with filter 0, zlib stored blocks */
    size_t raw_len = (size_t)h * (1 + (size_t)w * 4);
    unsigned char *raw = malloc(raw_len);
    if (!raw) return false;
    for (int y = 0; y < h; y++) {
        raw[y * (1 + (size_t)w * 4)] = 0;
        memcpy(raw + y * (1 + (size_t)w * 4) + 1, rgba + (size_t)y * w * 4, (size_t)w * 4);
    }
    size_t zcap = raw_len + raw_len / 65535 * 5 + 64;
    unsigned char *z = malloc(zcap);
    if (!z) { free(raw); return false; }
    size_t zp = 0;
    z[zp++] = 0x78; z[zp++] = 0x01;
    size_t off = 0;
    while (off < raw_len) {
        size_t chunk = raw_len - off > 65535 ? 65535 : raw_len - off;
        z[zp++] = off + chunk >= raw_len ? 1 : 0;
        z[zp++] = (unsigned char)(chunk & 0xff);
        z[zp++] = (unsigned char)(chunk >> 8);
        z[zp++] = (unsigned char)(~chunk & 0xff);
        z[zp++] = (unsigned char)((~chunk >> 8) & 0xff);
        memcpy(z + zp, raw + off, chunk);
        zp += chunk;
        off += chunk;
    }
    uint32_t adler_a = 1, adler_b = 0;
    for (size_t i = 0; i < raw_len; i++) {
        adler_a = (adler_a + raw[i]) % 65521;
        adler_b = (adler_b + adler_a) % 65521;
    }
    uint32_t adler = (adler_b << 16) | adler_a;
    z[zp++] = (unsigned char)(adler >> 24); z[zp++] = (unsigned char)(adler >> 16);
    z[zp++] = (unsigned char)(adler >> 8);  z[zp++] = (unsigned char)adler;
    FILE *f = fopen(path, "wb");
    if (!f) { free(raw); free(z); return false; }
    static const unsigned char sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    fwrite(sig, 1, 8, f);
    unsigned char ihdr[13] = {0};
    ihdr[0]=(unsigned char)(w>>24); ihdr[1]=(unsigned char)(w>>16);
    ihdr[2]=(unsigned char)(w>>8);  ihdr[3]=(unsigned char)w;
    ihdr[4]=(unsigned char)(h>>24); ihdr[5]=(unsigned char)(h>>16);
    ihdr[6]=(unsigned char)(h>>8);  ihdr[7]=(unsigned char)h;
    ihdr[8]=8; ihdr[9]=6; /* 8-bit RGBA */
    png_chunk(f, "IHDR", ihdr, 13);
    png_chunk(f, "IDAT", z, zp);
    png_chunk(f, "IEND", NULL, 0);
    fclose(f);
    free(raw); free(z);
    return true;
}
bool tools_write_dds(const char *path, const unsigned char *rgba, int w, int h)
{
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    unsigned char hdr[128];
    memset(hdr, 0, sizeof(hdr));
    memcpy(hdr, "DDS ", 4);
    uint32_t *u = (uint32_t *)hdr;
    u[1] = 124;                 /* dwSize */
    u[2] = 0x1007;              /* caps|height|width|pixelformat */
    u[3] = (uint32_t)h;
    u[4] = (uint32_t)w;
    u[5] = (uint32_t)(w * 4);   /* pitch */
    u[19] = 32;                 /* pf size */
    u[20] = 0x41;               /* RGB | ALPHAPIXELS */
    u[21] = 32;                 /* bit count */
    u[22] = 0x00ff0000;         /* R mask (BGRA in memory) */
    u[23] = 0x0000ff00;
    u[24] = 0x000000ff;
    u[25] = 0xff000000;
    u[27] = 0x1000;             /* DDSCAPS_TEXTURE */
    fwrite(hdr, 1, 128, f);
    for (int i = 0; i < w * h; i++) {
        unsigned char bgra[4] = {rgba[i*4+2], rgba[i*4+1], rgba[i*4], rgba[i*4+3]};
        fwrite(bgra, 1, 4, f);
    }
    fclose(f);
    return true;
}

/* ---------------- telemetry simulator ---------------- */
void tools_telemetry_step(Telemetry *t, float dt, float throttle, float brake)
{
    if (!t->engine_on) {
        t->rpm = fmaxf(0, t->rpm - 900 * dt);
        t->speed_kmh = fmaxf(0, t->speed_kmh - 18 * dt);
        return;
    }
    float accel = throttle * (t->speed_kmh < 30 ? 14.0f : t->speed_kmh < 70 ? 7.0f : 3.2f);
    accel -= brake * 26.0f;
    accel -= t->speed_kmh * 0.012f;
    t->speed_kmh = fmaxf(0, fminf(125, t->speed_kmh + accel * dt));
    static const float gear_top[] = {0, 12, 22, 34, 48, 62, 78, 95, 112, 125, 140, 160, 190};
    t->gear = 1;
    for (int g = 1; g <= 12; g++)
        if (t->speed_kmh > gear_top[g]) t->gear = g + 1 > 12 ? 12 : g + 1;
    float lo = gear_top[t->gear - 1], hi = gear_top[t->gear];
    float frac = hi > lo ? (t->speed_kmh - lo) / (hi - lo) : 0;
    t->rpm = 650 + frac * 1250 + throttle * 250;
    if (t->speed_kmh < 0.5f) t->rpm = 650 + throttle * 900;
    t->fuel_l = fmaxf(0, t->fuel_l - dt * (0.004f + throttle * 0.02f));
    t->odometer_km += t->speed_kmh * dt / 3600.0f;
    if (brake > 0.9f && t->speed_kmh > 60) t->damage_pct = fminf(100, t->damage_pct + dt * 0.4f);
}

/* ---------------- selftest ---------------- */
int tools_selftest(void)
{
    int fails = 0;
#define CHECK(name, cond) do { printf("%s %s\n", (cond) ? "OK  " : "FAIL", name); \
    if (!(cond)) fails++; } while (0)
    ManifestInfo mi;
    CHECK("manifest parse", tools_parse_manifest(
        "SiiNunit\n{\nmod_package : .package {\n display_name: \"Test Mod\"\n"
        " author: \"Francy\"\n category: \"truck\"\n package_version: \"1.2\"\n}\n}",
        &mi) && strcmp(mi.display_name, "Test Mod") == 0 &&
        strcmp(mi.category, "truck") == 0);
    RoutePlan rp = tools_plan_route(800, 32, 1.75, 20, 0.06);
    CHECK("route planner", rp.road_km == 1000 && rp.fuel_l == 320 && rp.profit > 0);
    const char *cities[] = {"Milano", "Berlino", "Roma"};
    CargoJob jobs[10];
    CHECK("cargo market", tools_cargo_market(42, cities, 3, jobs, 10) == 10 &&
          jobs[0].payout > 0);
    Telemetry t = {0, 650, 400, 0, 0, 1, true};
    for (int i = 0; i < 600; i++) tools_telemetry_step(&t, 0.1f, 1, 0);
    CHECK("telemetry accel", t.speed_kmh > 60 && t.rpm > 600 && t.gear > 4);
    ProjectState ps = {{0.1f, 0.2f, 0.3f}, 2, true, false, true, false, 1, 0, 2, "Noir"};
    ProjectState back;
    memset(&back, 0, sizeof(back));
    CHECK("project export/import",
          tools_project_export("/tmp/htool-selftest.json", &ps) &&
          tools_project_import("/tmp/htool-selftest.json", &back) &&
          back.trailer_type == 2 && back.spoiler && back.quality == 2);
    unsigned char px[16] = {255,0,0,255, 0,255,0,255, 0,0,255,255, 255,255,255,255};
    CHECK("png export", tools_write_png("/tmp/htool-selftest.png", px, 2, 2));
    CHECK("dds export", tools_write_dds("/tmp/htool-selftest.dds", px, 2, 2));
    ModEntry mods[2];
    memset(mods, 0, sizeof(mods));
    copy_str(mods[0].name, sizeof(mods[0].name), "a.scs");
    copy_str(mods[1].name, sizeof(mods[1].name), "b.scs");
    copy_str(mods[0].manifest.category, 64, "truck");
    copy_str(mods[1].manifest.category, 64, "truck");
    mods[0].enabled = mods[1].enabled = true;
    char buf[1024];
    CHECK("mod conflicts", tools_mod_conflicts(mods, 2, buf, sizeof(buf)) == 1);
    printf("selftest: %d failures\n", fails);
    return fails;
#undef CHECK
}
