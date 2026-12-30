/* HTool .SCS wrapper implementation (C++20 behind the C API in
 * scs_wrapper.h). Original code; external tools are user-supplied:
 *  - sk-zk Extractor (GPL-2.0, HashFS v1/v2 + ZIP):
 *      extractor <archive> -d <dest>
 *  - scs-extract (chaoyangnz):  scs-extract <archive> <dest>
 *    scs-extract (Luzifer):     scs-extract -x -d <dest> <archive>
 *  - official scs_packer (SCS Modding Wiki, Game Archive Packer):
 *      scs_packer extract <archive> -root <dest>   (extracts v1+v2)
 *  - ZIP fallbacks: 7z x -o<dest> -- <archive> | unzip -q <arc> -d <dest>
 *                   | tar -xf <archive> -C <dest>
 * No shell is ever involved: argv arrays, timeout, captured output,
 * post-extraction tree validation (slip/symlink/bomb limits). */
#include "scs_wrapper.h"
#include "../core/htool_core.h"
#include "../core/internal.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#ifndef _WIN32
#include <fcntl.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#else
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

namespace fs = std::filesystem;
using ht::fmt;
using ht::set_error;

namespace {

constexpr int kDefaultTimeoutMs = 120000;
constexpr uint64_t kMaxExtractBytes = 16ull * 1024 * 1024 * 1024; /* 16 GiB */
constexpr size_t kMaxExtractFiles = 500000;

std::string env_or(const char *name, const char *fallback = "") {
    const char *v = std::getenv(name);
    return v && v[0] ? v : fallback;
}
std::string lower_of(std::string s) {
    for (auto &c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}
std::string base_name(const std::string &p) {
    size_t at = p.find_last_of("/\\");
    return at == std::string::npos ? p : p.substr(at + 1);
}
bool is_executable_file(const fs::path &p) {
    std::error_code ec;
    if (!fs::is_regular_file(p, ec)) return false;
#ifndef _WIN32
    return ::access(p.c_str(), X_OK) == 0;
#else
    return true;
#endif
}

/* ---------------- SHA-256 (original, FIPS 180-4) ---------------- */
struct Sha256 {
    uint32_t h[8] = {0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,
                     0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
    uint64_t total = 0;
    uint8_t block[64];
    size_t used = 0;
    static uint32_t rr(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }
    void compress(const uint8_t *p) {
        static const uint32_t K[64] = {
            0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
            0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
            0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
            0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
            0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
            0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
            0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
            0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
        uint32_t w[64];
        for (int i = 0; i < 16; i++)
            w[i] = (uint32_t)p[i*4] << 24 | (uint32_t)p[i*4+1] << 16 |
                   (uint32_t)p[i*4+2] << 8 | p[i*4+3];
        for (int i = 16; i < 64; i++) {
            uint32_t s0 = rr(w[i-15],7) ^ rr(w[i-15],18) ^ (w[i-15] >> 3);
            uint32_t s1 = rr(w[i-2],17) ^ rr(w[i-2],19) ^ (w[i-2] >> 10);
            w[i] = w[i-16] + s0 + w[i-7] + s1;
        }
        uint32_t a=h[0],b=h[1],c=h[2],d=h[3],e=h[4],f=h[5],g=h[6],hh=h[7];
        for (int i = 0; i < 64; i++) {
            uint32_t S1 = rr(e,6) ^ rr(e,11) ^ rr(e,25);
            uint32_t ch = (e & f) ^ (~e & g);
            uint32_t t1 = hh + S1 + ch + K[i] + w[i];
            uint32_t S0 = rr(a,2) ^ rr(a,13) ^ rr(a,22);
            uint32_t mj = (a & b) ^ (a & c) ^ (b & c);
            uint32_t t2 = S0 + mj;
            hh=g; g=f; f=e; e=d+t1; d=c; c=b; b=a; a=t1+t2;
        }
        h[0]+=a;h[1]+=b;h[2]+=c;h[3]+=d;h[4]+=e;h[5]+=f;h[6]+=g;h[7]+=hh;
    }
    void update(const uint8_t *p, size_t n) {
        total += n;
        while (n) {
            size_t take = std::min(n, 64 - used);
            std::memcpy(block + used, p, take);
            used += take; p += take; n -= take;
            if (used == 64) { compress(block); used = 0; }
        }
    }
    std::string hex() {
        uint64_t bits = total * 8;
        uint8_t pad = 0x80;
        update(&pad, 1);
        uint8_t zero = 0;
        while (used != 56) update(&zero, 1);
        /* append length without counting it in total */
        uint8_t lenb[8];
        for (int i = 0; i < 8; i++) lenb[i] = (uint8_t)(bits >> (56 - 8 * i));
        std::memcpy(block + 56, lenb, 8);
        compress(block);
        char out[65];
        for (int i = 0; i < 8; i++)
            std::snprintf(out + i * 8, 9, "%08x", h[i]);
        return out;
    }
};

/* ---------------- process runner (no shell) ---------------- */
int run_process(const std::vector<std::string> &args, int timeout_ms,
                std::string &captured) {
    captured.clear();
    if (args.empty()) return -1;
    if (timeout_ms <= 0) timeout_ms = kDefaultTimeoutMs;
#ifndef _WIN32
    int pipefd[2];
    if (::pipe(pipefd) != 0) return -1;
    pid_t pid = ::fork();
    if (pid < 0) { ::close(pipefd[0]); ::close(pipefd[1]); return -1; }
    if (pid == 0) {
        ::dup2(pipefd[1], STDOUT_FILENO);
        ::dup2(pipefd[1], STDERR_FILENO);
        ::close(pipefd[0]); ::close(pipefd[1]);
        std::vector<char *> argv;
        for (auto &a : args) argv.push_back(const_cast<char *>(a.c_str()));
        argv.push_back(nullptr);
        ::execvp(argv[0], argv.data());
        _exit(127);
    }
    ::close(pipefd[1]);
    int flags = ::fcntl(pipefd[0], F_GETFL, 0);
    ::fcntl(pipefd[0], F_SETFL, flags | O_NONBLOCK);
    auto deadline = std::chrono::steady_clock::now() +
                    std::chrono::milliseconds(timeout_ms);
    int status = 0;
    bool done = false, timed_out = false;
    char buf[4096];
    while (!done) {
        ssize_t n;
        while ((n = ::read(pipefd[0], buf, sizeof(buf))) > 0)
            if (captured.size() < 65536) captured.append(buf, (size_t)n);
        pid_t r = ::waitpid(pid, &status, WNOHANG);
        if (r == pid) done = true;
        else if (std::chrono::steady_clock::now() > deadline) {
            timed_out = true;
            ::kill(pid, SIGKILL);
            ::waitpid(pid, &status, 0);
            done = true;
        } else {
            ::usleep(5000);
        }
    }
    ssize_t n;
    while ((n = ::read(pipefd[0], buf, sizeof(buf))) > 0)
        if (captured.size() < 65536) captured.append(buf, (size_t)n);
    ::close(pipefd[0]);
    if (timed_out) return -2;
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    return -1;
#else
    /* Windows: CreateProcess with quoted command line (no cmd.exe). */
    auto quote = [](const std::string &a) {
        if (a.find_first_of(" \t\"") == std::string::npos) return a;
        std::string q = "\"";
        for (char c : a) { if (c == '"') q += '\\'; q += c; }
        return q + "\"";
    };
    std::string cmd;
    for (size_t i = 0; i < args.size(); i++) {
        if (i) cmd += ' ';
        cmd += quote(args[i]);
    }
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE rd = nullptr, wr = nullptr;
    if (!CreatePipe(&rd, &wr, &sa, 0)) return -1;
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOA si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = wr; si.hStdError = wr;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    PROCESS_INFORMATION pi{};
    std::vector<char> cmdbuf(cmd.begin(), cmd.end());
    cmdbuf.push_back(0);
    BOOL ok = CreateProcessA(nullptr, cmdbuf.data(), nullptr, nullptr, TRUE,
                             CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(wr);
    if (!ok) { CloseHandle(rd); return -1; }
    auto deadline = std::chrono::steady_clock::now() +
                    std::chrono::milliseconds(timeout_ms);
    DWORD exit_code = 0;
    bool timed_out = false;
    for (;;) {
        DWORD avail = 0;
        if (PeekNamedPipe(rd, nullptr, 0, nullptr, &avail, nullptr) && avail) {
            char buf[4096];
            DWORD got = 0;
            if (ReadFile(rd, buf, sizeof(buf), &got, nullptr) && got &&
                captured.size() < 65536)
                captured.append(buf, got);
        }
        if (WaitForSingleObject(pi.hProcess, 5) == WAIT_OBJECT_0) break;
        if (std::chrono::steady_clock::now() > deadline) {
            timed_out = true;
            TerminateProcess(pi.hProcess, 124);
            WaitForSingleObject(pi.hProcess, 5000);
            break;
        }
    }
    GetExitCodeProcess(pi.hProcess, &exit_code);
    CloseHandle(pi.hProcess); CloseHandle(pi.hThread); CloseHandle(rd);
    if (timed_out) return -2;
    return (int)exit_code;
#endif
}

/* ---------------- tool discovery ---------------- */
int kind_from_name(const std::string &path) {
    std::string b = lower_of(base_name(path));
    if (b.find("scs_packer") != std::string::npos ||
        b.find("scs-packer") != std::string::npos)
        return HT_SCS_TOOL_SCS_PACKER;
    if (b.find("scs-extract") != std::string::npos ||
        b.find("scs_extract") != std::string::npos ||
        b.find("scs_extractor") != std::string::npos)
        return HT_SCS_TOOL_SCS_EXTRACT;
    if (b.find("extractor") != std::string::npos)
        return HT_SCS_TOOL_EXTRACTOR;
    if (b.rfind("7z", 0) == 0) return HT_SCS_TOOL_7Z;
    if (b.rfind("unzip", 0) == 0) return HT_SCS_TOOL_UNZIP;
    if (b.rfind("tar", 0) == 0) return HT_SCS_TOOL_TAR;
    return HT_SCS_TOOL_CUSTOM;
}

std::vector<std::string> candidate_names(bool hashfs) {
#ifdef _WIN32
    if (hashfs) return {"extractor.exe", "scs-extract.exe", "scs_packer.exe",
                        "scs_extractor.exe"};
    return {"7z.exe", "7za.exe", "unzip.exe", "tar.exe"};
#else
    if (hashfs) return {"extractor", "scs-extract", "scs_packer",
                        "scs_extractor"};
    return {"7z", "7za", "unzip", "tar"};
#endif
}

bool find_tool(const std::vector<std::string> &explicit_paths,
               const char *search_dir, bool hashfs, ht_scs_tool_info *out) {
    std::memset(out, 0, sizeof(*out));
    out->kind = HT_SCS_TOOL_NONE;
    for (auto &p : explicit_paths) {
        if (p.empty()) continue;
        if (is_executable_file(p)) {
            out->found = 1;
            out->kind = kind_from_name(p);
            std::snprintf(out->path, sizeof(out->path), "%s", p.c_str());
            std::snprintf(out->detail, sizeof(out->detail),
                          "tool configurato: %s", p.c_str());
            return true;
        }
        std::snprintf(out->detail, sizeof(out->detail),
                      "tool configurato non eseguibile: %s", p.c_str());
    }
    std::vector<fs::path> dirs;
    if (search_dir && search_dir[0]) dirs.emplace_back(search_dir);
    dirs.emplace_back(".");
    dirs.emplace_back("tools");
    std::string path_env = env_or("PATH");
    size_t at = 0;
    while (at <= path_env.size()) {
        size_t colon = path_env.find(
#ifdef _WIN32
            ';',
#else
            ':',
#endif
            at);
        std::string d = path_env.substr(
            at, colon == std::string::npos ? std::string::npos : colon - at);
        if (!d.empty()) dirs.emplace_back(d);
        if (colon == std::string::npos) break;
        at = colon + 1;
    }
    for (auto &name : candidate_names(hashfs))
        for (auto &d : dirs) {
            fs::path p = d / name;
            if (is_executable_file(p)) {
                out->found = 1;
                out->kind = kind_from_name(name);
                std::snprintf(out->path, sizeof(out->path), "%s",
                              p.string().c_str());
                std::snprintf(out->detail, sizeof(out->detail),
                              "tool trovato: %s", p.string().c_str());
                return true;
            }
        }
    if (!out->detail[0])
        std::snprintf(out->detail, sizeof(out->detail),
                      hashfs ? "nessun tool HashFS trovato (extractor / "
                               "scs-extract / scs_packer)"
                             : "nessun tool ZIP esterno trovato (7z/unzip/tar)");
    return false;
}

/* ---------------- extraction tree validation ---------------- */
bool validate_tree(const fs::path &root, int &files, uint64_t &bytes,
                   std::string &err) {
    files = 0; bytes = 0;
    std::error_code ec;
    fs::path canon_root = fs::weakly_canonical(root, ec);
    for (auto it = fs::recursive_directory_iterator(root, ec);
         !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        const auto &e = *it;
        if (e.is_symlink(ec)) {
            err = "symlink rifiutato nell'estratto: " + e.path().string();
            return false;
        }
        fs::path rel = fs::relative(e.path(), root, ec);
        if (ec || rel.empty() || rel.string().rfind("..", 0) == 0) {
            err = "percorso fuori sandbox: " + e.path().string();
            return false;
        }
        if (e.is_regular_file(ec)) {
            files++;
            bytes += e.file_size(ec);
            if ((size_t)files > kMaxExtractFiles ||
                bytes > kMaxExtractBytes) {
                err = "limite anti-bomb superato (file/byte estratti)";
                return false;
            }
        }
    }
    (void)canon_root;
    return true;
}

bool write_marker(const fs::path &dir, const std::string &sha,
                  uint64_t archive_size, int format) {
    std::ofstream f(dir / ".htool-cache.json", std::ios::binary);
    if (!f) return false;
    f << "{\"archive_sha256\":\"" << sha << "\",\"archive_size\":"
      << archive_size << ",\"format\":" << format << "}\n";
    return (bool)f;
}
bool marker_matches(const fs::path &dir, const std::string &sha) {
    std::ifstream f(dir / ".htool-cache.json", std::ios::binary);
    if (!f) return false;
    std::string text((std::istreambuf_iterator<char>(f)),
                     std::istreambuf_iterator<char>());
    return text.find(sha) != std::string::npos;
}

/* Native extraction through htool_core archive reader (ZIP + HashFS v1),
 * with the same slip/bomb limits applied while writing. */
bool extract_native(const std::string &archive, const fs::path &dest,
                    std::string &err) {
    ht_archive *arc = ht_archive_open_path(archive.c_str());
    if (!arc) { err = ht_last_error(); return false; }
    int n = ht_archive_entry_count(arc);
    uint64_t total = 0;
    int written = 0;
    for (int i = 0; i < n; i++) {
        ht_entry_info info;
        if (ht_archive_entry(arc, i, &info) != HT_OK) continue;
        if (info.is_dir || !info.path_known) continue;
        std::string raw_name = info.name;
        for (auto &c : raw_name) if (c == '\\') c = '/';
        bool traversal = raw_name.rfind("../", 0) == 0 ||
                         raw_name.find("/../") != std::string::npos ||
                         raw_name == ".." ||
                         (raw_name.size() >= 3 && raw_name.substr(raw_name.size()-3) == "/..");
        std::string name = ht::normalize_path(info.name);
        if (traversal || !ht::path_is_safe(name)) {
            err = "entry non sicura rifiutata: " + name;
            ht_archive_close(arc);
            return false;
        }
        total += info.size;
        if (total > kMaxExtractBytes || (size_t)i > kMaxExtractFiles) {
            err = "limite anti-bomb superato in estrazione nativa";
            ht_archive_close(arc);
            return false;
        }
        ht_buffer buf{nullptr, 0};
        if (ht_archive_read(arc, i, &buf) != HT_OK) {
            err = ht_last_error();
            ht_archive_close(arc);
            return false;
        }
        fs::path out = dest / name;
        std::error_code ec;
        fs::create_directories(out.parent_path(), ec);
        std::ofstream f(out, std::ios::binary);
        if (!f) {
            err = "scrittura fallita: " + out.string();
            ht_buffer_free(&buf);
            ht_archive_close(arc);
            return false;
        }
        f.write((const char *)buf.data, (std::streamsize)buf.len);
        written++;
        ht_buffer_free(&buf);
        if (!f) {
            err = "scrittura fallita: " + out.string();
            ht_archive_close(arc);
            return false;
        }
    }
    ht_archive_close(arc);
    if (written == 0 && n > 0) {
        err = "nessuna entry sicura estratta (zip-slip/entry rifiutate)";
        return false;
    }
    return true;
}

std::vector<std::string> tool_command(int kind, const std::string &tool,
                                      const std::string &archive,
                                      const std::string &dest) {
    switch (kind) {
    case HT_SCS_TOOL_EXTRACTOR: /* sk-zk Extractor */
        return {tool, archive, "-d", dest};
    case HT_SCS_TOOL_SCS_PACKER: /* official scs_packer */
        return {tool, "extract", archive, "-root", dest};
    case HT_SCS_TOOL_SCS_EXTRACT:
        /* chaoyangnz form; Luzifer form tried by caller on failure */
        return {tool, archive, dest};
    case HT_SCS_TOOL_7Z:
        return {tool, "x", "-y", "-o" + dest, "--", archive};
    case HT_SCS_TOOL_UNZIP:
        return {tool, "-q", "-o", archive, "-d", dest};
    case HT_SCS_TOOL_TAR:
        return {tool, "-xf", archive, "-C", dest};
    default:
        return {};
    }
}

std::vector<std::string> custom_command(const std::string &templ,
                                        const std::string &archive,
                                        const std::string &dest) {
    std::vector<std::string> args;
    std::string cur;
    bool quoted = false;
    auto flush = [&] {
        if (!cur.empty()) { args.push_back(cur); cur.clear(); }
    };
    for (char c : templ) {
        if (c == '"') quoted = !quoted;
        else if (!quoted && (c == ' ' || c == '\t')) flush();
        else cur += c;
    }
    flush();
    for (auto &a : args) {
        size_t at;
        while ((at = a.find("{archive}")) != std::string::npos)
            a.replace(at, 9, archive);
        while ((at = a.find("{dest}")) != std::string::npos)
            a.replace(at, 6, dest);
    }
    return args;
}

std::string cache_root_of(const ht_scs_config *cfg) {
    if (cfg && cfg->cache_root[0]) return cfg->cache_root;
    std::string env = env_or("HTOOL_SCS_CACHE");
    if (!env.empty()) return env;
    std::error_code ec;
    fs::path tmp = fs::temp_directory_path(ec);
    if (ec) tmp = ".";
    return (tmp / "htool-scs-cache").string();
}

} // namespace

extern "C" {

const char *ht_scs_format_name(int format) {
    switch (format) {
    case HT_SCS_ZIP: return "ZIP (.scs mod)";
    case HT_SCS_HASHFS1: return "HashFS v1 (SCS#)";
    case HT_SCS_HASHFS2: return "HashFS v2 (SCS#, 1.50+)";
    default: return "sconosciuto";
    }
}

int ht_scs_detect_bytes(const uint8_t *data, size_t len, ht_scs_info *out) {
    if (!out) return -1;
    std::memset(out, 0, sizeof(*out));
    out->format = HT_SCS_UNKNOWN;
    if (!data || len < 4) {
        std::snprintf(out->detail, sizeof(out->detail),
                      "file troppo piccolo per i magic bytes");
        return 0;
    }
    std::memcpy(out->magic, data, 4);
    if (data[0] == 'P' && data[1] == 'K' &&
        ((data[2] == 3 && data[3] == 4) || (data[2] == 5 && data[3] == 6) ||
         (data[2] == 7 && data[3] == 8))) {
        out->format = HT_SCS_ZIP;
        std::snprintf(out->detail, sizeof(out->detail),
                      "magic PK: archivio ZIP (mod), lettura nativa HTool");
        return 0;
    }
    if (std::memcmp(data, "SCS#", 4) == 0) {
        uint32_t version = len >= 6 ? (uint32_t)(data[4] | (data[5] << 8)) : 0;
        if (version == 0 && len >= 5) version = data[4];
        out->version = version;
        out->format = version >= 2 ? HT_SCS_HASHFS2 : HT_SCS_HASHFS1;
        std::snprintf(out->detail, sizeof(out->detail),
                      "magic SCS#: HashFS v%u ufficiale%s", version,
                      version >= 2 ? ", serve tool esterno (Extractor/"
                                     "scs_packer) o cartella estratta"
                                   : ", lettura nativa + fallback tool");
        return 0;
    }
    std::snprintf(out->detail, sizeof(out->detail),
                  "magic %02x %02x %02x %02x: non ZIP ne' HashFS",
                  data[0], data[1], data[2], data[3]);
    return 0;
}

int ht_scs_detect_file(const char *path, ht_scs_info *out) {
    if (!path || !out) {
        set_error(HT_ERR_INVALID, "ht_scs_detect_file: argomento nullo");
        return -1;
    }
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        set_error(HT_ERR_IO, fmt("apertura fallita: %s", path));
        return -1;
    }
    uint8_t head[8] = {0};
    f.read((char *)head, sizeof(head));
    size_t got = (size_t)f.gcount();
    int rc = ht_scs_detect_bytes(head, got, out);
    std::error_code ec;
    out->file_size = fs::file_size(path, ec);
    if (ec) out->file_size = 0;
    return rc;
}

int ht_scs_sha256_file(const char *path, char out_hex[65]) {
    if (!path || !out_hex) return -1;
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        set_error(HT_ERR_IO, fmt("apertura fallita: %s", path));
        return -1;
    }
    Sha256 sha;
    char buf[65536];
    while (f) {
        f.read(buf, sizeof(buf));
        std::streamsize n = f.gcount();
        if (n > 0) sha.update((const uint8_t *)buf, (size_t)n);
    }
    std::string hex = sha.hex();
    std::memcpy(out_hex, hex.c_str(), 65);
    return 0;
}

int ht_scs_run_process(const char *const *argv, int timeout_ms,
                       char *out, size_t out_cap) {
    if (!argv || !argv[0]) return -1;
    std::vector<std::string> args;
    for (int i = 0; argv[i]; i++) args.emplace_back(argv[i]);
    std::string captured;
    int rc = run_process(args, timeout_ms, captured);
    if (out && out_cap) {
        std::snprintf(out, out_cap, "%s", captured.c_str());
    }
    return rc;
}

int ht_scs_probe_tool(const char *path, int timeout_ms,
                      ht_scs_tool_info *out) {
    if (!path || !out) return -1;
    std::memset(out, 0, sizeof(*out));
    out->kind = kind_from_name(path);
    std::snprintf(out->path, sizeof(out->path), "%s", path);
    if (!is_executable_file(path)) {
        std::snprintf(out->detail, sizeof(out->detail),
                      "non eseguibile: %s", path);
        return -1;
    }
    out->found = 1;
    std::string captured;
    int rc = run_process({path, "--help"},
                         timeout_ms > 0 ? timeout_ms : 10000, captured);
    if (rc == -2) {
        std::snprintf(out->detail, sizeof(out->detail),
                      "probe --help in timeout: %s", path);
        return -1;
    }
    size_t eol = captured.find('\n');
    std::string first = captured.substr(0, eol);
    if (!first.empty() && first.back() == '\r') first.pop_back();
    std::snprintf(out->version_line, sizeof(out->version_line), "%s",
                  first.c_str());
    std::snprintf(out->detail, sizeof(out->detail),
                  "probe --help exit %d: %s", rc, path);
    return 0;
}

int ht_scs_find_hashfs_tool(const ht_scs_config *cfg, const char *search_dir,
                            ht_scs_tool_info *out) {
    if (!out) return -1;
    std::vector<std::string> explicit_paths;
    if (cfg) {
        explicit_paths.emplace_back(cfg->extractor_path);
        explicit_paths.emplace_back(cfg->packer_path);
    }
    explicit_paths.push_back(env_or("HTOOL_SCS_EXTRACTOR"));
    explicit_paths.push_back(env_or("HTOOL_SCS_PACKER"));
    bool ok = find_tool(explicit_paths, search_dir, true, out);
    if (!ok && !env_or("HTOOL_SCS_TOOL_CMD").empty()) {
        out->found = 1;
        out->kind = HT_SCS_TOOL_CUSTOM;
        std::snprintf(out->path, sizeof(out->path), "%s",
                      env_or("HTOOL_SCS_TOOL_CMD").c_str());
        std::snprintf(out->detail, sizeof(out->detail),
                      "tool custom da HTOOL_SCS_TOOL_CMD");
        return 0;
    }
    return ok ? 0 : -1;
}

int ht_scs_find_zip_tool(const ht_scs_config *cfg, const char *search_dir,
                         ht_scs_tool_info *out) {
    if (!out) return -1;
    std::vector<std::string> explicit_paths;
    if (cfg) explicit_paths.emplace_back(cfg->sevenzip_path);
    explicit_paths.push_back(env_or("HTOOL_SCS_7Z"));
    return find_tool(explicit_paths, search_dir, false, out) ? 0 : -1;
}

int ht_scs_extract(const char *archive_path, const ht_scs_config *cfg,
                   const char *search_dir, ht_scs_extract_result *out) {
    if (!archive_path || !out) {
        set_error(HT_ERR_INVALID, "ht_scs_extract: argomento nullo");
        return -1;
    }
    std::memset(out, 0, sizeof(*out));
    ht_scs_info info;
    if (ht_scs_detect_file(archive_path, &info) != 0) return -1;
    out->format = info.format;
    if (info.format == HT_SCS_UNKNOWN) {
        set_error(HT_ERR_FORMAT,
                  fmt("%s: %s", archive_path, info.detail));
        return -1;
    }
    char sha[65];
    if (ht_scs_sha256_file(archive_path, sha) != 0) return -1;
    std::snprintf(out->archive_sha256, sizeof(out->archive_sha256), "%s", sha);

    fs::path root = cache_root_of(cfg);
    std::string stem = base_name(archive_path);
    for (auto &c : stem)
        if (!std::isalnum((unsigned char)c) && c != '.' && c != '-' && c != '_')
            c = '_';
    fs::path dest = root / (stem + "-" + std::string(sha).substr(0, 16));
    std::snprintf(out->extracted_dir, sizeof(out->extracted_dir), "%s",
                  dest.string().c_str());

    std::error_code ec;
    if (fs::is_directory(dest, ec) && marker_matches(dest, sha)) {
        std::string err;
        if (validate_tree(dest, out->file_count, out->total_bytes, err)) {
            out->from_cache = 1;
            std::snprintf(out->log, sizeof(out->log),
                          "cache valida (SHA-256 archivio): %s, %d file",
                          dest.string().c_str(), out->file_count);
            return 0;
        }
    }
    /* fresh extraction into a staging dir, then atomic-ish rename */
    fs::path staging = dest.string() + ".staging";
    fs::remove_all(staging, ec);
    fs::create_directories(staging, ec);
    if (ec) {
        set_error(HT_ERR_IO, "creazione cache fallita: " + staging.string());
        return -1;
    }
    int timeout = cfg && cfg->timeout_ms > 0 ? cfg->timeout_ms
                                             : kDefaultTimeoutMs;
    bool prefer_external = cfg && cfg->prefer_external;
    std::string log, err;
    bool done = false;
    int used_kind = HT_SCS_TOOL_NONE;

    auto try_external = [&](bool hashfs) -> bool {
        ht_scs_tool_info tool;
        int found = hashfs ? ht_scs_find_hashfs_tool(cfg, search_dir, &tool)
                           : ht_scs_find_zip_tool(cfg, search_dir, &tool);
        if (found != 0 || !tool.found) {
            err = tool.detail;
            return false;
        }
        std::vector<std::vector<std::string>> attempts;
        if (tool.kind == HT_SCS_TOOL_CUSTOM)
            attempts.push_back(custom_command(tool.path, archive_path,
                                              staging.string()));
        else {
            attempts.push_back(tool_command(tool.kind, tool.path,
                                            archive_path, staging.string()));
            if (tool.kind == HT_SCS_TOOL_SCS_EXTRACT)
                attempts.push_back({tool.path, "-x", "-d", staging.string(),
                                    archive_path}); /* Luzifer form */
        }
        for (auto &cmd : attempts) {
            if (cmd.empty()) continue;
            std::string captured;
            int rc = run_process(cmd, timeout, captured);
            log += fmt("tool %s exit %d\n%s\n", tool.path, rc,
                       captured.substr(0, 1200).c_str());
            if (rc == 0) {
                std::string verr;
                int files; uint64_t bytes;
                if (validate_tree(staging, files, bytes, verr) && files > 0) {
                    used_kind = tool.kind;
                    return true;
                }
                err = files == 0 ? "tool uscito 0 ma nessun file estratto"
                                 : verr;
            } else if (rc == -2) {
                err = fmt("tool in timeout dopo %d ms: %s", timeout, tool.path);
            } else {
                err = fmt("tool exit %d: %s", rc,
                          captured.substr(0, 400).c_str());
            }
            /* clean partial output before next attempt */
            fs::remove_all(staging, ec);
            fs::create_directories(staging, ec);
        }
        return false;
    };

    if (info.format == HT_SCS_ZIP || info.format == HT_SCS_HASHFS1) {
        if (prefer_external) done = try_external(info.format != HT_SCS_ZIP);
        if (!done) {
            std::string nerr;
            if (extract_native(archive_path, staging, nerr)) {
                done = true;
                used_kind = HT_SCS_TOOL_NONE;
                log += "estrazione nativa htool_core\n";
            } else {
                err = nerr;
                /* Unsafe entries are refused outright: no external
                 * fallback that might silently sanitize them. */
                bool unsafe = nerr.find("non sicura") != std::string::npos ||
                          nerr.find("zip-slip") != std::string::npos;
                if (!prefer_external && !unsafe)
                    done = try_external(info.format != HT_SCS_ZIP);
            }
        }
    } else { /* HashFS v2: external tool only, declared */
        done = try_external(true);
        if (!done) {
            fs::remove_all(staging, ec);
            set_error(HT_ERR_UNSUPPORTED,
                      fmt("HashFS v2: %s. Metti extractor (sk-zk, GPL-2.0) o "
                          "scs_packer ufficiale accanto a htool, in PATH o "
                          "imposta HTOOL_SCS_EXTRACTOR/HTOOL_SCS_PACKER; "
                          "in alternativa apri una cartella estratta. "
                          "Nessun bypass.", err.c_str()));
            return -1;
        }
    }
    if (!done) {
        fs::remove_all(staging, ec);
        set_error(HT_ERR_FORMAT,
                  fmt("estrazione %s fallita: %s", archive_path, err.c_str()));
        return -1;
    }
    std::string verr;
    if (!validate_tree(staging, out->file_count, out->total_bytes, verr)) {
        fs::remove_all(staging, ec);
        set_error(HT_ERR_LIMIT, "estratto rifiutato: " + verr);
        return -1;
    }
    write_marker(staging, sha, info.file_size, info.format);
    fs::remove_all(dest, ec);
    fs::rename(staging, dest, ec);
    if (ec) {
        set_error(HT_ERR_IO, "spostamento cache fallito: " + dest.string());
        return -1;
    }
    out->tool_kind = used_kind;
    std::snprintf(out->log, sizeof(out->log), "%s%d file, %llu byte -> %s",
                  log.c_str(), out->file_count,
                  (unsigned long long)out->total_bytes, dest.string().c_str());
    return 0;
}

} // extern "C"
