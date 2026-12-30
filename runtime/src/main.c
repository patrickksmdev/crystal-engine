#include <execinfo.h>
#include <fcntl.h>
#include <signal.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "rt.h"
#include "gamelib.h"
#include "game_profile.h"
#include "launcher.h"

extern _Thread_local Cpu *g_tls_cpu;
extern void hle_heap_stats(uint64_t *out_bump_used, uint64_t *out_freed_pool, uint64_t *out_cap);

static char g_crash_logs_dir[1088];
static volatile int32_t g_crash_area_id = -1;
static volatile int32_t g_crash_map_id = -1;
static char g_crash_area_name[64];

void prism_crash_set_location(int32_t area_id, int32_t map_id, const char *area_name) {
    __atomic_store_n(&g_crash_area_id, area_id, __ATOMIC_RELAXED);
    __atomic_store_n(&g_crash_map_id, map_id, __ATOMIC_RELAXED);
    if (area_name && area_name[0]) {
        size_t i = 0;
        for (; i + 1 < sizeof(g_crash_area_name) && area_name[i]; i++) {
            g_crash_area_name[i] = area_name[i];
        }
        g_crash_area_name[i] = '\0';
    } else {
        g_crash_area_name[0] = '\0';
    }
}

static void crash_write_str(int fd, const char *s) {
    if (fd < 0 || !s) return;
    size_t len = strlen(s);
    if (len > 0) (void)write(fd, s, len);
}

static void crash_write_u64_hex(int fd, uint64_t v) {
    static const char hex[] = "0123456789abcdef";
    char buf[19];
    buf[0] = '0';
    buf[1] = 'x';
    int started = 0;
    int pos = 2;
    for (int shift = 60; shift >= 0; shift -= 4) {
        int d = (int)((v >> shift) & 0xfull);
        if (d || started || shift == 0) {
            started = 1;
            buf[pos++] = hex[d];
        }
    }
    (void)write(fd, buf, (size_t)pos);
}

static void crash_write_u64_dec(int fd, uint64_t v) {
    char buf[24];
    int pos = 24;
    if (v == 0) {
        buf[--pos] = '0';
    } else {
        while (v > 0) {
            buf[--pos] = (char)('0' + (v % 10));
            v /= 10;
        }
    }
    (void)write(fd, buf + pos, (size_t)(24 - pos));
}

static void crash_write_i32_dec(int fd, int32_t v) {
    if (v < 0) {
        (void)write(fd, "-", 1);
        crash_write_u64_dec(fd, (uint64_t)(-(int64_t)v));
    } else {
        crash_write_u64_dec(fd, (uint64_t)v);
    }
}

static void crash_append_str(char *dst, size_t cap, size_t *io_pos, const char *src) {
    if (!src) return;
    size_t p = *io_pos;
    while (p + 1 < cap && *src) dst[p++] = *src++;
    dst[p] = '\0';
    *io_pos = p;
}

static void crash_append_u64_dec(char *dst, size_t cap, size_t *io_pos, uint64_t v) {
    char tmp[24];
    int n = 0;
    if (v == 0) tmp[n++] = '0';
    else while (v > 0) { tmp[n++] = (char)('0' + (v % 10)); v /= 10; }
    size_t p = *io_pos;
    while (n > 0 && p + 1 < cap) dst[p++] = tmp[--n];
    dst[p] = '\0';
    *io_pos = p;
}

static char g_crash_fatal_reason[512];

void prism_crash_set_fatal(const char *msg) {
    if (!msg) return;
    size_t i = 0;
    while (msg[i] && i + 1 < sizeof(g_crash_fatal_reason)) {
        g_crash_fatal_reason[i] = msg[i];
        i++;
    }
    g_crash_fatal_reason[i] = '\0';
}

static void crash_emit_report(int fd, int sig, siginfo_t *si, Cpu *c, uint64_t epoch, void **bt, int nbt) {
    const GameProfile *prof = g_game_profile;
    crash_write_str(fd, "\n=== PRISM RECOMP CRASH REPORT ===\n");
    crash_write_str(fd, "timestamp: "); crash_write_u64_dec(fd, epoch); crash_write_str(fd, "\n");
    crash_write_str(fd, "signal: "); crash_write_i32_dec(fd, sig);
    crash_write_str(fd, "  fault_addr: ");
    crash_write_u64_hex(fd, si ? (uint64_t)(uintptr_t)si->si_addr : 0);
    crash_write_str(fd, "\n");
    if (prof) {
        crash_write_str(fd, "game: ");
        crash_write_str(fd, prof->id ? prof->id : "?");
        crash_write_str(fd, " (");
        crash_write_str(fd, prof->name ? prof->name : "?");
        crash_write_str(fd, ")\nbuild_id: ");
        crash_write_str(fd, prof->build_id ? prof->build_id : "?");
        crash_write_str(fd, "\n");
    } else {
        crash_write_str(fd, "game: unknown (no profile loaded)\n");
    }
    int32_t area_id = __atomic_load_n(&g_crash_area_id, __ATOMIC_RELAXED);
    int32_t map_id = __atomic_load_n(&g_crash_map_id, __ATOMIC_RELAXED);
    crash_write_str(fd, "location: area_id="); crash_write_i32_dec(fd, area_id);
    crash_write_str(fd, " map_id="); crash_write_i32_dec(fd, map_id);
    if (g_crash_area_name[0]) {
        crash_write_str(fd, " name=");
        crash_write_str(fd, g_crash_area_name);
    }
    crash_write_str(fd, "\n");

    uint64_t bump_used = 0, freed_pool = 0, heap_cap = 0;
    hle_heap_stats(&bump_used, &freed_pool, &heap_cap);
    crash_write_str(fd, "hle_heap: bump_used=");
    crash_write_u64_dec(fd, bump_used >> 20);
    crash_write_str(fd, " MB  freed_pool=");
    crash_write_u64_dec(fd, freed_pool >> 20);
    crash_write_str(fd, " MB  cap=");
    crash_write_u64_dec(fd, heap_cap >> 20);
    crash_write_str(fd, " MB\n");

    if (g_crash_fatal_reason[0]) {
        crash_write_str(fd, "fatal: ");
        crash_write_str(fd, g_crash_fatal_reason);
        crash_write_str(fd, "\n");
    }
    const char *exc_class = NULL, *exc_msg = NULL;
    void *const *orig_bt = NULL;
    int orig_nbt = 0;
    extern void eh_get_fatal_info(const char **, const char **, void *const **, int *);
    eh_get_fatal_info(&exc_class, &exc_msg, &orig_bt, &orig_nbt);
    if (exc_class) {
        crash_write_str(fd, "exception: ");
        crash_write_str(fd, exc_class);
        if (exc_msg) {
            crash_write_str(fd, ": ");
            crash_write_str(fd, exc_msg);
        }
        crash_write_str(fd, "\n");
    }
    if (c) {
        crash_write_str(fd, "guest: pc="); crash_write_u64_hex(fd, c->pc);
        crash_write_str(fd, " lr="); crash_write_u64_hex(fd, c->x[30]);
        crash_write_str(fd, " sp="); crash_write_u64_hex(fd, c->sp);
        crash_write_str(fd, " x0="); crash_write_u64_hex(fd, c->x[0]);
        crash_write_str(fd, " x1="); crash_write_u64_hex(fd, c->x[1]);
        crash_write_str(fd, " x2="); crash_write_u64_hex(fd, c->x[2]);
        crash_write_str(fd, "\n");
    }
    if (orig_bt && orig_nbt > 0) {
        crash_write_str(fd, "original_throw_backtrace:\n");
        backtrace_symbols_fd((void *const *)orig_bt, orig_nbt, fd);
    }
    crash_write_str(fd, "backtrace:\n");
    if (nbt > 0) backtrace_symbols_fd(bt, nbt, fd);
    crash_write_str(fd, "=== END CRASH REPORT ===\n");
}

static void crash_handler(int sig, siginfo_t *si, void *uc) {
    (void)uc;
    Cpu *c = g_tls_cpu;
    uint64_t epoch = (uint64_t)time(NULL);
    void *bt[48];
    int nbt = backtrace(bt, 48);

    crash_emit_report(STDERR_FILENO, sig, si, c, epoch, bt, nbt);

    if (g_crash_logs_dir[0]) {
        char path[1200];
        size_t p = 0;
        path[0] = '\0';
        const char *gid = (g_game_profile && g_game_profile->id) ? g_game_profile->id : "host";
        crash_append_str(path, sizeof(path), &p, g_crash_logs_dir);
        crash_append_str(path, sizeof(path), &p, "/crash_");
        crash_append_str(path, sizeof(path), &p, gid);
        crash_append_str(path, sizeof(path), &p, "_");
        crash_append_u64_dec(path, sizeof(path), &p, epoch);
        crash_append_str(path, sizeof(path), &p, ".log");

        int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd >= 0) {
            crash_emit_report(fd, sig, si, c, epoch, bt, nbt);
            close(fd);
            crash_write_str(STDERR_FILENO, "[prism-recomp] crash log written to: ");
            crash_write_str(STDERR_FILENO, path);
            crash_write_str(STDERR_FILENO, "\n");
        }
    }
    _exit(128 + sig);
}

static void call_guest(Cpu *c, uint64_t addr) {
    c->pc = addr;
    rt_dispatch(c);
}

const char *g_game_dir = "../game";
char **g_launch_argv = NULL;

extern void prism_meta_session_start(void);
extern void prism_meta_session_flush(void);

int main(int argc, char **argv) {
    g_launch_argv = argv;
    bool force_launcher = false;
    bool prepare_mode = false;
    const char *arg_game_dir = NULL;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--launcher")) {
            force_launcher = true;
        } else if (!strcmp(argv[i], "--prepare")) {
            prepare_mode = true;
        } else if (!strcmp(argv[i], "--game") && i + 1 < argc) {
            arg_game_dir = argv[++i];
        } else if (!strncmp(argv[i], "--game=", 7)) {
            arg_game_dir = argv[i] + 7;
        } else if (!arg_game_dir) {
            arg_game_dir = argv[i];
        }
    }
    static char selected_game_dir[1024];
    const char *game_dir = arg_game_dir ? arg_game_dir : "../game";
    g_game_dir = game_dir;
    char exefs[1024];
    snprintf(exefs, sizeof exefs, "%s/exefs", game_dir);

    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = crash_handler;
    sa.sa_flags = SA_SIGINFO;
    sigaction(SIGSEGV, &sa, NULL);
    sigaction(SIGBUS, &sa, NULL);
    sigaction(SIGABRT, &sa, NULL);
    sigaction(SIGFPE, &sa, NULL);

    /* Prevent SDL2 from hijacking SIGINT/SIGTERM into SDL_QUIT events that
     * would otherwise leave the window open until force-killed. */
    setenv("SDL_NO_SIGNAL_HANDLERS", "1", 0);

    /* Default PRISM_DATA (falling back to NIER_DATA for legacy setups) to
     * a writable Linux XDG data directory so libprism_game.so, saves, mods,
     * caches, and settings persist across runs.
     * Respects an optional user-chosen path in $XDG_CONFIG_HOME/prism-recomp/data_dir.txt. */
    const char *existing_data = getenv("PRISM_DATA");
    if (!existing_data || !existing_data[0]) existing_data = getenv("NIER_DATA");
    if (!existing_data || !existing_data[0]) {
        const char *rl_data = getenv("RECOMPLAUNCHER_DATA");
        const char *xdg_cfg = getenv("XDG_CONFIG_HOME");
        const char *xdg = getenv("XDG_DATA_HOME");
        const char *home = getenv("HOME");
        char data_dir[1024];
        data_dir[0] = '\0';

        if (rl_data && rl_data[0]) {
            snprintf(data_dir, sizeof data_dir, "%s", rl_data);
        }

        char cfg_path[1024];
        if (data_dir[0]) {
            cfg_path[0] = '\0';
        } else if (xdg_cfg && xdg_cfg[0]) {
            snprintf(cfg_path, sizeof cfg_path, "%s/prism-recomp/data_dir.txt", xdg_cfg);
        } else if (home && home[0]) {
            snprintf(cfg_path, sizeof cfg_path, "%s/.config/prism-recomp/data_dir.txt", home);
        } else {
            cfg_path[0] = '\0';
        }
        if (cfg_path[0]) {
            FILE *f = fopen(cfg_path, "rb");
            if (f) {
                if (fgets(data_dir, sizeof data_dir, f)) {
                    size_t len = strlen(data_dir);
                    while (len > 0 && (data_dir[len - 1] == '\n' || data_dir[len - 1] == '\r' ||
                                       data_dir[len - 1] == ' ' || data_dir[len - 1] == '\t')) {
                        data_dir[--len] = '\0';
                    }
                }
                fclose(f);
            }
        }

        if (!data_dir[0]) {
            if (xdg && xdg[0]) {
                mkdir(xdg, 0755);
                snprintf(data_dir, sizeof data_dir, "%s/prism-recomp", xdg);
            } else if (home && home[0]) {
                char local_dir[1024];
                char share_dir[1024];
                snprintf(local_dir, sizeof local_dir, "%s/.local", home);
                mkdir(local_dir, 0755);
                snprintf(share_dir, sizeof share_dir, "%s/.local/share", home);
                mkdir(share_dir, 0755);
                snprintf(data_dir, sizeof data_dir, "%s/prism-recomp", share_dir);
            } else {
                snprintf(data_dir, sizeof data_dir, "./prism_data");
            }
        }
        mkdir(data_dir, 0755);
        setenv("PRISM_DATA", data_dir, 1);
        setenv("NIER_DATA", data_dir, 1);
        LOG("[prism-recomp] PRISM_DATA not set; defaulting to %s\n", data_dir);
    } else {
        setenv("PRISM_DATA", existing_data, 1);
        setenv("NIER_DATA", existing_data, 1);
    }

    {
        const char *pd = getenv("PRISM_DATA");
        if (pd && pd[0]) {
            snprintf(g_crash_logs_dir, sizeof g_crash_logs_dir, "%s/logs", pd);
            mkdir(g_crash_logs_dir, 0755);
        }
    }

    /* Load saved game_dir from $PRISM_DATA/game_dir.txt if no CLI arg was provided. */
    static char saved_game_dir[1024];
    if (!arg_game_dir) {
        const char *nd = getenv("PRISM_DATA");
        if (nd && nd[0]) {
            char gd_path[1100];
            snprintf(gd_path, sizeof gd_path, "%s/game_dir.txt", nd);
            FILE *gf = fopen(gd_path, "rb");
            if (gf) {
                if (fgets(saved_game_dir, sizeof saved_game_dir, gf)) {
                    size_t len = strlen(saved_game_dir);
                    while (len > 0 && (saved_game_dir[len - 1] == '\n' || saved_game_dir[len - 1] == '\r')) {
                        saved_game_dir[--len] = '\0';
                    }
                    if (saved_game_dir[0]) {
                        game_dir = saved_game_dir;
                        g_game_dir = game_dir;
                        snprintf(exefs, sizeof exefs, "%s/exefs", game_dir);
                    }
                }
                fclose(gf);
            }
        }
    }

    if (prepare_mode) {
        return echo_prepare_headless(game_dir);
    }

    LOG("[prism-recomp] starting with game_dir=%s\n", game_dir);

    const char *sdl_vd = getenv("SDL_VIDEODRIVER");
    bool is_headless = (sdl_vd && !strcmp(sdl_vd, "dummy")) ||
                       (getenv("ECHO_AUTO_INPUT") && getenv("ECHO_AUTO_INPUT")[0] == '1') ||
                       (getenv("ECHO_NO_LAUNCHER") && getenv("ECHO_NO_LAUNCHER")[0] == '1');

    char main_nso_check[1100];
    snprintf(main_nso_check, sizeof main_nso_check, "%s/main", exefs);
    bool game_files_ok = (access(main_nso_check, R_OK) == 0);

    char update_reason[256] = {0};
    bool lib_needs_update = echo_gamelib_needs_update(game_dir, update_reason, sizeof update_reason);

    if (force_launcher || ((!gamelib_present(game_dir) || !game_files_ok || lib_needs_update) && !is_headless)) {
        const char *reason = force_launcher
                                 ? "Launcher opened with --launcher."
                                 : !gamelib_present(game_dir)
                                       ? "libprism_game.so not found. Build it from your extracted game files to play."
                                       : !game_files_ok
                                             ? "Game folder not found. Please select your extracted game files."
                                             : update_reason;
        if (!echo_run_launcher(game_dir, reason, selected_game_dir, sizeof selected_game_dir)) {
            LOG("[prism-recomp] launcher closed without starting game\n");
            return 0;
        }
        game_dir = selected_game_dir;
        g_game_dir = game_dir;
        snprintf(exefs, sizeof exefs, "%s/exefs", game_dir);
    }

    char lib_why[512] = {0};
    if (!gamelib_load(game_dir, lib_why, sizeof lib_why)) {
        FATAL("cannot load game library: %s\n", lib_why);
    }
    const EchoGameLibTables *gt = gamelib_tables();

    plat_reserve_guest();
    plat_commit(TLS_BASE, TLS_SIZE);
    plat_commit(HLE_HEAP, HLE_HEAP_SIZE);
    plat_commit(GUEST_STACK_BASE, 0x1000000); // 16 MB initial stack

    dispatch_add_table(gt->subsdk0_addrs, gt->subsdk0_fns, *gt->subsdk0_count);
    dispatch_add_table(gt->main_addrs, gt->main_fns, *gt->main_count);
    dispatch_init();

    loader_load(exefs);
    prism_meta_session_start();
    atexit(prism_meta_session_flush);

    Cpu cpu;
    memset(&cpu, 0, sizeof cpu);
    cpu.sp = GUEST_STACK_BASE + 0x1000000 - 16;
    cpu.tpidr = TLS_BASE;
    cpu.tpidrro = TLS_BASE + 0x1000;

    uint64_t nnInit = loader_find_symbol("nninitStartup");
    if (nnInit) {
        LOG("[boot] calling nninitStartup at 0x%llx\n", (unsigned long long)nnInit);
        call_guest(&cpu, nnInit);
    }

    for (int mi = 0; mi < g_nmodules; mi++) {
        Module *m = &g_modules[mi];
        if (m->init) {
            LOG("[boot] calling %s DT_INIT 0x%llx\n", m->name, (unsigned long long)m->init);
            call_guest(&cpu, m->init);
        } else if (m->init_array && m->init_array_sz) {
            uint64_t count = m->init_array_sz / 8;
            uint64_t *arr = (uint64_t *)m->init_array;
            LOG("[boot] running %s init_array (%llu entries)\n", m->name, (unsigned long long)count);
            for (uint64_t i = 0; i < count; i++) {
                if (arr[i] && arr[i] != ~0ull) call_guest(&cpu, arr[i]);
            }
        }
    }

    uint64_t nnMain = loader_find_symbol("nnMain");
    if (!nnMain) {
        LOG("[boot] nnMain not exported; calling main+0x%llx\n", (unsigned long long)g_modules[1].text_off);
        nnMain = g_modules[1].base + g_modules[1].text_off;
    }
    LOG("[boot] jumping to nnMain at 0x%llx\n", (unsigned long long)nnMain);
    call_guest(&cpu, nnMain);
    LOG("[boot] nnMain returned\n");
    return 0;
}
