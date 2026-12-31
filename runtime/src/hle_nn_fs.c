#include "hle.h"
#include "game_profile.h"
#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define MAX_MODS 64

typedef struct {
    char name[256];
    char root[1024];
    bool enabled;
    uint64_t hit_count;
    int conflict_count;
} ModEntry;

static pthread_mutex_t g_mods_mu = PTHREAD_MUTEX_INITIALIZER;
static bool g_mods_loaded = false;
static char g_mods_dir[1024] = "./mods";
static ModEntry g_mods[MAX_MODS];
static int g_mod_count = 0;

static const char *get_data_dir(void) {
    const char *data = getenv("PRISM_DATA");
    if (!data || !data[0]) data = getenv("NIER_DATA");
    return (data && data[0]) ? data : NULL;
}

static void mkdir_p(const char *path) {
    if (!path || !path[0]) return;
    char tmp[1024];
    snprintf(tmp, sizeof tmp, "%s", path);
    size_t len = strlen(tmp);
    while (len > 1 && tmp[len - 1] == '/') tmp[--len] = '\0';
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            mkdir(tmp, 0755);
            *p = '/';
        }
    }
    mkdir(tmp, 0755);
}

static void get_disabled_mods_path(char *out, size_t n) {
    snprintf(out, n, "%s/disabled_mods.txt", g_mods_dir);
}

static void get_mods_order_path(char *out, size_t n) {
    snprintf(out, n, "%s/mods_order.txt", g_mods_dir);
}

static int find_order_rank(char order[][256], int order_n, const char *name) {
    for (int i = 0; i < order_n; i++) {
        if (strcmp(order[i], name) == 0) return i;
    }
    return order_n + 1;
}

static void save_mods_order_locked(void) {
    mkdir_p(g_mods_dir);
    char path[1088];
    get_mods_order_path(path, sizeof path);
    FILE *f = fopen(path, "wb");
    if (!f) return;
    for (int i = 0; i < g_mod_count; i++) {
        fprintf(f, "%s\n", g_mods[i].name);
    }
    fclose(f);
}

static uint64_t fnv1a_path(const char *rel) {
    uint64_t h = 14695981039346656037ull;
    for (const unsigned char *p = (const unsigned char *)rel; *p; p++) {
        h ^= (uint64_t)*p;
        h *= 1099511628211ull;
    }
    return h;
}

#define MAX_CONFLICT_FILES 8192
typedef struct {
    uint64_t hash;
    int owner;
    bool conflicted;
} ConflictHashSlot;

static void collect_mod_files(const char *base_dir, const char *rel_prefix, int mod_idx, int depth,
                              ConflictHashSlot *table, int *used, uint64_t *owner_mask_bits) {
    if (depth > 16 || *used >= MAX_CONFLICT_FILES) return;
    char full_dir[1400];
    if (rel_prefix[0]) {
        snprintf(full_dir, sizeof full_dir, "%s/%s", base_dir, rel_prefix);
    } else {
        snprintf(full_dir, sizeof full_dir, "%s", base_dir);
    }
    DIR *d = opendir(full_dir);
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d)) != NULL && *used < MAX_CONFLICT_FILES) {
        if (de->d_name[0] == '.' &&
            (de->d_name[1] == '\0' || (de->d_name[1] == '.' && de->d_name[2] == '\0'))) {
            continue;
        }
        char rel[1024];
        if (rel_prefix[0]) {
            snprintf(rel, sizeof rel, "%s/%s", rel_prefix, de->d_name);
        } else {
            snprintf(rel, sizeof rel, "%s", de->d_name);
        }
        char full[1600];
        snprintf(full, sizeof full, "%s/%s", base_dir, rel);
        struct stat st;
        if (stat(full, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            collect_mod_files(base_dir, rel, mod_idx, depth + 1, table, used, owner_mask_bits);
        } else if (S_ISREG(st.st_mode)) {
            uint64_t h = fnv1a_path(rel);
            int slot = (int)(h & (MAX_CONFLICT_FILES * 2 - 1));
            for (int probe = 0; probe < MAX_CONFLICT_FILES * 2; probe++) {
                ConflictHashSlot *e = &table[slot];
                if (e->owner < 0) {
                    e->hash = h;
                    e->owner = mod_idx;
                    e->conflicted = false;
                    (*used)++;
                    break;
                }
                if (e->hash == h) {
                    if (e->owner != mod_idx) {
                        if (!e->conflicted) {
                            e->conflicted = true;
                            g_mods[e->owner].conflict_count++;
                        }
                        g_mods[mod_idx].conflict_count++;
                        if (mod_idx < 64) owner_mask_bits[mod_idx] |= (1ull << (e->owner & 63));
                    }
                    break;
                }
                slot = (slot + 1) & (MAX_CONFLICT_FILES * 2 - 1);
            }
        }
    }
    closedir(d);
}

static void compute_mod_conflicts_locked(void) {
    for (int i = 0; i < g_mod_count; i++) g_mods[i].conflict_count = 0;
    int enabled_n = 0;
    for (int i = 0; i < g_mod_count; i++) {
        if (g_mods[i].enabled) enabled_n++;
    }
    if (enabled_n < 2) return;
    ConflictHashSlot *table = (ConflictHashSlot *)malloc((size_t)(MAX_CONFLICT_FILES * 2) * sizeof(ConflictHashSlot));
    if (!table) return;
    for (int i = 0; i < MAX_CONFLICT_FILES * 2; i++) {
        table[i].hash = 0;
        table[i].owner = -1;
        table[i].conflicted = false;
    }
    int used = 0;
    uint64_t dummy_mask[MAX_MODS] = {0};
    for (int i = 0; i < g_mod_count; i++) {
        if (!g_mods[i].enabled) continue;
        collect_mod_files(g_mods[i].root, "", i, 0, table, &used, dummy_mask);
    }
    free(table);
}

static bool name_in_file(const char *path, const char *name) {
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    char line[512];
    bool found = false;
    while (fgets(line, sizeof line, f)) {
        size_t len = strlen(line);
        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) line[--len] = '\0';
        if (len > 0 && strcmp(line, name) == 0) {
            found = true;
            break;
        }
    }
    fclose(f);
    return found;
}

static bool is_name_in_disabled_file_locked(const char *name) {
    char path[1088];
    get_disabled_mods_path(path, sizeof path);
    struct stat st;
    if (stat(path, &st) == 0) {
        return name_in_file(path, name);
    }
    const char *legacy_data = get_data_dir();
    if (legacy_data) {
        char legacy[1088];
        snprintf(legacy, sizeof legacy, "%s/disabled_mods.txt", legacy_data);
        return name_in_file(legacy, name);
    }
    return false;
}

static void save_disabled_mods_locked(void) {
    mkdir_p(g_mods_dir);
    char path[1088];
    get_disabled_mods_path(path, sizeof path);
    FILE *f = fopen(path, "wb");
    if (!f) return;
    for (int i = 0; i < g_mod_count; i++) {
        if (!g_mods[i].enabled) {
            fprintf(f, "%s\n", g_mods[i].name);
        }
    }
    fclose(f);
}

static int cmp_mod_entry(const void *a, const void *b) {
    return strcmp(((const ModEntry *)a)->name, ((const ModEntry *)b)->name);
}

static void get_saves_dir(char *out, size_t n) {
    const char *data = get_data_dir();
    const char *game_id = (g_game_profile && g_game_profile->id && g_game_profile->id[0])
                              ? g_game_profile->id
                              : NULL;
    char base[1024];
    if (data) {
        snprintf(base, sizeof base, "%s/saves", data);
    } else {
        snprintf(base, sizeof base, "./saves");
    }
    if (game_id) {
        snprintf(out, n, "%s/%s", base, game_id);
    } else {
        snprintf(out, n, "%s", base);
    }
    mkdir_p(out);
}

static void scan_mods_locked(void) {
    const char *env_dir = getenv("PRISM_MODS_DIR");
    if (!env_dir || !env_dir[0]) env_dir = getenv("ECHO_MODS_DIR");
    if (env_dir && env_dir[0]) {
        snprintf(g_mods_dir, sizeof g_mods_dir, "%s", env_dir);
    } else {
        const char *data = get_data_dir();
        const char *game_id = (g_game_profile && g_game_profile->id && g_game_profile->id[0])
                                  ? g_game_profile->id
                                  : NULL;
        char base[1024];
        if (data) {
            snprintf(base, sizeof base, "%s/mods", data);
        } else {
            snprintf(base, sizeof base, "./mods");
        }
        if (game_id) {
            snprintf(g_mods_dir, sizeof g_mods_dir, "%s/%s", base, game_id);
        } else {
            snprintf(g_mods_dir, sizeof g_mods_dir, "%s", base);
        }
    }
    mkdir_p(g_mods_dir);

    g_mod_count = 0;
    DIR *d = opendir(g_mods_dir);
    if (!d) {
        g_mods_loaded = true;
        return;
    }

    struct dirent *de;
    while ((de = readdir(d)) != NULL && g_mod_count < MAX_MODS) {
        if (de->d_name[0] == '.') continue;
        char mod_path[1024];
        snprintf(mod_path, sizeof mod_path, "%s/%s", g_mods_dir, de->d_name);
        struct stat st;
        if (stat(mod_path, &st) != 0 || !S_ISDIR(st.st_mode)) continue;

        ModEntry *m = &g_mods[g_mod_count++];
        snprintf(m->name, sizeof m->name, "%s", de->d_name);

        /* Match "romfs" case-insensitively (many Switch mods use "RomFS/"). */
        bool found_romfs = false;
        DIR *md = opendir(mod_path);
        if (md) {
            struct dirent *mde;
            while ((mde = readdir(md)) != NULL) {
                if (mde->d_name[0] == '.') continue;
                if (strcasecmp(mde->d_name, "romfs") == 0) {
                    char romfs_sub[1200];
                    snprintf(romfs_sub, sizeof romfs_sub, "%s/%s", mod_path, mde->d_name);
                    struct stat rst;
                    if (stat(romfs_sub, &rst) == 0 && S_ISDIR(rst.st_mode)) {
                        snprintf(m->root, sizeof m->root, "%s", romfs_sub);
                        found_romfs = true;
                        break;
                    }
                }
            }
            closedir(md);
        }
        if (!found_romfs) {
            snprintf(m->root, sizeof m->root, "%s", mod_path);
        }
        m->enabled = !is_name_in_disabled_file_locked(m->name);
        m->hit_count = 0;
        m->conflict_count = 0;
    }
    closedir(d);

    if (g_mod_count > 1) {
        qsort(g_mods, (size_t)g_mod_count, sizeof(ModEntry), cmp_mod_entry);
        char order_path[1088];
        get_mods_order_path(order_path, sizeof order_path);
        FILE *of = fopen(order_path, "rb");
        if (of) {
            char order[MAX_MODS][256];
            int order_n = 0;
            char line[512];
            while (fgets(line, sizeof line, of) && order_n < MAX_MODS) {
                size_t len = strlen(line);
                while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) line[--len] = '\0';
                if (len > 0) snprintf(order[order_n++], sizeof order[0], "%s", line);
            }
            fclose(of);
            if (order_n > 0) {
                // Stable insertion sort by rank in mods_order.txt (unlisted mods keep alpha order at end)
                for (int i = 1; i < g_mod_count; i++) {
                    ModEntry cur = g_mods[i];
                    int cur_r = find_order_rank(order, order_n, cur.name);
                    int j = i - 1;
                    while (j >= 0 && find_order_rank(order, order_n, g_mods[j].name) > cur_r) {
                        g_mods[j + 1] = g_mods[j];
                        j--;
                    }
                    g_mods[j + 1] = cur;
                }
            }
        }
    }
    compute_mod_conflicts_locked();
    for (int i = 0; i < g_mod_count; i++) {
        LOG("[fs] mod[%d] '%s' (%s, conflicts=%d) -> %s\n",
            i, g_mods[i].name, g_mods[i].enabled ? "enabled" : "disabled",
            g_mods[i].conflict_count, g_mods[i].root);
    }
    g_mods_loaded = true;
}

static void ensure_mods_loaded(void) {
    pthread_mutex_lock(&g_mods_mu);
    if (!g_mods_loaded) scan_mods_locked();
    pthread_mutex_unlock(&g_mods_mu);
}

const char *prism_fs_mods_dir(void) {
    ensure_mods_loaded();
    return g_mods_dir;
}

int prism_fs_mod_count(void) {
    ensure_mods_loaded();
    pthread_mutex_lock(&g_mods_mu);
    int n = g_mod_count;
    pthread_mutex_unlock(&g_mods_mu);
    return n;
}

const char *prism_fs_mod_name(int index) {
    ensure_mods_loaded();
    pthread_mutex_lock(&g_mods_mu);
    const char *name = (index >= 0 && index < g_mod_count) ? g_mods[index].name : "";
    pthread_mutex_unlock(&g_mods_mu);
    return name;
}

bool prism_fs_mod_enabled(int index) {
    ensure_mods_loaded();
    pthread_mutex_lock(&g_mods_mu);
    bool en = (index >= 0 && index < g_mod_count) ? g_mods[index].enabled : false;
    pthread_mutex_unlock(&g_mods_mu);
    return en;
}

void prism_fs_mod_set_enabled(int index, bool enabled) {
    ensure_mods_loaded();
    pthread_mutex_lock(&g_mods_mu);
    if (index >= 0 && index < g_mod_count) {
        g_mods[index].enabled = enabled;
        save_disabled_mods_locked();
        compute_mod_conflicts_locked();
        LOG("[fs] mod '%s' %s\n", g_mods[index].name, enabled ? "enabled" : "disabled");
    }
    pthread_mutex_unlock(&g_mods_mu);
}

uint64_t prism_fs_mod_hit_count(int index) {
    ensure_mods_loaded();
    pthread_mutex_lock(&g_mods_mu);
    uint64_t hits = (index >= 0 && index < g_mod_count) ? g_mods[index].hit_count : 0;
    pthread_mutex_unlock(&g_mods_mu);
    return hits;
}

int prism_fs_mod_conflicts(int index) {
    ensure_mods_loaded();
    pthread_mutex_lock(&g_mods_mu);
    int c = (index >= 0 && index < g_mod_count) ? g_mods[index].conflict_count : 0;
    pthread_mutex_unlock(&g_mods_mu);
    return c;
}

bool prism_fs_mod_move(int index, int delta) {
    ensure_mods_loaded();
    bool moved = false;
    pthread_mutex_lock(&g_mods_mu);
    int target = index + delta;
    if (index >= 0 && index < g_mod_count && target >= 0 && target < g_mod_count && delta != 0) {
        ModEntry tmp = g_mods[index];
        g_mods[index] = g_mods[target];
        g_mods[target] = tmp;
        save_mods_order_locked();
        compute_mod_conflicts_locked();
        LOG("[fs] moved mod '%s' %d -> %d\n", tmp.name, index, target);
        moved = true;
    }
    pthread_mutex_unlock(&g_mods_mu);
    return moved;
}

void prism_fs_reload_mods(void) {
    pthread_mutex_lock(&g_mods_mu);
    scan_mods_locked();
    pthread_mutex_unlock(&g_mods_mu);
}

static bool has_parent_traversal(const char *rel) {
    if (!rel) return false;
    const char *p = rel;
    while (*p) {
        if (p[0] == '.' && p[1] == '.' && (p[2] == '/' || p[2] == '\0')) {
            return true;
        }
        const char *slash = strchr(p, '/');
        if (!slash) break;
        p = slash + 1;
    }
    return false;
}

static bool is_rom_path(const char *guest_path, const char **out_rel) {
    const char *colon = strchr(guest_path, ':');
    const char *rel = colon ? colon + 1 : guest_path;
    while (*rel == '/') rel++;
    if (out_rel) *out_rel = rel;
    return (colon && strncmp(guest_path, "rom", 3) == 0);
}

static void join_rel(char *out, size_t n, const char *root, const char *rel) {
    if (rel && rel[0]) {
        snprintf(out, n, "%s/%s", root, rel);
    } else {
        snprintf(out, n, "%s", root);
    }
}

static bool resolve_rom_path(const char *rel, char *out, size_t n, const char **out_mod, int *out_mod_idx) {
    if (out_mod) *out_mod = NULL;
    if (out_mod_idx) *out_mod_idx = -1;
    if (!has_parent_traversal(rel)) {
        ensure_mods_loaded();
        pthread_mutex_lock(&g_mods_mu);
        for (int i = g_mod_count - 1; i >= 0; i--) {
            if (!g_mods[i].enabled) continue;
            char candidate[1024];
            join_rel(candidate, sizeof candidate, g_mods[i].root, rel);
            struct stat st;
            if (stat(candidate, &st) == 0) {
                snprintf(out, n, "%s", candidate);
                if (out_mod) *out_mod = g_mods[i].name;
                if (out_mod_idx) *out_mod_idx = i;
                pthread_mutex_unlock(&g_mods_mu);
                return true;
            }
        }
        pthread_mutex_unlock(&g_mods_mu);
    }

    char base[1024];
    snprintf(base, sizeof base, "%s/romfs", g_game_dir);
    join_rel(out, n, base, rel);
    struct stat st;
    return stat(out, &st) == 0;
}

static void map_fs_path(const char *guest_path, char *out, size_t n) {
    const char *rel = NULL;
    if (is_rom_path(guest_path, &rel)) {
        resolve_rom_path(rel, out, n, NULL, NULL);
    } else {
        char saves_dir[1024];
        get_saves_dir(saves_dir, sizeof saves_dir);
        snprintf(out, n, "%s/%s", saves_dir, rel);
    }
}

HLE_FUNC("_ZN2nn2fs17QueryMountRomSizeEPm", hle_fs_query_rom_size) {
    ST64(c->x[0], 0);
    c->x[0] = RES_OK;
}

HLE_FUNC("_ZN2nn2fs8MountRomEPKcPvm", hle_fs_mount_rom) {
    LOG("[fs] MountRom(%s)\n", (const char *)(uintptr_t)c->x[0]);
    c->x[0] = RES_OK;
}

HLE_FUNC("_ZN2nn2fs13UnmountMountEPKc", hle_fs_unmount_mount) { (void)c; }
HLE_FUNC("_ZN2nn2fs7UnmountEPKc", hle_fs_unmount) { (void)c; }
#define MAX_SAVE_BACKUPS 5
#define SAVE_BACKUP_MIN_INTERVAL_SEC 5

static pthread_mutex_t g_backup_mu = PTHREAD_MUTEX_INITIALIZER;
static time_t g_last_backup_sec = 0;

static int cmp_str_asc(const void *a, const void *b) {
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

static void remove_dir_recursive(const char *path) {
    DIR *d = opendir(path);
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        char child[1400];
        snprintf(child, sizeof child, "%s/%s", path, de->d_name);
        struct stat st;
        if (stat(child, &st) == 0 && S_ISDIR(st.st_mode)) {
            remove_dir_recursive(child);
        } else {
            unlink(child);
        }
    }
    closedir(d);
    rmdir(path);
}

static bool copy_file_bytes(const char *src, const char *dst) {
    FILE *in = fopen(src, "rb");
    if (!in) return false;
    FILE *out = fopen(dst, "wb");
    if (!out) {
        fclose(in);
        return false;
    }
    unsigned char buf[16384];
    size_t n;
    bool ok = true;
    while ((n = fread(buf, 1, sizeof buf, in)) > 0) {
        if (fwrite(buf, 1, n, out) != n) {
            ok = false;
            break;
        }
    }
    if (ferror(in)) ok = false;
    fclose(in);
    if (fclose(out) != 0) ok = false;
    return ok;
}

static void backup_saves_rotating(void) {
    pthread_mutex_lock(&g_backup_mu);
    time_t now = time(NULL);
    if (g_last_backup_sec != 0 && (now - g_last_backup_sec) < SAVE_BACKUP_MIN_INTERVAL_SEC) {
        pthread_mutex_unlock(&g_backup_mu);
        return;
    }

    char saves_dir[1024];
    get_saves_dir(saves_dir, sizeof saves_dir);
    DIR *d = opendir(saves_dir);
    if (!d) {
        pthread_mutex_unlock(&g_backup_mu);
        return;
    }

    bool has_files = false;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..") ||
            !strcmp(de->d_name, "backups") || !strcmp(de->d_name, "meta.ini")) {
            continue;
        }
        char sp[1400];
        snprintf(sp, sizeof sp, "%s/%s", saves_dir, de->d_name);
        struct stat st;
        if (stat(sp, &st) == 0 && S_ISREG(st.st_mode)) {
            has_files = true;
            break;
        }
    }
    closedir(d);
    if (!has_files) {
        pthread_mutex_unlock(&g_backup_mu);
        return;
    }

    char backups_root[1152];
    snprintf(backups_root, sizeof backups_root, "%s/backups", saves_dir);
    mkdir_p(backups_root);

    struct tm tm_buf;
    localtime_r(&now, &tm_buf);
    char stamp[32];
    strftime(stamp, sizeof stamp, "%Y%m%d_%H%M%S", &tm_buf);

    char snap_dir[1280];
    snprintf(snap_dir, sizeof snap_dir, "%s/%s", backups_root, stamp);
    mkdir_p(snap_dir);

    d = opendir(saves_dir);
    if (!d) {
        pthread_mutex_unlock(&g_backup_mu);
        return;
    }
    int copied = 0;
    while ((de = readdir(d)) != NULL) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..") ||
            !strcmp(de->d_name, "backups") || !strcmp(de->d_name, "meta.ini")) {
            continue;
        }
        char sp[1400];
        char dp[1600];
        snprintf(sp, sizeof sp, "%s/%s", saves_dir, de->d_name);
        struct stat st;
        if (stat(sp, &st) != 0 || !S_ISREG(st.st_mode)) continue;
        snprintf(dp, sizeof dp, "%s/%s", snap_dir, de->d_name);
        if (copy_file_bytes(sp, dp)) copied++;
    }
    closedir(d);

    if (copied > 0) {
        g_last_backup_sec = now;
        LOG("[fs] save backup created: %s (%d file%s)\n", snap_dir, copied, copied == 1 ? "" : "s");
    }

    // Rotate: keep only the newest MAX_SAVE_BACKUPS directories.
    DIR *bd = opendir(backups_root);
    if (bd) {
        char *names[128];
        int count = 0;
        while ((de = readdir(bd)) != NULL && count < 128) {
            if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
            char bp[1400];
            snprintf(bp, sizeof bp, "%s/%s", backups_root, de->d_name);
            struct stat st;
            if (stat(bp, &st) == 0 && S_ISDIR(st.st_mode)) {
                names[count++] = strdup(de->d_name);
            }
        }
        closedir(bd);
        if (count > MAX_SAVE_BACKUPS) {
            qsort(names, (size_t)count, sizeof(names[0]), cmp_str_asc);
            int to_remove = count - MAX_SAVE_BACKUPS;
            for (int i = 0; i < to_remove; i++) {
                char old_dir[1400];
                snprintf(old_dir, sizeof old_dir, "%s/%s", backups_root, names[i]);
                remove_dir_recursive(old_dir);
            }
        }
        for (int i = 0; i < count; i++) free(names[i]);
    }

    pthread_mutex_unlock(&g_backup_mu);
}

static pthread_mutex_t g_meta_mu = PTHREAD_MUTEX_INITIALIZER;
static time_t g_session_last_flush = 0;

void prism_meta_session_flush(void) {
    if (!g_game_profile || !g_game_profile->id || !g_game_profile->id[0]) return;
    pthread_mutex_lock(&g_meta_mu);
    if (g_session_last_flush == 0) {
        pthread_mutex_unlock(&g_meta_mu);
        return;
    }
    time_t now = time(NULL);
    uint64_t delta = (now > g_session_last_flush) ? (uint64_t)(now - g_session_last_flush) : 0;
    g_session_last_flush = now;

    char saves_dir[1088];
    get_saves_dir(saves_dir, sizeof saves_dir);
    char path[1152];
    snprintf(path, sizeof path, "%s/meta.ini", saves_dir);

    uint64_t total_sec = 0;
    FILE *rf = fopen(path, "rb");
    if (rf) {
        char line[256];
        while (fgets(line, sizeof line, rf)) {
            if (strncmp(line, "playtime_sec=", 13) == 0) {
                total_sec = strtoull(line + 13, NULL, 10);
                break;
            }
        }
        fclose(rf);
    }
    total_sec += delta;

    FILE *wf = fopen(path, "wb");
    if (wf) {
        fprintf(wf, "playtime_sec=%llu\n", (unsigned long long)total_sec);
        fprintf(wf, "last_played=%lld\n", (long long)now);
        fclose(wf);
    }
    pthread_mutex_unlock(&g_meta_mu);
}

void prism_meta_session_start(void) {
    pthread_mutex_lock(&g_meta_mu);
    g_session_last_flush = time(NULL);
    pthread_mutex_unlock(&g_meta_mu);
}

HLE_FUNC("_ZN2nn2fs6CommitEPKc", hle_fs_commit) {
    backup_saves_rotating();
    prism_meta_session_flush();
    c->x[0] = RES_OK;
}
HLE_FUNC("_ZN2nn2fs14EnsureSaveDataERKNS_7account3UidE", hle_fs_ensure_save) {
    char saves_dir[1024];
    get_saves_dir(saves_dir, sizeof saves_dir);
    mkdir(saves_dir, 0755);
    c->x[0] = RES_OK;
}
HLE_FUNC("_ZN2nn2fs13MountSaveDataEPKcRKNS_7account3UidE", hle_fs_mount_save) {
    char saves_dir[1024];
    get_saves_dir(saves_dir, sizeof saves_dir);
    mkdir(saves_dir, 0755);
    c->x[0] = RES_OK;
}
HLE_FUNC("_ZN2nn2fs15GetSaveDataSizeEPlS1_RKNS_7account3UidE", hle_fs_save_size) {
    if (c->x[0]) ST64(c->x[0], 64ull << 20);
    if (c->x[1]) ST64(c->x[1], 16ull << 20);
    c->x[0] = RES_OK;
}

// nn::account stubs
HLE_FUNC("_ZN2nn7account10InitializeEv", hle_acc_init) { (void)c; }
HLE_FUNC("_ZN2nn7account22TryOpenPreselectedUserEPNS0_10UserHandleE", hle_acc_try_open) {
    if (c->x[0]) {
        ST64(c->x[0], 1ull);
        ST64(c->x[0] + 8, 0ull);
    }
    c->x[0] = 1; // bool true
}
HLE_FUNC("_ZN2nn7account12PopOpenUsersEPiPNS0_10UserHandleEi", hle_acc_pop_users) {
    if (c->x[0]) ST32(c->x[0], 1);
    if (c->x[1] && c->x[2] > 0) {
        ST64(c->x[1], 1ull);
        ST64(c->x[1] + 8, 0ull);
    }
    c->x[0] = RES_OK;
}
HLE_FUNC("_ZN2nn7account9GetUserIdEPNS0_3UidERKNS0_10UserHandleE", hle_acc_get_uid) {
    if (c->x[0]) {
        ST64(c->x[0], 0x1122334455667788ull);
        ST64(c->x[0] + 8, 0x99aabbccddeeff01ull);
    }
    c->x[0] = RES_OK;
}
HLE_FUNC("_ZN2nn7account9CloseUserERKNS0_10UserHandleE", hle_acc_close) { (void)c; }
HLE_FUNC("_ZN2nn7account13PushOpenUsersEv", hle_acc_push_users) { (void)c; }

HLE_FUNC("_ZN2nn2fs12GetEntryTypeEPNS0_18DirectoryEntryTypeEPKc", hle_fs_get_entry_type) {
    uint32_t *out_type = (uint32_t *)(uintptr_t)c->x[0];
    const char *path = (const char *)(uintptr_t)c->x[1];
    char host[1024];
    map_fs_path(path, host, sizeof host);
    struct stat st;
    if (stat(host, &st) != 0) {
        LOG("[fs] GetEntryType(%s) -> NOT FOUND (%s)\n", path, host);
        c->x[0] = MAKE_RESULT(2, 1); // PathNotFound
        return;
    }
    *out_type = S_ISDIR(st.st_mode) ? 0 : 1; // 0=Directory, 1=File
    c->x[0] = RES_OK;
}

HLE_FUNC("_ZN2nn2fs8OpenFileEPNS0_10FileHandleEPKci", hle_fs_open_file) {
    uint64_t *handle_out = (uint64_t *)(uintptr_t)c->x[0];
    const char *path = (const char *)(uintptr_t)c->x[1];
    int mode = (int)c->x[2];
    const char *rel = NULL;
    const char *mod_name = NULL;
    int mod_idx = -1;
    char host[1024];
    if (is_rom_path(path, &rel)) {
        resolve_rom_path(rel, host, sizeof host, &mod_name, &mod_idx);
    } else {
        map_fs_path(path, host, sizeof host);
    }
    const char *fmode = (mode & 2) ? ((mode & 1) ? "r+b" : "wb") : "rb";
    FILE *f = fopen(host, fmode);
    if (!f && (mode & 2)) f = fopen(host, "w+b");
    if (!f) {
        LOG("[fs] OpenFile(%s, mode=%d) -> NOT FOUND (%s)\n", path, mode, host);
        c->x[0] = MAKE_RESULT(2, 1);
        return;
    }
    if (mod_name) {
        if (mod_idx >= 0) {
            pthread_mutex_lock(&g_mods_mu);
            if (mod_idx < g_mod_count && strcmp(g_mods[mod_idx].name, mod_name) == 0) {
                g_mods[mod_idx].hit_count++;
            }
            pthread_mutex_unlock(&g_mods_mu);
        }
        LOG("[fs] OpenFile(%s) -> ok [mod: %s]\n", path, mod_name);
    } else {
        LOG("[fs] OpenFile(%s) -> ok\n", path);
    }
    *handle_out = (uint64_t)(uintptr_t)f;
    c->x[0] = RES_OK;
}

HLE_FUNC("_ZN2nn2fs9CloseFileENS0_10FileHandleE", hle_fs_close_file) {
    FILE *f = (FILE *)(uintptr_t)c->x[0];
    if (f) fclose(f);
}

HLE_FUNC("_ZN2nn2fs11GetFileSizeEPlNS0_10FileHandleE", hle_fs_get_file_size) {
    int64_t *out_sz = (int64_t *)(uintptr_t)c->x[0];
    FILE *f = (FILE *)(uintptr_t)c->x[1];
    if (!f) { c->x[0] = MAKE_RESULT(2, 1); return; }
    flockfile(f);
    off_t cur = ftello(f);
    fseeko(f, 0, SEEK_END);
    *out_sz = (int64_t)ftello(f);
    fseeko(f, cur, SEEK_SET);
    funlockfile(f);
    c->x[0] = RES_OK;
}

HLE_FUNC("_ZN2nn2fs8ReadFileENS0_10FileHandleElPvm", hle_fs_read_file_3) {
    FILE *f = (FILE *)(uintptr_t)c->x[0];
    int64_t off = (int64_t)c->x[1];
    void *dst = (void *)(uintptr_t)c->x[2];
    size_t sz = (size_t)c->x[3];
    if (!f) { c->x[0] = MAKE_RESULT(2, 1); return; }
    flockfile(f);
    fseeko(f, (off_t)off, SEEK_SET);
    (void)fread(dst, 1, sz, f);
    funlockfile(f);
    c->x[0] = RES_OK;
}

HLE_FUNC("_ZN2nn2fs8ReadFileEPmNS0_10FileHandleElPvm", hle_fs_read_file_4) {
    uint64_t *out_read = (uint64_t *)(uintptr_t)c->x[0];
    FILE *f = (FILE *)(uintptr_t)c->x[1];
    int64_t off = (int64_t)c->x[2];
    void *dst = (void *)(uintptr_t)c->x[3];
    size_t sz = (size_t)c->x[4];
    if (!f) { c->x[0] = MAKE_RESULT(2, 1); return; }
    flockfile(f);
    fseeko(f, (off_t)off, SEEK_SET);
    *out_read = (uint64_t)fread(dst, 1, sz, f);
    funlockfile(f);
    c->x[0] = RES_OK;
}

typedef struct {
    char name[769];
    char reserved0[3];
    int8_t type;
    char reserved1[3];
    int64_t size;
} NnFsDirectoryEntry;

typedef struct {
    DIR *dir;
    char base[1024];
    int mode;
    /* Merged directory listing for rom: paths (base + enabled mods) */
    bool merged;
    NnFsDirectoryEntry *entries;
    int64_t count;
    int64_t cap;
    int64_t pos;
} OpenDir;

static void merged_dir_add_layer(OpenDir *od, const char *dir_path) {
    DIR *d = opendir(dir_path);
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
        char full[2048];
        snprintf(full, sizeof full, "%s/%s", dir_path, de->d_name);
        struct stat st;
        if (stat(full, &st) != 0) continue;
        bool is_dir = S_ISDIR(st.st_mode);
        if ((is_dir && !(od->mode & 1)) || (!is_dir && !(od->mode & 2))) continue;

        /* Deduplicate by name; later layers (mods) override earlier ones */
        int64_t found = -1;
        for (int64_t i = 0; i < od->count; i++) {
            if (strcmp(od->entries[i].name, de->d_name) == 0) {
                found = i;
                break;
            }
        }
        NnFsDirectoryEntry *ent;
        if (found >= 0) {
            ent = &od->entries[found];
        } else {
            if (od->count >= od->cap) {
                int64_t new_cap = od->cap ? od->cap * 2 : 64;
                NnFsDirectoryEntry *nb = realloc(od->entries, (size_t)new_cap * sizeof(NnFsDirectoryEntry));
                if (!nb) continue;
                od->entries = nb;
                od->cap = new_cap;
            }
            ent = &od->entries[od->count++];
        }
        memset(ent, 0, sizeof *ent);
        snprintf(ent->name, sizeof ent->name, "%s", de->d_name);
        ent->type = is_dir ? 0 : 1;
        ent->size = is_dir ? 0 : (int64_t)st.st_size;
    }
    closedir(d);
}

HLE_FUNC("_ZN2nn2fs13OpenDirectoryEPNS0_15DirectoryHandleEPKci", hle_fs_open_dir) {
    uint64_t *handle_out = (uint64_t *)(uintptr_t)c->x[0];
    const char *path = (const char *)(uintptr_t)c->x[1];
    int mode = (int)c->x[2];
    const char *rel = NULL;

    if (is_rom_path(path, &rel)) {
        ensure_mods_loaded();
        bool any_exists = false;
        char base_root[1024];
        char base_dir[1024];
        snprintf(base_root, sizeof base_root, "%s/romfs", g_game_dir);
        join_rel(base_dir, sizeof base_dir, base_root, rel);
        struct stat st;
        if (stat(base_dir, &st) == 0 && S_ISDIR(st.st_mode)) any_exists = true;

        OpenDir *od = calloc(1, sizeof *od);
        od->merged = true;
        od->mode = mode;

        if (any_exists) merged_dir_add_layer(od, base_dir);

        pthread_mutex_lock(&g_mods_mu);
        for (int i = 0; i < g_mod_count; i++) {
            if (!g_mods[i].enabled) continue;
            char mdir[1024];
            join_rel(mdir, sizeof mdir, g_mods[i].root, rel);
            if (stat(mdir, &st) == 0 && S_ISDIR(st.st_mode)) {
                any_exists = true;
                merged_dir_add_layer(od, mdir);
            }
        }
        pthread_mutex_unlock(&g_mods_mu);

        if (!any_exists) {
            free(od->entries);
            free(od);
            LOG("[fs] OpenDirectory(%s) -> NOT FOUND (%s)\n", path, base_dir);
            c->x[0] = MAKE_RESULT(2, 1);
            return;
        }
        LOG("[fs] OpenDirectory(%s) -> ok (%lld entries)\n", path, (long long)od->count);
        *handle_out = (uint64_t)(uintptr_t)od;
        c->x[0] = RES_OK;
        return;
    }

    char host[1024];
    map_fs_path(path, host, sizeof host);
    DIR *d = opendir(host);
    if (!d) {
        LOG("[fs] OpenDirectory(%s) -> NOT FOUND (%s)\n", path, host);
        c->x[0] = MAKE_RESULT(2, 1);
        return;
    }
    LOG("[fs] OpenDirectory(%s) -> ok\n", path);
    OpenDir *od = calloc(1, sizeof *od);
    od->dir = d;
    snprintf(od->base, sizeof od->base, "%s", host);
    od->mode = mode;
    *handle_out = (uint64_t)(uintptr_t)od;
    c->x[0] = RES_OK;
}

HLE_FUNC("_ZN2nn2fs14CloseDirectoryENS0_15DirectoryHandleE", hle_fs_close_dir) {
    OpenDir *od = (OpenDir *)(uintptr_t)c->x[0];
    if (od) {
        if (od->dir) closedir(od->dir);
        free(od->entries);
        free(od);
    }
}

HLE_FUNC("_ZN2nn2fs22GetDirectoryEntryCountEPlNS0_15DirectoryHandleE", hle_fs_dir_count) {
    int64_t *out = (int64_t *)(uintptr_t)c->x[0];
    OpenDir *od = (OpenDir *)(uintptr_t)c->x[1];
    if (!od) { *out = 0; c->x[0] = MAKE_RESULT(2, 1); return; }
    if (od->merged) {
        *out = od->count;
        c->x[0] = RES_OK;
        return;
    }
    if (!od->dir) { *out = 0; c->x[0] = MAKE_RESULT(2, 1); return; }
    long pos = telldir(od->dir);
    rewinddir(od->dir);
    int64_t cnt = 0;
    struct dirent *de;
    while ((de = readdir(od->dir)) != NULL) {
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
        char full[2048];
        snprintf(full, sizeof full, "%s/%s", od->base, de->d_name);
        struct stat st;
        if (stat(full, &st) != 0) continue;
        bool is_dir = S_ISDIR(st.st_mode);
        if ((is_dir && (od->mode & 1)) || (!is_dir && (od->mode & 2))) cnt++;
    }
    seekdir(od->dir, pos);
    *out = cnt;
    c->x[0] = RES_OK;
}

HLE_FUNC("_ZN2nn2fs13ReadDirectoryEPlPNS0_14DirectoryEntryENS0_15DirectoryHandleEl", hle_fs_read_dir) {
    int64_t *out_cnt = (int64_t *)(uintptr_t)c->x[0];
    NnFsDirectoryEntry *entries = (NnFsDirectoryEntry *)(uintptr_t)c->x[1];
    OpenDir *od = (OpenDir *)(uintptr_t)c->x[2];
    int64_t max_entries = (int64_t)c->x[3];
    if (!od) { *out_cnt = 0; c->x[0] = MAKE_RESULT(2, 1); return; }
    if (od->merged) {
        int64_t n = 0;
        while (n < max_entries && od->pos < od->count) {
            entries[n++] = od->entries[od->pos++];
        }
        *out_cnt = n;
        c->x[0] = RES_OK;
        return;
    }
    if (!od->dir) { *out_cnt = 0; c->x[0] = MAKE_RESULT(2, 1); return; }
    int64_t n = 0;
    struct dirent *de;
    while (n < max_entries && (de = readdir(od->dir)) != NULL) {
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
        char full[2048];
        snprintf(full, sizeof full, "%s/%s", od->base, de->d_name);
        struct stat st;
        if (stat(full, &st) != 0) continue;
        bool is_dir = S_ISDIR(st.st_mode);
        if ((is_dir && !(od->mode & 1)) || (!is_dir && !(od->mode & 2))) continue;
        memset(&entries[n], 0, sizeof entries[n]);
        snprintf(entries[n].name, sizeof entries[n].name, "%s", de->d_name);
        entries[n].type = is_dir ? 0 : 1;
        entries[n].size = is_dir ? 0 : (int64_t)st.st_size;
        n++;
    }
    *out_cnt = n;
    c->x[0] = RES_OK;
}

HLE_FUNC("_ZN2nn2fs10CreateFileEPKcl", hle_fs_create_file) {
    const char *path = (const char *)(uintptr_t)c->x[0];
    int64_t size = (int64_t)c->x[1];
    char host[1024];
    map_fs_path(path, host, sizeof host);
    FILE *f = fopen(host, "wb");
    if (!f) {
        c->x[0] = MAKE_RESULT(2, 1);
        return;
    }
    if (size > 0) {
        if (ftruncate(fileno(f), (off_t)size) != 0) {}
    }
    fclose(f);
    LOG("[fs] CreateFile(%s, %lld) -> ok\n", path, (long long)size);
    c->x[0] = RES_OK;
}

HLE_FUNC("_ZN2nn2fs11SetFileSizeENS0_10FileHandleEl", hle_fs_set_file_size) {
    FILE *f = (FILE *)(uintptr_t)c->x[0];
    int64_t size = (int64_t)c->x[1];
    if (!f) { c->x[0] = MAKE_RESULT(2, 1); return; }
    fflush(f);
    if (ftruncate(fileno(f), (off_t)size) != 0) {}
    c->x[0] = RES_OK;
}

HLE_FUNC("_ZN2nn2fs9WriteFileENS0_10FileHandleElPKvmRKNS0_11WriteOptionE", hle_fs_write_file) {
    FILE *f = (FILE *)(uintptr_t)c->x[0];
    int64_t offset = (int64_t)c->x[1];
    const void *buf = (const void *)(uintptr_t)c->x[2];
    size_t size = (size_t)c->x[3];
    if (!f) { c->x[0] = MAKE_RESULT(2, 1); return; }
    flockfile(f);
    fseeko(f, (off_t)offset, SEEK_SET);
    if (size > 0 && buf) fwrite(buf, 1, size, f);
    fflush(f);
    funlockfile(f);
    c->x[0] = RES_OK;
}

HLE_FUNC("_ZN2nn2fs9FlushFileENS0_10FileHandleE", hle_fs_flush_file) {
    FILE *f = (FILE *)(uintptr_t)c->x[0];
    if (f) fflush(f);
    c->x[0] = RES_OK;
}
