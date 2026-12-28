#include "launcher.h"
#include "game_profile.h"
#include "gamelib.h"
#include "nnsdk/nvn/menu.h"

#include <SDL2/SDL.h>
#include <SDL2/SDL_vulkan.h>
#include <dirent.h>
#include <libgen.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vulkan/vulkan.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "imgui.h"
#include "imgui_impl_sdl2.h"
#include "imgui_impl_vulkan.h"
#include "ui_theme.h"

#ifndef PRISM_RECOMP_VERSION
#define PRISM_RECOMP_VERSION "dev"
#endif

namespace {

bool file_ok(const std::string& p) {
    struct stat st{};
    return !p.empty() && stat(p.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}

bool dir_ok(const std::string& p) {
    struct stat st{};
    return !p.empty() && stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

std::string clean_path(const std::string& p) {
    if (p.empty()) return p;
    std::error_code ec;
    auto norm = std::filesystem::weakly_canonical(p, ec);
    if (!ec) return norm.string();
    return std::filesystem::path(p).lexically_normal().string();
}

std::string prism_data_dir() {
    const char* d = getenv("PRISM_DATA");
    if (!d || !d[0]) d = getenv("NIER_DATA");
    return (d && d[0]) ? std::string(d) : std::string(".");
}

std::string config_file_path(const char* name) {
    const char* xdg_cfg = getenv("XDG_CONFIG_HOME");
    const char* home = getenv("HOME");
    if (xdg_cfg && xdg_cfg[0]) {
        mkdir(xdg_cfg, 0755);
        std::string dir = std::string(xdg_cfg) + "/prism-recomp";
        mkdir(dir.c_str(), 0755);
        return dir + "/" + name;
    }
    if (home && home[0]) {
        std::string cfg = std::string(home) + "/.config";
        mkdir(cfg.c_str(), 0755);
        std::string dir = cfg + "/prism-recomp";
        mkdir(dir.c_str(), 0755);
        return dir + "/" + name;
    }
    return "";
}

std::string load_config_line(const char* name) {
    std::string cfg = config_file_path(name);
    if (cfg.empty()) return "";
    FILE* f = fopen(cfg.c_str(), "rb");
    if (!f) return "";
    char buf[1024];
    std::string out;
    if (fgets(buf, sizeof(buf), f)) {
        size_t len = strlen(buf);
        while (len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == '\r' ||
                           buf[len - 1] == ' ' || buf[len - 1] == '\t')) {
            buf[--len] = '\0';
        }
        out = buf;
    }
    fclose(f);
    return out;
}

void save_config_line(const char* name, const std::string& val) {
    if (val.empty()) return;
    std::string cfg = config_file_path(name);
    if (cfg.empty()) return;
    FILE* f = fopen(cfg.c_str(), "wb");
    if (f) {
        fprintf(f, "%s\n", val.c_str());
        fclose(f);
    }
}

void save_custom_data_dir(const std::string& path) {
    if (path.empty()) return;
    mkdir(path.c_str(), 0755);
    setenv("PRISM_DATA", path.c_str(), 1);
    setenv("NIER_DATA", path.c_str(), 1);
    save_config_line("data_dir.txt", path);
}

void save_custom_games_dir(const std::string& path) {
    if (path.empty()) return;
    save_config_line("games_dir.txt", path);
}

void restore_host_env() {
    const char* orig = getenv("PRISM_ORIG_LD_LIBRARY_PATH");
    if (orig) {
        if (orig[0]) setenv("LD_LIBRARY_PATH", orig, 1);
        else unsetenv("LD_LIBRARY_PATH");
    }
}

std::string pick_folder_dialog(const char* title, const std::string& initial) {
    int pipefd[2];
    if (pipe(pipefd) != 0) return "";
    pid_t pid = fork();
    if (pid == 0) {
        close(pipefd[0]);
        dup2(pipefd[1], STDOUT_FILENO);
        close(pipefd[1]);
        restore_host_env();
        std::string title_arg = std::string("--title=") + title;
        std::string init_arg = std::string("--filename=") + initial;
        if (!initial.empty() && initial.back() != '/') init_arg.push_back('/');
        char* const zargv[] = {
            (char*)"zenity",
            (char*)"--file-selection",
            (char*)"--directory",
            (char*)title_arg.c_str(),
            (char*)init_arg.c_str(),
            nullptr
        };
        execvp("zenity", zargv);
        char* const kargv[] = {
            (char*)"kdialog",
            (char*)"--title", (char*)title,
            (char*)"--getexistingdirectory", (char*)initial.c_str(),
            nullptr
        };
        execvp("kdialog", kargv);
        _exit(127);
    }
    close(pipefd[1]);
    char buf[1024];
    size_t got = 0;
    ssize_t r;
    while (got + 1 < sizeof(buf) && (r = read(pipefd[0], buf + got, sizeof(buf) - 1 - got)) > 0) {
        got += (size_t)r;
    }
    close(pipefd[0]);
    buf[got] = '\0';
    int st = 0;
    waitpid(pid, &st, 0);
    if (!WIFEXITED(st) || WEXITSTATUS(st) != 0) return "";
    while (got > 0 && (buf[got - 1] == '\n' || buf[got - 1] == '\r')) buf[--got] = '\0';
    return std::string(buf);
}

void open_folder(const std::string& path) {
    mkdir(path.c_str(), 0755);
    pid_t pid = fork();
    if (pid == 0) {
        restore_host_env();
        char* const argv[] = {(char*)"xdg-open", (char*)path.c_str(), nullptr};
        execvp("xdg-open", argv);
        _exit(127);
    }
}

void set_prism_window_icon(SDL_Window* win) {
    constexpr int S = 64;
    std::vector<uint32_t> px(S * S, 0);
    const float cx = (S - 1) * 0.5f;
    const float cy = (S - 1) * 0.5f;

    for (int y = 0; y < S; y++) {
        for (int x = 0; x < S; x++) {
            float dx = (x - cx) / (S * 0.5f);
            float dy = (y - cy) / (S * 0.5f);
            // Dark rounded badge background
            float r2 = dx * dx + dy * dy;
            if (r2 > 0.96f) continue;

            // Crystal diamond shape
            float md = std::fabs(dx) * 1.38f + std::fabs(dy) * 0.98f;
            uint8_t r = 16, g = 20, b = 30, a = 255;
            if (r2 > 0.86f) {
                // Subtle gold rim
                r = 212; g = 170; b = 78;
            } else if (md < 0.72f) {
                // Faceted crystal shading
                float t = 1.0f - (md / 0.72f);
                bool left = (dx < 0.0f);
                bool top = (dy < 0.0f);
                float facet = (top && left) ? 1.15f : (top ? 0.98f : (left ? 0.80f : 0.68f));
                float rf = (72.0f + 165.0f * t) * facet;
                float gf = (158.0f + 92.0f * t) * facet;
                float bf = (218.0f + 37.0f * t) * facet;
                // Gold core highlight
                if (md < 0.22f) {
                    float c = 1.0f - md / 0.22f;
                    rf = rf * (1.0f - c * 0.45f) + 255.0f * (c * 0.45f);
                    gf = gf * (1.0f - c * 0.45f) + 235.0f * (c * 0.45f);
                    bf = bf * (1.0f - c * 0.45f) + 170.0f * (c * 0.45f);
                }
                r = (uint8_t)std::clamp(rf, 0.0f, 255.0f);
                g = (uint8_t)std::clamp(gf, 0.0f, 255.0f);
                b = (uint8_t)std::clamp(bf, 0.0f, 255.0f);
            }
            px[y * S + x] = ((uint32_t)a << 24) | ((uint32_t)b << 16) | ((uint32_t)g << 8) | r;
        }
    }
    SDL_Surface* surf = SDL_CreateRGBSurfaceWithFormatFrom(
        px.data(), S, S, 32, S * 4, SDL_PIXELFORMAT_RGBA32);
    if (surf) {
        SDL_SetWindowIcon(win, surf);
        SDL_FreeSurface(surf);
    }
}

int count_files_recursive(const std::string& dir_path, int max_count = 999) {
    DIR* d = opendir(dir_path.c_str());
    if (!d) return 0;
    int total = 0;
    struct dirent* ent;
    while ((ent = readdir(d)) != nullptr && total < max_count) {
        if (ent->d_name[0] == '.') continue;
        std::string full = dir_path + "/" + ent->d_name;
        struct stat st{};
        if (stat(full.c_str(), &st) != 0) continue;
        if (S_ISREG(st.st_mode)) total++;
        else if (S_ISDIR(st.st_mode)) total += count_files_recursive(full, max_count - total);
    }
    closedir(d);
    return std::min(total, max_count);
}

ImVec4 game_accent_color(const char* id) {
    if (!id) return ImVec4(0.95f, 0.76f, 0.34f, 1.0f);
    if (strcmp(id, "ff1") == 0) return ImVec4(0.36f, 0.68f, 0.98f, 1.0f);  // Crystal blue
    if (strcmp(id, "ff2") == 0) return ImVec4(0.90f, 0.42f, 0.42f, 1.0f);  // Rebel red
    if (strcmp(id, "ff3") == 0) return ImVec4(0.42f, 0.84f, 0.74f, 1.0f);  // Wind teal
    if (strcmp(id, "ff4") == 0) return ImVec4(0.62f, 0.56f, 0.96f, 1.0f);  // Dark knight violet
    if (strcmp(id, "ff5") == 0) return ImVec4(0.95f, 0.76f, 0.34f, 1.0f);  // Dawn gold
    if (strcmp(id, "ff6") == 0) return ImVec4(0.45f, 0.82f, 0.56f, 1.0f);  // Magitek emerald
    return ImVec4(0.95f, 0.76f, 0.34f, 1.0f);
}

std::string get_exe_dir() {
    char buf[1024];
    ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n <= 0) return ".";
    buf[n] = '\0';
    return std::string(dirname(buf));
}

struct RepoPaths {
    std::string repo_root;
    std::string work_root;
    std::string games_root;
    std::string python_bin;
    bool is_appimage = false;
};

RepoPaths detect_paths(const char* initial_game_dir) {
    RepoPaths out{};
    std::string exe = get_exe_dir();
    const char* appdir = getenv("APPDIR");
    if (file_ok(exe + "/../share/prism-recomp/tools/gen.py")) {
        out.repo_root = exe + "/../share/prism-recomp";
        out.is_appimage = true;
    } else if (file_ok(exe + "/../tools/gen.py")) {
        out.repo_root = exe + "/..";
    } else if (file_ok(exe + "/tools/gen.py")) {
        out.repo_root = exe;
    } else if (file_ok("./tools/gen.py")) {
        char cwd[1024];
        if (getcwd(cwd, sizeof(cwd))) out.repo_root = cwd;
        else out.repo_root = ".";
    } else {
        out.repo_root = exe + "/..";
    }
    if (appdir && appdir[0]) out.is_appimage = true;
    out.repo_root = clean_path(out.repo_root);

    // AppImage mount (/tmp/.mount_*) is read-only; keep generated files & .so in PRISM_DATA.
    out.work_root = clean_path(out.is_appimage ? prism_data_dir() : out.repo_root);

    // Prefer PRISM_GAMES_DIR, then saved games_dir.txt, then parent of initial_game_dir.
    const char* env_gd = getenv("PRISM_GAMES_DIR");
    if (env_gd && env_gd[0] && dir_ok(env_gd)) {
        out.games_root = env_gd;
    } else {
        std::string saved_gd = load_config_line("games_dir.txt");
        if (!saved_gd.empty() && dir_ok(saved_gd)) {
            out.games_root = saved_gd;
        }
    }
    if (out.games_root.empty() && initial_game_dir && initial_game_dir[0]) {
        std::string g(initial_game_dir);
        while (g.size() > 1 && g.back() == '/') g.pop_back();
        size_t sl = g.find_last_of('/');
        if (sl != std::string::npos) {
            std::string parent = g.substr(0, sl);
            if (dir_ok(parent + "/ff6/exefs") || dir_ok(parent + "/ff1/exefs")) {
                out.games_root = parent;
            }
        }
    }
    if (out.games_root.empty()) {
        if (!out.is_appimage) {
            if (dir_ok(out.repo_root + "/../games")) {
                out.games_root = out.repo_root + "/../games";
            } else if (dir_ok(out.repo_root + "/games")) {
                out.games_root = out.repo_root + "/games";
            } else {
                out.games_root = out.repo_root + "/../games";
            }
        } else {
            const char* appimage = getenv("APPIMAGE");
            if (appimage && appimage[0]) {
                std::string ai(appimage);
                size_t sl = ai.find_last_of('/');
                if (sl != std::string::npos) {
                    std::string ai_dir = ai.substr(0, sl);
                    if (dir_ok(ai_dir + "/games")) out.games_root = ai_dir + "/games";
                }
            }
            if (out.games_root.empty()) {
                const char* home = getenv("HOME");
                if (home && home[0]) {
                    std::string hg = std::string(home) + "/Games";
                    out.games_root = dir_ok(hg) ? hg : std::string(home);
                } else {
                    out.games_root = ".";
                }
            }
        }
    }

    // Keep .venv/bin/python3 symlink intact so Python finds pyvenv.cfg (weakly_canonical breaks venvs).
    if (file_ok(out.repo_root + "/../.venv/bin/python3")) {
        out.python_bin = std::filesystem::path(out.repo_root + "/../.venv/bin/python3").lexically_normal().string();
    } else if (file_ok(out.repo_root + "/.venv/bin/python3")) {
        out.python_bin = std::filesystem::path(out.repo_root + "/.venv/bin/python3").lexically_normal().string();
    } else {
        out.python_bin = "python3";
    }
    out.games_root = clean_path(out.games_root);
    return out;
}

std::string read_nso_build_id(const std::string& nso_path) {
    FILE* f = fopen(nso_path.c_str(), "rb");
    if (!f) return "";
    uint8_t hdr[0x60];
    size_t got = fread(hdr, 1, sizeof(hdr), f);
    fclose(f);
    if (got < sizeof(hdr) || memcmp(hdr, "NSO0", 4) != 0) return "";
    char bid[65];
    for (int i = 0; i < 32; i++) snprintf(bid + i * 2, 3, "%02x", hdr[0x40 + i]);
    int len = 64;
    while (len > 0 && bid[len - 1] == '0') bid[--len] = '\0';
    return std::string(bid);
}

struct GameEntry {
    const GameProfile* profile = nullptr;
    std::string dump_dir;
    std::string gen_dir;
    std::string lib_path;
    std::string found_build_id;
    bool dumped = false;
    bool has_subsdk0 = false;
    bool has_romfs = false;
    bool generated = false;
    bool compiled = false;
    bool build_id_match = false;
    bool has_saves = false;
    int backup_count = 0;
    std::string last_backup_label;
    uint64_t playtime_sec = 0;
    time_t last_played = 0;
    int mod_files = 0;
};

struct SaveBackupInfo {
    std::string name;
    std::string display;
    std::string path;
    int file_count = 0;
    uint64_t total_bytes = 0;
};

struct SaveExportInfo {
    std::string name;
    std::string path;
    uint64_t size_bytes = 0;
    bool matches_game = false;
};

std::string format_backup_stamp(const std::string& name) {
    if (name.size() >= 15 && name[8] == '_') {
        std::string s = name.substr(0, 4) + "-" + name.substr(4, 2) + "-" + name.substr(6, 2) +
                        " " + name.substr(9, 2) + ":" + name.substr(11, 2) + ":" + name.substr(13, 2);
        if (name.size() > 15) s += " " + name.substr(15);
        return s;
    }
    return name;
}

static std::string game_meta_path(const std::string& game_id) {
    return prism_data_dir() + "/saves/" + game_id + "/meta.ini";
}

static void load_game_meta(const std::string& game_id, uint64_t& playtime_sec, time_t& last_played) {
    playtime_sec = 0;
    last_played = 0;
    FILE* f = fopen(game_meta_path(game_id).c_str(), "rb");
    if (!f) return;
    char line[256];
    while (fgets(line, sizeof(line), f)) {
        char* eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        const char* val = eq + 1;
        if (strcmp(line, "playtime_sec") == 0) {
            playtime_sec = strtoull(val, nullptr, 10);
        } else if (strcmp(line, "last_played") == 0) {
            last_played = (time_t)strtoll(val, nullptr, 10);
        }
    }
    fclose(f);
}

static void save_game_last_played(const std::string& game_id, uint64_t playtime_sec) {
    std::string saves_root = prism_data_dir() + "/saves";
    mkdir(saves_root.c_str(), 0755);
    std::string game_dir = saves_root + "/" + game_id;
    mkdir(game_dir.c_str(), 0755);
    FILE* f = fopen(game_meta_path(game_id).c_str(), "wb");
    if (!f) return;
    fprintf(f, "playtime_sec=%llu\n", (unsigned long long)playtime_sec);
    fprintf(f, "last_played=%lld\n", (long long)time(nullptr));
    fclose(f);
}

static std::string format_playtime(uint64_t sec) {
    uint64_t mins = sec / 60;
    uint64_t hrs = mins / 60;
    mins %= 60;
    char buf[64];
    if (hrs > 0) snprintf(buf, sizeof(buf), "%lluh %llum", (unsigned long long)hrs, (unsigned long long)mins);
    else snprintf(buf, sizeof(buf), "%llum", (unsigned long long)std::max<uint64_t>(1, mins));
    return std::string(buf);
}

struct UpdateState {
    std::atomic<bool> started{false};
    std::atomic<bool> has_update{false};
    std::mutex mu;
    std::string latest_tag;
};

static bool parse_semver(const std::string& s, int& maj, int& min, int& pat) {
    maj = min = pat = 0;
    const char* p = s.c_str();
    if (*p == 'v' || *p == 'V') p++;
    return sscanf(p, "%d.%d.%d", &maj, &min, &pat) >= 2;
}

static void start_update_check(UpdateState& ust) {
    bool expected = false;
    if (!ust.started.compare_exchange_strong(expected, true)) return;
    std::thread([&ust]() {
        FILE* p = popen("curl -sf --max-time 4 https://api.github.com/repos/patrickksmdev/prism-recomp/releases/latest 2>/dev/null", "r");
        if (!p) return;
        std::string body;
        char buf[1024];
        while (size_t n = fread(buf, 1, sizeof buf, p)) {
            body.append(buf, n);
            if (body.size() > 65536) break;
        }
        pclose(p);
        size_t pos = body.find("\"tag_name\"");
        if (pos == std::string::npos) return;
        size_t q1 = body.find('"', body.find(':', pos) + 1);
        if (q1 == std::string::npos) return;
        size_t q2 = body.find('"', q1 + 1);
        if (q2 == std::string::npos) return;
        std::string tag = body.substr(q1 + 1, q2 - q1 - 1);
        int cmaj, cmin, cpat, lmaj, lmin, lpat;
        if (!parse_semver(PRISM_RECOMP_VERSION, cmaj, cmin, cpat)) return;
        if (!parse_semver(tag, lmaj, lmin, lpat)) return;
        bool newer = (lmaj > cmaj) || (lmaj == cmaj && lmin > cmin) ||
                     (lmaj == cmaj && lmin == cmin && lpat > cpat);
        if (newer) {
            std::lock_guard lock(ust.mu);
            ust.latest_tag = tag;
            ust.has_update.store(true, std::memory_order_release);
        }
    }).detach();
}

static std::string now_compact_stamp() {
    time_t now = time(nullptr);
    struct tm lt{};
    localtime_r(&now, &lt);
    char buf[32];
    strftime(buf, sizeof(buf), "%Y%m%d_%H%M%S", &lt);
    return std::string(buf);
}

static bool ends_with_ci(const std::string& s, const std::string& suffix) {
    if (s.size() < suffix.size()) return false;
    size_t off = s.size() - suffix.size();
    for (size_t i = 0; i < suffix.size(); ++i) {
        if (tolower((unsigned char)s[off + i]) != tolower((unsigned char)suffix[i])) return false;
    }
    return true;
}

static bool is_safe_tar_entry(const std::string& raw) {
    if (raw.empty()) return false;
    if (raw[0] == '/') return false;
    std::string s = raw;
    if (s.size() >= 2 && s[0] == '.' && s[1] == '/') s = s.substr(2);
    if (s.empty() || s == ".") return true;
    size_t pos = 0;
    while (pos <= s.size()) {
        size_t slash = s.find('/', pos);
        std::string part = (slash == std::string::npos) ? s.substr(pos) : s.substr(pos, slash - pos);
        if (part == "..") return false;
        if (slash == std::string::npos) break;
        pos = slash + 1;
    }
    return true;
}

static std::vector<SaveExportInfo> list_save_exports(const std::string& game_id) {
    namespace fs = std::filesystem;
    std::vector<SaveExportInfo> out;
    std::error_code ec;
    fs::path exports_dir = fs::path(prism_data_dir()) / "exports";
    if (!fs::is_directory(exports_dir, ec)) return out;
    std::string prefix = game_id + "_";
    for (const auto& entry : fs::directory_iterator(exports_dir, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        std::string name = entry.path().filename().string();
        if (!ends_with_ci(name, ".tar.gz") && !ends_with_ci(name, ".tgz")) continue;
        SaveExportInfo info;
        info.name = name;
        info.path = entry.path().string();
        info.size_bytes = entry.file_size(ec);
        info.matches_game = (name.rfind(prefix, 0) == 0);
        out.push_back(std::move(info));
    }
    std::sort(out.begin(), out.end(), [](const SaveExportInfo& a, const SaveExportInfo& b) {
        if (a.matches_game != b.matches_game) return a.matches_game > b.matches_game;
        return a.name > b.name;  // newest first
    });
    return out;
}

static bool import_saves_archive(const std::string& game_id, const std::string& archive_path,
                                 std::string& err_out) {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (!fs::is_regular_file(archive_path, ec)) {
        err_out = "Archive file not found.";
        return false;
    }

    // Validate archive entries before extracting (no absolute paths or "..").
    int pfd[2];
    if (pipe(pfd) != 0) {
        err_out = "Failed to create pipe for archive validation.";
        return false;
    }
    pid_t pid = fork();
    if (pid == 0) {
        close(pfd[0]);
        dup2(pfd[1], STDOUT_FILENO);
        close(pfd[1]);
        char* const argv[] = {
            (char*)"tar", (char*)"-tzf", (char*)archive_path.c_str(), nullptr
        };
        execvp("tar", argv);
        _exit(127);
    }
    if (pid < 0) {
        close(pfd[0]);
        close(pfd[1]);
        err_out = "Failed to launch tar for validation.";
        return false;
    }
    close(pfd[1]);
    std::string listing;
    char buf[1024];
    ssize_t nread;
    while ((nread = read(pfd[0], buf, sizeof buf)) > 0) {
        listing.append(buf, (size_t)nread);
    }
    close(pfd[0]);
    int status = 0;
    waitpid(pid, &status, 0);
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        err_out = "Archive is invalid or unreadable.";
        return false;
    }

    int entry_count = 0;
    size_t start = 0;
    while (start < listing.size()) {
        size_t nl = listing.find('\n', start);
        std::string line = (nl == std::string::npos) ? listing.substr(start) : listing.substr(start, nl - start);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (!line.empty()) {
            if (!is_safe_tar_entry(line)) {
                err_out = "Archive contains unsafe path: " + line;
                return false;
            }
            if (line != "." && line != "./") entry_count++;
        }
        if (nl == std::string::npos) break;
        start = nl + 1;
    }
    if (entry_count == 0) {
        err_out = "Archive does not contain any save files.";
        return false;
    }

    fs::path saves_dir = fs::path(prism_data_dir()) / "saves" / game_id;
    fs::create_directories(saves_dir, ec);

    // Safety snapshot of current saves before overwriting.
    fs::path safety_dir = saves_dir / "backups" / (now_compact_stamp() + "_pre_import");
    bool made_safety = false;
    for (const auto& f : fs::directory_iterator(saves_dir, ec)) {
        if (!f.is_regular_file(ec)) continue;
        if (!made_safety) {
            fs::create_directories(safety_dir, ec);
            made_safety = true;
        }
        fs::copy_file(f.path(), safety_dir / f.path().filename(),
                      fs::copy_options::overwrite_existing, ec);
    }

    pid_t epid = fork();
    if (epid == 0) {
        char* const argv[] = {
            (char*)"tar", (char*)"-xzf", (char*)archive_path.c_str(),
            (char*)"--no-same-owner",
            (char*)"-C", (char*)saves_dir.c_str(),
            nullptr
        };
        execvp("tar", argv);
        _exit(127);
    }
    if (epid < 0) {
        err_out = "Failed to launch tar for extraction.";
        return false;
    }
    int estatus = 0;
    waitpid(epid, &estatus, 0);
    if (!WIFEXITED(estatus) || WEXITSTATUS(estatus) != 0) {
        err_out = "Failed to extract save archive.";
        return false;
    }
    return true;
}

static bool export_saves_archive(const std::string& game_id, std::string& out_path) {
    namespace fs = std::filesystem;
    std::string data_dir = prism_data_dir();
    std::string saves_dir = data_dir + "/saves/" + game_id;
    std::error_code ec;
    if (!fs::is_directory(saves_dir, ec)) return false;
    std::string exports_dir = data_dir + "/exports";
    fs::create_directories(exports_dir, ec);
    out_path = exports_dir + "/" + game_id + "_saves_" + now_compact_stamp() + ".tar.gz";

    pid_t pid = fork();
    if (pid == 0) {
        char* const argv[] = {
            (char*)"tar", (char*)"-czf", (char*)out_path.c_str(),
            (char*)"--exclude=backups",
            (char*)"-C", (char*)saves_dir.c_str(),
            (char*)".", nullptr
        };
        execvp("tar", argv);
        _exit(127);
    }
    if (pid < 0) return false;
    int status = 0;
    waitpid(pid, &status, 0);
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

static bool export_diagnostics_report(const GameEntry& g, std::string& out_path) {
    namespace fs = std::filesystem;
    std::string data_dir = prism_data_dir();
    std::string exports_dir = data_dir + "/exports";
    std::error_code ec;
    fs::create_directories(exports_dir, ec);
    out_path = exports_dir + "/" + g.profile->id + "_diagnostics_" + now_compact_stamp() + ".txt";
    FILE* f = fopen(out_path.c_str(), "wb");
    if (!f) return false;

    fprintf(f, "=== prism-recomp diagnostics ===\n");
    fprintf(f, "game_id=%s\n", g.profile->id);
    fprintf(f, "game_name=%s\n", g.profile->name);
    fprintf(f, "expected_build_id=%s\n", g.profile->build_id ? g.profile->build_id : "");
    fprintf(f, "found_build_id=%s\n", g.found_build_id.c_str());
    fprintf(f, "build_id_match=%d\n", g.build_id_match ? 1 : 0);
    fprintf(f, "dumped=%d\ncompiled=%d\nhas_saves=%d\nbackups=%d\nmod_files=%d\n",
            g.dumped ? 1 : 0, g.compiled ? 1 : 0, g.has_saves ? 1 : 0, g.backup_count, g.mod_files);
    fprintf(f, "playtime_sec=%llu\n", (unsigned long long)g.playtime_sec);

    auto append_file = [&](const std::string& title, const std::string& path) {
        fprintf(f, "\n--- %s (%s) ---\n", title.c_str(), path.c_str());
        FILE* sf = fopen(path.c_str(), "rb");
        if (!sf) {
            fprintf(f, "(not found)\n");
            return;
        }
        char buf[1024];
        size_t n = 0;
        while ((n = fread(buf, 1, sizeof buf, sf)) > 0) fwrite(buf, 1, n, f);
        fclose(sf);
        fprintf(f, "\n");
    };
    append_file("global settings", data_dir + "/prism_settings.ini");
    append_file("game settings", data_dir + "/prism_settings_" + g.profile->id + ".ini");
    append_file("disabled_mods.txt", data_dir + "/mods/" + g.profile->id + "/disabled_mods.txt");
    append_file("mods_order.txt", data_dir + "/mods/" + g.profile->id + "/mods_order.txt");

    fprintf(f, "\n--- installed mod folders ---\n");
    std::string mdir = data_dir + "/mods/" + g.profile->id;
    if (fs::is_directory(mdir, ec)) {
        for (const auto& entry : fs::directory_iterator(mdir, ec)) {
            if (entry.is_directory(ec)) {
                fprintf(f, "- %s\n", entry.path().filename().string().c_str());
            }
        }
    }
    fclose(f);
    return true;
}

static std::string format_epoch(time_t t) {
    if (t <= 0) return "";
    struct tm lt{};
    localtime_r(&t, &lt);
    char buf[64];
    strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M", &lt);
    return std::string(buf);
}

std::vector<SaveBackupInfo> list_save_backups(const std::string& game_id) {
    namespace fs = std::filesystem;
    std::vector<SaveBackupInfo> out;
    std::error_code ec;
    fs::path root = fs::path(prism_data_dir()) / "saves" / game_id / "backups";
    if (!fs::is_directory(root, ec)) return out;
    for (const auto& entry : fs::directory_iterator(root, ec)) {
        if (!entry.is_directory(ec)) continue;
        SaveBackupInfo info;
        info.name = entry.path().filename().string();
        info.display = format_backup_stamp(info.name);
        info.path = entry.path().string();
        for (const auto& f : fs::directory_iterator(entry.path(), ec)) {
            if (!f.is_regular_file(ec)) continue;
            info.file_count++;
            info.total_bytes += f.file_size(ec);
        }
        if (info.file_count > 0) out.push_back(std::move(info));
    }
    std::sort(out.begin(), out.end(), [](const SaveBackupInfo& a, const SaveBackupInfo& b) {
        return a.name > b.name;  // newest first
    });
    return out;
}

int restore_save_backup(const std::string& game_id, const std::string& backup_dir, std::string& err_out) {
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::path saves_dir = fs::path(prism_data_dir()) / "saves" / game_id;
    fs::path src_dir = backup_dir;
    if (!fs::is_directory(src_dir, ec)) {
        err_out = "Backup folder not found.";
        return -1;
    }
    fs::create_directories(saves_dir, ec);

    // Safety snapshot of current saves before overwriting.
    time_t now = time(nullptr);
    struct tm tm_buf{};
    localtime_r(&now, &tm_buf);
    char stamp[32];
    strftime(stamp, sizeof stamp, "%Y%m%d_%H%M%S", &tm_buf);
    fs::path safety_dir = saves_dir / "backups" / (std::string(stamp) + "_pre_restore");
    bool made_safety = false;
    for (const auto& f : fs::directory_iterator(saves_dir, ec)) {
        if (!f.is_regular_file(ec)) continue;
        if (!made_safety) {
            fs::create_directories(safety_dir, ec);
            made_safety = true;
        }
        fs::copy_file(f.path(), safety_dir / f.path().filename(),
                      fs::copy_options::overwrite_existing, ec);
    }

    int restored = 0;
    for (const auto& f : fs::directory_iterator(src_dir, ec)) {
        if (!f.is_regular_file(ec)) continue;
        fs::copy_file(f.path(), saves_dir / f.path().filename(),
                      fs::copy_options::overwrite_existing, ec);
        if (ec) {
            err_out = ec.message();
            return -1;
        }
        restored++;
    }
    return restored;
}

std::vector<GameEntry> scan_games(const RepoPaths& paths) {
    int count = 0;
    const GameProfile* profs = game_profile_all(&count);
    std::vector<GameEntry> out;
    out.reserve(count);

    std::string exe = get_exe_dir();

    for (int i = 0; i < count; i++) {
        GameEntry e{};
        e.profile = &profs[i];
        e.dump_dir = clean_path(paths.games_root + "/" + profs[i].id);
        e.gen_dir = clean_path(paths.work_root + "/games/" + profs[i].id + "/generated");

        std::string nso = e.dump_dir + "/exefs/main";
        if (file_ok(nso)) {
            e.dumped = true;
            e.found_build_id = read_nso_build_id(nso);
            e.build_id_match = (e.found_build_id == profs[i].build_id);
        }
        e.has_subsdk0 = file_ok(e.dump_dir + "/exefs/subsdk0");
        e.has_romfs = dir_ok(e.dump_dir + "/romfs");
        std::string data_dir = prism_data_dir();
        e.has_saves = count_files_recursive(data_dir + "/saves/" + profs[i].id, 1) > 0;
        {
            auto bks = list_save_backups(profs[i].id);
            e.backup_count = (int)bks.size();
            if (!bks.empty()) e.last_backup_label = bks[0].display;
        }
        load_game_meta(profs[i].id, e.playtime_sec, e.last_played);
        e.mod_files = count_files_recursive(data_dir + "/mods/" + profs[i].id, 999);

        if (file_ok(e.gen_dir + "/main_eh.c") || file_ok(e.gen_dir + "/main_000.c") ||
            file_ok(e.gen_dir + "/main_table.c")) {
            e.generated = true;
        }

        // Check per-game library locations
        std::string cand1 = clean_path(paths.work_root + "/games/" + profs[i].id + "/libprism_game.so");
        std::string cand2 = clean_path(paths.work_root + "/games/" + profs[i].id + "/build/libprism_game.so");
        std::string cand3 = clean_path(e.dump_dir + "/libprism_game.so");
        std::string cand4 = clean_path(exe + "/libprism_game.so");
        std::string cand5 = clean_path(exe + "/libecho_game.so");

        if (file_ok(cand1)) {
            e.lib_path = cand1;
            e.compiled = true;
        } else if (file_ok(cand2)) {
            e.lib_path = cand2;
            e.compiled = true;
        } else if (file_ok(cand3)) {
            e.lib_path = cand3;
            e.compiled = true;
        } else if (strcmp(profs[i].id, "ff6") == 0 && file_ok(cand4)) {
            e.lib_path = cand4;
            e.compiled = true;
        } else if (strcmp(profs[i].id, "ff6") == 0 && file_ok(cand5)) {
            e.lib_path = cand5;
            e.compiled = true;
        } else {
            e.lib_path = cand1;
        }

        out.push_back(std::move(e));
    }
    return out;
}

struct BuildState {
    std::mutex mu;
    std::atomic<bool> running{false};
    std::atomic<bool> done{false};
    std::atomic<bool> failed{false};
    std::atomic<bool> cancel{false};
    std::atomic<float> progress{0.0f};
    std::atomic<int> active_pid{-1};
    std::string status;
    std::string log;
    std::string target_id;
    std::thread worker;

    void set_status(const std::string& s) {
        std::lock_guard lock(mu);
        status = s;
    }
    void append_log(const std::string& line) {
        std::lock_guard lock(mu);
        log += line;
        if (log.size() > 262144) log.erase(0, log.size() - 196608);
    }
    std::string get_status() {
        std::lock_guard lock(mu);
        return status;
    }
    void join_if_finished() {
        if (worker.joinable() && !running.load(std::memory_order_acquire)) {
            worker.join();
        }
    }
};

int run_shell_stream(const std::string& cmd, BuildState& st, FILE* logf,
                     bool track_cc = false, float cc_start = 0.0f, float cc_end = 1.0f) {
    if (st.cancel.load()) return -1;
    int pipefd[2];
    if (pipe(pipefd) != 0) return -1;

    pid_t pid = fork();
    if (pid == 0) {
        close(pipefd[0]);
        dup2(pipefd[1], STDOUT_FILENO);
        dup2(pipefd[1], STDERR_FILENO);
        close(pipefd[1]);
        execl("/bin/sh", "sh", "-c", cmd.c_str(), (char*)nullptr);
        _exit(127);
    }
    close(pipefd[1]);
    st.active_pid.store(pid);

    int cc_total = 0;
    int cc_done = 0;
    std::string line_buf;

    auto handle_line = [&](const std::string& ln) {
        if (!track_cc) return;
        if (ln.rfind("[cc:total] ", 0) == 0) {
            int t = atoi(ln.c_str() + 11);
            if (t > 0) {
                cc_total = t;
                cc_done = 0;
            }
        } else if (ln.rfind("[cc] ", 0) == 0 || ln.rfind("[cc:subsdk0] ", 0) == 0 || ln == "[cc:skip]") {
            cc_done++;
            if (cc_total > 0) {
                float frac = std::min((float)cc_done / (float)cc_total, 1.0f);
                st.progress.store(cc_start + (cc_end - cc_start - 0.02f) * frac);
            }
            if (ln != "[cc:skip]") {
                size_t sp = ln.find(' ');
                std::string fname = (sp != std::string::npos) ? ln.substr(sp + 1) : ln;
                char sbuf[192];
                if (cc_total > 0) {
                    int pct = std::min((cc_done * 100) / cc_total, 100);
                    snprintf(sbuf, sizeof(sbuf), "Compiling %d/%d (%d%%) — %s", cc_done, cc_total, pct, fname.c_str());
                } else {
                    snprintf(sbuf, sizeof(sbuf), "Compiling %d — %s", cc_done, fname.c_str());
                }
                st.set_status(sbuf);
            }
        } else if (ln.rfind("[ld] ", 0) == 0) {
            st.progress.store(cc_end - 0.01f);
            st.set_status("Linking libprism_game.so...");
        }
    };

    char buf[1024];
    ssize_t n;
    while ((n = read(pipefd[0], buf, sizeof(buf) - 1)) > 0) {
        buf[n] = '\0';
        st.append_log(buf);
        if (logf) {
            fwrite(buf, 1, (size_t)n, logf);
            fflush(logf);
        }
        if (track_cc) {
            for (ssize_t i = 0; i < n; i++) {
                if (buf[i] == '\n' || buf[i] == '\r') {
                    if (!line_buf.empty()) {
                        handle_line(line_buf);
                        line_buf.clear();
                    }
                } else if (line_buf.size() < 512) {
                    line_buf.push_back(buf[i]);
                }
            }
        }
    }
    if (track_cc && !line_buf.empty()) handle_line(line_buf);
    close(pipefd[0]);

    int wstatus = 0;
    waitpid(pid, &wstatus, 0);
    st.active_pid.store(-1);
    if (st.cancel.load()) return -1;
    return WIFEXITED(wstatus) ? WEXITSTATUS(wstatus) : -1;
}

#define PRISM_GAMELIB_ABI 1

static void fnv1a_file(const std::string& path, uint64_t& h, bool& any) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return;
    any = true;
    unsigned char buf[4096];
    size_t n = 0;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) {
        for (size_t i = 0; i < n; i++) {
            h ^= (uint64_t)buf[i];
            h *= 1099511628211ull;
        }
    }
    fclose(f);
}

static uint64_t compute_codegen_hash(const RepoPaths& paths, bool& ok) {
    uint64_t h = 14695981039346656037ull;
    ok = false;
    fnv1a_file(paths.repo_root + "/tools/gen.py", h, ok);
    fnv1a_file(paths.repo_root + "/tools/lifter.py", h, ok);
    fnv1a_file(paths.repo_root + "/tools/fix_jumptables.py", h, ok);
    fnv1a_file(paths.repo_root + "/tools/eh_instrument.py", h, ok);
    fnv1a_file(paths.repo_root + "/runtime/src/cpu.h", h, ok);
    return h;
}

static void write_gamelib_meta(const RepoPaths& paths, const std::string& so_path) {
    bool ok = false;
    uint64_t hash = compute_codegen_hash(paths, ok);
    std::string meta_path = so_path + ".meta";
    FILE* f = fopen(meta_path.c_str(), "wb");
    if (!f) return;
    fprintf(f, "abi=%d\n", PRISM_GAMELIB_ABI);
    fprintf(f, "codegen=%016llx\n", (unsigned long long)(ok ? hash : 0ull));
    fprintf(f, "engine=%s\n", PRISM_RECOMP_VERSION);
    fclose(f);
}

void start_build(BuildState& st, RepoPaths paths, GameEntry entry,
                 bool do_gen, bool do_jt, bool do_eh, bool do_compile, bool clean_rebuild) {
    st.join_if_finished();
    st.running.store(true);
    st.done.store(false);
    st.failed.store(false);
    st.cancel.store(false);
    st.progress.store(0.02f);
    st.target_id = entry.profile->id;
    {
        std::lock_guard lock(st.mu);
        st.log.clear();
        st.status = std::string("Starting build for ") + entry.profile->name + "...";
    }

    st.worker = std::thread([&st, paths, entry, do_gen, do_jt, do_eh, do_compile, clean_rebuild]() {
        std::string data = prism_data_dir();
        mkdir(data.c_str(), 0755);
        std::string log_path = data + "/launcher_" + entry.profile->id + ".log";
        FILE* logf = fopen(log_path.c_str(), "wb");

        std::string gen_dir = entry.gen_dir;
        std::string game_out_dir = paths.work_root + "/games/" + entry.profile->id;
        std::string out_so = game_out_dir + "/libprism_game.so";
        std::string obj_dir = game_out_dir + "/obj";
        std::string py = paths.python_bin;
        std::string nso_main = entry.dump_dir + "/exefs/main";
        std::string nso_sub = entry.dump_dir + "/exefs/subsdk0";

        int total_steps = (do_gen ? 2 : 0) + (do_jt ? 1 : 0) + (do_eh ? 1 : 0) + (do_compile ? 1 : 0);
        if (total_steps <= 0) total_steps = 1;
        int cur_step = 0;

        auto fail = [&](const std::string& msg) {
            st.set_status(msg);
            st.append_log("\n[ERROR] " + msg + "\n");
            st.failed.store(true);
            st.running.store(false);
            if (logf) fclose(logf);
        };

        auto run_step = [&](const std::string& label, const std::string& cmd, bool track_cc = false) -> bool {
            st.set_status(label);
            st.append_log("\n=== " + label + " ===\n$ " + cmd + "\n");
            float p_start = 0.05f + 0.90f * ((float)cur_step / (float)total_steps);
            float p_end = 0.05f + 0.90f * ((float)(cur_step + 1) / (float)total_steps);
            st.progress.store(p_start);
            int rc = run_shell_stream(cmd, st, logf, track_cc, p_start, p_end);
            if (st.cancel.load()) {
                fail("Build cancelled by user.");
                return false;
            }
            if (rc != 0) {
                fail(label + " failed (exit " + std::to_string(rc) + ")");
                return false;
            }
            cur_step++;
            st.progress.store(p_end);
            return true;
        };

        std::string mk = "mkdir -p '" + gen_dir + "' '" + obj_dir + "'";
        if (run_shell_stream(mk, st, logf) != 0) {
            fail("Failed to create output directories.");
            return;
        }

        std::string sub_bid = read_nso_build_id(nso_sub);
        std::string sub_cache_dir = !sub_bid.empty() ? (paths.work_root + "/cache/subsdk0/" + sub_bid) : "";
        std::string sub_gen_dir = !sub_cache_dir.empty() ? (sub_cache_dir + "/generated") : "";
        std::string sub_obj_dir = !sub_cache_dir.empty() ? (sub_cache_dir + "/obj") : "";
        bool sub_cache_hit = !sub_gen_dir.empty() && file_ok(sub_gen_dir + "/subsdk0_table.c") && !clean_rebuild;
        bool use_sub_cache = !sub_cache_dir.empty() && (do_gen || sub_cache_hit);

        if (do_gen) {
            if (use_sub_cache) {
                std::string mk_sub = "mkdir -p '" + sub_gen_dir + "' '" + sub_obj_dir + "'";
                if (run_shell_stream(mk_sub, st, logf) != 0) {
                    fail("Failed to create shared subsdk0 cache directories.");
                    return;
                }
                if (sub_cache_hit) {
                    st.append_log("\n[cache] Reusing shared subsdk0 (" + sub_bid + ")\n");
                    cur_step++;
                    st.progress.store(0.05f + 0.90f * ((float)cur_step / (float)total_steps));
                } else {
                    std::string c1 = "'" + py + "' '" + paths.repo_root + "/tools/gen.py' subsdk0 '" +
                                     nso_sub + "' 0x7100000000 '" + sub_gen_dir + "'";
                    if (!run_step("Lifting subsdk0 (shared cache)", c1)) return;
                }
            } else {
                std::string c1 = "'" + py + "' '" + paths.repo_root + "/tools/gen.py' subsdk0 '" +
                                 nso_sub + "' 0x7100000000 '" + gen_dir + "'";
                if (!run_step("Lifting subsdk0", c1)) return;
            }

            std::string c2 = "'" + py + "' '" + paths.repo_root + "/tools/gen.py' main '" +
                             nso_main + "' 0x7101000000 '" + gen_dir + "'";
            if (!run_step("Lifting main", c2)) return;
        }

        if (do_jt) {
            std::string c3 = "'" + py + "' '" + paths.repo_root + "/tools/fix_jumptables.py' --nso '" +
                             nso_main + "' --gen-dir '" + gen_dir + "' && '" +
                             py + "' '" + paths.repo_root + "/tools/fix_jumptables.py' --nso '" +
                             nso_main + "' --gen-dir '" + gen_dir + "'";
            if (!run_step("Resolving jump tables (2 passes)", c3)) return;
        }

        if (do_eh) {
            std::string c4 = "'" + py + "' '" + paths.repo_root + "/tools/eh_instrument.py' --nso '" +
                             nso_main + "' --gen-dir '" + gen_dir + "' --base 0x7101000000";
            if (!run_step("Instrumenting C++ exceptions (EH)", c4)) return;
        }

        if (do_compile) {
            std::string inc_dir = paths.repo_root + "/runtime/src";
            std::string entry_c = paths.repo_root + "/tools/gamelib_entry.c";
            std::string clean_cmd = clean_rebuild ? ("rm -rf '" + obj_dir + "' && ") : "";
            std::string c5;
            if (use_sub_cache) {
                std::string clean_sub = clean_rebuild ? ("rm -rf '" + sub_obj_dir + "' && ") : "";
                c5 =
                    "CC=$(command -v clang || command -v gcc || true); "
                    "if [ -z \"$CC\" ]; then echo 'No C compiler (clang/gcc) found!'; exit 1; fi; "
                    "CACHE=$(command -v ccache || command -v sccache || true); "
                    "echo \"Using compiler: $CC${CACHE:+ (cache: $CACHE)}\"; "
                    + clean_sub + clean_cmd +
                    "mkdir -p '" + sub_obj_dir + "' '" + obj_dir + "' && "
                    "SUB_N=$(find '" + sub_gen_dir + "' -maxdepth 1 -name '*.c' | wc -l); "
                    "MAIN_N=$(find '" + gen_dir + "' -maxdepth 1 -name '*.c' ! -name 'subsdk0_*.c' | wc -l); "
                    "echo \"[cc:total] $((SUB_N + MAIN_N + 1))\"; "
                    "export PRISM_CC=\"$CC\" PRISM_CACHE=\"$CACHE\" PRISM_INC='" + inc_dir + "' && "
                    "find '" + sub_gen_dir + "' -maxdepth 1 -name '*.c' -print0 | "
                    "PRISM_OBJ='" + sub_obj_dir + "' xargs -0 -r -P $(nproc) -n 1 sh -c '"
                    "base=$(basename \"$1\"); out=\"$PRISM_OBJ/$base.o\"; "
                    "if [ ! -f \"$out\" ] || [ \"$1\" -nt \"$out\" ]; then "
                    "echo \"[cc:subsdk0] $base\"; "
                    "${PRISM_CACHE:+\"$PRISM_CACHE\"} \"$PRISM_CC\" -O2 -fPIC -Wno-unused-variable -Wno-unused-label -Wno-parentheses "
                    "-Wno-shift-count-overflow -Wno-unused-function -Wno-unused-but-set-variable "
                    "-I\"$PRISM_INC\" -c \"$1\" -o \"$out\" || exit 255; else echo \"[cc:skip]\"; fi' _ && "
                    "export PRISM_OBJ='" + obj_dir + "' && "
                    "{ find '" + gen_dir + "' -maxdepth 1 -name '*.c' ! -name 'subsdk0_*.c' -print0; printf '%s\\0' '" + entry_c + "'; } | "
                    "xargs -0 -P $(nproc) -n 1 sh -c '"
                    "base=$(basename \"$1\"); out=\"$PRISM_OBJ/$base.o\"; "
                    "if [ ! -f \"$out\" ] || [ \"$1\" -nt \"$out\" ]; then "
                    "echo \"[cc] $base\"; "
                    "${PRISM_CACHE:+\"$PRISM_CACHE\"} \"$PRISM_CC\" -O2 -fPIC -Wno-unused-variable -Wno-unused-label -Wno-parentheses "
                    "-Wno-shift-count-overflow -Wno-unused-function -Wno-unused-but-set-variable "
                    "-I\"$PRISM_INC\" -c \"$1\" -o \"$out\" || exit 255; else echo \"[cc:skip]\"; fi' _ && "
                    "rm -f '" + obj_dir + "'/subsdk0_*.o && "
                    "echo '[ld] Linking " + out_so + "...' && "
                    "\"$PRISM_CC\" -shared -Wl,--allow-shlib-undefined '" + sub_obj_dir + "'/*.o '" + obj_dir + "'/*.o -o '" + out_so + "'";
            } else {
                c5 =
                    "CC=$(command -v clang || command -v gcc || true); "
                    "if [ -z \"$CC\" ]; then echo 'No C compiler (clang/gcc) found!'; exit 1; fi; "
                    "CACHE=$(command -v ccache || command -v sccache || true); "
                    "echo \"Using compiler: $CC${CACHE:+ (cache: $CACHE)}\"; "
                    + clean_cmd + "mkdir -p '" + obj_dir + "' && "
                    "MAIN_N=$(find '" + gen_dir + "' -maxdepth 1 -name '*.c' | wc -l); "
                    "echo \"[cc:total] $((MAIN_N + 1))\"; "
                    "export PRISM_CC=\"$CC\" PRISM_CACHE=\"$CACHE\" PRISM_INC='" + inc_dir + "' PRISM_OBJ='" + obj_dir + "' && "
                    "{ find '" + gen_dir + "' -maxdepth 1 -name '*.c' -print0; printf '%s\\0' '" + entry_c + "'; } | "
                    "xargs -0 -P $(nproc) -n 1 sh -c '"
                    "base=$(basename \"$1\"); out=\"$PRISM_OBJ/$base.o\"; "
                    "if [ ! -f \"$out\" ] || [ \"$1\" -nt \"$out\" ]; then "
                    "echo \"[cc] $base\"; "
                    "${PRISM_CACHE:+\"$PRISM_CACHE\"} \"$PRISM_CC\" -O2 -fPIC -Wno-unused-variable -Wno-unused-label -Wno-parentheses "
                    "-Wno-shift-count-overflow -Wno-unused-function -Wno-unused-but-set-variable "
                    "-I\"$PRISM_INC\" -c \"$1\" -o \"$out\" || exit 255; else echo \"[cc:skip]\"; fi' _ && "
                    "echo '[ld] Linking " + out_so + "...' && "
                    "\"$PRISM_CC\" -shared -Wl,--allow-shlib-undefined '" + obj_dir + "'/*.o -o '" + out_so + "'";
            }
            if (!run_step("Compiling libprism_game.so", c5, true)) return;
            write_gamelib_meta(paths, out_so);
        }

        st.progress.store(1.0f);
        st.set_status(std::string("Finished! ") + entry.profile->name + " is ready to play.");
        st.done.store(true);
        st.running.store(false);
        if (logf) fclose(logf);
    });
}

// Minimal Vulkan setup for the launcher window
struct LauncherVk {
    VkInstance instance = VK_NULL_HANDLE;
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    VkPhysicalDevice gpu = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    uint32_t queue_family = 0;
    VkQueue queue = VK_NULL_HANDLE;
    VkSwapchainKHR swapchain = VK_NULL_HANDLE;
    VkFormat format = VK_FORMAT_B8G8R8A8_UNORM;
    VkExtent2D extent{};
    VkRenderPass render_pass = VK_NULL_HANDLE;
    VkCommandPool cmd_pool = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkSemaphore img_sem = VK_NULL_HANDLE;
    VkSemaphore done_sem = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    std::vector<VkImage> images;
    std::vector<VkImageView> views;
    std::vector<VkFramebuffer> fbs;

    bool init(SDL_Window* win) {
        unsigned ext_count = 0;
        if (!SDL_Vulkan_GetInstanceExtensions(win, &ext_count, nullptr)) return false;
        std::vector<const char*> exts(ext_count);
        SDL_Vulkan_GetInstanceExtensions(win, &ext_count, exts.data());

        VkApplicationInfo ai{VK_STRUCTURE_TYPE_APPLICATION_INFO};
        ai.pApplicationName = "prism-recomp launcher";
        ai.apiVersion = VK_API_VERSION_1_1;
        VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
        ici.pApplicationInfo = &ai;
        ici.enabledExtensionCount = (uint32_t)exts.size();
        ici.ppEnabledExtensionNames = exts.data();
        if (vkCreateInstance(&ici, nullptr, &instance) != VK_SUCCESS) return false;
        if (!SDL_Vulkan_CreateSurface(win, instance, &surface)) return false;

        uint32_t gcount = 0;
        vkEnumeratePhysicalDevices(instance, &gcount, nullptr);
        if (!gcount) return false;
        std::vector<VkPhysicalDevice> gpus(gcount);
        vkEnumeratePhysicalDevices(instance, &gcount, gpus.data());
        gpu = gpus[0];

        uint32_t qcount = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(gpu, &qcount, nullptr);
        std::vector<VkQueueFamilyProperties> qprops(qcount);
        vkGetPhysicalDeviceQueueFamilyProperties(gpu, &qcount, qprops.data());
        for (uint32_t i = 0; i < qcount; i++) {
            VkBool32 pres = VK_FALSE;
            vkGetPhysicalDeviceSurfaceSupportKHR(gpu, i, surface, &pres);
            if ((qprops[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) && pres) {
                queue_family = i;
                break;
            }
        }

        float prio = 1.0f;
        VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        qci.queueFamilyIndex = queue_family;
        qci.queueCount = 1;
        qci.pQueuePriorities = &prio;
        const char* dev_exts[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
        VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
        dci.queueCreateInfoCount = 1;
        dci.pQueueCreateInfos = &qci;
        dci.enabledExtensionCount = 1;
        dci.ppEnabledExtensionNames = dev_exts;
        if (vkCreateDevice(gpu, &dci, nullptr, &device) != VK_SUCCESS) return false;
        vkGetDeviceQueue(device, queue_family, 0, &queue);

        VkCommandPoolCreateInfo cpci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        cpci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        cpci.queueFamilyIndex = queue_family;
        vkCreateCommandPool(device, &cpci, nullptr, &cmd_pool);
        VkCommandBufferAllocateInfo cbai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        cbai.commandPool = cmd_pool;
        cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        cbai.commandBufferCount = 1;
        vkAllocateCommandBuffers(device, &cbai, &cmd);

        VkSemaphoreCreateInfo sci{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        vkCreateSemaphore(device, &sci, nullptr, &img_sem);
        vkCreateSemaphore(device, &sci, nullptr, &done_sem);
        VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        fci.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        vkCreateFence(device, &fci, nullptr, &fence);

        return rebuild_swapchain(win);
    }

    void destroy_swapchain() {
        for (auto fb : fbs) vkDestroyFramebuffer(device, fb, nullptr);
        fbs.clear();
        for (auto v : views) vkDestroyImageView(device, v, nullptr);
        views.clear();
        images.clear();
        if (swapchain) {
            vkDestroySwapchainKHR(device, swapchain, nullptr);
            swapchain = VK_NULL_HANDLE;
        }
    }

    bool rebuild_swapchain(SDL_Window* win) {
        vkDeviceWaitIdle(device);
        destroy_swapchain();
        int w = 0, h = 0;
        SDL_Vulkan_GetDrawableSize(win, &w, &h);
        if (w <= 0 || h <= 0) return false;

        VkSurfaceCapabilitiesKHR caps{};
        vkGetPhysicalDeviceSurfaceCapabilitiesKHR(gpu, surface, &caps);
        extent = caps.currentExtent.width != UINT32_MAX ? caps.currentExtent
                                                        : VkExtent2D{(uint32_t)w, (uint32_t)h};
        uint32_t fcount = 0;
        vkGetPhysicalDeviceSurfaceFormatsKHR(gpu, surface, &fcount, nullptr);
        std::vector<VkSurfaceFormatKHR> fmts(fcount);
        vkGetPhysicalDeviceSurfaceFormatsKHR(gpu, surface, &fcount, fmts.data());
        format = fmts.empty() ? VK_FORMAT_B8G8R8A8_UNORM : fmts[0].format;
        VkColorSpaceKHR cs = fmts.empty() ? VK_COLOR_SPACE_SRGB_NONLINEAR_KHR : fmts[0].colorSpace;
        for (auto& sf : fmts) {
            if (sf.format == VK_FORMAT_B8G8R8A8_UNORM && sf.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
                format = sf.format;
                cs = sf.colorSpace;
                break;
            }
        }

        if (!render_pass) {
            VkAttachmentDescription att{};
            att.format = format;
            att.samples = VK_SAMPLE_COUNT_1_BIT;
            att.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
            att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            att.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            att.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
            VkAttachmentReference ref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
            VkSubpassDescription sp{};
            sp.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
            sp.colorAttachmentCount = 1;
            sp.pColorAttachments = &ref;
            VkSubpassDependency dep{};
            dep.srcSubpass = VK_SUBPASS_EXTERNAL;
            dep.dstSubpass = 0;
            dep.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
            dep.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
            dep.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
            VkRenderPassCreateInfo rpci{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
            rpci.attachmentCount = 1;
            rpci.pAttachments = &att;
            rpci.subpassCount = 1;
            rpci.pSubpasses = &sp;
            rpci.dependencyCount = 1;
            rpci.pDependencies = &dep;
            vkCreateRenderPass(device, &rpci, nullptr, &render_pass);
        }

        uint32_t img_count = std::max(caps.minImageCount, 2u);
        if (caps.maxImageCount > 0 && img_count > caps.maxImageCount) img_count = caps.maxImageCount;
        VkSwapchainCreateInfoKHR sci{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
        sci.surface = surface;
        sci.minImageCount = img_count;
        sci.imageFormat = format;
        sci.imageColorSpace = cs;
        sci.imageExtent = extent;
        sci.imageArrayLayers = 1;
        sci.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        sci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
        sci.preTransform = caps.currentTransform;
        sci.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
        sci.presentMode = VK_PRESENT_MODE_FIFO_KHR;
        sci.clipped = VK_TRUE;
        if (vkCreateSwapchainKHR(device, &sci, nullptr, &swapchain) != VK_SUCCESS) return false;

        vkGetSwapchainImagesKHR(device, swapchain, &img_count, nullptr);
        images.resize(img_count);
        vkGetSwapchainImagesKHR(device, swapchain, &img_count, images.data());
        views.resize(img_count);
        fbs.resize(img_count);
        for (uint32_t i = 0; i < img_count; i++) {
            VkImageViewCreateInfo vci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
            vci.image = images[i];
            vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
            vci.format = format;
            vci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            vkCreateImageView(device, &vci, nullptr, &views[i]);
            VkFramebufferCreateInfo fci{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
            fci.renderPass = render_pass;
            fci.attachmentCount = 1;
            fci.pAttachments = &views[i];
            fci.width = extent.width;
            fci.height = extent.height;
            fci.layers = 1;
            vkCreateFramebuffer(device, &fci, nullptr, &fbs[i]);
        }
        return true;
    }

    void shutdown() {
        if (!device) return;
        vkDeviceWaitIdle(device);
        destroy_swapchain();
        if (render_pass) vkDestroyRenderPass(device, render_pass, nullptr);
        if (fence) vkDestroyFence(device, fence, nullptr);
        if (img_sem) vkDestroySemaphore(device, img_sem, nullptr);
        if (done_sem) vkDestroySemaphore(device, done_sem, nullptr);
        if (cmd_pool) vkDestroyCommandPool(device, cmd_pool, nullptr);
        vkDestroyDevice(device, nullptr);
        if (surface) vkDestroySurfaceKHR(instance, surface, nullptr);
        if (instance) vkDestroyInstance(instance, nullptr);
        device = VK_NULL_HANDLE;
    }
};

void apply_prism_style() {
    ImGuiStyle& s = ImGui::GetStyle();
    s = ImGuiStyle();
    ImGui::StyleColorsDark(&s);
    s.WindowRounding = 0.0f;
    s.ChildRounding = 10.0f;
    s.FrameRounding = 7.0f;
    s.GrabRounding = 6.0f;
    s.ScrollbarRounding = 8.0f;
    s.FramePadding = ImVec2(12.0f, 8.0f);
    s.ItemSpacing = ImVec2(10.0f, 8.0f);
    s.WindowBorderSize = 0.0f;
    s.ChildBorderSize = 1.0f;

    ImVec4* c = s.Colors;
    const ImVec4 gold(0.95f, 0.76f, 0.34f, 1.00f);
    const ImVec4 gold_dim(0.68f, 0.52f, 0.22f, 1.00f);
    c[ImGuiCol_WindowBg] = ImVec4(0.06f, 0.07f, 0.10f, 1.00f);
    c[ImGuiCol_ChildBg] = ImVec4(0.09f, 0.11f, 0.15f, 1.00f);
    c[ImGuiCol_Border] = ImVec4(0.32f, 0.38f, 0.50f, 0.30f);
    c[ImGuiCol_Text] = ImVec4(0.95f, 0.94f, 0.90f, 1.00f);
    c[ImGuiCol_TextDisabled] = ImVec4(0.58f, 0.62f, 0.70f, 1.00f);
    c[ImGuiCol_FrameBg] = ImVec4(0.13f, 0.16f, 0.22f, 1.00f);
    c[ImGuiCol_FrameBgHovered] = ImVec4(0.19f, 0.24f, 0.33f, 1.00f);
    c[ImGuiCol_Button] = ImVec4(0.14f, 0.18f, 0.25f, 1.00f);
    c[ImGuiCol_ButtonHovered] = ImVec4(0.22f, 0.28f, 0.40f, 1.00f);
    c[ImGuiCol_ButtonActive] = ImVec4(0.28f, 0.36f, 0.52f, 1.00f);
    c[ImGuiCol_CheckMark] = gold;
    c[ImGuiCol_PlotHistogram] = gold;
    c[ImGuiCol_SliderGrab] = gold_dim;
    c[ImGuiCol_SliderGrabActive] = gold;
}

}  // namespace

extern "C" {

bool echo_gamelib_needs_update(const char* game_dir, char* out_reason, size_t out_size) {
    if (!game_dir || !game_dir[0]) return false;
    const char* env_lib = getenv("PRISM_GAME_LIB");
    if (!env_lib || !env_lib[0]) env_lib = getenv("ECHO_GAME_LIB");
    std::vector<std::string> candidates;
    if (env_lib && env_lib[0]) candidates.push_back(std::string(env_lib) + ".meta");
    candidates.push_back(std::string(game_dir) + "/libprism_game.so.meta");
    candidates.push_back(get_exe_dir() + "/libprism_game.so.meta");

    std::string meta_path;
    for (const auto& p : candidates) {
        if (file_ok(p)) { meta_path = p; break; }
    }
    if (meta_path.empty()) return false;  // legacy pre-stamp .so: don't force rebuild

    FILE* f = fopen(meta_path.c_str(), "rb");
    if (!f) return false;
    int meta_abi = -1;
    uint64_t meta_hash = 0;
    char line[256];
    while (fgets(line, sizeof line, f)) {
        if (strncmp(line, "abi=", 4) == 0) meta_abi = atoi(line + 4);
        else if (strncmp(line, "codegen=", 8) == 0) meta_hash = strtoull(line + 8, nullptr, 16);
    }
    fclose(f);

    if (meta_abi >= 0 && meta_abi != PRISM_GAMELIB_ABI) {
        if (out_reason && out_size > 0) {
            snprintf(out_reason, out_size, "Game library ABI updated (%d -> %d). Rebuild required.",
                     meta_abi, PRISM_GAMELIB_ABI);
        }
        return true;
    }
    if (meta_hash != 0) {
        RepoPaths paths = detect_paths(game_dir);
        bool ok = false;
        uint64_t cur_hash = compute_codegen_hash(paths, ok);
        if (ok && cur_hash != meta_hash) {
            if (out_reason && out_size > 0) {
                snprintf(out_reason, out_size, "Recompiler codegen updated. Rebuild recommended.");
            }
            return true;
        }
    }
    return false;
}

int echo_prepare_headless(const char* game_dir) {
    if (!game_dir || !dir_ok(game_dir)) {
        printf("wrong-input game folder not found: %s\n", game_dir ? game_dir : "(null)");
        fflush(stdout);
        return 1;
    }
    std::string gd(game_dir);
    std::string nso_main = gd + "/exefs/main";
    std::string nso_sub = gd + "/exefs/subsdk0";
    if (!file_ok(nso_main)) {
        printf("wrong-input game missing exefs/main in %s\n", game_dir);
        fflush(stdout);
        return 1;
    }
    if (!file_ok(nso_sub)) {
        printf("wrong-input game missing exefs/subsdk0 in %s\n", game_dir);
        fflush(stdout);
        return 1;
    }

    std::string data = prism_data_dir();
    mkdir(data.c_str(), 0755);
    std::string out_so = data + "/" + ECHO_GAMELIB_NAME;
    if (file_ok(out_so) || gamelib_present(game_dir)) {
        printf("progress 1.0 Ready\n");
        fflush(stdout);
        return 0;
    }

    RepoPaths paths = detect_paths(game_dir);
    std::string bid = read_nso_build_id(nso_main);
    const GameProfile* prof = game_profile_select_by_build_id(bid.c_str());
    std::string game_id = (prof && prof->id) ? std::string(prof->id) : std::string("game");

    std::string work_dir = data + "/build_" + game_id;
    std::string gen_dir = work_dir + "/generated";
    std::string obj_dir = work_dir + "/obj";
    std::string py = paths.python_bin;
    std::string inc_dir = paths.repo_root + "/runtime/src";
    std::string entry_c = paths.repo_root + "/tools/gamelib_entry.c";

    auto run_step = [&](float prog, const char* label, const std::string& cmd) -> bool {
        printf("progress %.2f %s\n", prog, label);
        fflush(stdout);
        int rc = system(cmd.c_str());
        if (rc != 0) {
            fprintf(stderr, "[prepare] step failed (rc=%d): %s\n", rc, label);
            return false;
        }
        return true;
    };

    std::string sub_bid = read_nso_build_id(nso_sub);
    std::string sub_gen_dir = !sub_bid.empty() ? (data + "/cache/subsdk0/" + sub_bid + "/generated") : gen_dir;
    std::string sub_obj_dir = !sub_bid.empty() ? (data + "/cache/subsdk0/" + sub_bid + "/obj") : obj_dir;
    std::string mk = "mkdir -p '" + gen_dir + "' '" + obj_dir + "' '" + sub_gen_dir + "' '" + sub_obj_dir + "'";
    if (system(mk.c_str()) != 0) return 1;

    if (!file_ok(sub_gen_dir + "/subsdk0_table.c")) {
        if (!run_step(0.05f, "Lifting subsdk0",
                      "'" + py + "' '" + paths.repo_root + "/tools/gen.py' subsdk0 '" +
                          nso_sub + "' 0x7100000000 '" + sub_gen_dir + "'"))
            return 1;
    } else {
        printf("progress 0.15 Reusing cached subsdk0\n");
        fflush(stdout);
    }

    if (!run_step(0.20f, "Lifting main",
                  "'" + py + "' '" + paths.repo_root + "/tools/gen.py' main '" +
                      nso_main + "' 0x7101000000 '" + gen_dir + "'"))
        return 1;

    if (!run_step(0.45f, "Resolving jump tables (2 passes)",
                  "'" + py + "' '" + paths.repo_root + "/tools/fix_jumptables.py' --nso '" +
                      nso_main + "' --gen-dir '" + gen_dir + "' && '" +
                      py + "' '" + paths.repo_root + "/tools/fix_jumptables.py' --nso '" +
                      nso_main + "' --gen-dir '" + gen_dir + "'"))
        return 1;

    if (!run_step(0.60f, "Instrumenting C++ exceptions (EH)",
                  "'" + py + "' '" + paths.repo_root + "/tools/eh_instrument.py' --nso '" +
                      nso_main + "' --gen-dir '" + gen_dir + "' --base 0x7101000000"))
        return 1;

    std::string compile_cmd;
    if (!sub_bid.empty()) {
        compile_cmd =
            "CC=$(command -v clang || command -v gcc || true); "
            "if [ -z \"$CC\" ]; then echo 'No C compiler (clang/gcc) found!' >&2; exit 1; fi; "
            "export PRISM_CC=\"$CC\" PRISM_INC='" + inc_dir + "' && "
            "PRISM_OBJ='" + sub_obj_dir + "' find '" + sub_gen_dir + "' -maxdepth 1 -name '*.c' -print0 | "
            "PRISM_OBJ='" + sub_obj_dir + "' xargs -0 -r -P $(nproc) -n 1 sh -c '"
            "base=$(basename \"$1\"); out=\"$PRISM_OBJ/$base.o\"; "
            "if [ ! -f \"$out\" ] || [ \"$1\" -nt \"$out\" ]; then "
            "\"$PRISM_CC\" -O2 -fPIC -Wno-unused-variable -Wno-unused-label -Wno-parentheses "
            "-Wno-shift-count-overflow -Wno-unused-function -Wno-unused-but-set-variable "
            "-I\"$PRISM_INC\" -c \"$1\" -o \"$out\" || exit 255; fi' _ && "
            "export PRISM_OBJ='" + obj_dir + "' && "
            "{ find '" + gen_dir + "' -maxdepth 1 -name '*.c' ! -name 'subsdk0_*.c' -print0; printf '%s\\0' '" + entry_c + "'; } | "
            "xargs -0 -P $(nproc) -n 1 sh -c '"
            "base=$(basename \"$1\"); out=\"$PRISM_OBJ/$base.o\"; "
            "if [ ! -f \"$out\" ] || [ \"$1\" -nt \"$out\" ]; then "
            "\"$PRISM_CC\" -O2 -fPIC -Wno-unused-variable -Wno-unused-label -Wno-parentheses "
            "-Wno-shift-count-overflow -Wno-unused-function -Wno-unused-but-set-variable "
            "-I\"$PRISM_INC\" -c \"$1\" -o \"$out\" || exit 255; fi' _ && "
            "\"$PRISM_CC\" -shared -Wl,--allow-shlib-undefined '" + sub_obj_dir + "'/*.o '" + obj_dir + "'/*.o -o '" + out_so + "'";
    } else {
        compile_cmd =
            "CC=$(command -v clang || command -v gcc || true); "
            "if [ -z \"$CC\" ]; then echo 'No C compiler (clang/gcc) found!' >&2; exit 1; fi; "
            "export PRISM_CC=\"$CC\" PRISM_INC='" + inc_dir + "' PRISM_OBJ='" + obj_dir + "' && "
            "{ find '" + gen_dir + "' -maxdepth 1 -name '*.c' -print0; printf '%s\\0' '" + entry_c + "'; } | "
            "xargs -0 -P $(nproc) -n 1 sh -c '"
            "base=$(basename \"$1\"); out=\"$PRISM_OBJ/$base.o\"; "
            "if [ ! -f \"$out\" ] || [ \"$1\" -nt \"$out\" ]; then "
            "\"$PRISM_CC\" -O2 -fPIC -Wno-unused-variable -Wno-unused-label -Wno-parentheses "
            "-Wno-shift-count-overflow -Wno-unused-function -Wno-unused-but-set-variable "
            "-I\"$PRISM_INC\" -c \"$1\" -o \"$out\" || exit 255; fi' _ && "
            "\"$PRISM_CC\" -shared -Wl,--allow-shlib-undefined '" + obj_dir + "'/*.o -o '" + out_so + "'";
    }
    if (!run_step(0.70f, "Compiling libprism_game.so", compile_cmd)) return 1;

    printf("progress 1.0 Ready\n");
    fflush(stdout);
    return 0;
}

bool echo_run_launcher(const char* initial_game_dir, const char* reason,
                       char* out_game_dir, size_t out_size) {
    (void)reason;
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER) != 0) {
        fprintf(stderr, "[launcher] SDL_Init failed: %s\n", SDL_GetError());
        return false;
    }

    SDL_Window* win = SDL_CreateWindow("Prism Recomp — Launcher",
                                       SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                       1040, 660,
                                       SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
    if (!win) {
        fprintf(stderr, "[launcher] SDL_CreateWindow failed: %s\n", SDL_GetError());
        SDL_Quit();
        return false;
    }
    set_prism_window_icon(win);

    std::vector<SDL_GameController*> controllers;
    for (int i = 0; i < SDL_NumJoysticks(); i++) {
        if (SDL_IsGameController(i)) {
            if (SDL_GameController* gc = SDL_GameControllerOpen(i)) {
                controllers.push_back(gc);
            }
        }
    }

    LauncherVk vk;
    if (!vk.init(win)) {
        fprintf(stderr, "[launcher] Vulkan init failed\n");
        SDL_DestroyWindow(win);
        SDL_Quit();
        return false;
    }

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;
    prism_ui::UiFonts ui_fonts = prism_ui::load_ui_fonts();
    apply_prism_style();
    io.FontGlobalScale = ui_fonts.font_scale(1.0f);
    ImGui_ImplSDL2_InitForVulkan(win);

    ImGui_ImplVulkan_InitInfo init{};
    init.ApiVersion = VK_API_VERSION_1_1;
    init.Instance = vk.instance;
    init.PhysicalDevice = vk.gpu;
    init.Device = vk.device;
    init.QueueFamily = vk.queue_family;
    init.Queue = vk.queue;
    init.RenderPass = vk.render_pass;
    init.MinImageCount = std::max((uint32_t)vk.images.size(), 2u);
    init.ImageCount = std::max((uint32_t)vk.images.size(), 2u);
    init.MSAASamples = VK_SAMPLE_COUNT_1_BIT;
    init.DescriptorPoolSize = 8;
    ImGui_ImplVulkan_Init(&init);

    RepoPaths paths = detect_paths(initial_game_dir);
    char games_root_buf[1024];
    snprintf(games_root_buf, sizeof(games_root_buf), "%s", paths.games_root.c_str());
    char data_dir_buf[1024];
    snprintf(data_dir_buf, sizeof(data_dir_buf), "%s", prism_data_dir().c_str());

    std::vector<GameEntry> games = scan_games(paths);
    static UpdateState s_update_state;
    const char* no_upd = getenv("PRISM_NO_UPDATE_CHECK");
    if (!no_upd || strcmp(no_upd, "1") != 0) {
        start_update_check(s_update_state);
    }
    int selected = 0;
    for (int i = 0; i < (int)games.size(); i++) {
        if (games[i].compiled) {
            selected = i;
            break;
        }
    }

    bool do_gen = true;
    bool do_jt = true;
    bool do_eh = true;
    bool do_compile = true;
    bool clean_rebuild = false;
    bool log_user_toggled = false;
    bool log_open = false;
    bool open_clean_confirm = false;
    std::vector<GameEntry> build_queue;
    int queue_total = 0;
    int queue_done = 0;
    BuildState bstate;

    bool quit = false;
    bool play = false;

    while (!quit && !play) {
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            ImGui_ImplSDL2_ProcessEvent(&ev);
            if (ev.type == SDL_QUIT) {
                quit = true;
            } else if (ev.type == SDL_WINDOWEVENT && ev.window.event == SDL_WINDOWEVENT_SIZE_CHANGED) {
                vk.rebuild_swapchain(win);
            } else if (ev.type == SDL_CONTROLLERDEVICEADDED) {
                if (SDL_IsGameController(ev.cdevice.which)) {
                    if (SDL_GameController* gc = SDL_GameControllerOpen(ev.cdevice.which)) {
                        controllers.push_back(gc);
                    }
                }
            } else if (ev.type == SDL_CONTROLLERDEVICEREMOVED) {
                SDL_JoystickID jid = ev.cdevice.which;
                controllers.erase(
                    std::remove_if(controllers.begin(), controllers.end(),
                                   [jid](SDL_GameController* gc) {
                                       SDL_Joystick* j = SDL_GameControllerGetJoystick(gc);
                                       if (j && SDL_JoystickInstanceID(j) == jid) {
                                           SDL_GameControllerClose(gc);
                                           return true;
                                       }
                                       return false;
                                   }),
                    controllers.end());
            }
        }

        if (bstate.done.exchange(false)) {
            games = scan_games(paths);
            if (!build_queue.empty() && !bstate.cancel.load() && !bstate.failed.load()) {
                queue_done++;
                GameEntry next = build_queue.front();
                build_queue.erase(build_queue.begin());
                for (int i = 0; i < (int)games.size(); i++) {
                    if (strcmp(games[i].profile->id, next.profile->id) == 0) {
                        selected = i;
                        break;
                    }
                }
                log_user_toggled = false;
                log_open = true;
                start_build(bstate, paths, next, true, true, true, true, false);
            } else {
                build_queue.clear();
                queue_total = 0;
                queue_done = 0;
            }
        }
        if (bstate.running.load(std::memory_order_acquire) || bstate.failed.load(std::memory_order_acquire)) {
            if (!log_user_toggled) log_open = true;
            if (bstate.failed.load(std::memory_order_acquire) || bstate.cancel.load(std::memory_order_acquire)) {
                build_queue.clear();
                queue_total = 0;
                queue_done = 0;
            }
        }

        int win_w = 0, win_h = 0;
        SDL_GetWindowSize(win, &win_w, &win_h);
        if (win_w <= 0 || win_h <= 0) {
            SDL_Delay(16);
            continue;
        }

        ImGui_ImplVulkan_NewFrame();
        ImGui_ImplSDL2_NewFrame();
        ImGui::NewFrame();

        ImGui::SetNextWindowPos(ImVec2(0, 0), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2((float)win_w, (float)win_h), ImGuiCond_Always);
        ImGui::Begin("##prism_launcher", nullptr,
                     ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                         ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse);

        const float sidebar_w = 278.0f;
        const float footer_h = 44.0f;
        const float body_h = (float)win_h - footer_h - 16.0f;

        // Left game list
        int ready_count = 0;
        int missing_build_count = 0;
        for (const GameEntry& ge : games) {
            if (ge.compiled && ge.dumped) ready_count++;
            else if (ge.dumped && !ge.compiled) missing_build_count++;
        }
        ImGui::BeginChild("##games_list", ImVec2(sidebar_w, body_h), true);
        ImGui::TextColored(ImVec4(0.95f, 0.76f, 0.34f, 1.00f), "PRISM RECOMP");
        ImGui::SameLine(sidebar_w - 64.0f);
        ImGui::TextDisabled("%s", PRISM_RECOMP_VERSION);
        ImGui::TextDisabled("Pixel Remaster Suite (%d/%d)", ready_count, (int)games.size());
        if (s_update_state.has_update.load(std::memory_order_acquire)) {
            std::string tag;
            {
                std::lock_guard lock(s_update_state.mu);
                tag = s_update_state.latest_tag;
            }
            if (!tag.empty()) {
                std::string lbl = "Update available: " + tag;
                if (prism_ui::secondary_button(lbl.c_str(), ImVec2(-1, 26.0f))) {
                    open_folder("https://github.com/patrickksmdev/prism-recomp/releases/latest");
                }
            }
        }
        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        for (int i = 0; i < (int)games.size(); i++) {
            const GameEntry& g = games[i];
            bool is_sel = (i == selected);
            ImVec4 badge_col = (g.compiled && g.dumped) ? ImVec4(0.32f, 0.85f, 0.56f, 1.0f)
                              : g.generated ? ImVec4(0.95f, 0.78f, 0.32f, 1.0f)
                              : g.dumped ? ImVec4(0.45f, 0.72f, 0.98f, 1.0f)
                              : ImVec4(0.55f, 0.58f, 0.64f, 1.0f);
            const char* badge = (g.compiled && g.dumped) ? "READY"
                              : g.generated ? "UNBUILT"
                              : g.dumped ? "DUMPED"
                              : "MISSING";

            ImVec4 accent = game_accent_color(g.profile->id);
            if (is_sel) ImGui::PushStyleColor(ImGuiCol_Header, ImVec4(0.20f, 0.25f, 0.36f, 1.0f));
            ImVec2 row_pos = ImGui::GetCursorScreenPos();
            char label[128];
            snprintf(label, sizeof(label), "  %s##g_%d", g.profile->name, i);
            if (ImGui::Selectable(label, is_sel, ImGuiSelectableFlags_AllowDoubleClick, ImVec2(0, 36.0f))) {
                selected = i;
                if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && g.compiled && g.dumped && !bstate.running.load()) {
                    snprintf(out_game_dir, out_size, "%s", g.dump_dir.c_str());
                    setenv("PRISM_GAME_LIB", g.lib_path.c_str(), 1);
                    setenv("ECHO_GAME_LIB", g.lib_path.c_str(), 1);
                    play = true;
                }
            }
            if (is_sel) {
                ImGui::GetWindowDrawList()->AddRectFilled(
                    ImVec2(row_pos.x, row_pos.y + 4.0f),
                    ImVec2(row_pos.x + 4.0f, row_pos.y + 32.0f),
                    ImGui::ColorConvertFloat4ToU32(accent), 2.0f);
                ImGui::PopStyleColor();
            }
            if (ImGui::IsItemHovered() && g.compiled && g.dumped) {
                ImGui::SetTooltip("Double-click to launch %s", g.profile->name);
            }
            ImGui::SameLine(sidebar_w - 84.0f);
            ImGui::TextColored(badge_col, "%s", badge);
        }
        if (missing_build_count > 0) {
            ImGui::Spacing();
            ImGui::Separator();
            ImGui::Spacing();
            bool sidebar_busy = bstate.running.load(std::memory_order_acquire);
            ImGui::BeginDisabled(sidebar_busy);
            char batch_label[64];
            snprintf(batch_label, sizeof(batch_label), "Build All Missing (%d)", missing_build_count);
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.86f, 0.64f, 0.22f, 1.0f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.95f, 0.74f, 0.30f, 1.0f));
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.76f, 0.54f, 0.16f, 1.0f));
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.08f, 0.07f, 0.05f, 1.0f));
            if (ImGui::Button(batch_label, ImVec2(-1.0f, 34.0f))) {
                build_queue.clear();
                for (int i = 0; i < (int)games.size(); i++) {
                    if (games[i].dumped && !games[i].compiled) {
                        build_queue.push_back(games[i]);
                    }
                }
                if (!build_queue.empty()) {
                    queue_total = (int)build_queue.size();
                    queue_done = 0;
                    GameEntry first = build_queue.front();
                    build_queue.erase(build_queue.begin());
                    for (int i = 0; i < (int)games.size(); i++) {
                        if (strcmp(games[i].profile->id, first.profile->id) == 0) {
                            selected = i;
                            break;
                        }
                    }
                    log_user_toggled = false;
                    log_open = true;
                    start_build(bstate, paths, first, true, true, true, true, false);
                }
            }
            ImGui::PopStyleColor(4);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                ImGui::SetTooltip("Compile all dumped games sequentially (reuses shared subsdk0 cache)");
            }
            ImGui::EndDisabled();
        }
        ImGui::EndChild();

        ImGui::SameLine();

        // Right detail + actions panel
        ImGui::BeginChild("##game_detail", ImVec2(0, body_h), true);
        bool busy = bstate.running.load(std::memory_order_acquire);

        if (selected >= 0 && selected < (int)games.size()) {
            GameEntry g = games[selected];

            // Header: title + friendly status pill
            ImGui::SetWindowFontScale(1.45f);
            ImGui::TextColored(ImVec4(0.98f, 0.96f, 0.90f, 1.0f), "%s", g.profile->name);
            ImGui::SetWindowFontScale(1.0f);

            ImVec4 status_col = (g.compiled && g.dumped) ? ImVec4(0.32f, 0.85f, 0.56f, 1.0f)
                              : g.dumped ? ImVec4(0.95f, 0.78f, 0.32f, 1.0f)
                              : ImVec4(0.90f, 0.45f, 0.45f, 1.0f);
            const char* status_text = (g.compiled && g.dumped) ? "Ready to play"
                                    : g.dumped ? "Dump found — click Build to compile"
                                    : "Game files not found";
            ImGui::TextColored(status_col, "%s", status_text);
            ImGui::SameLine(0.0f, 10.0f);
            ImGui::TextDisabled("|");
            ImGui::SameLine(0.0f, 10.0f);
            ImGui::TextColored(g.has_saves ? ImVec4(0.32f, 0.85f, 0.56f, 1.0f)
                                           : ImVec4(0.58f, 0.62f, 0.70f, 1.0f),
                               "%s", g.has_saves ? "Save found" : "No saves yet");
            if (g.mod_files > 0) {
                ImGui::SameLine(0.0f, 10.0f);
                ImGui::TextDisabled("|");
                ImGui::SameLine(0.0f, 10.0f);
                ImGui::TextColored(ImVec4(0.45f, 0.72f, 0.98f, 1.0f), "Mods: %d", g.mod_files);
            }
            if (g.playtime_sec > 0 || g.last_played > 0 || !g.last_backup_label.empty()) {
                std::string meta_line;
                if (g.playtime_sec > 0) {
                    meta_line += "Playtime: " + format_playtime(g.playtime_sec);
                }
                if (g.last_played > 0) {
                    if (!meta_line.empty()) meta_line += "  |  ";
                    meta_line += "Last played: " + format_epoch(g.last_played);
                }
                if (!g.last_backup_label.empty()) {
                    if (!meta_line.empty()) meta_line += "  |  ";
                    meta_line += "Last backup: " + g.last_backup_label;
                }
                ImGui::TextColored(ImVec4(0.62f, 0.66f, 0.74f, 1.0f), "%s", meta_line.c_str());
            }

            ImGui::Spacing();

            // Primary action bar right at the top
            if (g.compiled && g.dumped) {
                ImGui::BeginDisabled(busy);
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.20f, 0.68f, 0.42f, 1.0f));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.26f, 0.78f, 0.50f, 1.0f));
                ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.16f, 0.56f, 0.34f, 1.0f));
                if (ImGui::Button("PLAY", ImVec2(170.0f, 44.0f))) {
                    save_game_last_played(g.profile->id, g.playtime_sec);
                    snprintf(out_game_dir, out_size, "%s", g.dump_dir.c_str());
                    setenv("PRISM_GAME_LIB", g.lib_path.c_str(), 1);
                    setenv("ECHO_GAME_LIB", g.lib_path.c_str(), 1);
                    play = true;
                }
                ImGui::PopStyleColor(3);
                ImGui::EndDisabled();

                ImGui::SameLine();
                ImGui::BeginDisabled(busy);
                if (ImGui::Button("Rebuild", ImVec2(110.0f, 44.0f))) {
                    if (clean_rebuild) {
                        open_clean_confirm = true;
                    } else {
                        log_user_toggled = false;
                        log_open = true;
                        start_build(bstate, paths, g, do_gen, do_jt, do_eh, do_compile, false);
                    }
                }
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                    ImGui::SetTooltip("Incrementally rebuild game code (reuses cached objects & shared subsdk0)");
                }
                ImGui::EndDisabled();
            } else if (g.dumped) {
                ImGui::BeginDisabled(busy);
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.86f, 0.64f, 0.22f, 1.0f));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.95f, 0.74f, 0.30f, 1.0f));
                ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.76f, 0.54f, 0.16f, 1.0f));
                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.08f, 0.07f, 0.05f, 1.0f));
                if (ImGui::Button("BUILD GAME", ImVec2(170.0f, 44.0f))) {
                    if (clean_rebuild) {
                        open_clean_confirm = true;
                    } else {
                        log_user_toggled = false;
                        log_open = true;
                        start_build(bstate, paths, g, do_gen, do_jt, do_eh, do_compile, false);
                    }
                }
                ImGui::PopStyleColor(4);
                ImGui::EndDisabled();
            } else {
                if (ImGui::Button("Open Games Folder", ImVec2(170.0f, 44.0f))) {
                    open_folder(paths.games_root);
                }
                ImGui::SameLine();
                if (ImGui::Button("Refresh", ImVec2(100.0f, 44.0f))) {
                    games = scan_games(paths);
                }
            }

            if (busy) {
                ImGui::SameLine();
                if (ImGui::Button("Cancel", ImVec2(100.0f, 44.0f))) {
                    build_queue.clear();
                    queue_total = 0;
                    queue_done = 0;
                    bstate.cancel.store(true);
                    int pid = bstate.active_pid.load();
                    if (pid > 0) kill(pid, SIGTERM);
                }
            } else {
                ImGui::Dummy(ImVec2(0.0f, 6.0f));
                const float sec_h = 32.0f;
                const float gap = 8.0f;
                const float avail_w = ImGui::GetContentRegionAvail().x;
                const float sec_w = std::max(96.0f, std::min(132.0f, (avail_w - gap * 3.0f) * 0.25f));
                if (prism_ui::secondary_button("Open Saves", ImVec2(sec_w, sec_h))) {
                    std::string base = prism_data_dir() + "/saves";
                    mkdir(base.c_str(), 0755);
                    open_folder(base + "/" + g.profile->id);
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Open save files folder for %s", g.profile->id);
                ImGui::SameLine(0.0f, gap);
                if (prism_ui::secondary_button("Backups", ImVec2(sec_w, sec_h))) {
                    ImGui::OpenPopup("Restore Save Backup");
                }
                if (ImGui::IsItemHovered()) {
                    ImGui::SetTooltip("Restore, export, or import saves for %s (%d backup%s available)",
                                      g.profile->id, g.backup_count, g.backup_count == 1 ? "" : "s");
                }
                ImGui::SameLine(0.0f, gap);
                if (prism_ui::secondary_button("Open Mods", ImVec2(sec_w, sec_h))) {
                    std::string base = prism_data_dir() + "/mods";
                    mkdir(base.c_str(), 0755);
                    open_folder(base + "/" + g.profile->id);
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Open LayeredFS mods folder for %s", g.profile->id);
                ImGui::SameLine(0.0f, gap);
                if (prism_ui::secondary_button("Diagnostics", ImVec2(sec_w, sec_h))) {
                    std::string out_path;
                    if (export_diagnostics_report(g, out_path)) {
                        open_folder(prism_data_dir() + "/exports");
                    }
                }
                if (ImGui::IsItemHovered()) {
                    ImGui::SetTooltip("Export settings, build_id, and mod list (no game files) to exports/");
                }

                static std::string s_restore_msg;
                static bool s_restore_err = false;
                static std::string s_restore_game;
                static bool s_import_mode = false;
                if (s_restore_game != g.profile->id) {
                    s_restore_game = g.profile->id;
                    s_restore_msg.clear();
                    s_restore_err = false;
                    s_import_mode = false;
                }
                ImGui::SetNextWindowSize(ImVec2(580.0f, 380.0f), ImGuiCond_Appearing);
                if (ImGui::BeginPopupModal("Restore Save Backup", nullptr, ImGuiWindowFlags_NoResize)) {
                    if (!s_import_mode) {
                        auto backups = list_save_backups(g.profile->id);
                        ImGui::TextColored(prism_ui::kAccent, "%s — Save Backups", g.profile->name);
                        ImGui::TextDisabled("Restoring creates a safety backup of your current save first.");
                        ImGui::Separator();
                        ImGui::Spacing();
                        if (!s_restore_msg.empty()) {
                            ImGui::TextColored(s_restore_err ? ImVec4(1.0f, 0.45f, 0.45f, 1.0f)
                                                             : ImVec4(0.32f, 0.88f, 0.56f, 1.0f),
                                               "%s", s_restore_msg.c_str());
                            ImGui::Spacing();
                        }
                        ImGui::BeginChild("##backup_list", ImVec2(0, -48.0f), ImGuiChildFlags_Border);
                        if (backups.empty()) {
                            ImGui::TextDisabled("No backups found.");
                        } else {
                            for (size_t bi = 0; bi < backups.size(); ++bi) {
                                const auto& b = backups[bi];
                                ImGui::PushID((int)bi);
                                ImGui::AlignTextToFramePadding();
                                ImGui::Text("%s", b.display.c_str());
                                ImGui::SameLine(270.0f);
                                ImGui::TextDisabled("%d files  •  %.0f KB", b.file_count,
                                                    (double)b.total_bytes / 1024.0);
                                ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - 90.0f);
                                if (prism_ui::primary_button("Restore", ImVec2(82.0f, 26.0f))) {
                                    std::string err;
                                    int n = restore_save_backup(g.profile->id, b.path, err);
                                    if (n >= 0) {
                                        s_restore_err = false;
                                        s_restore_msg = "Restored " + std::to_string(n) +
                                                        " file(s) from " + b.display + " (current save backed up).";
                                        games = scan_games(paths);
                                    } else {
                                        s_restore_err = true;
                                        s_restore_msg = "Restore failed: " + err;
                                    }
                                }
                                ImGui::PopID();
                            }
                        }
                        ImGui::EndChild();
                        ImGui::Spacing();
                        if (prism_ui::secondary_button("Open Folder", ImVec2(114.0f, 30.0f))) {
                            open_folder(prism_data_dir() + "/saves/" + g.profile->id + "/backups");
                        }
                        ImGui::SameLine(0.0f, 8.0f);
                        if (prism_ui::secondary_button("Export Saves", ImVec2(118.0f, 30.0f))) {
                            std::string out_path;
                            if (export_saves_archive(g.profile->id, out_path)) {
                                s_restore_msg = "Exported: " + out_path;
                                s_restore_err = false;
                                open_folder(prism_data_dir() + "/exports");
                            } else {
                                s_restore_msg = "Failed to export saves archive.";
                                s_restore_err = true;
                            }
                        }
                        ImGui::SameLine(0.0f, 8.0f);
                        if (prism_ui::secondary_button("Import Saves", ImVec2(118.0f, 30.0f))) {
                            s_import_mode = true;
                            s_restore_msg.clear();
                            s_restore_err = false;
                        }
                        ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - 96.0f);
                        if (prism_ui::secondary_button("Close", ImVec2(96.0f, 30.0f))) {
                            s_restore_msg.clear();
                            s_import_mode = false;
                            ImGui::CloseCurrentPopup();
                        }
                    } else {
                        auto exports = list_save_exports(g.profile->id);
                        ImGui::TextColored(prism_ui::kAccent, "%s — Import Save Archive", g.profile->name);
                        ImGui::TextDisabled("Place .tar.gz save archives in exports/. Current saves are backed up first.");
                        ImGui::Separator();
                        ImGui::Spacing();
                        if (!s_restore_msg.empty()) {
                            ImGui::TextColored(s_restore_err ? ImVec4(1.0f, 0.45f, 0.45f, 1.0f)
                                                             : ImVec4(0.32f, 0.88f, 0.56f, 1.0f),
                                               "%s", s_restore_msg.c_str());
                            ImGui::Spacing();
                        }
                        ImGui::BeginChild("##export_list", ImVec2(0, -48.0f), ImGuiChildFlags_Border);
                        if (exports.empty()) {
                            ImGui::TextDisabled("No .tar.gz archives found in exports/.");
                        } else {
                            for (size_t ei = 0; ei < exports.size(); ++ei) {
                                const auto& ex = exports[ei];
                                ImGui::PushID((int)ei);
                                ImGui::AlignTextToFramePadding();
                                if (ex.matches_game) {
                                    ImGui::Text("%s", ex.name.c_str());
                                } else {
                                    ImGui::TextDisabled("%s", ex.name.c_str());
                                }
                                ImGui::SameLine(372.0f);
                                ImGui::TextDisabled("%.0f KB", (double)ex.size_bytes / 1024.0);
                                ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - 90.0f);
                                if (prism_ui::primary_button("Import", ImVec2(82.0f, 26.0f))) {
                                    std::string err;
                                    if (import_saves_archive(g.profile->id, ex.path, err)) {
                                        s_restore_err = false;
                                        s_restore_msg = "Imported " + ex.name + " (current save backed up).";
                                        games = scan_games(paths);
                                    } else {
                                        s_restore_err = true;
                                        s_restore_msg = "Import failed: " + err;
                                    }
                                }
                                ImGui::PopID();
                            }
                        }
                        ImGui::EndChild();
                        ImGui::Spacing();
                        if (prism_ui::secondary_button("Back to Backups", ImVec2(138.0f, 30.0f))) {
                            s_import_mode = false;
                            s_restore_msg.clear();
                            s_restore_err = false;
                        }
                        ImGui::SameLine(0.0f, 8.0f);
                        if (prism_ui::secondary_button("Open Exports", ImVec2(124.0f, 30.0f))) {
                            std::string exp_dir = prism_data_dir() + "/exports";
                            mkdir(exp_dir.c_str(), 0755);
                            open_folder(exp_dir);
                        }
                        ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - 96.0f);
                        if (prism_ui::secondary_button("Close", ImVec2(96.0f, 30.0f))) {
                            s_restore_msg.clear();
                            s_import_mode = false;
                            ImGui::CloseCurrentPopup();
                        }
                    }
                    ImGui::EndPopup();
                }
            }

            // Progress bar (visible while building or after a build)
            if (busy || bstate.progress.load() > 0.0f) {
                ImGui::Spacing();
                ImGui::ProgressBar(bstate.progress.load(), ImVec2(-1, 22.0f));
                if (queue_total > 1) {
                    ImGui::TextColored(bstate.failed.load() ? ImVec4(1.0f, 0.45f, 0.45f, 1.0f)
                                                            : ImVec4(0.86f, 0.90f, 0.95f, 1.0f),
                                       "[%d/%d] %s", queue_done + 1, queue_total, bstate.get_status().c_str());
                } else {
                    ImGui::TextColored(bstate.failed.load() ? ImVec4(1.0f, 0.45f, 0.45f, 1.0f)
                                                            : ImVec4(0.86f, 0.90f, 0.95f, 1.0f),
                                       "%s", bstate.get_status().c_str());
                }
            }

            // Onboarding card when dump is missing or build_id mismatches
            if (!g.dumped || !g.build_id_match) {
                ImGui::Spacing();
                ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.12f, 0.14f, 0.20f, 1.0f));
                ImGui::BeginChild("##onboarding", ImVec2(0, 148.0f), true);
                ImGui::TextColored(ImVec4(0.95f, 0.76f, 0.34f, 1.0f),
                                   g.dumped ? "Build ID mismatch detected" : "Setup guide — place your game dump here");
                ImGui::TextDisabled("%s", g.dump_dir.c_str());
                if (g.profile->required_version && g.profile->required_version[0]) {
                    ImGui::TextColored(ImVec4(0.55f, 0.80f, 1.0f, 1.0f),
                                       "Required update: %s", g.profile->required_version);
                }
                ImGui::Spacing();
                auto check_item = [](bool ok, const char* label) {
                    ImGui::TextColored(ok ? ImVec4(0.32f, 0.85f, 0.56f, 1.0f)
                                          : ImVec4(0.90f, 0.45f, 0.45f, 1.0f),
                                       "%s %s", ok ? "[OK]" : "[--]", label);
                };
                check_item(g.dumped, "exefs/main");
                ImGui::SameLine(180.0f);
                check_item(g.has_subsdk0, "exefs/subsdk0");
                check_item(g.has_romfs, "romfs/");
                ImGui::SameLine(180.0f);
                check_item(g.build_id_match, "Compatible Build ID");
                if (g.dumped && !g.build_id_match) {
                    ImGui::TextDisabled("Found: %s  (expected: %s)", g.found_build_id.c_str(), g.profile->build_id);
                }
                ImGui::EndChild();
                ImGui::PopStyleColor();
            }

            ImGui::Spacing();
            ImGui::Separator();
            ImGui::Spacing();

            // Collapsible Settings (Folders) — kept clean and out of the way for daily play
            ImGuiTreeNodeFlags settings_flags = (!g.dumped && ready_count == 0) ? ImGuiTreeNodeFlags_DefaultOpen : 0;
            if (ImGui::CollapsingHeader("Settings  (Folders)", settings_flags)) {
                ImGui::Indent(8.0f);
                ImGui::BeginDisabled(busy);

                ImGui::Text("Games Directory");
                ImGui::SetNextItemWidth(-236.0f);
                ImGui::InputText("##games_root", games_root_buf, sizeof(games_root_buf));
                ImGui::SameLine();
                if (ImGui::Button("Browse...##games", ImVec2(105.0f, 0))) {
                    std::string picked = pick_folder_dialog("Select Games Directory", games_root_buf);
                    if (!picked.empty()) {
                        picked = clean_path(picked);
                        snprintf(games_root_buf, sizeof(games_root_buf), "%s", picked.c_str());
                        paths.games_root = picked;
                        save_custom_games_dir(picked);
                        games = scan_games(paths);
                    }
                }
                ImGui::SameLine();
                if (ImGui::Button("Refresh##cfg", ImVec2(105.0f, 0))) {
                    paths.games_root = clean_path(games_root_buf);
                    snprintf(games_root_buf, sizeof(games_root_buf), "%s", paths.games_root.c_str());
                    if (dir_ok(paths.games_root)) save_custom_games_dir(paths.games_root);
                    games = scan_games(paths);
                }

                ImGui::Spacing();
                ImGui::Text("Saves & Mods Folder");
                static uint64_t saved_toast_until = 0;
                ImGui::SetNextItemWidth(-236.0f);
                ImGui::InputText("##data_dir", data_dir_buf, sizeof(data_dir_buf));
                ImGui::SameLine();
                if (ImGui::Button("Browse...##data", ImVec2(105.0f, 0))) {
                    std::string picked = pick_folder_dialog("Select Saves & Mods Folder", data_dir_buf);
                    if (!picked.empty()) {
                        picked = clean_path(picked);
                        snprintf(data_dir_buf, sizeof(data_dir_buf), "%s", picked.c_str());
                        save_custom_data_dir(data_dir_buf);
                        if (paths.is_appimage) {
                            paths.work_root = data_dir_buf;
                            games = scan_games(paths);
                        }
                        saved_toast_until = SDL_GetTicks64() + 2500;
                    }
                }
                ImGui::SameLine();
                if (ImGui::Button("Save", ImVec2(105.0f, 0))) {
                    std::string cleaned = clean_path(data_dir_buf);
                    snprintf(data_dir_buf, sizeof(data_dir_buf), "%s", cleaned.c_str());
                    save_custom_data_dir(data_dir_buf);
                    if (paths.is_appimage) {
                        paths.work_root = data_dir_buf;
                        games = scan_games(paths);
                    }
                    saved_toast_until = SDL_GetTicks64() + 2500;
                }
                if (SDL_GetTicks64() < saved_toast_until) {
                    ImGui::TextColored(ImVec4(0.32f, 0.85f, 0.56f, 1.0f), "Folder saved.");
                }

                ImGui::EndDisabled();
                ImGui::Unindent(8.0f);
                ImGui::Spacing();
            }

            // Collapsible Advanced / Developer Options
            if (ImGui::CollapsingHeader("Advanced / Developer Options")) {
                ImGui::Indent(8.0f);
                ImGui::TextDisabled("Game ID:   %s  |  Title ID: %s  |  Update: %s",
                                    g.profile->id, g.profile->title_id,
                                    (g.profile->required_version && g.profile->required_version[0])
                                        ? g.profile->required_version : "unknown");
                ImGui::TextDisabled("Dump:      %s", g.dumped ? g.dump_dir.c_str() : "(not found)");
                if (g.dumped) {
                    ImGui::TextColored(g.build_id_match ? ImVec4(0.32f, 0.85f, 0.56f, 1.0f)
                                                        : ImVec4(0.95f, 0.78f, 0.32f, 1.0f),
                                       "Build ID:  %s (%s)",
                                       g.found_build_id.c_str(),
                                       g.build_id_match ? "OK" : "MISMATCH");
                }
                ImGui::TextDisabled("Generated: %s", g.generated ? g.gen_dir.c_str() : "(not generated yet)");
                ImGui::TextDisabled("Library:   %s", g.compiled ? g.lib_path.c_str() : "(not compiled yet)");
                ImGui::TextDisabled("Engine:    %s", paths.repo_root.c_str());
                ImGui::Spacing();

                ImGui::BeginDisabled(busy);
                ImGui::Checkbox("Lift C (gen.py)", &do_gen);
                ImGui::SameLine();
                ImGui::Checkbox("Jump Tables", &do_jt);
                ImGui::SameLine();
                ImGui::Checkbox("EH Instrument", &do_eh);
                ImGui::SameLine();
                ImGui::Checkbox("Compile .so", &do_compile);
                ImGui::SameLine();
                ImGui::Checkbox("Clean rebuild", &clean_rebuild);
                ImGui::EndDisabled();

                ImGui::Unindent(8.0f);
                ImGui::Spacing();
            }

            // Collapsible Build Log — auto-opens when building or on error
            ImGui::SetNextItemOpen(log_open, ImGuiCond_Always);
            bool clicked_log = ImGui::CollapsingHeader("Build Log");
            if (ImGui::IsItemClicked()) {
                log_open = !log_open;
                log_user_toggled = true;
            }
            if (clicked_log) {
                if (ImGui::Button("Copy Log", ImVec2(100.0f, 0))) {
                    std::lock_guard lock(bstate.mu);
                    SDL_SetClipboardText(bstate.log.c_str());
                }
                ImGui::SameLine();
                ImGui::TextDisabled("Saved to %s/launcher_%s.log", prism_data_dir().c_str(), g.profile->id);

                ImGui::BeginChild("##build_log", ImVec2(0, 0), true, ImGuiWindowFlags_HorizontalScrollbar);
                {
                    std::lock_guard lock(bstate.mu);
                    if (bstate.log.empty()) {
                        ImGui::TextDisabled("No build output yet.");
                    } else {
                        ImGui::TextUnformatted(bstate.log.c_str());
                    }
                    if (busy && ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 24.0f) {
                        ImGui::SetScrollHereY(1.0f);
                    }
                }
                ImGui::EndChild();
            }
        }
        ImGui::EndChild();

        // Footer
        ImGui::Separator();
        ImGui::TextDisabled("Double-click a ready game to launch");
        ImGui::SameLine((float)win_w - 110.0f);
        if (ImGui::Button("Quit", ImVec2(90.0f, 28.0f))) {
            quit = true;
        }

        if (open_clean_confirm) {
            ImGui::OpenPopup("Confirm Clean Rebuild");
            open_clean_confirm = false;
        }
        if (ImGui::BeginPopupModal("Confirm Clean Rebuild", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            if (selected >= 0 && selected < (int)games.size()) {
                GameEntry g = games[selected];
                ImGui::Text("Clean rebuild will delete cached objects for %s", g.profile->name);
                ImGui::TextDisabled("and recompile everything from scratch (takes longer).");
                ImGui::Spacing();
                ImGui::Separator();
                ImGui::Spacing();
                if (ImGui::Button("Clean & Rebuild", ImVec2(140.0f, 32.0f))) {
                    log_user_toggled = false;
                    log_open = true;
                    start_build(bstate, paths, g, do_gen, do_jt, do_eh, do_compile, true);
                    ImGui::CloseCurrentPopup();
                }
                ImGui::SameLine();
                if (ImGui::Button("Cancel", ImVec2(100.0f, 32.0f))) {
                    ImGui::CloseCurrentPopup();
                }
            }
            ImGui::EndPopup();
        }

        ImGui::End();
        ImGui::Render();

        // Present frame
        vkWaitForFences(vk.device, 1, &vk.fence, VK_TRUE, UINT64_MAX);
        uint32_t img_idx = 0;
        VkResult ar = vkAcquireNextImageKHR(vk.device, vk.swapchain, UINT64_MAX, vk.img_sem, VK_NULL_HANDLE, &img_idx);
        if (ar == VK_ERROR_OUT_OF_DATE_KHR) {
            vk.rebuild_swapchain(win);
            continue;
        }
        vkResetFences(vk.device, 1, &vk.fence);
        vkResetCommandBuffer(vk.cmd, 0);
        VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        vkBeginCommandBuffer(vk.cmd, &bi);
        VkClearValue clear{};
        clear.color = {{0.06f, 0.07f, 0.10f, 1.0f}};
        VkRenderPassBeginInfo rpbi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        rpbi.renderPass = vk.render_pass;
        rpbi.framebuffer = vk.fbs[img_idx];
        rpbi.renderArea = {{0, 0}, vk.extent};
        rpbi.clearValueCount = 1;
        rpbi.pClearValues = &clear;
        vkCmdBeginRenderPass(vk.cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
        ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), vk.cmd);
        vkCmdEndRenderPass(vk.cmd);
        vkEndCommandBuffer(vk.cmd);

        VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        si.waitSemaphoreCount = 1;
        si.pWaitSemaphores = &vk.img_sem;
        si.pWaitDstStageMask = &wait_stage;
        si.commandBufferCount = 1;
        si.pCommandBuffers = &vk.cmd;
        si.signalSemaphoreCount = 1;
        si.pSignalSemaphores = &vk.done_sem;
        vkQueueSubmit(vk.queue, 1, &si, vk.fence);

        VkPresentInfoKHR pi{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
        pi.waitSemaphoreCount = 1;
        pi.pWaitSemaphores = &vk.done_sem;
        pi.swapchainCount = 1;
        pi.pSwapchains = &vk.swapchain;
        pi.pImageIndices = &img_idx;
        vkQueuePresentKHR(vk.queue, &pi);
    }

    if (bstate.running.load()) {
        bstate.cancel.store(true);
        int pid = bstate.active_pid.load();
        if (pid > 0) kill(pid, SIGTERM);
    }
    if (bstate.worker.joinable()) bstate.worker.join();

    vkDeviceWaitIdle(vk.device);
    ImGui_ImplVulkan_Shutdown();
    ImGui_ImplSDL2_Shutdown();
    ImGui::DestroyContext();
    vk.shutdown();
    for (SDL_GameController* gc : controllers) SDL_GameControllerClose(gc);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return play;
}

}  // extern "C"
