#include "hle.h"
#include "game_profile.h"
#include "plugins/ff_pr/ff_pr_api.h"
#include "plugins/ff_pr/ff_pr_internal.h"
#include "plugins/ff_pr/ff_pr_profile.h"
#include "plugins/ff_pr/blue_magic_data.h"
#include "plugins/ff_pr/ff6_rage_parties.h"
#include "plugins/ff_pr/ff6_rage_info.h"
#include "plugins/ff_pr/treasure_data.h"
#include "plugins/ff_pr/bestiary_data.h"
#include "plugins/ff_pr/area_extras_data.h"
#include <string.h>
#include <time.h>

extern void prism_crash_set_location(int32_t area_id, int32_t map_id, const char *area_name);

uint64_t g_ff_pr_user_data_mgr = 0;
static int g_bestiary_refresh_pending = 0;
static int g_ff6_esper_check_pending = 0;
static int g_ff6_esper_snap_battle = 0;
static int g_ff5_job_check_pending = 0;
static int g_ff5_job_snap_battle = 0;
static int g_ff13_spell_restore_pending = 0;

// ---------------------------------------------------------------------------
// Shared Enemy ATB Overlay Hooks (FF4 / FF5 / FF6)
// ---------------------------------------------------------------------------
#include "nnsdk/nvn/menu.h"

static inline GuestFn ff_resolve_addr(uint64_t addr) { return ff_pr_resolve_addr(addr); }

static int ff_is_enemy_unit(uint64_t unit_ptr) {
    if (!unit_ptr) return 0;
    uint64_t klass = LD64(unit_ptr);
    if (!klass) return 0;
    uint64_t name_ptr = LD64(klass + 0x10);
    if (!name_ptr) return 0;
    const char *name = (const char *)(uintptr_t)name_ptr;
    return strcmp(name, "BattleEnemyData") == 0;
}

static int ff_is_player_unit(uint64_t unit_ptr) {
    if (!unit_ptr) return 0;
    uint64_t klass = LD64(unit_ptr);
    if (!klass) return 0;
    uint64_t name_ptr = LD64(klass + 0x10);
    if (!name_ptr) return 0;
    const char *name = (const char *)(uintptr_t)name_ptr;
    return strcmp(name, "BattlePlayerData") == 0;
}

// Check BattleUnitData::<IsRemove> (and <IsWithdrawaled> on FF5).
// Offsets are directly after <BattleUnitDataInfo> (unit_info_off).
static int ff_is_unit_removed(uint64_t unit_ptr) {
    if (unit_ptr < 0x7100000000ull || unit_ptr >= 0x7400000000ull || (unit_ptr & 7ull) != 0 ||
        !g_game_profile) return 0;
    const uint32_t info_off = ff_pr_active_profile()->unit_info_off;
    if (!info_off) return 0;
    if (ff_pr_is_game(FF_PR_GAME_FF5)) {
        uint8_t withdrawn = LD8(unit_ptr + info_off + 0x0c);
        uint8_t removed   = LD8(unit_ptr + info_off + 0x0d);
        return (withdrawn | removed) != 0;
    }
    return LD8(unit_ptr + info_off + 0x0a) != 0;
}

static const char *ff_obj_class_name(uint64_t obj);

static uint64_t ff_find_anim_state_ctrl(uint64_t entity) {
    if (entity < 0x7100000000ull || entity >= 0x7400000000ull || (entity & 7ull) != 0 ||
        !g_game_profile) return 0;
    static const char *s_game = NULL;
    static uint32_t s_cached_off = 0;
    const char *gid = g_game_profile->id ? g_game_profile->id : "";
    if (s_game != gid) {
        s_game = gid;
        s_cached_off = 0;
    }
    if (s_cached_off >= 0x18) {
        uint64_t cand = LD64(entity + s_cached_off);
        const char *cn = ff_obj_class_name(cand);
        if (cn && strcmp(cn, "AnimStateController") == 0) return cand;
    }
    for (uint32_t off = 0x18; off <= 0x120; off += 8) {
        uint64_t cand = LD64(entity + off);
        const char *cn = ff_obj_class_name(cand);
        if (cn && strcmp(cn, "AnimStateController") == 0) {
            s_cached_off = off;
            return cand;
        }
    }
    return 0;
}

// Check Last.Battle.AnimStateController::{isEscaping, isEscape}.
static int ff_is_enemy_escaped(uint64_t entity) {
    uint64_t asc = ff_find_anim_state_ctrl(entity);
    if (!asc || !g_game_profile || !g_game_profile->id) return 0;
    const char *id = g_game_profile->id;
    uint32_t off_escaping = 0x45, off_escape = 0x4c; // ff1, ff2, ff5
    if (strcmp(id, "ff3") == 0) {
        off_escaping = 0x45; off_escape = 0x50;
    } else if (strcmp(id, "ff4") == 0) {
        off_escaping = 0x49; off_escape = 0x50;
    } else if (strcmp(id, "ff6") == 0) {
        off_escaping = 0x49; off_escape = 0x54;
    }
    uint8_t escaping = LD8(asc + off_escaping);
    uint8_t escaped  = LD8(asc + off_escape);
    if (strcmp(id, "ff6") == 0) {
        escaped |= LD8(asc + 0x4a) | LD8(asc + 0x4b); // isAnywhereEscaping / isMagicTrainEscaping
    }
    return (escaping | escaped) != 0;
}

static const char *ff_obj_class_name(uint64_t obj) {
    if (obj < 0x7100000000ull || obj >= 0x7400000000ull || (obj & 7ull) != 0) return NULL;
    uint64_t klass = LD64(obj);
    if (klass < 0x7100000000ull || klass >= 0x7400000000ull || (klass & 7ull) != 0) return NULL;
    uint64_t name_ptr = LD64(klass + 0x10);
    if (name_ptr < 0x7100000000ull || name_ptr >= 0x7400000000ull) return NULL;
    return (const char *)(uintptr_t)name_ptr;
}

static int ff_is_unity_renderer(uint64_t obj) {
    const char *name = ff_obj_class_name(obj);
    if (!name) return 0;
    return strcmp(name, "SpriteRenderer") == 0 || strcmp(name, "MeshRenderer") == 0 ||
           strcmp(name, "SkinnedMeshRenderer") == 0;
}

static uint64_t ff_find_sprite_renderer(uint64_t entity) {
    static uint32_t s_cached_off = 0;
    static uint32_t s_cached_inner = 0;
    static const char *s_cached_game = NULL;
    static int s_dumped = 0;
    const char *gid = (g_game_profile && g_game_profile->id) ? g_game_profile->id : "";
    if (s_cached_game != gid) {
        s_cached_game = gid;
        s_cached_off = 0;
        s_cached_inner = 0;
        s_dumped = 0;
    }
    if (s_cached_off >= 0x18) {
        uint64_t p = LD64(entity + s_cached_off);
        if (s_cached_inner) {
            if (p >= 0x7100000000ull && p < 0x7400000000ull && (p & 7ull) == 0) {
                uint64_t inner = LD64(p + s_cached_inner);
                if (ff_is_unity_renderer(inner)) return inner;
            }
        } else if (ff_is_unity_renderer(p)) {
            return p;
        }
    }
    // 1) Direct Renderer field on BattleEnemyEntity / BattleSpriteEntity
    for (uint32_t off = 0x18; off <= 0x120; off += 8) {
        uint64_t cand = LD64(entity + off);
        if (ff_is_unity_renderer(cand)) {
            s_cached_off = off;
            s_cached_inner = 0;
            return cand;
        }
    }
    // 2) Wrapped inside EntityMeshRenderer (Pixel Remaster enemies)
    uint64_t first_emr = 0;
    for (uint32_t off = 0x18; off <= 0x90; off += 8) {
        uint64_t cand = LD64(entity + off);
        const char *cn = ff_obj_class_name(cand);
        if (!cn || strcmp(cn, "EntityMeshRenderer") != 0) continue;
        if (!first_emr) first_emr = cand;
        for (uint32_t ioff = 0x10; ioff <= 0x90; ioff += 8) {
            uint64_t inner = LD64(cand + ioff);
            if (ff_is_unity_renderer(inner)) {
                s_cached_off = off;
                s_cached_inner = ioff;
                LOG("[overlay] Found %s at entity+0x%x -> +0x%x\n",
                    ff_obj_class_name(inner), off, ioff);
                return inner;
            }
        }
    }
    if (!s_dumped) {
        s_dumped = 1;
        LOG("[overlay] Renderer not found on entity=0x%llx (emr=0x%llx)\n",
            (unsigned long long)entity, (unsigned long long)first_emr);
        if (first_emr) {
            for (uint32_t ioff = 0x10; ioff <= 0x90; ioff += 8) {
                const char *in = ff_obj_class_name(LD64(first_emr + ioff));
                if (in) LOG("[overlay]   emr+0x%x -> (%s)\n", ioff, in);
            }
        }
    }
    return 0;
}

static float ff_get_enemy_screen_top_y(Cpu *c, uint64_t entity, uint64_t battle_cam,
                                       GuestFn cam_w2s, float cam_h, float fallback_foot_y) {
    if (!entity || !g_game_profile || !ff_pr_active_profile()->il2cpp_resolve_icall ||
        !ff_pr_active_profile()->renderer_bounds_icall_str || cam_h < 1.0f) {
        return 0.0f;
    }
    static uint64_t s_bounds_icall = 0;
    static const char *s_bounds_game = NULL;
    static int s_logged_bounds = 0;
    const char *gid = g_game_profile->id ? g_game_profile->id : "";
    if (s_bounds_game != gid) {
        s_bounds_game = gid;
        s_bounds_icall = 0;
        s_logged_bounds = 0;
    }
    if (!s_bounds_icall) {
        GuestFn resolve = ff_resolve_addr(ff_pr_active_profile()->il2cpp_resolve_icall);
        if (!resolve) {
            if (!s_logged_bounds) { s_logged_bounds = 1; LOG("[overlay] resolve_icall fn missing\n"); }
            return 0.0f;
        }
        Cpu sv = *c;
        c->x[0] = ff_pr_active_profile()->renderer_bounds_icall_str;
        c->x[1] = 0;
        c->pc = ff_pr_active_profile()->il2cpp_resolve_icall;
        resolve(c);
        s_bounds_icall = c->x[0];
        *c = sv;
        if (!s_bounds_icall) {
            if (!s_logged_bounds) { s_logged_bounds = 1; LOG("[overlay] get_bounds_Injected resolved to 0\n"); }
            return 0.0f;
        }
    }
    uint64_t sr = ff_find_sprite_renderer(entity);
    if (!sr) return 0.0f;
    GuestFn get_bounds = ff_resolve_addr(s_bounds_icall);
    if (!get_bounds) get_bounds = dispatch_lookup(s_bounds_icall);
    if (!get_bounds) {
        if (!s_logged_bounds) { s_logged_bounds = 1; LOG("[overlay] get_bounds dispatch missing for 0x%llx\n", (unsigned long long)s_bounds_icall); }
        return 0.0f;
    }

    Cpu sv = *c;
    // UnityEngine.Bounds is 24 bytes: float center[3], float extents[3].
    uint64_t bounds_addr = (c->sp - 32ull) & ~15ull;
    c->sp = bounds_addr - 16ull;
    memset((void *)(uintptr_t)bounds_addr, 0, 24);
    c->x[0] = sr;
    c->x[1] = bounds_addr;
    c->pc = s_bounds_icall;
    get_bounds(c);
    float b[6] = {0};
    memcpy(b, (const void *)(uintptr_t)bounds_addr, sizeof(b));
    *c = sv;

    float ext_y = b[4];
    if (!(ext_y > 0.01f && ext_y < 50.0f)) {
        if (!s_logged_bounds) { s_logged_bounds = 1; LOG("[overlay] bad bounds ext_y=%.3f (center=%.2f,%.2f,%.2f ext=%.2f,%.2f,%.2f)\n", ext_y, b[0], b[1], b[2], b[3], b[4], b[5]); }
        return 0.0f;
    }
    float tx = b[0];
    float ty = b[1] + ext_y;
    float tz = b[2];

    sv = *c;
    c->x[0] = battle_cam;
    memset(&c->v[0], 0, 16); memcpy(&c->v[0], &tx, 4);
    memset(&c->v[1], 0, 16); memcpy(&c->v[1], &ty, 4);
    memset(&c->v[2], 0, 16); memcpy(&c->v[2], &tz, 4);
    c->x[1] = 0; c->pc = ff_pr_active_profile()->cam_world_to_screen;
    cam_w2s(c);
    float top_sy = 0.0f;
    memcpy(&top_sy, &c->v[1], 4);
    *c = sv;

    float top_norm = 1.0f - (top_sy / cam_h);
    if (top_norm < 0.0f || top_norm >= fallback_foot_y) {
        if (!s_logged_bounds) { s_logged_bounds = 1; LOG("[overlay] bad top_norm=%.3f (foot=%.3f top_sy=%.2f cam_h=%.1f)\n", top_norm, fallback_foot_y, top_sy, cam_h); }
        return 0.0f;
    }
    if (!s_logged_bounds) {
        s_logged_bounds = 1;
        LOG("[overlay] sprite bounds OK (sr=0x%llx, ext_y=%.2f, foot=%.3f, top=%.3f)\n",
            (unsigned long long)sr, ext_y, fallback_foot_y, top_norm);
    }
    return top_norm;
}

static int32_t g_scanned_monster_ids[512];
static int g_scanned_monster_count = 0;
static int g_bestiary_synced = 0;
static int32_t g_bestiary_last_area = -1;
static int32_t g_bestiary_last_map = -1;
static uint64_t g_bestiary_last_ms = 0;
static int g_gps_bestiary_active = 0;
static int32_t g_gps_bestiary_last_idx = -1;
static int32_t g_gps_bestiary_last_area = -1;
static int32_t g_gps_bestiary_last_map = -1;
static uint64_t g_gps_bestiary_last_content = 0;
static uint64_t g_gps_bestiary_last_open_ms = 0;

static uint64_t g_stolen_units[PRISM_MAX_ENEMY_ATB];
static int g_stolen_count = 0;

static void ff_stolen_clear(void) {
    g_stolen_count = 0;
}

static int ff_stolen_contains(uint64_t unit) {
    if (unit < 0x10000ull) return 0;
    for (int i = 0; i < g_stolen_count; i++) {
        if (g_stolen_units[i] == unit) return 1;
    }
    return 0;
}

static void ff_stolen_add(uint64_t unit) {
    if (unit < 0x10000ull || ff_stolen_contains(unit)) return;
    if (g_stolen_count < PRISM_MAX_ENEMY_ATB) {
        g_stolen_units[g_stolen_count++] = unit;
    }
}

static int ff_check_unit_stolen(Cpu *c, uint64_t unit, int32_t monster_id) {
    if (g_game_profile && unit >= 0x10000ull && monster_id > 0) {
        const char *gid = g_game_profile->id;
        // FF5/FF6 key stolen state by (enemy_idx + monster_id * 100).
        if (strcmp(gid, "ff5") == 0 || strcmp(gid, "ff6") == 0) {
            const int is_ff5 = (gid[2] == '5');
            const uint64_t get_mgr_addr  = is_ff5 ? 0x71030f57f0ull : 0x7102efaef0ull;
            const uint64_t dict_off      = is_ff5 ? 0xa0ull         : 0xc8ull;
            const uint64_t idx_off       = is_ff5 ? 0x70ull         : 0x68ull;
            const uint64_t check_fn_addr = is_ff5 ? 0x7102a8cac0ull : 0x7102997d60ull;
            GuestFn get_mgr = ff_resolve_addr(get_mgr_addr);
            GuestFn check_fn = ff_resolve_addr(check_fn_addr);
            if (get_mgr && check_fn) {
                Cpu tmp = *c;
                tmp.x[0] = 0; tmp.x[1] = 0; tmp.pc = get_mgr_addr;
                get_mgr(&tmp);
                uint64_t mgr = tmp.x[0];
                uint64_t dict = (mgr >= 0x10000ull) ? LD64(mgr + dict_off) : 0;
                if (dict >= 0x10000ull) {
                    int32_t eidx = (int32_t)LD32(unit + idx_off);
                    int32_t key = eidx + monster_id * 100;
                    tmp.x[0] = dict;
                    tmp.x[1] = (uint64_t)(uint32_t)key;
                    tmp.x[2] = 1u;
                    tmp.x[3] = 0;
                    tmp.pc = check_fn_addr;
                    check_fn(&tmp);
                    return (int)(tmp.x[0] & 1u);
                }
            }
        }
        // FF3/FF4 key stolen state by MonsterMaster* directly.
        if (strcmp(gid, "ff3") == 0 || strcmp(gid, "ff4") == 0) {
            const int is_ff3 = (gid[2] == '3');
            const uint64_t get_mgr_addr  = is_ff3 ? 0x7102c64a30ull : 0x7102bdfd10ull;
            const uint64_t dict_off      = is_ff3 ? 0xa0ull         : 0xa8ull;
            const uint64_t master_off    = is_ff3 ? 0x40ull         : 0x48ull;
            const uint64_t check_fn_addr = is_ff3 ? 0x7102b86730ull : 0x7102def290ull;
            uint64_t master = LD64(unit + master_off);
            GuestFn get_mgr = ff_resolve_addr(get_mgr_addr);
            GuestFn check_fn = ff_resolve_addr(check_fn_addr);
            if (master >= 0x10000ull && get_mgr && check_fn) {
                Cpu tmp = *c;
                tmp.x[0] = 0; tmp.x[1] = 0; tmp.pc = get_mgr_addr;
                get_mgr(&tmp);
                uint64_t mgr = tmp.x[0];
                uint64_t dict = (mgr >= 0x10000ull) ? LD64(mgr + dict_off) : 0;
                if (dict >= 0x10000ull) {
                    tmp.x[0] = dict;
                    tmp.x[1] = master;
                    tmp.x[2] = 0;
                    tmp.pc = check_fn_addr;
                    check_fn(&tmp);
                    return (int)(tmp.x[0] & 1u);
                }
            }
        }
    }
    return ff_stolen_contains(unit);
}

static int32_t g_bestiary_known_ids[512];
static int g_bestiary_known_count = 0;
static int g_bestiary_known_synced = 0;

static void ff_scanned_clear(void) {
    g_scanned_monster_count = 0;
    g_bestiary_synced = 0;
    g_bestiary_known_count = 0;
    g_bestiary_known_synced = 0;
    g_bestiary_last_area = -1;
    g_bestiary_last_map = -1;
    g_gps_bestiary_active = 0;
    g_gps_bestiary_last_idx = -1;
    g_gps_bestiary_last_area = -1;
    g_gps_bestiary_last_map = -1;
    g_gps_bestiary_last_content = 0;
    g_gps_bestiary_last_open_ms = 0;
    ff_stolen_clear();
}

static int ff_scanned_contains(int32_t monster_id) {
    if (monster_id <= 0) return 0;
    for (int i = 0; i < g_scanned_monster_count; i++) {
        if (g_scanned_monster_ids[i] == monster_id) return 1;
    }
    return 0;
}

static void ff_scanned_add(int32_t monster_id) {
    if (monster_id <= 0 || ff_scanned_contains(monster_id)) return;
    if (g_scanned_monster_count < 512) {
        g_scanned_monster_ids[g_scanned_monster_count++] = monster_id;
    }
}

static int ff_bestiary_collect_released(Cpu *c, int32_t *out_ids, int max_ids) {
    if (!g_game_profile || !ff_pr_active_profile()->picbook_instance ||
        !ff_pr_active_profile()->picbook_get_books || !ff_pr_active_profile()->monster_get_id ||
        !out_ids || max_ids <= 0) {
        return 0;
    }
    GuestFn pb_inst = ff_resolve_addr(ff_pr_active_profile()->picbook_instance);
    GuestFn pb_books = ff_resolve_addr(ff_pr_active_profile()->picbook_get_books);
    GuestFn get_id = ff_resolve_addr(ff_pr_active_profile()->monster_get_id);
    if (!pb_inst || !pb_books || !get_id) return 0;

    int out_n = 0;
    Cpu saved = *c;
    c->x[0] = 0; c->x[1] = 0; c->pc = ff_pr_active_profile()->picbook_instance;
    pb_inst(c);
    uint64_t inst = c->x[0];
    if (inst < 0x10000ull) { *c = saved; return 0; }

    c->x[0] = inst; c->x[1] = 0; c->pc = ff_pr_active_profile()->picbook_get_books;
    pb_books(c);
    uint64_t list = c->x[0];
    if (list < 0x10000ull) { *c = saved; return 0; }

    uint64_t items = LD64(list + 0x10);
    int32_t cnt = (int32_t)LD32(list + 0x18);
    if (items < 0x10000ull || cnt <= 0 || cnt > 1024) { *c = saved; return 0; }

    for (int32_t i = 0; i < cnt && out_n < max_ids; i++) {
        uint64_t pb = LD64(items + 0x20 + (uint64_t)i * 8);
        if (pb < 0x10000ull || !LD8(pb + 0x20)) continue;  // IsRelease
        uint64_t glist = LD64(pb + 0x28);  // GroupMonsters
        if (glist < 0x10000ull) continue;
        uint64_t gitems = LD64(glist + 0x10);
        int32_t gcnt = (int32_t)LD32(glist + 0x18);
        if (gitems < 0x10000ull || gcnt <= 0 || gcnt > 64) continue;
        for (int32_t j = 0; j < gcnt && out_n < max_ids; j++) {
            uint64_t m = LD64(gitems + 0x20 + (uint64_t)j * 8);
            if (m < 0x10000ull) continue;
            c->x[0] = m; c->x[1] = 0; c->pc = ff_pr_active_profile()->monster_get_id;
            get_id(c);
            int32_t mid = (int32_t)c->x[0];
            if (mid <= 0) continue;
            int dup = 0;
            for (int k = 0; k < out_n; k++) {
                if (out_ids[k] == mid) { dup = 1; break; }
            }
            if (!dup) out_ids[out_n++] = mid;
        }
    }
    *c = saved;
    return out_n;
}

static void ff_bestiary_sync_once(Cpu *c) {
    if (g_bestiary_synced || !prism_menu_libra_bestiary()) return;
    g_bestiary_synced = 1;
    int32_t ids[512];
    int n = ff_bestiary_collect_released(c, ids, 512);
    for (int i = 0; i < n; i++) {
        ff_scanned_add(ids[i]);
    }
}

static int ff_is_monster_in_bestiary(Cpu *c, int32_t monster_id) {
    if (monster_id <= 0) return 0;
    if (!g_bestiary_known_synced) {
        g_bestiary_known_synced = 1;
        g_bestiary_known_count = ff_bestiary_collect_released(c, g_bestiary_known_ids, 512);
    }
    for (int i = 0; i < g_bestiary_known_count; i++) {
        if (g_bestiary_known_ids[i] == monster_id) return 1;
    }
    return 0;
}

static int32_t ff_get_enemy_monster_id(Cpu *c, uint64_t unit) {
    if (!unit || !ff_is_enemy_unit(unit) || !g_game_profile ||
        !ff_pr_active_profile()->enemy_master_off || !ff_pr_active_profile()->monster_get_id) {
        return 0;
    }
    uint64_t master = LD64(unit + ff_pr_active_profile()->enemy_master_off);
    if (master < 0x10000ull) return 0;
    GuestFn get_id = ff_resolve_addr(ff_pr_active_profile()->monster_get_id);
    if (!get_id) return 0;
    Cpu saved = *c;
    c->x[0] = master; c->x[1] = 0; c->pc = ff_pr_active_profile()->monster_get_id;
    get_id(c);
    int32_t id = (int32_t)c->x[0];
    *c = saved;
    return id;
}

static void ff_scan_hook(Cpu *c, uint64_t addr) {
    GuestFn orig = ff_resolve_addr(addr);
    if (!orig) return;
    if (g_game_profile && ff_pr_active_profile()->scan_add_hp_msg == addr && c->x[0]) {
        uint64_t unit = LD64(c->x[0] + ff_pr_active_profile()->scan_target_off);
        int32_t mid = ff_get_enemy_monster_id(c, unit);
        if (mid > 0) ff_scanned_add(mid);
    }
    orig(c);
}

// FF4/FF5/FF6 ScanBattleFunction::AddHpMessageId
__attribute__((visibility("default"))) void f_7102d72e70(Cpu *c) { ff_scan_hook(c, 0x7102d72e70ull); }
__attribute__((visibility("default"))) void f_7102ed14f0(Cpu *c) { ff_scan_hook(c, 0x7102ed14f0ull); }
__attribute__((visibility("default"))) void f_7102c38b40(Cpu *c) { ff_scan_hook(c, 0x7102c38b40ull); }  // FF2
__attribute__((visibility("default"))) void f_7102d3d310(Cpu *c) { ff_scan_hook(c, 0x7102d3d310ull); }  // FF3
__attribute__((visibility("default"))) void f_71031174f0(Cpu *c) { ff_scan_hook(c, 0x71031174f0ull); }

static uint64_t g_msg_mgr = 0;
static const GameProfile *g_loot_cache_profile = NULL;
typedef struct {
    int32_t content_id;
    char name[40];
} LootNameCache;
static LootNameCache g_loot_cache[256];
static int g_loot_cache_count = 0;

static void ff_il2cpp_str_to_utf8(uint64_t str_obj, char *out, size_t out_cap) {
    if (!out || out_cap == 0) return;
    out[0] = '\0';
    if (str_obj < 0x10000ull) return;
    int32_t len = (int32_t)LD32(str_obj + 0x10);
    if (len <= 0 || len > 120) return;
    size_t pos = 0;
    int in_tag = 0;
    for (int32_t i = 0; i < len && pos + 4 < out_cap; i++) {
        uint16_t ch = (uint16_t)LD16(str_obj + 0x14 + (uint64_t)i * 2);
        // Strip inline Pixel Remaster icon tags like "<IC_DRAG>".
        if (ch == '<') { in_tag = 1; continue; }
        if (ch == '>' && in_tag) { in_tag = 0; continue; }
        if (in_tag) continue;
        if (ch < 0x80) {
            out[pos++] = (char)ch;
        } else if (ch < 0x800) {
            out[pos++] = (char)(0xC0 | (ch >> 6));
            out[pos++] = (char)(0x80 | (ch & 0x3F));
        } else {
            out[pos++] = (char)(0xE0 | (ch >> 12));
            out[pos++] = (char)(0x80 | ((ch >> 6) & 0x3F));
            out[pos++] = (char)(0x80 | (ch & 0x3F));
        }
    }
    out[pos] = '\0';
}

static void ff_msg_mgr_hook(Cpu *c, uint64_t addr) {
    GuestFn orig = ff_resolve_addr(addr);
    if (!orig) return;
    if (g_game_profile && ff_pr_active_profile()->msg_mgr_get_message == addr && c->x[0] >= 0x10000ull) {
        g_msg_mgr = c->x[0];
    }
    orig(c);
}

__attribute__((visibility("default"))) void f_7102b20190(Cpu *c) { ff_msg_mgr_hook(c, 0x7102b20190ull); }  // FF1 MessageManager::GetMessage
__attribute__((visibility("default"))) void f_7102bace70(Cpu *c) { ff_msg_mgr_hook(c, 0x7102bace70ull); }  // FF2 MessageManager::GetMessage
__attribute__((visibility("default"))) void f_7102aeb350(Cpu *c) { ff_msg_mgr_hook(c, 0x7102aeb350ull); }  // FF3 MessageManager::GetMessage
__attribute__((visibility("default"))) void f_7103063450(Cpu *c) { ff_msg_mgr_hook(c, 0x7103063450ull); }  // FF4 MessageManager::GetMessage
__attribute__((visibility("default"))) void f_7102d46260(Cpu *c) { ff_msg_mgr_hook(c, 0x7102d46260ull); }  // FF5 MessageManager::GetMessage
__attribute__((visibility("default"))) void f_710328fdb0(Cpu *c) { ff_msg_mgr_hook(c, 0x710328fdb0ull); }  // FF6 MessageManager::GetMessage

static int ff_resolve_content_name(Cpu *c, int32_t content_id, char *out, size_t out_cap) {
    if (!out || out_cap == 0 || content_id <= 0 || !g_game_profile ||
        !ff_pr_active_profile()->master_get_inst_fn || !ff_pr_active_profile()->master_get_inst_mi_slot ||
        !ff_pr_active_profile()->master_get_data_fn || !ff_pr_active_profile()->content_get_data_mi_slot ||
        !ff_pr_active_profile()->msg_mgr_get_message || g_msg_mgr < 0x10000ull) {
        if (out && out_cap) out[0] = '\0';
        return 0;
    }
    if (g_loot_cache_profile != g_game_profile) {
        g_loot_cache_profile = g_game_profile;
        g_loot_cache_count = 0;
    }
    for (int i = 0; i < g_loot_cache_count; i++) {
        if (g_loot_cache[i].content_id == content_id) {
            snprintf(out, out_cap, "%s", g_loot_cache[i].name);
            return out[0] != '\0';
        }
    }
    GuestFn get_inst = ff_resolve_addr(ff_pr_active_profile()->master_get_inst_fn);
    GuestFn get_data = ff_resolve_addr(ff_pr_active_profile()->master_get_data_fn);
    GuestFn get_msg  = ff_resolve_addr(ff_pr_active_profile()->msg_mgr_get_message);
    if (!get_inst || !get_data || !get_msg) {
        out[0] = '\0';
        return 0;
    }
    uint64_t inst_mi_p = LD64(ff_pr_active_profile()->master_get_inst_mi_slot);
    uint64_t inst_mi   = (inst_mi_p >= 0x10000ull) ? LD64(inst_mi_p) : 0;
    uint64_t data_mi_p = LD64(ff_pr_active_profile()->content_get_data_mi_slot);
    uint64_t data_mi   = (data_mi_p >= 0x10000ull) ? LD64(data_mi_p) : 0;
    if (inst_mi < 0x10000ull || data_mi < 0x10000ull) {
        out[0] = '\0';
        return 0;
    }
    char tmp[40] = {0};
    Cpu sv = *c;
    c->x[0] = inst_mi;
    c->pc = ff_pr_active_profile()->master_get_inst_fn;
    get_inst(c);
    uint64_t master_mgr = c->x[0];
    if (master_mgr >= 0x10000ull) {
        c->x[0] = master_mgr;
        c->x[1] = (uint64_t)(uint32_t)content_id;
        c->x[2] = data_mi;
        c->pc = ff_pr_active_profile()->master_get_data_fn;
        get_data(c);
        uint64_t content = c->x[0];
        if (content >= 0x10000ull) {
            uint64_t str_arr = LD64(content + 0x10);
            uint32_t str_len = (str_arr >= 0x10000ull) ? LD32(str_arr + 0x18) : 0;
            uint64_t mes_id  = (str_len > 0) ? LD64(str_arr + 0x20) : 0;
            if (mes_id >= 0x10000ull) {
                c->x[0] = g_msg_mgr;
                c->x[1] = mes_id;
                c->x[2] = 0;
                c->x[3] = 0;
                c->pc = ff_pr_active_profile()->msg_mgr_get_message;
                get_msg(c);
                uint64_t name_str = c->x[0];
                ff_il2cpp_str_to_utf8(name_str, tmp, sizeof(tmp));
            }
        }
    }
    *c = sv;
    if (g_loot_cache_count < 256) {
        g_loot_cache[g_loot_cache_count].content_id = content_id;
        snprintf(g_loot_cache[g_loot_cache_count].name, sizeof(g_loot_cache[0].name), "%s", tmp);
        g_loot_cache_count++;
    }
    snprintf(out, out_cap, "%s", tmp);
    return out[0] != '\0';
}

static const GameProfile *g_drop_w_profile = NULL;
static int32_t g_drop_w[8] = {0};
static int32_t g_drop_w_total = 0;

static void ff_ensure_drop_weights(Cpu *c) {
    if (!g_game_profile || !ff_pr_active_profile()->drop_weight_fn || !ff_pr_active_profile()->drop_weight_base) return;
    if (g_drop_w_profile == g_game_profile && g_drop_w_total > 0) return;
    GuestFn get_w = ff_resolve_addr(ff_pr_active_profile()->drop_weight_fn);
    GuestFn init_meta = ff_pr_active_profile()->il2cpp_init_meta_fn
                            ? ff_resolve_addr(ff_pr_active_profile()->il2cpp_init_meta_fn) : NULL;
    if (!get_w) return;
    static const uint32_t kSlotOff[8] = {0x10, 0x30, 0x38, 0x18, 0x28, 0x08, 0x20, 0x00};
    Cpu sv = *c;
    int32_t total = 0;
    for (int i = 0; i < 8; i++) {
        uint64_t key_p = LD64(ff_pr_active_profile()->drop_weight_base + kSlotOff[i]);
        int32_t w = 0;
        if (key_p >= 0x10000ull) {
            uint64_t key = LD64(key_p);
            if (key < 0x1000000000ull && init_meta) {
                c->x[0] = key_p;
                c->pc = ff_pr_active_profile()->il2cpp_init_meta_fn;
                init_meta(c);
                key = LD64(key_p);
            }
            if (key >= 0x1000000000ull) {
                c->x[0] = key;
                c->x[1] = 0;
                c->pc = ff_pr_active_profile()->drop_weight_fn;
                get_w(c);
                w = (int32_t)c->x[0];
            }
        }
        g_drop_w[i] = (w > 0) ? w : 0;
        total += g_drop_w[i];
    }
    *c = sv;
    g_drop_w_total = total;
    if (total > 0) {
        g_drop_w_profile = g_game_profile;
    }
}

static void ff_user_data_chars_hook(Cpu *c, uint64_t addr) {
    GuestFn orig = ff_resolve_addr(addr);
    if (!orig) return;
    if (c->x[0] >= 0x10000ull && g_game_profile &&
        ((ff_pr_is_game(FF_PR_GAME_FF5) && addr == 0x7102bbd190ull) ||
         (ff_pr_is_game(FF_PR_GAME_FF6) && addr == 0x7102d46f10ull))) {
        g_ff_pr_user_data_mgr = c->x[0];
    }
    orig(c);
}

__attribute__((visibility("default"))) void f_7102bbd190(Cpu *c) { ff_user_data_chars_hook(c, 0x7102bbd190ull); }  // FF5 UserDataManager::get_OwnedCharacterList
__attribute__((visibility("default"))) void f_7102d46f10(Cpu *c) { ff_user_data_chars_hook(c, 0x7102d46f10ull); }  // FF6 UserDataManager::get_OwnedCharacterList

static uint32_t ff_get_learned_blue_mask(void) {
    if (!g_game_profile || !g_game_profile->id || g_ff_pr_user_data_mgr < 0x10000ull) return 0;
    const int is_ff6 = (ff_pr_is_game(FF_PR_GAME_FF6));
    if (!is_ff6 && !ff_pr_is_game(FF_PR_GAME_FF5)) return 0;
    const int32_t *ab_ids = is_ff6 ? k_ff6_blue_ab_ids : k_ff5_blue_ab_ids;
    const int ab_cnt = is_ff6 ? (int)(sizeof(k_ff6_blue_ab_ids) / sizeof(k_ff6_blue_ab_ids[0]))
                              : (int)(sizeof(k_ff5_blue_ab_ids) / sizeof(k_ff5_blue_ab_ids[0]));
    // Read OwnedCharacterData.OwnedAbilityList (List<OwnedAbility>) -> saveData.abilityId:
    //   FF5: OwnedAbilityList = +0x20 (AdditionOrderOwnedAbilityIds @ +0x48 stores contentId,
    //        which numerically collides with Blue Magic abilityIds 383..412!)
    //   FF6: ownedAbilityList = +0x10
    const uint32_t ab_list_off = is_ff6 ? 0x10u : 0x20u;
    uint64_t ch_list = LD64(g_ff_pr_user_data_mgr + 0x30);
    if (ch_list < 0x10000ull) return 0;
    uint64_t ch_items = LD64(ch_list + 0x10);
    int32_t ch_cnt = (int32_t)LD32(ch_list + 0x18);
    if (ch_items < 0x10000ull || ch_cnt <= 0 || ch_cnt > 32) return 0;
    uint32_t learned = 0;
    for (int32_t ci = 0; ci < ch_cnt; ci++) {
        uint64_t ch = LD64(ch_items + 0x20 + (uint64_t)ci * 8);
        if (ch < 0x10000ull) continue;
        uint64_t ab_list = LD64(ch + ab_list_off);
        if (ab_list < 0x10000ull) continue;
        uint64_t ab_items = LD64(ab_list + 0x10);
        int32_t n = (int32_t)LD32(ab_list + 0x18);
        if (ab_items < 0x10000ull || n <= 0 || n > 512) continue;
        for (int32_t ai = 0; ai < n; ai++) {
            uint64_t oa = LD64(ab_items + 0x20 + (uint64_t)ai * 8);
            if (oa < 0x10000ull || oa >= 0x8000000000ull) continue;
            uint64_t sd = LD64(oa + 0x20);
            if (sd < 0x10000ull || sd >= 0x8000000000ull) continue;
            int32_t aid = (int32_t)LD32(sd + 0x10);
            for (int bi = 0; bi < ab_cnt; bi++) {
                if (ab_ids[bi] == aid) {
                    learned |= (1u << (uint32_t)bi);
                    break;
                }
            }
        }
    }
    return learned;
}

static uint8_t ff_has_blue_magic(int32_t mid, uint32_t learned_mask) {
    if (!g_game_profile || !g_game_profile->id || mid <= 0) return 0;
    const BlueMagicEntry *ents = NULL;
    int cnt = 0;
    if (ff_pr_is_game(FF_PR_GAME_FF5)) {
        ents = k_ff5_blue_entries;
        cnt = (int)(sizeof(k_ff5_blue_entries) / sizeof(k_ff5_blue_entries[0]));
    } else if (ff_pr_is_game(FF_PR_GAME_FF6)) {
        ents = k_ff6_blue_entries;
        cnt = (int)(sizeof(k_ff6_blue_entries) / sizeof(k_ff6_blue_entries[0]));
    } else {
        return 0;
    }
    for (int i = 0; i < cnt; i++) {
        if ((int32_t)ents[i].mid == mid) {
            return ((ents[i].mask & ~learned_mask) != 0) ? 1 : 2;
        }
    }
    return 0;
}

// FF6 Rage (Rampage): ability_id 800..1054 maps directly to monster_id = ability_id - 799
// (252 valid Rages; monster IDs 56, 65, and 188 have no Rage ability entry).
#define FF6_RAGE_TOTAL 252

static inline int ff6_is_rage_monster(int32_t mid) {
    return mid >= 1 && mid <= 255 && mid != 56 && mid != 65 && mid != 188;
}

static int32_t ff6_collect_learned_rages(uint64_t out_mask[4]) {
    if (out_mask) {
        out_mask[0] = out_mask[1] = out_mask[2] = out_mask[3] = 0;
    }
    if (!ff_pr_is_game(FF_PR_GAME_FF6)) return 0;
    if (g_ff_pr_user_data_mgr < 0x10000ull || g_ff_pr_user_data_mgr >= 0x8000000000ull) return 0;
    uint64_t ch_list = LD64(g_ff_pr_user_data_mgr + 0x30);
    if (ch_list < 0x10000ull || ch_list >= 0x8000000000ull) return 0;
    uint64_t ch_items = LD64(ch_list + 0x10);
    int32_t ch_cnt = (int32_t)LD32(ch_list + 0x18);
    if (ch_items < 0x10000ull || ch_items >= 0x8000000000ull || ch_cnt <= 0 || ch_cnt > 32) return 0;
    uint64_t mask[4] = {0, 0, 0, 0};
    int32_t count = 0;
    for (int32_t ci = 0; ci < ch_cnt; ci++) {
        uint64_t ch = LD64(ch_items + 0x20 + (uint64_t)ci * 8);
        if (ch < 0x10000ull || ch >= 0x8000000000ull) continue;
        uint64_t ab_list = LD64(ch + 0x10);  // FF6: ownedAbilityList @ +0x10
        if (ab_list < 0x10000ull || ab_list >= 0x8000000000ull) continue;
        uint64_t ab_items = LD64(ab_list + 0x10);
        int32_t n = (int32_t)LD32(ab_list + 0x18);
        if (ab_items < 0x10000ull || ab_items >= 0x8000000000ull || n <= 0 || n > 512) continue;
        for (int32_t ai = 0; ai < n; ai++) {
            uint64_t oa = LD64(ab_items + 0x20 + (uint64_t)ai * 8);
            if (oa < 0x10000ull || oa >= 0x8000000000ull) continue;
            uint64_t sd = LD64(oa + 0x20);
            if (sd < 0x10000ull || sd >= 0x8000000000ull) continue;
            int32_t aid = (int32_t)LD32(sd + 0x10);
            int32_t slv = (int32_t)LD32(sd + 0x18);
            if (aid < 800 || aid > 1054) continue;
            // FF6 PR pre-populates all 252 Rages in ownedAbilityList with skillLevel=0;
            // only entries with skillLevel > 0 are actually learned.
            if (slv <= 0) continue;
            int32_t mid = aid - 799;
            if (!ff6_is_rage_monster(mid)) continue;
            uint64_t bit = 1ull << (uint32_t)(mid & 63);
            if ((mask[mid >> 6] & bit) == 0) {
                mask[mid >> 6] |= bit;
                count++;
            }
        }
    }
    static int32_t s_last_count = -1;
    if (count != s_last_count) {
        s_last_count = count;
        LOG("[ff6-rage] learned=%d/%d\n", count, FF6_RAGE_TOTAL);
    }
    if (out_mask) {
        out_mask[0] = mask[0];
        out_mask[1] = mask[1];
        out_mask[2] = mask[2];
        out_mask[3] = mask[3];
    }
    return count;
}

static uint8_t ff6_has_rage(int32_t mid, const uint64_t learned_mask[4]) {
    if (!ff6_is_rage_monster(mid)) return 0;
    return (learned_mask[mid >> 6] & (1ull << (uint32_t)(mid & 63))) ? 2 : 1;
}

static const Ff6RagePartyEntry *ff6_find_rage_party(int32_t party_id) {
    int lo = 0, hi = k_ff6_rage_party_count - 1;
    while (lo <= hi) {
        int mid = (lo + hi) >> 1;
        int32_t pid = (int32_t)k_ff6_rage_parties[mid].party_id;
        if (pid == party_id) return &k_ff6_rage_parties[mid];
        if (pid < party_id) lo = mid + 1;
        else hi = mid - 1;
    }
    return NULL;
}

static int32_t ff6_count_available_rages(uint64_t bf, const uint64_t learned_mask[4]) {
    if (bf < 0x10000ull || bf >= 0x8000000000ull || (bf & 7ull) != 0) return 0;
    uint64_t dict = LD64(bf + 0x28);  // Dictionary<int, OpenGroupHolder> openGroupList
    if (dict < 0x10000ull || dict >= 0x8000000000ull || (dict & 7ull) != 0) return 0;
    uint64_t entries = LD64(dict + 0x18);
    int32_t count = (int32_t)LD32(dict + 0x20);
    if (entries < 0x10000ull || entries >= 0x8000000000ull || count <= 0 || count > 256) return 0;

    uint64_t avail_mask[4] = {0, 0, 0, 0};
    if (learned_mask) {
        avail_mask[0] = learned_mask[0];
        avail_mask[1] = learned_mask[1];
        avail_mask[2] = learned_mask[2];
        avail_mask[3] = learned_mask[3];
    }
    int32_t open_parties = 0;
    for (int32_t i = 0; i < count; i++) {
        uint64_t ent = entries + 0x20 + (uint64_t)i * 24ull;
        if ((int32_t)LD32(ent + 0x00) < 0) continue;
        uint64_t holder = LD64(ent + 0x10);  // OpenGroupHolder
        if (holder < 0x10000ull || holder >= 0x8000000000ull || (holder & 7ull) != 0) continue;
        uint64_t plist = LD64(holder + 0x10);  // List<BeastFieldEncountPartyTable>
        if (plist < 0x10000ull || plist >= 0x8000000000ull || (plist & 7ull) != 0) continue;
        uint64_t pitems = LD64(plist + 0x10);
        int32_t pcnt = (int32_t)LD32(plist + 0x18);
        if (pitems < 0x10000ull || pitems >= 0x8000000000ull || pcnt <= 0 || pcnt > 64) continue;
        for (int32_t j = 0; j < pcnt; j++) {
            uint64_t pt = LD64(pitems + 0x20 + (uint64_t)j * 8ull);
            if (pt < 0x10000ull || pt >= 0x8000000000ull || (pt & 7ull) != 0) continue;
            int32_t party_id = (int32_t)LD32(pt + 0x18);  // monster_party_id
            open_parties++;
            const Ff6RagePartyEntry *rp = ff6_find_rage_party(party_id);
            if (!rp) continue;
            for (int k = 0; k < (int)rp->count; k++) {
                int32_t mid = (int32_t)rp->mids[k];
                if (!ff6_is_rage_monster(mid)) continue;
                avail_mask[mid >> 6] |= (1ull << (uint32_t)(mid & 63));
            }
        }
    }
    int32_t avail = 0;
    for (int w = 0; w < 4; w++) {
        avail += __builtin_popcountll(avail_mask[w]);
    }
    static int32_t s_last_avail = -1;
    static int32_t s_last_parties = -1;
    if (avail != s_last_avail || open_parties != s_last_parties) {
        s_last_avail = avail;
        s_last_parties = open_parties;
        LOG("[ff6-rage] available=%d/%d (open_parties=%d)\n", avail, FF6_RAGE_TOTAL, open_parties);
    }
    return avail;
}

static int ff6_query_veldt_state(Cpu *c, uint64_t *out_bf) {
    if (out_bf) *out_bf = 0;
    if (!ff_pr_is_game(FF_PR_GAME_FF6)) return 0;
    uint64_t fn_addr = ff_pr_active_profile()->beast_field_instance;
    if (!fn_addr) return 0;
    GuestFn get_inst = ff_resolve_addr(fn_addr);
    if (!get_inst) return 0;
    Cpu sv = *c;
    c->x[0] = 0;
    c->pc = fn_addr;
    get_inst(c);
    uint64_t bf = c->x[0];
    *c = sv;
    if (bf < 0x10000ull || bf >= 0x8000000000ull || (bf & 7ull) != 0) return 0;
    if (out_bf) *out_bf = bf;
    int32_t attr = (int32_t)LD32(bf + 0x38);  // currentFootAttributeType
    int in_v = 0;
    GuestFn is_bf = ff_resolve_addr(0x7102e571c0ull);
    if (is_bf) {
        Cpu sv2 = *c;
        c->x[0] = bf;
        c->x[1] = 0;
        c->pc = 0x7102e571c0ull;
        is_bf(c);
        in_v = (int)(c->x[0] & 1);
        *c = sv2;
    } else {
        in_v = (attr == 31 || attr == 32) ? 1 : 0;
    }
    static int s_last_attr = -999;
    static int s_last_inv = -1;
    if (attr != s_last_attr || in_v != s_last_inv) {
        s_last_attr = attr;
        s_last_inv = in_v;
        LOG("[ff6-rage] veldt=%d attr=%d bf=0x%llx\n", in_v, attr, (unsigned long long)bf);
    }
    return in_v;
}

// FF6 Gau Leap / Veldt return tracking (shared by Learn All While Away & Instant Gau Return).
static uint64_t g_ff6_veldt_seen_mids[4] = {0, 0, 0, 0};
static int g_ff6_gau_is_away = 0;
static int g_ff6_gau_leap_battle = 0;
static int g_ff6_gau_returning_enemy = 0;
static int g_ff6_gau_return_boosted = 0;
static int g_ff6_last_in_veldt = 0;

static void ff6_record_veldt_seen_mid(int32_t mid) {
    if (!g_ff6_gau_is_away || !g_ff6_last_in_veldt) return;
    if (!ff6_is_rage_monster(mid)) return;
    uint64_t bit = 1ull << (uint32_t)(mid & 63);
    if ((g_ff6_veldt_seen_mids[mid >> 6] & bit) == 0) {
        g_ff6_veldt_seen_mids[mid >> 6] |= bit;
        LOG("[ff6-rage] recorded Veldt enemy mid=%d while Gau away\n", mid);
    }
}

// FF6 Sabin Blitz (KeyInput.BattleInfomationController::SpecialAbilityInputUpdate):
// Advance currentSpecialInputIndex (+0xD8) to count - 1 so pressing Confirm once
// executes the selected Blitz immediately without entering the directional sequence.
__attribute__((visibility("default"))) void f_7102a99a20(Cpu *c) {
    GuestFn orig = ff_resolve_addr(0x7102a99a20ull);
    if (!orig) return;
    uint64_t self = c->x[0];
    if (g_game_profile && g_game_profile->id &&
        ff_pr_is_game(FF_PR_GAME_FF6) &&
        prism_menu_ff6_instant_blitz() &&
        self >= 0x10000ull && self < 0x8000000000ull && (self & 7ull) == 0) {
        uint64_t list = LD64(self + 0xE0ull);  // currentSpecialCommandIdList
        if (list >= 0x10000ull && list < 0x8000000000ull && (list & 7ull) == 0) {
            int32_t count = (int32_t)LD32(list + 0x18ull);
            int32_t cur_idx = (int32_t)LD32(self + 0xD8ull);
            if (count > 0 && count <= 32 && cur_idx < count - 1) {
                ST32(self + 0xD8ull, (uint32_t)(count - 1));
                LOG("[ff6-blitz] ready for confirm (steps=%d)\n", count);
            }
        }
    }
    orig(c);
}

__attribute__((visibility("default"))) void f_71028bfe40(Cpu *c) {  // FF6 RemoveGauInBattle (Leap)
    GuestFn orig = ff_resolve_addr(0x71028bfe40ull);
    if (!orig) return;
    if (ff_pr_is_game(FF_PR_GAME_FF6)) {
        if (!g_ff6_gau_is_away) {
            g_ff6_gau_is_away = 1;
            g_ff6_gau_leap_battle = 1;
            g_ff6_gau_returning_enemy = 0;
            g_ff6_gau_return_boosted = 0;
            g_ff6_veldt_seen_mids[0] = g_ff6_veldt_seen_mids[1] = 0;
            g_ff6_veldt_seen_mids[2] = g_ff6_veldt_seen_mids[3] = 0;
            LOG("[ff6-rage] Gau leaped (tracking Veldt encounters until return)\n");
        }
    }
    orig(c);
}

__attribute__((visibility("default"))) void f_71028c2a20(Cpu *c) {  // FF6 ChangeEnemyPartyGau
    GuestFn orig = ff_resolve_addr(0x71028c2a20ull);
    if (!orig) return;
    orig(c);
    if (ff_pr_is_game(FF_PR_GAME_FF6)) {
        g_ff6_gau_returning_enemy = 1;
        g_ff6_gau_return_boosted = 0;
        LOG("[ff6-rage] ChangeEnemyPartyGau fired (Gau returning as enemy)\n");
    }
}

__attribute__((visibility("default"))) void f_71028c36b0(Cpu *c) {  // FF6 JoinGauInBattle
    GuestFn orig = ff_resolve_addr(0x71028c36b0ull);
    if (!orig) return;
    orig(c);
    if (!ff_pr_is_game(FF_PR_GAME_FF6)) return;
    if (prism_menu_ff6_veldt_learn_all() && g_ff6_gau_is_away) {
        GuestFn obj_new = ff_resolve_addr(0x7101114fd0ull);  // il2cpp_object_new
        GuestFn ctor    = ff_resolve_addr(0x7102967db0ull);  // LearningRampage helper .ctor
        GuestFn teach   = ff_resolve_addr(0x7102972ce0ull);  // teach Rage abilityId
        uint64_t cls_slot = LD64(0x710569cf08ull);
        uint64_t cls_ptr  = (cls_slot >= 0x10000ull && cls_slot < 0x8000000000ull) ? LD64(cls_slot) : 0;
        if (obj_new && ctor && teach && cls_ptr >= 0x10000ull && cls_ptr < 0x8000000000ull) {
            Cpu sv = *c;
            c->x[0] = cls_ptr;
            c->pc = 0x7101114fd0ull;
            obj_new(c);
            uint64_t helper = c->x[0];
            if (helper >= 0x10000ull && helper < 0x8000000000ull) {
                c->x[0] = helper;
                c->x[1] = 0;
                c->pc = 0x7102967db0ull;
                ctor(c);

                uint64_t learned_mask[4] = {0, 0, 0, 0};
                ff6_collect_learned_rages(learned_mask);
                int32_t taught = 0;
                for (int32_t mid = 1; mid <= 255; mid++) {
                    if (!ff6_is_rage_monster(mid)) continue;
                    uint64_t bit = 1ull << (uint32_t)(mid & 63);
                    if ((g_ff6_veldt_seen_mids[mid >> 6] & bit) == 0) continue;
                    if ((learned_mask[mid >> 6] & bit) != 0) continue;
                    c->x[0] = helper;
                    c->x[1] = 12u;  // Gau CharacterStatusId
                    c->x[2] = (uint32_t)(mid + 799);
                    c->x[3] = 0;
                    c->pc = 0x7102972ce0ull;
                    teach(c);
                    taught++;
                }
                LOG("[ff6-rage] JoinGauInBattle: taught %d extra Rage(s) from Veldt battles\n", taught);
            }
            *c = sv;
        }
    }
    g_ff6_gau_is_away = 0;
    g_ff6_gau_leap_battle = 0;
    g_ff6_gau_returning_enemy = 0;
    g_ff6_gau_return_boosted = 0;
    g_ff6_veldt_seen_mids[0] = g_ff6_veldt_seen_mids[1] = 0;
    g_ff6_veldt_seen_mids[2] = g_ff6_veldt_seen_mids[3] = 0;
}

static void ff6_rage_refresh(Cpu *c) {
    if (!ff_pr_is_game(FF_PR_GAME_FF6)) {
        prism_rage_clear();
        return;
    }
    PrismRageSnapshot snap;
    memset(&snap, 0, sizeof(snap));
    uint64_t learned_mask[4] = {0, 0, 0, 0};
    snap.learned = ff6_collect_learned_rages(learned_mask);
    snap.total = FF6_RAGE_TOTAL;
    uint64_t bf = 0;
    snap.in_veldt = (uint8_t)ff6_query_veldt_state(c, &bf);
    g_ff6_last_in_veldt = (int)snap.in_veldt;
    if (bf) {
        snap.available = ff6_count_available_rages(bf, learned_mask);
    }
    snap.valid = 1u;
    prism_rage_set_snapshot(&snap);
}

static int ff6_party_has_unlearned_rage(int32_t party_id, const uint64_t learned_mask[4]) {
    const Ff6RagePartyEntry *rp = ff6_find_rage_party(party_id);
    if (!rp) return 0;
    for (int k = 0; k < (int)rp->count; k++) {
        if (ff6_has_rage((int32_t)rp->mids[k], learned_mask) == 1) {
            return 1;
        }
    }
    return 0;
}

static int ff6_group_has_unlearned_rage(uint64_t holder, const uint64_t learned_mask[4]) {
    if (holder < 0x10000ull || holder >= 0x8000000000ull || (holder & 7ull) != 0) return 0;
    uint64_t plist = LD64(holder + 0x10);
    if (plist < 0x10000ull || plist >= 0x8000000000ull || (plist & 7ull) != 0) return 0;
    uint64_t pitems = LD64(plist + 0x10);
    int32_t pcnt = (int32_t)LD32(plist + 0x18);
    if (pitems < 0x10000ull || pitems >= 0x8000000000ull || pcnt <= 0 || pcnt > 64) return 0;
    for (int32_t j = 0; j < pcnt; j++) {
        uint64_t pt = LD64(pitems + 0x20 + (uint64_t)j * 8ull);
        if (pt < 0x10000ull || pt >= 0x8000000000ull || (pt & 7ull) != 0) continue;
        if (ff6_party_has_unlearned_rage((int32_t)LD32(pt + 0x18), learned_mask)) {
            return 1;
        }
    }
    return 0;
}

static int ff6_find_next_incomplete_group(uint64_t bf, int32_t cur_group,
                                          const uint64_t learned_mask[4],
                                          int32_t *out_group) {
    if (bf < 0x10000ull || bf >= 0x8000000000ull || (bf & 7ull) != 0) return 0;
    uint64_t dict = LD64(bf + 0x28);
    if (dict < 0x10000ull || dict >= 0x8000000000ull || (dict & 7ull) != 0) return 0;
    uint64_t entries = LD64(dict + 0x18);
    int32_t count = (int32_t)LD32(dict + 0x20);
    if (entries < 0x10000ull || entries >= 0x8000000000ull || count <= 0 || count > 256) return 0;

    int has_after = 0, best_after = 0x7fffffff;
    int has_wrap = 0, best_wrap = 0x7fffffff;
    for (int32_t i = 0; i < count; i++) {
        uint64_t ent = entries + 0x20 + (uint64_t)i * 24ull;
        if ((int32_t)LD32(ent + 0x00) < 0) continue;
        int32_t gid = (int32_t)LD32(ent + 0x08);
        uint64_t holder = LD64(ent + 0x10);
        if (!ff6_group_has_unlearned_rage(holder, learned_mask)) continue;
        if (gid > cur_group) {
            if (!has_after || gid < best_after) {
                has_after = 1;
                best_after = gid;
            }
        }
        if (!has_wrap || gid < best_wrap) {
            has_wrap = 1;
            best_wrap = gid;
        }
    }
    if (has_after) {
        *out_group = best_after;
        return 1;
    }
    if (has_wrap) {
        *out_group = best_wrap;
        return 1;
    }
    return 0;
}

__attribute__((visibility("default"))) void f_7102e58410(Cpu *c) {  // FF6 BeastFieldEncount::CreateLotteryMonsterParty
    GuestFn orig = ff_resolve_addr(0x7102e58410ull);
    if (!orig) return;
    uint64_t bf = c->x[0];
    if (g_game_profile && g_game_profile->id &&
        ff_pr_is_game(FF_PR_GAME_FF6) &&
        ff_pr_active_profile()->beast_field_create_party == 0x7102e58410ull &&
        prism_menu_ff6_veldt_skip_done() &&
        bf >= 0x10000ull && bf < 0x8000000000ull && (bf & 7ull) == 0) {
        uint64_t learned_mask[4] = {0, 0, 0, 0};
        ff6_collect_learned_rages(learned_mask);
        int32_t cur_group = (int32_t)LD32(bf + 0x14);  // seekGroupId
        int32_t next_group = 0;
        if (ff6_find_next_incomplete_group(bf, cur_group, learned_mask, &next_group)) {
            if (next_group != cur_group + 1) {
                LOG("[ff6-rage] skip veldt pack %d -> %d\n", cur_group, next_group);
            }
            GuestFn mp_get_id = ff_resolve_addr(0x7102cd7b70ull);  // MonsterParty::get_Id
            Cpu sv = *c;
            for (int tries = 0; tries < 16; tries++) {
                // CreateLotteryMonsterParty immediately calls SearchGroupId(seekGroupId + 1)
                ST32(bf + 0x14, (uint32_t)(next_group - 1));
                *c = sv;
                orig(c);
                uint64_t mp = c->x[0];
                if (!mp_get_id || mp < 0x10000ull || mp >= 0x8000000000ull || (mp & 7ull) != 0) {
                    return;
                }
                Cpu sv2 = *c;
                c->x[0] = mp;
                c->x[1] = 0;
                c->pc = 0x7102cd7b70ull;
                mp_get_id(c);
                int32_t pid = (int32_t)c->x[0];
                *c = sv2;
                if (ff6_party_has_unlearned_rage(pid, learned_mask)) {
                    if (tries > 0) {
                        LOG("[ff6-rage] rerolled pack %d to incomplete party %d (tries=%d)\n",
                            next_group, pid, tries + 1);
                    }
                    return;
                }
            }
            return;
        }
    }
    orig(c);
}

static uint8_t ff_map_condition_icon(int32_t ctype, int32_t sys_type) {
    switch (ctype) {
    case 4:   return PRISM_ST_NONE;      // Dying / Near Fatal (HP bar already turns red)
    case 9:   return PRISM_ST_BLIND;
    case 10:  return PRISM_ST_POISON;
    case 6:   return PRISM_ST_SILENCE;
    case 7:   return PRISM_ST_SLEEP;
    case 8:   return PRISM_ST_PARALYSIS;
    case 16:  return PRISM_ST_SLOW;
    case 17:
    case 517: return PRISM_ST_STOP;
    case 409: return PRISM_ST_FLOAT;
    case 11:  return PRISM_ST_PETRIFY;
    case 12:  return PRISM_ST_CONFUSE;
    case 410: return PRISM_ST_BERSERK;
    case 401: return PRISM_ST_MINI;      // Child / Mini
    case 402: return PRISM_ST_TOAD;      // Frog / Toad
    case 601: return PRISM_ST_KAPPA;     // Kappa / Imp (FF6)
    case 32:  return PRISM_ST_OLD;
    case 34:  return PRISM_ST_ZOMBIE;
    case 15:  return PRISM_ST_HASTE;
    case 19:  return PRISM_ST_PROTECT;
    case 412: return PRISM_ST_SHELL;
    case 413: return PRISM_ST_REFLECT;
    case 25:  return PRISM_ST_REGEN;
    case 14:  return PRISM_ST_BLINK;
    case 419: if (sys_type == 2) return PRISM_ST_INVISIBLE; break;
    case 602: if (sys_type == 2) return PRISM_ST_RERAISE; break;
    case 604: return PRISM_ST_INVISIBLE;
    default: break;
    }
    if (sys_type == 1) return PRISM_ST_DEBUFF_OTHER;
    if (sys_type == 2) return PRISM_ST_BUFF_OTHER;
    return PRISM_ST_NONE;
}

static uint8_t ff_read_enemy_statuses(Cpu *c, uint64_t param, uint8_t *out_icons, uint8_t max_out) {
    if (!param || !g_game_profile || ff_pr_active_profile()->weak_vtable_off < 0x20 || !out_icons || max_out == 0) {
        return 0;
    }
    uint64_t vt = LD64(param);
    if (vt < 0x10000ull) return 0;
    // ConfirmedConditionList is 2 virtual slots (0x20 bytes) before ConfirmedResistanceAttributeList.
    uint64_t cond_voff = ff_pr_active_profile()->weak_vtable_off - 0x20u;
    uint64_t fn_ptr = LD64(vt + cond_voff);
    uint64_t mi_ptr = LD64(vt + cond_voff + 8);
    if (fn_ptr < 0x10000ull) return 0;
    GuestFn fn = ff_resolve_addr(fn_ptr);
    if (!fn) fn = dispatch_lookup(fn_ptr);
    if (!fn) return 0;

    Cpu sv = *c;
    c->x[0] = param;
    c->x[1] = mi_ptr;
    c->pc = fn_ptr;
    fn(c);
    uint64_t clist = c->x[0];
    *c = sv;
    if (clist < 0x10000ull) return 0;

    // List<Condition>: _items at +0x10, _size at +0x18
    uint64_t items = LD64(clist + 0x10);
    int32_t cnt = (int32_t)LD32(clist + 0x18);
    if (items < 0x10000ull || cnt <= 0 || cnt > 64) return 0;

    uint8_t out_n = 0;
    for (int32_t i = 0; i < cnt && out_n < max_out; i++) {
        uint64_t cond = LD64(items + 0x20 + (uint64_t)i * 8);
        if (cond < 0x10000ull) continue;
        // MasterData<Condition> holds raw CSV int fields in the int[] array at +0x18 (len at +0x18, data at +0x20).
        uint64_t arr = LD64(cond + 0x18);
        uint32_t arr_len = (arr >= 0x10000ull) ? LD32(arr + 0x18) : 0;
        int32_t ctype = 0, sys_type = 0;
        if (arr_len >= 4) {
            ctype = (int32_t)LD32(arr + 0x24);     // index 1: condition_type
            sys_type = (int32_t)LD32(arr + 0x28);  // index 2: system_type
        } else {
            ctype = (int32_t)LD32(cond + 0x10);
        }
        uint8_t icon = ff_map_condition_icon(ctype, sys_type);
        if (icon == PRISM_ST_NONE) continue;
        int dup = 0;
        for (uint8_t k = 0; k < out_n; k++) {
            if (out_icons[k] == icon) { dup = 1; break; }
        }
        if (!dup) out_icons[out_n++] = icon;
    }
    return out_n;
}

static int g_saw_party_alive = 0;

static int g_ff6_runic_absorbed_pending = 0;

// FF6 Celes Runic (MagicSealSwordConditionFunction::ForciblyTarget, virtual Slot 18):
// When enabled, ally actions bypass Runic so only enemy spells are absorbed.
// Also records when Runic genuinely intercepts a spell so Keep Runic When Acting
// lets Runic expire normally after absorbing magic.
__attribute__((visibility("default"))) void f_7102affcb0(Cpu *c) {
    GuestFn orig = ff_resolve_addr(0x7102affcb0ull);
    if (!orig) return;
    if (g_game_profile && g_game_profile->id &&
        ff_pr_is_game(FF_PR_GAME_FF6) &&
        prism_menu_ff6_runic_ignore_allies()) {
        uint64_t act = c->x[1];
        if (act >= 0x10000ull && act < 0x8000000000ull && (act & 7ull) == 0) {
            uint64_t attacker = LD64(act + 0x10ull);  // BattleActData.AttackUnitData
            if (attacker >= 0x10000ull && attacker < 0x8000000000ull && ff_is_player_unit(attacker)) {
                c->x[0] = 0;  // return null -> do not intercept ally spell
                return;
            }
        }
    }
    orig(c);
    if (g_game_profile && g_game_profile->id &&
        ff_pr_is_game(FF_PR_GAME_FF6) &&
        c->x[0] >= 0x10000ull && c->x[0] < 0x8000000000ull &&
        (c->x[0] & 7ull) == 0 && LD32(c->x[0] + 0x18ull) > 0) {
        g_ff6_runic_absorbed_pending = 1;
    }
}

// FF6 Celes Runic (MagicSealSwordConditionFunction::Remove, virtual Slot 16):
// Keep Runic active when Celes takes another action while alive in battle
// (still clears after absorbing a spell, on KO, or at battle end).
static int ff6_unit_is_alive(uint64_t unit) {
    if (unit < 0x10000ull || unit >= 0x8000000000ull || (unit & 7ull) != 0) return 0;
    uint64_t info = LD64(unit + ff_pr_active_profile()->unit_info_off);
    uint64_t param = (info >= 0x10000ull && info < 0x8000000000ull) ? LD64(info + 0x10ull) : 0;
    if (param < 0x10000ull || param >= 0x8000000000ull) return 1;
    return ((int32_t)LD32(param + 0x14ull) > 0) ? 1 : 0;
}

static int g_ff6_readding_runic = 0;

static void ff6_readd_runic_condition(Cpu *c, uint64_t self, uint64_t unit) {
    if (g_ff6_readding_runic) return;
    uint64_t cond = LD64(self + 0x38ull);
    int32_t cond_id = 57;
    if (cond >= 0x10000ull && cond < 0x8000000000ull) {
        uint64_t arr = LD64(cond + 0x18ull);
        if (arr >= 0x10000ull && arr < 0x8000000000ull && LD32(arr + 0x18ull) > 0) {
            int32_t cid = (int32_t)LD32(arr + 0x20ull);
            if (cid > 0 && cid < 1000) cond_id = cid;
        }
    }
    GuestFn get_bc = ff_resolve_addr(0x7102efaef0ull);   // BattleProgress/Client getter
    GuestFn add_cond = ff_resolve_addr(0x7102c1ec40ull); // InterruptAddCondition(unit, int id)
    if (!get_bc || !add_cond) return;
    Cpu sv = *c;
    c->x[0] = 0;
    c->pc = 0x7102efaef0ull;
    get_bc(c);
    uint64_t bc = c->x[0];
    uint64_t mgr = (bc >= 0x10000ull && bc < 0x8000000000ull) ? LD64(bc + 0x80ull) : 0;
    if (mgr >= 0x10000ull && mgr < 0x8000000000ull) {
        g_ff6_readding_runic = 1;
        c->x[0] = mgr;
        c->x[1] = unit;
        c->x[2] = (uint32_t)cond_id;
        c->x[3] = 0;
        c->pc = 0x7102c1ec40ull;
        add_cond(c);
        g_ff6_readding_runic = 0;
        LOG("[ff6-runic] re-applied Runic condition (id=%d)\n", cond_id);
    }
    *c = sv;
}

__attribute__((visibility("default"))) void f_7102affb80(Cpu *c) {  // MagicSealSwordConditionFunction::Remove
    GuestFn orig = ff_resolve_addr(0x7102affb80ull);
    if (!orig) return;
    uint64_t self = c->x[0];
    int should_keep = 0;
    uint64_t unit = 0;
    if (g_game_profile && g_game_profile->id &&
        ff_pr_is_game(FF_PR_GAME_FF6) &&
        prism_menu_ff6_runic_keep_on_act() &&
        !g_ff6_readding_runic &&
        self >= 0x10000ull && self < 0x8000000000ull && (self & 7ull) == 0) {
        uint8_t targeted = LD8(self + 0xB8ull);  // isTargeted (set when absorbing a spell)
        unit = LD64(self + 0x10ull);
        if (g_ff6_runic_absorbed_pending || targeted) {
            g_ff6_runic_absorbed_pending = 0;
        } else if (g_saw_party_alive && ff6_unit_is_alive(unit)) {
            should_keep = 1;
        }
    }
    if (should_keep) {
        ff6_readd_runic_condition(c, self, unit);
        return;
    }
    orig(c);
}

// FF6 Celes Runic without sword (CommandUtility::IsAvailable):
// Allow Runic (command id 16) even when no sword is equipped.
__attribute__((visibility("default"))) void f_7102d9b0e0(Cpu *c) {
    GuestFn orig = ff_resolve_addr(0x7102d9b0e0ull);
    if (!orig) return;
    uint64_t cmd = c->x[1];
    orig(c);
    if ((c->x[0] & 1) == 0 &&
        g_game_profile && g_game_profile->id &&
        ff_pr_is_game(FF_PR_GAME_FF6) &&
        prism_menu_ff6_runic_any_weapon() &&
        cmd >= 0x10000ull && cmd < 0x8000000000ull && (cmd & 7ull) == 0) {
        uint64_t arr = LD64(cmd + 0x18ull);
        if (arr >= 0x10000ull && arr < 0x8000000000ull) {
            uint32_t len = LD32(arr + 0x18ull);
            if (len > 0 && (int32_t)LD32(arr + 0x20ull) == 16) {  // Runic command ID
                c->x[0] = 1;
            }
        }
    }
}

// FF6 Unlimited Esper Summons (BattleStatusControlInfo::IsUsedMagicStoneAbilityInBattle):
// Always report false so Espers can be summoned more than once per battle.
__attribute__((visibility("default"))) void f_7102f0e970(Cpu *c) {
    GuestFn orig = ff_resolve_addr(0x7102f0e970ull);
    if (!orig) return;
    if (ff_pr_is_game(FF_PR_GAME_FF6) && prism_menu_ff6_unlimited_esper()) {
        c->x[0] = 0;
        return;
    }
    orig(c);
}

// FF6 Esper Mastered post-battle notification:
// Snapshots each character's (magicStoneId, IsMasterLearnableAbility) at battle start
// and shows a toast on map return when any character transitions from unmastered -> mastered.
static void ff6_check_esper_mastered(Cpu *c, int allow_toast) {
    if (!ff_pr_is_game(FF_PR_GAME_FF6) || !prism_menu_ff6_esper_mastered_toast()) return;
    if (!ff_pr_ptr_valid(g_ff_pr_user_data_mgr)) return;

    GuestFn get_prov_mgr = ff_resolve_addr(0x71029f0fb0ull);  // Serial.ProviderManager::get_Instance
    GuestFn is_master_fn = ff_resolve_addr(0x7102b04830ull);  // MagicStoneProvider::IsMasterLearnableAbility
    if (!get_prov_mgr || !is_master_fn) return;

    uint64_t ch_list = LD64(g_ff_pr_user_data_mgr + 0x30ull);
    if (!ff_pr_ptr_valid(ch_list)) return;
    uint64_t ch_items = LD64(ch_list + 0x10ull);
    int32_t ch_cnt = (int32_t)LD32(ch_list + 0x18ull);
    if (!ff_pr_ptr_valid(ch_items) || ch_cnt <= 0 || ch_cnt > 32) return;

    Cpu saved = *c;
    c->x[0] = 0; c->x[1] = 0; c->pc = 0x71029f0fb0ull;
    get_prov_mgr(c);
    uint64_t prov_mgr = c->x[0];
    *c = saved;
    if (!ff_pr_ptr_valid(prov_mgr)) return;

    uint64_t magic_prov = LD64(prov_mgr + 0x128ull);  // ProviderManager::<MagicStoneProvider>
    if (!ff_pr_ptr_valid(magic_prov)) return;

    typedef struct {
        int32_t char_id;
        int32_t esper_id;
        uint8_t mastered;
        uint8_t used;
    } Ff6EsperSlot;
    static Ff6EsperSlot s_slots[32];

    char toast_buf[256];
    size_t toast_pos = 0;
    int mastered_count = 0;

    for (int32_t i = 0; i < ch_cnt; i++) {
        uint64_t ch = LD64(ch_items + 0x20ull + (uint64_t)i * 8ull);
        if (!ff_pr_ptr_valid(ch)) continue;
        uint64_t save_data = LD64(ch + 0x90ull);
        if (!ff_pr_ptr_valid(save_data)) continue;

        int32_t char_id = (int32_t)LD32(save_data + 0x10ull);
        int32_t esper_id = (int32_t)LD32(save_data + 0x98ull);

        int slot_idx = -1;
        for (int s = 0; s < 32; s++) {
            if (s_slots[s].used && s_slots[s].char_id == char_id) {
                slot_idx = s;
                break;
            }
            if (!s_slots[s].used && slot_idx < 0) {
                slot_idx = s;
            }
        }
        if (slot_idx < 0) continue;

        uint8_t mastered = 0;
        if (esper_id > 0) {
            Cpu sv2 = *c;
            c->x[0] = magic_prov;
            c->x[1] = ch;
            c->x[2] = (uint64_t)(uint32_t)esper_id;
            c->x[3] = 0;
            c->pc = 0x7102b04830ull;
            is_master_fn(c);
            mastered = (uint8_t)(c->x[0] & 1u);
            *c = sv2;
        }

        if (allow_toast && s_slots[slot_idx].used &&
            esper_id > 0 && s_slots[slot_idx].esper_id == esper_id &&
            s_slots[slot_idx].mastered == 0 && mastered == 1) {
            char cname[64] = {0};
            char ename[64] = {0};
            uint64_t name_str = LD64(save_data + 0x20ull);
            if (ff_pr_ptr_valid(name_str)) {
                ff_il2cpp_str_to_utf8(name_str, cname, sizeof(cname));
            }
            if (!cname[0]) snprintf(cname, sizeof(cname), "Char #%d", char_id);
            ff_resolve_content_name(c, esper_id, ename, sizeof(ename));

            int n = 0;
            if (mastered_count == 0) {
                n = snprintf(toast_buf + toast_pos, sizeof(toast_buf) - toast_pos,
                             ename[0] ? "ESPER MASTERED: %s (%s)" : "ESPER MASTERED: %s",
                             cname, ename);
            } else if (toast_pos + 8 < sizeof(toast_buf)) {
                n = snprintf(toast_buf + toast_pos, sizeof(toast_buf) - toast_pos,
                             ename[0] ? ", %s (%s)" : ", %s",
                             cname, ename);
            }
            if (n > 0) {
                size_t add = (size_t)n;
                if (toast_pos + add >= sizeof(toast_buf)) toast_pos = sizeof(toast_buf) - 1;
                else toast_pos += add;
            }
            mastered_count++;
            LOG("[ff6-esper] mastered: %s (%s, id=%d)\n", cname, ename[0] ? ename : "?", esper_id);
        }

        s_slots[slot_idx].used = 1;
        s_slots[slot_idx].char_id = char_id;
        s_slots[slot_idx].esper_id = esper_id;
        s_slots[slot_idx].mastered = mastered;
    }

    if (allow_toast && mastered_count > 0 && toast_buf[0]) {
        prism_menu_show_toast(toast_buf, 3500u);
    }
}

static const char *ff5_job_name(int32_t job_id) {
    static const char *kNames[23] = {
        "", "Freelancer", "Thief", "Monk", "Red Mage",
        "White Mage", "Black Mage", "Knight", "Ninja",
        "Ranger", "Geomancer", "Dragoon", "Bard",
        "Summoner", "Berserker", "Samurai", "Time Mage",
        "Chemist", "Dancer", "Blue Mage", "Mystic Knight",
        "Beastmaster", "Mime"
    };
    return (job_id > 0 && job_id < 23) ? kNames[job_id] : "";
}

// FF5 Job Mastered post-battle notification:
// Snapshots each character's (jobId, IsJobMaster) at battle start and shows a toast
// on map return when any character transitions from unmastered -> mastered.
static void ff5_check_job_mastered(Cpu *c, int allow_toast) {
    if (!ff_pr_is_game(FF_PR_GAME_FF5) || !prism_menu_ff5_job_mastered_toast()) return;
    if (!ff_pr_ptr_valid(g_ff_pr_user_data_mgr)) return;

    GuestFn get_prov_mgr = ff_resolve_addr(0x7102de78f0ull);  // Serial.ProviderManager::get_Instance
    GuestFn is_master_fn = ff_resolve_addr(0x71029a3db0ull);  // JobInfomationProvider::IsJobMaster
    GuestFn is_suppin_fn = ff_resolve_addr(0x71029a3dd0ull);  // JobInfomationProvider::IsSuppinJob
    if (!get_prov_mgr || !is_master_fn) return;

    uint64_t ch_list = LD64(g_ff_pr_user_data_mgr + 0x30ull);
    if (!ff_pr_ptr_valid(ch_list)) return;
    uint64_t ch_items = LD64(ch_list + 0x10ull);
    int32_t ch_cnt = (int32_t)LD32(ch_list + 0x18ull);
    if (!ff_pr_ptr_valid(ch_items) || ch_cnt <= 0 || ch_cnt > 32) return;

    Cpu saved = *c;
    c->x[0] = 0; c->x[1] = 0; c->pc = 0x7102de78f0ull;
    get_prov_mgr(c);
    uint64_t prov_mgr = c->x[0];
    *c = saved;
    if (!ff_pr_ptr_valid(prov_mgr)) return;

    uint64_t job_prov = LD64(prov_mgr + 0xC0ull);  // ProviderManager::<JobInfomationProvider>
    if (!ff_pr_ptr_valid(job_prov)) return;

    typedef struct {
        int32_t char_id;
        int32_t job_id;
        uint8_t mastered;
        uint8_t used;
    } Ff5JobSlot;
    static Ff5JobSlot s_slots[32];

    char toast_buf[256];
    size_t toast_pos = 0;
    int mastered_count = 0;

    for (int32_t i = 0; i < ch_cnt; i++) {
        uint64_t ch = LD64(ch_items + 0x20ull + (uint64_t)i * 8ull);
        if (!ff_pr_ptr_valid(ch)) continue;
        uint64_t save_data = LD64(ch + 0x88ull);  // OwnedCharacterData::saveData (FF5)
        if (!ff_pr_ptr_valid(save_data)) continue;

        int32_t char_id = (int32_t)LD32(save_data + 0x10ull);
        int32_t job_id  = (int32_t)LD32(save_data + 0x1Cull);

        int slot_idx = -1;
        for (int s = 0; s < 32; s++) {
            if (s_slots[s].used && s_slots[s].char_id == char_id) {
                slot_idx = s;
                break;
            }
            if (!s_slots[s].used && slot_idx < 0) {
                slot_idx = s;
            }
        }
        if (slot_idx < 0) continue;

        uint8_t is_suppin = 0;
        if (job_id > 0 && is_suppin_fn) {
            Cpu sv1 = *c;
            c->x[0] = job_prov;
            c->x[1] = (uint64_t)(uint32_t)job_id;
            c->x[2] = 0;
            c->pc = 0x71029a3dd0ull;
            is_suppin_fn(c);
            is_suppin = (uint8_t)(c->x[0] & 1u);
            *c = sv1;
        }

        uint8_t mastered = 0;
        if (job_id > 0 && !is_suppin) {
            Cpu sv2 = *c;
            c->x[0] = job_prov;
            c->x[1] = ch;
            c->x[2] = (uint64_t)(uint32_t)job_id;
            c->x[3] = 0;
            c->pc = 0x71029a3db0ull;
            is_master_fn(c);
            mastered = (uint8_t)(c->x[0] & 1u);
            *c = sv2;
        }

        if (allow_toast && s_slots[slot_idx].used &&
            job_id > 0 && !is_suppin && s_slots[slot_idx].job_id == job_id &&
            s_slots[slot_idx].mastered == 0 && mastered == 1) {
            char cname[64] = {0};
            uint64_t name_str = LD64(save_data + 0x20ull);
            if (ff_pr_ptr_valid(name_str)) {
                ff_il2cpp_str_to_utf8(name_str, cname, sizeof(cname));
            }
            if (!cname[0]) snprintf(cname, sizeof(cname), "Char #%d", char_id);
            const char *jname = ff5_job_name(job_id);

            int n = 0;
            if (mastered_count == 0) {
                n = snprintf(toast_buf + toast_pos, sizeof(toast_buf) - toast_pos,
                             jname[0] ? "JOB MASTERED: %s (%s)" : "JOB MASTERED: %s",
                             cname, jname);
            } else if (toast_pos + 8 < sizeof(toast_buf)) {
                n = snprintf(toast_buf + toast_pos, sizeof(toast_buf) - toast_pos,
                             jname[0] ? ", %s (%s)" : ", %s",
                             cname, jname);
            }
            if (n > 0) {
                size_t add = (size_t)n;
                if (toast_pos + add >= sizeof(toast_buf)) toast_pos = sizeof(toast_buf) - 1;
                else toast_pos += add;
            }
            mastered_count++;
            LOG("[ff5-job] mastered: %s (%s, id=%d)\n", cname, jname[0] ? jname : "?", job_id);
        }

        s_slots[slot_idx].used = 1;
        s_slots[slot_idx].char_id = char_id;
        s_slots[slot_idx].job_id = job_id;
        s_slots[slot_idx].mastered = mastered;
    }

    if (allow_toast && mastered_count > 0 && toast_buf[0]) {
        prism_menu_show_toast(toast_buf, 3500u);
    }
}

// FF6 Retroactive Esper Bonus (virtual floor on ConfirmedPower/Vitality/Agility/Magic):
// Never mutates saveData; computes delta = max(0, (lv - start_lv) * esper_bonus - actual_additional)
// so previously earned level-up bonuses are never double-stacked and hybrid builds are preserved.
static int ff6_lookup_esper_bonus(Cpu *c, int32_t esper_id, int32_t *out_ptype, int32_t *out_val) {
    if (esper_id <= 0 || !out_ptype || !out_val) return 0;
    typedef struct {
        int32_t id;
        int32_t ptype;
        int32_t val;
        uint8_t valid;
    } EsperBonusCache;
    static EsperBonusCache s_cache[64];

    for (int i = 0; i < 64; i++) {
        if (s_cache[i].valid && s_cache[i].id == esper_id) {
            *out_ptype = s_cache[i].ptype;
            *out_val = s_cache[i].val;
            return 1;
        }
    }

    GuestFn get_prov_mgr = ff_resolve_addr(0x71029f0fb0ull);  // Serial.ProviderManager::get_Instance
    GuestFn get_ptype_fn = ff_resolve_addr(0x7102b10aa0ull);  // MagicStoneProvider::GetParameterType
    GuestFn get_bval_fn  = ff_resolve_addr(0x7102b10ae0ull);  // MagicStoneProvider::GetBonusBaseValue
    if (!get_prov_mgr || !get_ptype_fn || !get_bval_fn) return 0;

    Cpu saved = *c;
    c->x[0] = 0; c->x[1] = 0; c->pc = 0x71029f0fb0ull;
    get_prov_mgr(c);
    uint64_t prov_mgr = c->x[0];
    if (!ff_pr_ptr_valid(prov_mgr)) { *c = saved; return 0; }

    uint64_t magic_prov = LD64(prov_mgr + 0x128ull);
    if (!ff_pr_ptr_valid(magic_prov)) { *c = saved; return 0; }

    c->x[0] = magic_prov; c->x[1] = (uint64_t)(uint32_t)esper_id; c->x[2] = 0;
    c->pc = 0x7102b10aa0ull;
    get_ptype_fn(c);
    int32_t ptype = (int32_t)c->x[0];

    c->x[0] = magic_prov; c->x[1] = (uint64_t)(uint32_t)esper_id; c->x[2] = 0;
    c->pc = 0x7102b10ae0ull;
    get_bval_fn(c);
    int32_t bval = (int32_t)c->x[0];
    *c = saved;

    for (int i = 0; i < 64; i++) {
        if (!s_cache[i].valid) {
            s_cache[i].id = esper_id;
            s_cache[i].ptype = ptype;
            s_cache[i].val = bval;
            s_cache[i].valid = 1;
            break;
        }
    }
    *out_ptype = ptype;
    *out_val = bval;
    return 1;
}

static void ff6_confirmed_stat_hook(Cpu *c, uint64_t addr, int32_t target_ptype) {
    GuestFn orig = ff_resolve_addr(addr);
    if (!orig) return;
    uint64_t param = c->x[0];
    orig(c);

    if (!ff_pr_is_game(FF_PR_GAME_FF6)) return;
    int start_lv = prism_menu_ff6_retro_esper_lv();
    if (start_lv <= 0 || !ff_pr_ptr_valid(param)) return;

    uint64_t param_save = LD64(param + 0x180ull);   // PlayerCharacterParameter::saveData
    uint64_t parent     = LD64(param + 0x188ull);   // PlayerCharacterParameter::parent (OwnedCharacterData)
    if (!ff_pr_ptr_valid(param_save) || !ff_pr_ptr_valid(parent)) return;

    uint64_t ch_save = LD64(parent + 0x90ull);      // OwnedCharacterData::saveData
    if (!ff_pr_ptr_valid(ch_save)) return;

    int32_t esper_id = (int32_t)LD32(ch_save + 0x98ull);
    if (esper_id <= 0) return;

    int32_t ptype = 0, bval = 0;
    if (!ff6_lookup_esper_bonus(c, esper_id, &ptype, &bval)) return;
    if (ptype != target_ptype || bval <= 0 || bval > 4) return;

    int32_t cur_lv = (int32_t)LD32(param + 0x10ull) + (int32_t)LD32(param_save + 0x28ull);
    if (cur_lv <= start_lv) return;

    int32_t retro_add  = (cur_lv - start_lv) * bval;
    int32_t spent_all  = (int32_t)LD32(param_save + 0x34u)   // addtionalPower
                       + (int32_t)LD32(param_save + 0x38u)   // addtionalVitality
                       + (int32_t)LD32(param_save + 0x3Cu)   // addtionalAgility
                       + (int32_t)LD32(param_save + 0x5Cu);  // addtionalMagic
    if (spent_all < 0) spent_all = 0;
    if (retro_add <= spent_all) return;

    int32_t cur_val = (int32_t)c->x[0];
    int32_t cap = cur_val > 128 ? cur_val : 128;
    int32_t next_val = cur_val + (retro_add - spent_all);
    if (next_val > cap) next_val = cap;
    c->x[0] = (uint64_t)(uint32_t)next_val;
}

__attribute__((visibility("default"))) void f_7102c4ec20(Cpu *c) { ff6_confirmed_stat_hook(c, 0x7102c4ec20ull, 4); }   // FF6 ConfirmedPower
__attribute__((visibility("default"))) void f_7102c4ee60(Cpu *c) { ff6_confirmed_stat_hook(c, 0x7102c4ee60ull, 5); }   // FF6 ConfirmedVitality
__attribute__((visibility("default"))) void f_7102c4f040(Cpu *c) { ff6_confirmed_stat_hook(c, 0x7102c4f040ull, 6); }   // FF6 ConfirmedAgility
__attribute__((visibility("default"))) void f_7102c4fd20(Cpu *c) { ff6_confirmed_stat_hook(c, 0x7102c4fd20ull, 14); }  // FF6 ConfirmedMagic

// ============================================================================
// FF4 Character QoL Hooks (Edward, Dark Knight Cecil, Tellah)
// ============================================================================

// FF4 Edward: No Auto-Hide (HideDyingConditionFunction::Update)
__attribute__((visibility("default"))) void f_7102af8eb0(Cpu *c) {
    GuestFn orig = ff_resolve_addr(0x7102af8eb0ull);
    if (!orig) return;
    if (ff_pr_is_game(FF_PR_GAME_FF4) && prism_menu_ff4_edward_no_auto_hide()) {
        return;
    }
    orig(c);
}

// FF4 Cecil DK: Darkness No HP Cost (BattleFunction44::UpdateParameter)
// Calls BattleBasicFunction::UpdateParameter (enemy damage) and skips the self-HP sacrifice.
__attribute__((visibility("default"))) void f_7102adf7b0(Cpu *c) {
    GuestFn orig = ff_resolve_addr(0x7102adf7b0ull);
    if (!orig) return;
    if (ff_pr_is_game(FF_PR_GAME_FF4) && prism_menu_ff4_darkness_no_hp_cost()) {
        GuestFn base_update = ff_resolve_addr(0x7102983350ull);  // BattleBasicFunction::UpdateParameter
        if (base_update) {
            c->x[1] = 0;
            base_update(c);
            return;
        }
    }
    orig(c);
}

// FF4 AbilityRandomGroup::get_InvocationRate
// - Group 1, Ability 220: Edward Sing dud (25%) -> 0 when Sing 100% is ON
// - Group 2, Ability 230: Tellah RecallFailure (20%) -> 0 when Recall No-Fail is ON
// - Group 4, Ability 222: Rosa Pray failure (50%) -> 0 when Pray 100% is ON
__attribute__((visibility("default"))) void f_7102cd9980(Cpu *c) {
    GuestFn orig = ff_resolve_addr(0x7102cd9980ull);
    if (!orig) return;
    uint64_t self = c->x[0];
    orig(c);
    if (!ff_pr_is_game(FF_PR_GAME_FF4) || !ff_pr_ptr_valid(self)) return;
    const bool want_sing   = prism_menu_ff4_edward_sing_100();
    const bool want_recall = prism_menu_ff4_recall_no_fail();
    const bool want_pray   = prism_menu_ff4_rosa_pray_100();
    if (!want_sing && !want_recall && !want_pray) return;

    GuestFn get_grp = ff_resolve_addr(0x7102cd98c0ull);  // AbilityRandomGroup::get_GroupId
    GuestFn get_ab  = ff_resolve_addr(0x7102cd9920ull);  // AbilityRandomGroup::get_AbilityId
    if (!get_grp || !get_ab) return;

    Cpu sv = *c;
    c->x[0] = self; c->x[1] = 0; c->pc = 0x7102cd98c0ull;
    get_grp(c);
    int32_t grp_id = (int32_t)c->x[0];

    c->x[0] = self; c->x[1] = 0; c->pc = 0x7102cd9920ull;
    get_ab(c);
    int32_t ab_id = (int32_t)c->x[0];
    *c = sv;

    if ((want_sing && grp_id == 1 && ab_id == 220) ||
        (want_recall && grp_id == 2 && ab_id == 230) ||
        (want_pray && grp_id == 4 && ab_id == 222)) {
        c->x[0] = 0;
    }
}

// FF4 Edward: Sing 100% accuracy (Ability::get_AccuracyRate for songs 77, 78, 79, 82)
__attribute__((visibility("default"))) void f_7102ec4bf0(Cpu *c) {
    GuestFn orig = ff_resolve_addr(0x7102ec4bf0ull);
    if (!orig) return;
    uint64_t self = c->x[0];
    orig(c);
    if (!ff_pr_is_game(FF_PR_GAME_FF4) || !prism_menu_ff4_edward_sing_100() ||
        !ff_pr_ptr_valid(self)) {
        return;
    }
    GuestFn get_id = ff_resolve_addr(0x7102ec46b0ull);  // Ability::get_Id
    if (!get_id) return;
    Cpu sv = *c;
    c->x[0] = self; c->x[1] = 0; c->pc = 0x7102ec46b0ull;
    get_id(c);
    int32_t ab_id = (int32_t)c->x[0];
    *c = sv;
    if (ab_id == 77 || ab_id == 78 || ab_id == 79 || ab_id == 82) {
        c->x[0] = 100;
    }
}

static int ff6_param_has_runic(Cpu *c, uint64_t param) {
    if (!param || !g_game_profile || ff_pr_active_profile()->weak_vtable_off < 0x20) return 0;
    uint64_t vt = LD64(param);
    if (vt < 0x10000ull || vt >= 0x8000000000ull) return 0;
    uint64_t cond_voff = ff_pr_active_profile()->weak_vtable_off - 0x20u;
    uint64_t fn_ptr = LD64(vt + cond_voff);
    uint64_t mi_ptr = LD64(vt + cond_voff + 8);
    if (fn_ptr < 0x10000ull) return 0;
    GuestFn fn = ff_resolve_addr(fn_ptr);
    if (!fn) fn = dispatch_lookup(fn_ptr);
    if (!fn) return 0;

    Cpu sv = *c;
    c->x[0] = param;
    c->x[1] = mi_ptr;
    c->pc = fn_ptr;
    fn(c);
    uint64_t clist = c->x[0];
    *c = sv;
    if (clist < 0x10000ull || clist >= 0x8000000000ull) return 0;
    uint64_t items = LD64(clist + 0x10);
    int32_t cnt = (int32_t)LD32(clist + 0x18);
    if (items < 0x10000ull || items >= 0x8000000000ull || cnt <= 0 || cnt > 64) return 0;
    for (int32_t i = 0; i < cnt; i++) {
        uint64_t cond = LD64(items + 0x20 + (uint64_t)i * 8);
        if (cond < 0x10000ull || cond >= 0x8000000000ull) continue;
        uint64_t arr = LD64(cond + 0x18);
        uint32_t arr_len = (arr >= 0x10000ull && arr < 0x8000000000ull) ? LD32(arr + 0x18) : 0;
        int32_t ctype = (arr_len >= 4) ? (int32_t)LD32(arr + 0x24) : (int32_t)LD32(cond + 0x10);
        if (ctype == 612) return 1;  // ConditionType.MagicSealSword (Runic)
    }
    return 0;
}

static void ff6_accelerate_bushido_chant(uint64_t atb_this) {
    if (atb_this < 0x10000ull || atb_this >= 0x8000000000ull) return;
    uint64_t clist = LD64(atb_this + 0x40ull);  // List<BattleProgressATB.ChantingInfo>
    if (clist < 0x10000ull || clist >= 0x8000000000ull) return;
    uint64_t items = LD64(clist + 0x10ull);
    int32_t cnt = (int32_t)LD32(clist + 0x18ull);
    if (items < 0x10000ull || items >= 0x8000000000ull || cnt <= 0 || cnt > 32) return;
    for (int32_t i = 0; i < cnt; i++) {
        uint64_t elem = items + 0x20ull + (uint64_t)i * 16ull;  // struct { actData@0x0, float time@0x8 }
        uint64_t act = LD64(elem + 0x00ull);
        if (act < 0x10000ull || act >= 0x8000000000ull) continue;
        uint64_t ab_list = LD64(act + 0x58ull);  // BattleActData.abilityList
        if (ab_list < 0x10000ull || ab_list >= 0x8000000000ull) continue;
        uint64_t ab_items = LD64(ab_list + 0x10ull);
        int32_t ab_cnt = (int32_t)LD32(ab_list + 0x18ull);
        if (ab_items < 0x10000ull || ab_items >= 0x8000000000ull || ab_cnt <= 0 || ab_cnt > 16) continue;
        uint64_t ab = LD64(ab_items + 0x20ull);
        if (ab < 0x10000ull || ab >= 0x8000000000ull) continue;
        uint64_t arr = LD64(ab + 0x18ull);
        uint32_t arr_len = (arr >= 0x10000ull && arr < 0x8000000000ull) ? LD32(arr + 0x18ull) : 0;
        if (arr_len > 4u && (int32_t)LD32(arr + 0x30ull) == 601) {  // AbilityType.Hissatsu (Bushido)
            float cur_t = 0.0f;
            uint32_t raw_t = LD32(elem + 0x08ull);
            memcpy(&cur_t, &raw_t, sizeof(float));
            if (cur_t > 0.0f) {
                ST32(elem + 0x08ull, 0u);
            }
        }
    }
}

static void ff4_accelerate_player_chant(uint64_t atb_this) {
    if (!ff_pr_ptr_valid(atb_this)) return;
    const bool want_cast = prism_menu_ff4_instant_cast();
    const bool want_jump = prism_menu_ff4_fast_jump();
    if (!want_cast && !want_jump) return;
    uint64_t clist = LD64(atb_this + 0x40ull);  // List<BattleProgressATB.ChantingInfo>
    if (!ff_pr_ptr_valid(clist)) return;
    uint64_t items = LD64(clist + 0x10ull);
    int32_t cnt = (int32_t)LD32(clist + 0x18ull);
    if (!ff_pr_ptr_valid(items) || cnt <= 0 || cnt > 32) return;
    for (int32_t i = 0; i < cnt; i++) {
        uint64_t elem = items + 0x20ull + (uint64_t)i * 16ull;  // struct { actData@0x0, float time@0x8 }
        uint64_t act = LD64(elem + 0x00ull);
        if (!ff_pr_ptr_valid(act)) continue;
        uint64_t attacker = LD64(act + 0x10ull);  // BattleActData::<AttackUnitData>
        if (!ff_pr_ptr_valid(attacker) || !ff_is_player_unit(attacker)) continue;
        // Separate Kain's Jump air-time (AbilityType.JumpDown = 16) from normal spell/skill cast.
        int is_jump = 0;
        uint64_t ab_list = LD64(act + 0x48ull);  // BattleActData.abilityList
        if (ff_pr_ptr_valid(ab_list)) {
            uint64_t ab_items = LD64(ab_list + 0x10ull);
            int32_t ab_cnt = (int32_t)LD32(ab_list + 0x18ull);
            if (ff_pr_ptr_valid(ab_items) && ab_cnt > 0 && ab_cnt <= 16) {
                uint64_t ab = LD64(ab_items + 0x20ull);
                if (ff_pr_ptr_valid(ab)) {
                    uint64_t arr = LD64(ab + 0x18ull);
                    uint32_t arr_len = ff_pr_ptr_valid(arr) ? LD32(arr + 0x18ull) : 0;
                    if (arr_len > 4u && (int32_t)LD32(arr + 0x30ull) == 16) {  // AbilityType.JumpDown
                        is_jump = 1;
                    }
                }
            }
        }
        if (is_jump ? !want_jump : !want_cast) continue;
        float cur_t = 0.0f;
        uint32_t raw_t = LD32(elem + 0x08ull);
        memcpy(&cur_t, &raw_t, sizeof(float));
        if (cur_t > 0.0f) {
            ST32(elem + 0x08ull, 0u);
        }
    }
}

// FF6 Setzer Slots: Serial.FF6.Management.SlotInfomationData::GetHitAbility(first, second, third)
// Verified in main_562.c: 7-7-BAR (5, 5, 2) selects PlayerJokerDeathAbilityId (215, party wipe).
// Replaces 7-7-BAR with Airship (3, 3, 3) when enabled.
__attribute__((visibility("default")))
void f_7102f64160(Cpu *c) {
    GuestFn orig = ff_resolve_addr(0x7102f64160ull);
    if (!orig) return;
    if (ff_pr_is_game(FF_PR_GAME_FF6) && prism_menu_ff6_no_joker_death() &&
        (uint32_t)c->x[1] == 5u && (uint32_t)c->x[2] == 5u && (uint32_t)c->x[3] == 2u) {
        c->x[1] = 3u;  // SlotDesignPattern.Airship
        c->x[2] = 3u;
        c->x[3] = 3u;
    }
    orig(c);
}

// Battle SE cleanup (FF1-FF6):
// Turbo speeds up Unity/vsync and GetSystemTick while nn::audio runs at 1x real time.
// Long skill/boss-death SEs can therefore outlive the battle and stack across fights.
// Track SE serials started via AudioManager::PlaySe during battle and fade them out
// on battle exit (only when turbo was used during that battle).
#define FF_BATTLE_SE_MAX 64
static uint64_t g_audio_mgr_inst = 0;
static int g_battle_se_active = 0;
static int g_battle_se_stopped_for_battle = 0;
static int g_battle_se_used_turbo = 0;
static int32_t g_battle_se_serials[FF_BATTLE_SE_MAX];
static int g_battle_se_count = 0;
static int g_battle_se_write = 0;

static void ff_battle_se_mark_active(void) {
    if (g_battle_se_stopped_for_battle) return;
    if (!g_battle_se_active) {
        g_battle_se_active = 1;
        g_battle_se_used_turbo = 0;
        g_battle_se_count = 0;
        g_battle_se_write = 0;
    }
    if (prism_menu_turbo_factor() > 1) {
        g_battle_se_used_turbo = 1;
    }
}

static void ff_battle_se_record(uint64_t mgr, int32_t serial) {
    if (mgr >= 0x10000ull && (mgr & 7ull) == 0) {
        g_audio_mgr_inst = mgr;
    }
    if (!g_battle_se_active || serial <= 0) return;
    if (prism_menu_turbo_factor() > 1) {
        g_battle_se_used_turbo = 1;
    }
    for (int i = 0; i < g_battle_se_count; i++) {
        if (g_battle_se_serials[i] == serial) return;
    }
    g_battle_se_serials[g_battle_se_write] = serial;
    g_battle_se_write = (g_battle_se_write + 1) % FF_BATTLE_SE_MAX;
    if (g_battle_se_count < FF_BATTLE_SE_MAX) g_battle_se_count++;
}

static void ff_battle_se_stop_all(Cpu *c, int battle_exited) {
    const FfPrProfile *prof = ff_pr_active_profile();
    int should_stop = (g_battle_se_used_turbo && g_battle_se_count > 0 &&
                       prof && prof->audio_stop_se &&
                       g_audio_mgr_inst >= 0x10000ull && (g_audio_mgr_inst & 7ull) == 0);
    int32_t serials[FF_BATTLE_SE_MAX];
    int count = g_battle_se_count;
    uint64_t mgr = g_audio_mgr_inst;

    g_battle_se_active = 0;
    g_battle_se_used_turbo = 0;
    g_battle_se_count = 0;
    g_battle_se_write = 0;
    g_battle_se_stopped_for_battle = battle_exited ? 0 : 1;

    if (!should_stop || !c) return;
    uint64_t se_channel = LD64(mgr + 0x30);
    if (se_channel < 0x10000ull || (se_channel & 7ull) != 0) return;

    GuestFn stop_fn = ff_resolve_addr(prof->audio_stop_se);
    if (!stop_fn) return;

    if (count > FF_BATTLE_SE_MAX) count = FF_BATTLE_SE_MAX;
    for (int i = 0; i < count; i++) serials[i] = g_battle_se_serials[i];

    Cpu saved = *c;
    const float fade_out = 0.08f;
    for (int i = 0; i < count; i++) {
        if (serials[i] <= 0) continue;
        c->x[0] = mgr;
        c->x[1] = (uint32_t)serials[i];
        memset(&c->v[0], 0, 16);
        memcpy(&c->v[0], &fade_out, sizeof(fade_out));
        stop_fn(c);
    }
    *c = saved;
}

static void ff_start_win_result_hook(Cpu *c, uint64_t addr) {
    GuestFn orig = ff_resolve_addr(addr);
    if (!orig) return;
    const FfPrProfile *prof = ff_pr_active_profile();
    if (prof && prof->battle_start_win_result == addr) {
        ff_battle_se_stop_all(c, 0);
        __atomic_store_n(&g_bestiary_refresh_pending, 1, __ATOMIC_RELEASE);
        if (ff_pr_is_game(FF_PR_GAME_FF6)) {
            __atomic_store_n(&g_ff6_esper_check_pending, 1, __ATOMIC_RELEASE);
        } else if (ff_pr_is_game(FF_PR_GAME_FF5)) {
            __atomic_store_n(&g_ff5_job_check_pending, 1, __ATOMIC_RELEASE);
        } else if (ff_pr_is_game(FF_PR_GAME_FF1) || ff_pr_is_game(FF_PR_GAME_FF3)) {
            __atomic_store_n(&g_ff13_spell_restore_pending, 1, __ATOMIC_RELEASE);
        }
    }
    orig(c);
}

__attribute__((visibility("default"))) void f_7102c028f0(Cpu *c) { ff_start_win_result_hook(c, 0x7102c028f0ull); }  // FF1 BattleController::StartWinResult
__attribute__((visibility("default"))) void f_7102a48460(Cpu *c) { ff_start_win_result_hook(c, 0x7102a48460ull); }  // FF2 BattleController::StartWinResult
__attribute__((visibility("default"))) void f_7102b58240(Cpu *c) { ff_start_win_result_hook(c, 0x7102b58240ull); }  // FF3 BattleController::StartWinResult
__attribute__((visibility("default"))) void f_7102a21530(Cpu *c) { ff_start_win_result_hook(c, 0x7102a21530ull); }  // FF4 BattleController::StartWinResult
__attribute__((visibility("default"))) void f_7102ba6400(Cpu *c) { ff_start_win_result_hook(c, 0x7102ba6400ull); }  // FF5 BattleController::StartWinResult
__attribute__((visibility("default"))) void f_7102c316d0(Cpu *c) { ff_start_win_result_hook(c, 0x7102c316d0ull); }  // FF6 BattleController::StartWinResult

static void ff_audio_play_se_hook(Cpu *c, uint64_t addr) {
    GuestFn orig = ff_resolve_addr(addr);
    if (!orig) return;
    uint64_t mgr = c->x[0];
    orig(c);
    const FfPrProfile *prof = ff_pr_active_profile();
    if (prof && prof->audio_play_se == addr) {
        ff_battle_se_record(mgr, (int32_t)c->x[0]);
    }
}

__attribute__((visibility("default"))) void f_71029f50a0(Cpu *c) { ff_audio_play_se_hook(c, 0x71029f50a0ull); }  // FF1 AudioManager::PlaySe
__attribute__((visibility("default"))) void f_7102921060(Cpu *c) { ff_audio_play_se_hook(c, 0x7102921060ull); }  // FF2 AudioManager::PlaySe
__attribute__((visibility("default"))) void f_710298d100(Cpu *c) { ff_audio_play_se_hook(c, 0x710298d100ull); }  // FF3 AudioManager::PlaySe
__attribute__((visibility("default"))) void f_710293bdd0(Cpu *c) { ff_audio_play_se_hook(c, 0x710293bdd0ull); }  // FF4 AudioManager::PlaySe
__attribute__((visibility("default"))) void f_71029fcab0(Cpu *c) { ff_audio_play_se_hook(c, 0x71029fcab0ull); }  // FF5 AudioManager::PlaySe
__attribute__((visibility("default"))) void f_7102b20a30(Cpu *c) { ff_audio_play_se_hook(c, 0x7102b20a30ull); }  // FF6 AudioManager::PlaySe

typedef struct {
    uint64_t char_data;
    uint32_t attr_mask;
} Ff5MagicSwordEntry;

static Ff5MagicSwordEntry g_ff5_ms_entries[8];
static int g_ff5_ms_count = 0;

static uint32_t ff5_read_unit_magic_sword_attr_mask(uint64_t unit, const FfPrProfile *prof);

static uint32_t ff5_lookup_magic_sword_attr_mask(uint64_t char_data) {
    if (!char_data) return 0u;
    int n = g_ff5_ms_count;
    if (n > 8) n = 8;
    for (int i = 0; i < n; i++) {
        if (g_ff5_ms_entries[i].char_data == char_data) {
            return g_ff5_ms_entries[i].attr_mask;
        }
    }
    return 0u;
}

static void ff_atb_update_gauge_hook(Cpu *c, uint64_t addr) {
    GuestFn orig = ff_resolve_addr(addr);
    if (!orig) return;
    uint64_t atb_this = c->x[0];
    orig(c);

    if (!g_game_profile || ff_pr_active_profile()->atb_update_gauge != addr) return;
    if (ff_pr_is_game(FF_PR_GAME_FF5)) {
        ff5_run_live_refresh(c);
    }
    if (!atb_this) return;

    uint64_t dict = LD64(atb_this + ff_pr_active_profile()->atb_dict_off);
    if (!dict) {
        g_ff5_ms_count = 0;
        prism_enemy_atb_clear();
        return;
    }
    uint64_t entries = LD64(dict + 0x18);
    int32_t count = (int32_t)LD32(dict + 0x20);
    if (!entries || count <= 0 || count > 64) {
        g_ff5_ms_count = 0;
        prism_enemy_atb_clear();
        return;
    }

    // Detect party wipeout (Game Over / Continue screen) where the game may
    // keep BattleProgressATB alive or remove dead party members without
    // calling Clear() immediately.
    int party_alive = 0;
    uint64_t ff6_runic_unit = 0;
    const int is_ff6 = (g_game_profile && g_game_profile->id &&
                        ff_pr_is_game(FF_PR_GAME_FF6));
    if (is_ff6 && !g_ff6_esper_snap_battle) {
        g_ff6_esper_snap_battle = 1;
        ff6_check_esper_mastered(c, 0);
    }
    if (ff_pr_is_game(FF_PR_GAME_FF5) && !g_ff5_job_snap_battle) {
        g_ff5_job_snap_battle = 1;
        ff5_check_job_mastered(c, 0);
    }
    if (is_ff6 && prism_menu_ff6_instant_bushido()) {
        ff6_accelerate_bushido_chant(atb_this);
    }
    if (ff_pr_is_game(FF_PR_GAME_FF4) &&
        (prism_menu_ff4_instant_cast() || prism_menu_ff4_fast_jump())) {
        ff4_accelerate_player_chant(atb_this);
    }
    const int check_ff6_runic = (is_ff6 && prism_menu_ff6_runic_indicator());
    const int is_ff5 = ff_pr_is_game(FF_PR_GAME_FF5);
    const FfPrProfile *prof = ff_pr_active_profile();
    int ff5_ms_n = 0;
    for (int32_t i = 0; i < count; i++) {
        uint64_t ent = entries + 0x20 + (uint64_t)i * 24;
        if ((int32_t)LD32(ent + 0x00) < 0) continue;
        uint64_t unit = LD64(ent + 0x08);
        if (!unit || !ff_is_player_unit(unit)) continue;
        if (is_ff5 && ff5_ms_n < 8) {
            // BattlePlayerData.<ownedCharacterData> @ +0x68
            // Read before BaseMaxHp check (FF5 PlayerCharacterParameter derives MaxHP from job/level).
            uint64_t ocd = LD64(unit + 0x68ull);
            if (ff_pr_ptr_valid(ocd)) {
                g_ff5_ms_entries[ff5_ms_n].char_data = ocd;
                g_ff5_ms_entries[ff5_ms_n].attr_mask = ff5_read_unit_magic_sword_attr_mask(unit, prof);
                ff5_ms_n++;
            }
        }
        uint64_t info = LD64(unit + prof->unit_info_off);
        uint64_t param = info ? LD64(info + 0x10) : 0;
        if (!param) continue;
        int32_t cur_hp = (int32_t)LD32(param + 0x14);
        int32_t max_hp = (int32_t)LD32(param + 0x1c);
        if (max_hp <= 0) continue;
        if (cur_hp > 0) {
            party_alive++;
            if (check_ff6_runic && !ff6_runic_unit && ff6_param_has_runic(c, param)) {
                ff6_runic_unit = unit;
            }
        }
    }
    if (is_ff5) {
        g_ff5_ms_count = ff5_ms_n;
    }
    if (is_ff6 && !ff6_runic_unit) {
        prism_menu_set_ff6_runic_state(false, -1.0f, -1.0f);
    }
    if (party_alive > 0) {
        g_saw_party_alive = 1;
    } else if (g_saw_party_alive) {
        prism_set_in_battle(false);
        prism_enemy_atb_clear();
        return;
    }

    prism_set_in_battle(true);
    ff_battle_se_mark_active();
    if (!prism_menu_enemy_atb() && !prism_menu_enemy_hp() &&
        !prism_menu_enemy_weak() && !prism_menu_enemy_loot() &&
        !prism_menu_enemy_blue() && !prism_menu_enemy_rage() &&
        !prism_menu_debug_overlay()) return;

    GuestFn cam_get_all = ff_resolve_addr(ff_pr_active_profile()->cam_get_main);
    GuestFn cam_w2s     = ff_resolve_addr(ff_pr_active_profile()->cam_world_to_screen);
    GuestFn obj_name    = ff_resolve_addr(ff_pr_active_profile()->obj_get_name);
    GuestFn cam_pw      = ff_resolve_addr(ff_pr_active_profile()->cam_get_pixel_w);
    GuestFn cam_ph      = ff_resolve_addr(ff_pr_active_profile()->cam_get_pixel_h);
    GuestFn comp_get_tr = ff_resolve_addr(ff_pr_active_profile()->comp_get_transform);
    GuestFn tr_get_pos  = ff_resolve_addr(ff_pr_active_profile()->trans_get_position);
    GuestFn is_chant    = ff_resolve_addr(ff_pr_active_profile()->atb_is_chanting);
    if (!cam_get_all || !cam_w2s || !obj_name || !cam_pw || !cam_ph || !comp_get_tr || !tr_get_pos) {
        return;
    }

    Cpu saved = *c;
    // Find "CameraBattle" among active cameras (it renders to a 384x216 pixel-art RT).
    c->x[0] = 0; c->x[1] = 0; c->pc = ff_pr_active_profile()->cam_get_main;
    cam_get_all(c);
    uint64_t cam_arr = c->x[0];
    int32_t cam_len = cam_arr ? (int32_t)LD32(cam_arr + 0x18) : 0;
    uint64_t battle_cam = 0;
    for (int32_t ci = 0; ci < cam_len; ci++) {
        uint64_t cam = LD64(cam_arr + 0x20 + (uint64_t)ci * 8);
        if (!cam) continue;
        c->x[0] = cam; c->x[1] = 0; c->pc = ff_pr_active_profile()->obj_get_name;
        obj_name(c);
        uint64_t str = c->x[0];
        if (!str) continue;
        int32_t sl = (int32_t)LD32(str + 0x10);
        if (sl == 12) {  // "CameraBattle"
            static const char kBattleCam[] = "CameraBattle";
            int match = 1;
            for (int k = 0; k < 12; k++) {
                if (LD16(str + 0x14 + (uint64_t)k * 2) != (uint16_t)kBattleCam[k]) {
                    match = 0;
                    break;
                }
            }
            if (match) {
                battle_cam = cam;
                break;
            }
        }
    }
    if (!battle_cam) {
        *c = saved;
        prism_enemy_atb_clear();
        return;
    }

    // Divide WorldToScreenPoint by CameraBattle's own pixel dimensions (e.g. 384x216).
    c->x[0] = battle_cam; c->x[1] = 0; c->pc = ff_pr_active_profile()->cam_get_pixel_w;
    cam_pw(c);
    float cam_w = (float)(int32_t)c->x[0];

    c->x[0] = battle_cam; c->x[1] = 0; c->pc = ff_pr_active_profile()->cam_get_pixel_h;
    cam_ph(c);
    float cam_h = (float)(int32_t)c->x[0];

    if (cam_w < 1.0f || cam_h < 1.0f) {
        *c = saved;
        return;
    }

    if (is_ff6 && ff6_runic_unit) {
        float rx = -1.0f, ry = -1.0f;
        uint64_t rinfo = LD64(ff6_runic_unit + ff_pr_active_profile()->unit_info_off);
        uint64_t rent = rinfo ? LD64(rinfo + ff_pr_active_profile()->info_entity_off) : 0;
        if (rent) {
            c->x[0] = rent; c->x[1] = 0; c->pc = ff_pr_active_profile()->comp_get_transform;
            comp_get_tr(c);
            uint64_t rtr = c->x[0];
            if (rtr) {
                c->x[0] = rtr; c->x[1] = 0; c->pc = ff_pr_active_profile()->trans_get_position;
                tr_get_pos(c);
                float rwx = 0.0f, rwy = 0.0f, rwz = 0.0f;
                memcpy(&rwx, &c->v[0], 4);
                memcpy(&rwy, &c->v[1], 4);
                memcpy(&rwz, &c->v[2], 4);
                c->x[0] = battle_cam;
                memset(&c->v[0], 0, 16); memcpy(&c->v[0], &rwx, 4);
                memset(&c->v[1], 0, 16); memcpy(&c->v[1], &rwy, 4);
                memset(&c->v[2], 0, 16); memcpy(&c->v[2], &rwz, 4);
                c->x[1] = 0; c->pc = ff_pr_active_profile()->cam_world_to_screen;
                cam_w2s(c);
                float rsx = 0.0f, rsy = 0.0f;
                memcpy(&rsx, &c->v[0], 4);
                memcpy(&rsy, &c->v[1], 4);
                rx = rsx / cam_w;
                ry = 1.0f - (rsy / cam_h);
            }
        }
        prism_menu_set_ff6_runic_state(true, rx, ry);
    }

    PrismEnemyAtbEntry out[PRISM_MAX_ENEMY_ATB];
    int out_n = 0;
    uint32_t learned_blue_mask = prism_menu_enemy_blue() ? ff_get_learned_blue_mask() : 0;
    uint64_t learned_rage_mask[4] = {0, 0, 0, 0};
    const int want_rage = (g_game_profile && g_game_profile->id &&
                           ff_pr_is_game(FF_PR_GAME_FF6) &&
                           prism_menu_enemy_rage());
    if (want_rage) {
        ff6_collect_learned_rages(learned_rage_mask);
    }
    for (int32_t i = 0; i < count && out_n < PRISM_MAX_ENEMY_ATB; i++) {
        uint64_t ent = entries + 0x20 + (uint64_t)i * 24;
        if ((int32_t)LD32(ent + 0x00) < 0) continue;
        uint64_t unit = LD64(ent + 0x08);
        if (!unit || !ff_is_enemy_unit(unit) || ff_is_unit_removed(unit)) continue;
        if (g_game_profile && g_game_profile->id &&
            ff_pr_is_game(FF_PR_GAME_FF6) &&
            g_ff6_gau_returning_enemy && !g_ff6_gau_return_boosted &&
            g_ff6_last_in_veldt &&
            prism_menu_ff6_veldt_instant_return()) {
            const float full_gauge = 100.0f;
            uint32_t raw_full = 0;
            memcpy(&raw_full, &full_gauge, sizeof(float));
            ST32(ent + 0x10, raw_full);
            g_ff6_gau_return_boosted = 1;
            int32_t g_mid = ff_get_enemy_monster_id(c, unit);
            LOG("[ff6-rage] Gau return enemy ATB boosted to 100 (mid=%d)\n", g_mid);
        }
        float gauge = 0.0f;
        uint32_t raw_g = LD32(ent + 0x10);
        memcpy(&gauge, &raw_g, sizeof(float));

        uint64_t info = LD64(unit + ff_pr_active_profile()->unit_info_off);
        uint64_t param = info ? LD64(info + 0x10) : 0;
        int32_t cur_hp = param ? (int32_t)LD32(param + 0x14) : 0;
        int32_t max_hp = param ? (int32_t)LD32(param + 0x1c) : 0;
        if (param && cur_hp <= 0) continue;  // skip dead enemies
        uint64_t entity = info ? LD64(info + ff_pr_active_profile()->info_entity_off) : 0;
        if (!entity || ff_is_enemy_escaped(entity)) continue;

        c->x[0] = entity; c->x[1] = 0; c->pc = ff_pr_active_profile()->comp_get_transform;
        comp_get_tr(c);
        uint64_t tr = c->x[0];
        if (!tr) continue;

        c->x[0] = tr; c->x[1] = 0; c->pc = ff_pr_active_profile()->trans_get_position;
        tr_get_pos(c);
        float wx = 0.0f, wy = 0.0f, wz = 0.0f;
        memcpy(&wx, &c->v[0], 4);
        memcpy(&wy, &c->v[1], 4);
        memcpy(&wz, &c->v[2], 4);

        c->x[0] = battle_cam;
        memset(&c->v[0], 0, 16); memcpy(&c->v[0], &wx, 4);
        memset(&c->v[1], 0, 16); memcpy(&c->v[1], &wy, 4);
        memset(&c->v[2], 0, 16); memcpy(&c->v[2], &wz, 4);
        c->x[1] = 0; c->pc = ff_pr_active_profile()->cam_world_to_screen;
        cam_w2s(c);
        float sx = 0.0f, sy = 0.0f;
        memcpy(&sx, &c->v[0], 4);
        memcpy(&sy, &c->v[1], 4);

        uint8_t chanting = 0;
        if (is_chant) {
            c->x[0] = atb_this; c->x[1] = unit; c->x[2] = 0;
            c->pc = ff_pr_active_profile()->atb_is_chanting;
            is_chant(c);
            chanting = (uint8_t)(c->x[0] & 1);
        }

        uint8_t scanned = 1;
        int32_t enemy_mid = 0;
        if (prism_menu_require_libra() || prism_menu_enemy_blue() || want_rage ||
            (g_ff6_gau_is_away && prism_menu_ff6_veldt_learn_all())) {
            enemy_mid = ff_get_enemy_monster_id(c, unit);
            if (enemy_mid > 0) {
                ff6_record_veldt_seen_mid(enemy_mid);
            }
        }
        if (prism_menu_require_libra()) {
            ff_bestiary_sync_once(c);
            scanned = (uint8_t)(enemy_mid > 0 && ff_scanned_contains(enemy_mid));
        }

        float ratio = gauge / 100.0f;
        if (ratio < 0.0f) ratio = 0.0f;
        if (ratio > 1.0f) ratio = 1.0f;

        uint32_t weak_mask = 0;
        uint32_t resist_mask = 0;
        uint32_t immune_mask = 0;
        uint32_t absorb_mask = 0;
        uint64_t cond_resist_mask = 0;
        if (prism_menu_enemy_weak() && scanned && param && ff_pr_active_profile()->weak_vtable_off) {
            uint64_t vt = LD64(param);
            uint64_t fn_ptr = vt ? LD64(vt + ff_pr_active_profile()->weak_vtable_off) : 0;
            uint64_t mi_ptr = vt ? LD64(vt + ff_pr_active_profile()->weak_vtable_off + 8) : 0;
            if (fn_ptr >= 0x10000ull) {
                GuestFn fn = ff_resolve_addr(fn_ptr);
                if (!fn) fn = dispatch_lookup(fn_ptr);
                if (!fn) continue;
                Cpu sv2 = *c;
                c->x[0] = param; c->x[1] = mi_ptr; c->pc = fn_ptr;
                fn(c);
                uint64_t rlist = c->x[0];
                *c = sv2;
                if (rlist >= 0x10000ull) {
                    // ConfirmedResistanceAttributeList returns Dictionary<AttributeType, ResistanceAttributeType>.
                    uint64_t ritems = LD64(rlist + 0x18);
                    int32_t rcnt = (int32_t)LD32(rlist + 0x20);
                    if (ritems >= 0x10000ull && rcnt > 0 && rcnt < 64) {
                        for (int32_t ri = 0; ri < rcnt; ri++) {
                            uint64_t ent = ritems + 0x20 + (uint64_t)ri * 16;
                            if ((int32_t)LD32(ent + 0x00) < 0) continue;
                            int32_t attr_id = (int32_t)LD32(ent + 0x08);
                            int32_t type_id = (int32_t)LD32(ent + 0x0c);
                            if (attr_id >= 1 && attr_id < 24) {
                                uint32_t bit = 1u << (uint32_t)attr_id;
                                if (type_id == 1 || type_id == 7 || type_id == 9 || type_id == 401) {
                                    weak_mask |= bit;
                                } else if (type_id == 2 || type_id == 402) {
                                    resist_mask |= bit;
                                } else if (type_id == 3) {
                                    immune_mask |= bit;
                                } else if (type_id == 4) {
                                    absorb_mask |= bit;
                                }
                            }
                        }
                    }
                }
            }
        }
        if (prism_menu_enemy_weak() && scanned && param && ff_pr_active_profile()->weak_vtable_off) {
            uint64_t vt = LD64(param);
            uint64_t rcvoff = ff_pr_active_profile()->weak_vtable_off + 0x10u;
            uint64_t fn_ptr = vt ? LD64(vt + rcvoff) : 0;
            uint64_t mi_ptr = vt ? LD64(vt + rcvoff + 8) : 0;
            if (fn_ptr >= 0x10000ull) {
                GuestFn fn = ff_resolve_addr(fn_ptr);
                if (!fn) fn = dispatch_lookup(fn_ptr);
                if (fn) {
                    Cpu sv2 = *c;
                    c->x[0] = param; c->x[1] = mi_ptr; c->pc = fn_ptr;
                    fn(c);
                    uint64_t rdict = c->x[0];
                    *c = sv2;
                    if (rdict >= 0x10000ull) {
                        uint64_t ritems = LD64(rdict + 0x18);
                        int32_t rcnt = (int32_t)LD32(rdict + 0x20);
                        if (ritems >= 0x10000ull && rcnt > 0 && rcnt < 128) {
                            for (int32_t ri = 0; ri < rcnt; ri++) {
                                uint64_t ent = ritems + 0x20 + (uint64_t)ri * 16;
                                if ((int32_t)LD32(ent + 0x00) < 0) continue;
                                int32_t cond_id = (int32_t)LD32(ent + 0x08);
                                int32_t rtype = (int32_t)LD32(ent + 0x0c);
                                if (rtype != 0 && cond_id >= 1 && cond_id < 64) {
                                    cond_resist_mask |= (1ull << (uint32_t)cond_id);
                                }
                            }
                        }
                    }
                }
            }
        }
        if (prism_menu_enemy_weak() && scanned && param &&
            ff_pr_active_profile()->param_undead_off &&
            LD8(param + ff_pr_active_profile()->param_undead_off)) {
            weak_mask |= (1u << 24);  // undead -> weak to Cure/Recovery
        }

        out[out_n].ratio = ratio;
        out[out_n].screen_x = sx / cam_w;
        out[out_n].screen_y = 1.0f - (sy / cam_h);
        out[out_n].screen_top_y = ff_get_enemy_screen_top_y(c, entity, battle_cam, cam_w2s, cam_h,
                                                            out[out_n].screen_y);
        out[out_n].hp = cur_hp;
        out[out_n].max_hp = max_hp;
        out[out_n].monster_id = ff_get_enemy_monster_id(c, unit);
        out[out_n].weak_mask = weak_mask;
        out[out_n].resist_mask = resist_mask;
        out[out_n].immune_mask = immune_mask;
        out[out_n].absorb_mask = absorb_mask;
        out[out_n].cond_resist_mask = cond_resist_mask;
        out[out_n].status_count = 0;
        memset(out[out_n].status_icons, 0, sizeof(out[out_n].status_icons));
        if (prism_menu_enemy_status() && param) {
            out[out_n].status_count = ff_read_enemy_statuses(
                c, param, out[out_n].status_icons, PRISM_MAX_ENEMY_STATUS);
        }
        out[out_n].steal_id[0] = 0;
        out[out_n].steal_id[1] = 0;
        out[out_n].steal_text[0] = '\0';
        out[out_n].stolen = (uint8_t)(ff_check_unit_stolen(c, unit, out[out_n].monster_id) ? 1 : 0);
        out[out_n].drop_count = 0;
        out[out_n].drop_rate = 0;
        for (int di = 0; di < 4; di++) out[out_n].drop_text[di][0] = '\0';
        if (prism_menu_enemy_loot() && scanned && ff_pr_active_profile()->enemy_master_off) {
            uint64_t master = LD64(unit + ff_pr_active_profile()->enemy_master_off);
            uint64_t arr = (master >= 0x10000ull) ? LD64(master + 0x18) : 0;
            uint32_t arr_len = (arr >= 0x10000ull) ? LD32(arr + 0x18) : 0;
            if (arr_len > 0x3b) {
                int32_t s1 = (int32_t)LD32(arr + 0x100);
                int32_t s2 = (int32_t)LD32(arr + 0x104);
                out[out_n].steal_id[0] = s1;
                out[out_n].steal_id[1] = s2;
                char n1[40] = {0}, n2[40] = {0};
                int ok1 = (s1 > 0) ? ff_resolve_content_name(c, s1, n1, sizeof(n1)) : 0;
                int ok2 = (s2 > 0 && s2 != s1) ? ff_resolve_content_name(c, s2, n2, sizeof(n2)) : 0;
                if (ok1 && ok2) {
                    snprintf(out[out_n].steal_text, sizeof(out[out_n].steal_text), "%s / %s", n1, n2);
                } else if (ok1) {
                    snprintf(out[out_n].steal_text, sizeof(out[out_n].steal_text), "%s", n1);
                } else if (ok2) {
                    snprintf(out[out_n].steal_text, sizeof(out[out_n].steal_text), "%s", n2);
                }
                int32_t drop_rate = 0;
                if (ff_pr_active_profile()->monster_get_drop_rate) {
                    GuestFn get_dr = ff_resolve_addr(ff_pr_active_profile()->monster_get_drop_rate);
                    if (get_dr) {
                        Cpu sv_dr = *c;
                        c->x[0] = master;
                        c->x[1] = 0;
                        c->pc = ff_pr_active_profile()->monster_get_drop_rate;
                        get_dr(c);
                        drop_rate = (int32_t)c->x[0];
                        *c = sv_dr;
                    }
                }
                ff_ensure_drop_weights(c);
                int base_rate = (prism_menu_drop_100() && drop_rate > 0) ? 100 : drop_rate;
                if (base_rate < 0) base_rate = 0;
                if (base_rate > 100) base_rate = 100;
                out[out_n].drop_rate = (uint8_t)base_rate;
                // Collect up to 4 distinct drop items across all 8 slots, summing their exact global slot weights.
                int32_t d_ids[4] = {0, 0, 0, 0};
                int32_t d_ws[4] = {0, 0, 0, 0};
                int d_num = 0;
                int32_t nonempty_w_total = 0;
                for (int di = 0; di < 8; di++) {
                    int32_t did = (int32_t)LD32(arr + 0xc0 + (uint64_t)di * 8);
                    int32_t w = (g_drop_w_total > 0) ? g_drop_w[di] : 0;
                    if (did <= 0) continue;
                    nonempty_w_total += w;
                    int found = -1;
                    for (int k = 0; k < d_num; k++) {
                        if (d_ids[k] == did) { found = k; break; }
                    }
                    if (found >= 0) {
                        d_ws[found] += w;
                    } else if (d_num < 4) {
                        d_ids[d_num] = did;
                        d_ws[d_num] = w;
                        d_num++;
                    }
                }
                int denom = (prism_menu_drop_100() && nonempty_w_total > 0) ? nonempty_w_total : g_drop_w_total;
                int out_d = 0;
                for (int k = 0; k < d_num && out_d < 4; k++) {
                    char d_name[40] = {0};
                    if (!ff_resolve_content_name(c, d_ids[k], d_name, sizeof(d_name))) continue;
                    if (denom > 0 && base_rate > 0 && d_ws[k] > 0) {
                        double pct = (double)base_rate * (double)d_ws[k] / (double)denom;
                        if (pct < 1.0) {
                            snprintf(out[out_n].drop_text[out_d], sizeof(out[out_n].drop_text[0]),
                                     "%s (<1%%)", d_name);
                        } else {
                            snprintf(out[out_n].drop_text[out_d], sizeof(out[out_n].drop_text[0]),
                                     "%s (%.0f%%)", d_name, pct);
                        }
                    } else {
                        snprintf(out[out_n].drop_text[out_d], sizeof(out[out_n].drop_text[0]),
                                 "%s", d_name);
                    }
                    out_d++;
                }
                out[out_n].drop_count = (uint8_t)out_d;
            }
        }
        out[out_n].ready = (gauge >= 100.0f) ? 1 : 0;
        out[out_n].chanting = chanting;
        out[out_n].scanned = scanned;
        out[out_n].has_blue_magic = (prism_menu_enemy_blue() && enemy_mid > 0)
                                        ? ff_has_blue_magic(enemy_mid, learned_blue_mask) : 0;
        out[out_n].has_rage = (want_rage && g_ff6_last_in_veldt && enemy_mid > 0)
                                  ? ff6_has_rage(enemy_mid, learned_rage_mask) : 0;
        out[out_n].in_bestiary = (out[out_n].monster_id > 0)
                                     ? (uint8_t)ff_is_monster_in_bestiary(c, out[out_n].monster_id) : 0;
        out_n++;
    }

    *c = saved;
    prism_enemy_atb_set_snapshot(out, out_n);
}

static void ff_atb_clear_hook(Cpu *c, uint64_t addr) {
    GuestFn orig = ff_resolve_addr(addr);
    if (!orig) return;
    if (g_game_profile && ff_pr_active_profile()->atb_clear == addr) {
        g_saw_party_alive = 0;
        g_ff6_gau_leap_battle = 0;
        g_ff6_gau_return_boosted = 0;
        g_ff6_runic_absorbed_pending = 0;
        prism_menu_set_ff6_runic_active(false);
        ff_scanned_clear();
        ff_battle_se_stop_all(c, 1);
        __atomic_store_n(&g_bestiary_refresh_pending, 1, __ATOMIC_RELEASE);
        if (ff_pr_is_game(FF_PR_GAME_FF6)) {
            g_ff6_esper_snap_battle = 0;
            __atomic_store_n(&g_ff6_esper_check_pending, 1, __ATOMIC_RELEASE);
        } else if (ff_pr_is_game(FF_PR_GAME_FF5)) {
            g_ff5_job_snap_battle = 0;
            g_ff5_ms_count = 0;
            __atomic_store_n(&g_ff5_job_check_pending, 1, __ATOMIC_RELEASE);
        }
        prism_set_in_battle(false);
        prism_enemy_atb_clear();
    }
    orig(c);
}

// FF4 BattleProgressATB
__attribute__((visibility("default"))) void f_7102be28a0(Cpu *c) { ff_atb_update_gauge_hook(c, 0x7102be28a0ull); }
__attribute__((visibility("default"))) void f_7102be60e0(Cpu *c) { ff_atb_clear_hook(c, 0x7102be60e0ull); }

// FF5 BattleProgressATB
__attribute__((visibility("default"))) void f_71030f86d0(Cpu *c) { ff_atb_update_gauge_hook(c, 0x71030f86d0ull); }
__attribute__((visibility("default"))) void f_71030fd2f0(Cpu *c) { ff_atb_clear_hook(c, 0x71030fd2f0ull); }

// FF6 BattleProgressATBFF6
__attribute__((visibility("default"))) void f_710332d410(Cpu *c) { ff_atb_update_gauge_hook(c, 0x710332d410ull); }
__attribute__((visibility("default"))) void f_710332af30(Cpu *c) { ff_atb_clear_hook(c, 0x710332af30ull); }

// Turn-based battle state & Enemy HP hooks (FF1 - FF3; BattleProgressTurn + BattleStatusControlInfo)
static uint64_t g_turn_status_info = 0;

static void ff_turn_status_ctor_hook(Cpu *c, uint64_t addr) {
    GuestFn orig = ff_resolve_addr(addr);
    if (!orig) return;
    uint64_t self = c->x[0];
    orig(c);
    if (g_game_profile && ff_pr_active_profile()->turn_status_ctor == addr && self) {
        g_turn_status_info = self;
    }
}

static void ff_turn_status_clear_hook(Cpu *c, uint64_t addr) {
    GuestFn orig = ff_resolve_addr(addr);
    if (!orig) return;
    if (g_game_profile && ff_pr_active_profile()->turn_status_clear == addr) {
        // Keep g_turn_status_info: FF1-FF3 reuse the instance across battles without re-running .ctor().
        prism_enemy_atb_clear();
    }
    orig(c);
}

static void ff_turn_update_hp_snapshot(Cpu *c) {
    if (!g_turn_status_info || (!prism_menu_enemy_hp() && !prism_menu_enemy_weak() && !prism_menu_enemy_loot() && !prism_menu_debug_overlay())) return;
    uint64_t list = LD64(g_turn_status_info + 0x18);  // List<BattleEnemyData>
    if (!list) {
        prism_enemy_atb_clear();
        return;
    }
    uint64_t items = LD64(list + 0x10);
    int32_t count = (int32_t)LD32(list + 0x18);
    if (!items || count <= 0 || count > 64) {
        prism_enemy_atb_clear();
        return;
    }

    GuestFn cam_get_all = ff_resolve_addr(ff_pr_active_profile()->cam_get_main);
    GuestFn cam_w2s     = ff_resolve_addr(ff_pr_active_profile()->cam_world_to_screen);
    GuestFn obj_name    = ff_resolve_addr(ff_pr_active_profile()->obj_get_name);
    GuestFn cam_pw      = ff_resolve_addr(ff_pr_active_profile()->cam_get_pixel_w);
    GuestFn cam_ph      = ff_resolve_addr(ff_pr_active_profile()->cam_get_pixel_h);
    GuestFn comp_get_tr = ff_resolve_addr(ff_pr_active_profile()->comp_get_transform);
    GuestFn tr_get_pos  = ff_resolve_addr(ff_pr_active_profile()->trans_get_position);
    if (!cam_get_all || !cam_w2s || !obj_name || !cam_pw || !cam_ph || !comp_get_tr || !tr_get_pos) {
        return;
    }

    Cpu saved = *c;
    c->x[0] = 0; c->x[1] = 0; c->pc = ff_pr_active_profile()->cam_get_main;
    cam_get_all(c);
    uint64_t cam_arr = c->x[0];
    int32_t cam_len = cam_arr ? (int32_t)LD32(cam_arr + 0x18) : 0;
    uint64_t battle_cam = 0;
    for (int32_t ci = 0; ci < cam_len; ci++) {
        uint64_t cam = LD64(cam_arr + 0x20 + (uint64_t)ci * 8);
        if (!cam) continue;
        c->x[0] = cam; c->x[1] = 0; c->pc = ff_pr_active_profile()->obj_get_name;
        obj_name(c);
        uint64_t str = c->x[0];
        if (!str || (int32_t)LD32(str + 0x10) != 12) continue;
        static const char kBattleCam[] = "CameraBattle";
        int match = 1;
        for (int k = 0; k < 12; k++) {
            if (LD16(str + 0x14 + (uint64_t)k * 2) != (uint16_t)kBattleCam[k]) {
                match = 0;
                break;
            }
        }
        if (match) {
            battle_cam = cam;
            break;
        }
    }
    if (!battle_cam) {
        *c = saved;
        prism_enemy_atb_clear();
        return;
    }

    c->x[0] = battle_cam; c->x[1] = 0; c->pc = ff_pr_active_profile()->cam_get_pixel_w;
    cam_pw(c);
    float cam_w = (float)(int32_t)c->x[0];
    c->x[0] = battle_cam; c->x[1] = 0; c->pc = ff_pr_active_profile()->cam_get_pixel_h;
    cam_ph(c);
    float cam_h = (float)(int32_t)c->x[0];
    if (cam_w < 1.0f || cam_h < 1.0f) {
        *c = saved;
        return;
    }

    PrismEnemyAtbEntry out[PRISM_MAX_ENEMY_ATB];
    int out_n = 0;
    uint32_t learned_blue_mask = prism_menu_enemy_blue() ? ff_get_learned_blue_mask() : 0;
    for (int32_t i = 0; i < count && out_n < PRISM_MAX_ENEMY_ATB; i++) {
        uint64_t unit = LD64(items + 0x20 + (uint64_t)i * 8);
        if (!unit || ff_is_unit_removed(unit)) continue;
        uint64_t info = LD64(unit + ff_pr_active_profile()->unit_info_off);
        uint64_t param = info ? LD64(info + 0x10) : 0;
        int32_t cur_hp = param ? (int32_t)LD32(param + 0x14) : 0;
        int32_t max_hp = param ? (int32_t)LD32(param + 0x1c) : 0;
        if (!param || cur_hp <= 0 || max_hp <= 0) continue;
        uint64_t entity = info ? LD64(info + ff_pr_active_profile()->info_entity_off) : 0;
        if (!entity || ff_is_enemy_escaped(entity)) continue;

        c->x[0] = entity; c->x[1] = 0; c->pc = ff_pr_active_profile()->comp_get_transform;
        comp_get_tr(c);
        uint64_t tr = c->x[0];
        if (!tr) continue;

        c->x[0] = tr; c->x[1] = 0; c->pc = ff_pr_active_profile()->trans_get_position;
        tr_get_pos(c);
        float wx = 0.0f, wy = 0.0f, wz = 0.0f;
        memcpy(&wx, &c->v[0], 4);
        memcpy(&wy, &c->v[1], 4);
        memcpy(&wz, &c->v[2], 4);

        c->x[0] = battle_cam;
        memset(&c->v[0], 0, 16); memcpy(&c->v[0], &wx, 4);
        memset(&c->v[1], 0, 16); memcpy(&c->v[1], &wy, 4);
        memset(&c->v[2], 0, 16); memcpy(&c->v[2], &wz, 4);
        c->x[1] = 0; c->pc = ff_pr_active_profile()->cam_world_to_screen;
        cam_w2s(c);
        float sx = 0.0f, sy = 0.0f;
        memcpy(&sx, &c->v[0], 4);
        memcpy(&sy, &c->v[1], 4);

        uint8_t scanned = 1;
        if (prism_menu_require_libra() && ff_pr_active_profile()->scan_add_hp_msg != 0) {
            ff_bestiary_sync_once(c);
            int32_t mid = ff_get_enemy_monster_id(c, unit);
            scanned = (uint8_t)(mid > 0 && ff_scanned_contains(mid));
        }

        uint32_t weak_mask = 0;
        uint32_t resist_mask = 0;
        uint32_t immune_mask = 0;
        uint32_t absorb_mask = 0;
        uint64_t cond_resist_mask = 0;
        if (prism_menu_enemy_weak() && scanned && param && ff_pr_active_profile()->weak_vtable_off) {
            uint64_t vt = LD64(param);
            uint64_t fn_ptr = vt ? LD64(vt + ff_pr_active_profile()->weak_vtable_off) : 0;
            uint64_t mi_ptr = vt ? LD64(vt + ff_pr_active_profile()->weak_vtable_off + 8) : 0;
            if (fn_ptr >= 0x10000ull) {
                GuestFn fn = ff_resolve_addr(fn_ptr);
                if (!fn) fn = dispatch_lookup(fn_ptr);
                if (fn) {
                    Cpu sv2 = *c;
                    c->x[0] = param; c->x[1] = mi_ptr; c->pc = fn_ptr;
                    fn(c);
                    uint64_t rlist = c->x[0];
                    *c = sv2;
                    if (rlist >= 0x10000ull) {
                        uint64_t ritems = LD64(rlist + 0x18);
                        int32_t rcnt = (int32_t)LD32(rlist + 0x20);
                        if (ritems >= 0x10000ull && rcnt > 0 && rcnt < 64) {
                            for (int32_t ri = 0; ri < rcnt; ri++) {
                                uint64_t ent = ritems + 0x20 + (uint64_t)ri * 16;
                                if ((int32_t)LD32(ent + 0x00) < 0) continue;
                                int32_t attr_id = (int32_t)LD32(ent + 0x08);
                                int32_t type_id = (int32_t)LD32(ent + 0x0c);
                                if (attr_id >= 1 && attr_id < 24) {
                                    uint32_t bit = 1u << (uint32_t)attr_id;
                                    if (type_id == 1 || type_id == 7 || type_id == 9 || type_id == 401) {
                                        weak_mask |= bit;
                                    } else if (type_id == 2 || type_id == 402) {
                                        resist_mask |= bit;
                                    } else if (type_id == 3) {
                                        immune_mask |= bit;
                                    } else if (type_id == 4) {
                                        absorb_mask |= bit;
                                    }
                                }
                            }
                        }
                    }
                }
            }
            if (vt) {
                uint64_t rcvoff = ff_pr_active_profile()->weak_vtable_off + 0x10u;
                uint64_t cfn_ptr = LD64(vt + rcvoff);
                uint64_t cmi_ptr = LD64(vt + rcvoff + 8);
                if (cfn_ptr >= 0x10000ull) {
                    GuestFn cfn = ff_resolve_addr(cfn_ptr);
                    if (!cfn) cfn = dispatch_lookup(cfn_ptr);
                    if (cfn) {
                        Cpu sv2 = *c;
                        c->x[0] = param; c->x[1] = cmi_ptr; c->pc = cfn_ptr;
                        cfn(c);
                        uint64_t rdict = c->x[0];
                        *c = sv2;
                        if (rdict >= 0x10000ull) {
                            uint64_t ritems = LD64(rdict + 0x18);
                            int32_t rcnt = (int32_t)LD32(rdict + 0x20);
                            if (ritems >= 0x10000ull && rcnt > 0 && rcnt < 128) {
                                for (int32_t ri = 0; ri < rcnt; ri++) {
                                    uint64_t ent = ritems + 0x20 + (uint64_t)ri * 16;
                                    if ((int32_t)LD32(ent + 0x00) < 0) continue;
                                    int32_t cond_id = (int32_t)LD32(ent + 0x08);
                                    int32_t rtype = (int32_t)LD32(ent + 0x0c);
                                    if (rtype != 0 && cond_id >= 1 && cond_id < 64) {
                                        cond_resist_mask |= (1ull << (uint32_t)cond_id);
                                    }
                                }
                            }
                        }
                    }
                }
            }
            if (ff_pr_active_profile()->param_undead_off &&
                LD8(param + ff_pr_active_profile()->param_undead_off)) {
                weak_mask |= (1u << 24);  // undead -> weak to Cure/Recovery
            }
        }

        out[out_n].ratio = 0.0f;
        out[out_n].screen_x = sx / cam_w;
        out[out_n].screen_y = 1.0f - (sy / cam_h);
        out[out_n].screen_top_y = ff_get_enemy_screen_top_y(c, entity, battle_cam, cam_w2s, cam_h,
                                                            out[out_n].screen_y);
        out[out_n].hp = cur_hp;
        out[out_n].max_hp = max_hp;
        out[out_n].monster_id = ff_get_enemy_monster_id(c, unit);
        out[out_n].weak_mask = weak_mask;
        out[out_n].resist_mask = resist_mask;
        out[out_n].immune_mask = immune_mask;
        out[out_n].absorb_mask = absorb_mask;
        out[out_n].cond_resist_mask = cond_resist_mask;
        out[out_n].status_count = 0;
        memset(out[out_n].status_icons, 0, sizeof(out[out_n].status_icons));
        if (prism_menu_enemy_status() && param) {
            out[out_n].status_count = ff_read_enemy_statuses(
                c, param, out[out_n].status_icons, PRISM_MAX_ENEMY_STATUS);
        }
        out[out_n].steal_id[0] = 0;
        out[out_n].steal_id[1] = 0;
        out[out_n].steal_text[0] = '\0';
        out[out_n].stolen = (uint8_t)(ff_check_unit_stolen(c, unit, out[out_n].monster_id) ? 1 : 0);
        out[out_n].drop_count = 0;
        out[out_n].drop_rate = 0;
        for (int di = 0; di < 4; di++) out[out_n].drop_text[di][0] = '\0';
        if (prism_menu_enemy_loot() && scanned && ff_pr_active_profile()->enemy_master_off) {
            uint64_t master = LD64(unit + ff_pr_active_profile()->enemy_master_off);
            uint64_t arr = (master >= 0x10000ull) ? LD64(master + 0x18) : 0;
            uint32_t arr_len = (arr >= 0x10000ull) ? LD32(arr + 0x18) : 0;
            if (arr_len > 0x3b) {
                if (ff_pr_active_profile()->steal_item_fn != 0) {
                    int32_t s1 = (int32_t)LD32(arr + 0x100);
                    int32_t s2 = (int32_t)LD32(arr + 0x104);
                    out[out_n].steal_id[0] = s1;
                    out[out_n].steal_id[1] = s2;
                    char n1[40] = {0}, n2[40] = {0};
                    int ok1 = (s1 > 0) ? ff_resolve_content_name(c, s1, n1, sizeof(n1)) : 0;
                    int ok2 = (s2 > 0 && s2 != s1) ? ff_resolve_content_name(c, s2, n2, sizeof(n2)) : 0;
                    if (ok1 && ok2) {
                        snprintf(out[out_n].steal_text, sizeof(out[out_n].steal_text), "%s / %s", n1, n2);
                    } else if (ok1) {
                        snprintf(out[out_n].steal_text, sizeof(out[out_n].steal_text), "%s", n1);
                    } else if (ok2) {
                        snprintf(out[out_n].steal_text, sizeof(out[out_n].steal_text), "%s", n2);
                    }
                }
                int32_t drop_rate = 0;
                if (ff_pr_active_profile()->monster_get_drop_rate) {
                    GuestFn get_dr = ff_resolve_addr(ff_pr_active_profile()->monster_get_drop_rate);
                    if (get_dr) {
                        Cpu sv_dr = *c;
                        c->x[0] = master;
                        c->x[1] = 0;
                        c->pc = ff_pr_active_profile()->monster_get_drop_rate;
                        get_dr(c);
                        drop_rate = (int32_t)c->x[0];
                        *c = sv_dr;
                    }
                }
                ff_ensure_drop_weights(c);
                int base_rate = (prism_menu_drop_100() && drop_rate > 0) ? 100 : drop_rate;
                if (base_rate < 0) base_rate = 0;
                if (base_rate > 100) base_rate = 100;
                out[out_n].drop_rate = (uint8_t)base_rate;
                int32_t d_ids[4] = {0, 0, 0, 0};
                int32_t d_ws[4] = {0, 0, 0, 0};
                int d_num = 0;
                int32_t nonempty_w_total = 0;
                for (int di = 0; di < 8; di++) {
                    int32_t did = (int32_t)LD32(arr + 0xc0 + (uint64_t)di * 8);
                    int32_t w = (g_drop_w_total > 0) ? g_drop_w[di] : 0;
                    if (did <= 0) continue;
                    nonempty_w_total += w;
                    int found = -1;
                    for (int k = 0; k < d_num; k++) {
                        if (d_ids[k] == did) { found = k; break; }
                    }
                    if (found >= 0) {
                        d_ws[found] += w;
                    } else if (d_num < 4) {
                        d_ids[d_num] = did;
                        d_ws[d_num] = w;
                        d_num++;
                    }
                }
                int denom = (prism_menu_drop_100() && nonempty_w_total > 0) ? nonempty_w_total : g_drop_w_total;
                int out_d = 0;
                for (int k = 0; k < d_num && out_d < 4; k++) {
                    char d_name[40] = {0};
                    if (!ff_resolve_content_name(c, d_ids[k], d_name, sizeof(d_name))) continue;
                    if (denom > 0 && base_rate > 0 && d_ws[k] > 0) {
                        double pct = (double)base_rate * (double)d_ws[k] / (double)denom;
                        if (pct < 1.0) {
                            snprintf(out[out_n].drop_text[out_d], sizeof(out[out_n].drop_text[0]),
                                     "%s (<1%%)", d_name);
                        } else {
                            snprintf(out[out_n].drop_text[out_d], sizeof(out[out_n].drop_text[0]),
                                     "%s (%.0f%%)", d_name, pct);
                        }
                    } else {
                        snprintf(out[out_n].drop_text[out_d], sizeof(out[out_n].drop_text[0]),
                                 "%s", d_name);
                    }
                    out_d++;
                }
                out[out_n].drop_count = (uint8_t)out_d;
            }
        }
        out[out_n].ready = 0;
        out[out_n].chanting = 0;
        out[out_n].scanned = scanned;
        out[out_n].in_bestiary = (out[out_n].monster_id > 0)
                                     ? (uint8_t)ff_is_monster_in_bestiary(c, out[out_n].monster_id) : 0;
        out_n++;
    }

    *c = saved;
    prism_enemy_atb_set_snapshot(out, out_n);
}

static void ff_turn_update_hook(Cpu *c, uint64_t addr) {
    GuestFn orig = ff_resolve_addr(addr);
    if (!orig) return;
    orig(c);
    if (g_game_profile && ff_pr_active_profile()->turn_update == addr) {
        prism_set_in_battle(true);
        ff_battle_se_mark_active();
        ff_turn_update_hp_snapshot(c);
    }
}

static void ff_turn_clear_hook(Cpu *c, uint64_t addr) {
    GuestFn orig = ff_resolve_addr(addr);
    if (!orig) return;
    if (g_game_profile && ff_pr_active_profile()->turn_clear == addr) {
        ff_battle_se_stop_all(c, 1);
        __atomic_store_n(&g_bestiary_refresh_pending, 1, __ATOMIC_RELEASE);
        prism_set_in_battle(false);
        prism_enemy_atb_clear();
    }
    orig(c);
}

__attribute__((visibility("default"))) void f_7102a2bee0(Cpu *c) { ff_turn_update_hook(c, 0x7102a2bee0ull); }
__attribute__((visibility("default"))) void f_7102a2dfe0(Cpu *c) { ff_turn_clear_hook(c, 0x7102a2dfe0ull); }
__attribute__((visibility("default"))) void f_7102a385d0(Cpu *c) { ff_turn_status_ctor_hook(c, 0x7102a385d0ull); }
__attribute__((visibility("default"))) void f_7102a39160(Cpu *c) { ff_turn_status_clear_hook(c, 0x7102a39160ull); }

__attribute__((visibility("default"))) void f_7102b84c50(Cpu *c) { ff_turn_update_hook(c, 0x7102b84c50ull); }
__attribute__((visibility("default"))) void f_7102b86b40(Cpu *c) { ff_turn_clear_hook(c, 0x7102b86b40ull); }
__attribute__((visibility("default"))) void f_7102f99e70(Cpu *c) { ff_turn_status_ctor_hook(c, 0x7102f99e70ull); }
__attribute__((visibility("default"))) void f_7102f9a870(Cpu *c) { ff_turn_status_clear_hook(c, 0x7102f9a870ull); }

__attribute__((visibility("default"))) void f_7102c6ca70(Cpu *c) { ff_turn_update_hook(c, 0x7102c6ca70ull); }
__attribute__((visibility("default"))) void f_7102c6ed90(Cpu *c) { ff_turn_clear_hook(c, 0x7102c6ed90ull); }
__attribute__((visibility("default"))) void f_7102b84980(Cpu *c) { ff_turn_status_ctor_hook(c, 0x7102b84980ull); }
__attribute__((visibility("default"))) void f_7102b85440(Cpu *c) { ff_turn_status_clear_hook(c, 0x7102b85440ull); }

// Global Monster::get_DropRate hooks (FF1 - FF6)
static void ff_drop_rate_hook(Cpu *c, uint64_t addr) {
    GuestFn orig = ff_resolve_addr(addr);
    if (!orig) return;
    orig(c);
    if (g_game_profile && ff_pr_active_profile()->monster_get_drop_rate == addr &&
        prism_menu_drop_100() && (int32_t)c->x[0] > 0) {
        c->x[0] = 100u;
    }
}

// FF4-FF6 BattleItemDropPlug::LotIndividualDropItem(Monster*)
// If Always Drop is enabled and the weighted roll landed on an empty slot (contentId == 0),
// pick the first non-empty DropContentId1..8 slot so a real item drops whenever one exists.
static void ff_drop_lot_hook(Cpu *c, uint64_t addr) {
    GuestFn orig = ff_resolve_addr(addr);
    if (!orig) return;
    uint64_t monster = c->x[1];
    orig(c);
    const bool force_drop = prism_menu_drop_100();
    const int rare_mode = prism_menu_rare_drop_mode();
    if (!g_game_profile || ff_pr_active_profile()->drop_lot_item != addr || (!force_drop && rare_mode <= 0)) {
        return;
    }
    uint64_t res = c->x[0];
    if (res < 0x10000ull || monster < 0x10000ull) return;
    int32_t cur_id = (int32_t)LD32(res + 0x10);
    if (!force_drop && cur_id == 0) return;
    uint64_t arr = LD64(monster + 0x18);
    if (arr < 0x10000ull || (uint32_t)LD32(arr + 0x18) < 0x38u) return;
    if (rare_mode > 0) {
        // Higher DropContentId1..8 slot indices hold rarer drops.
        int32_t pick_ids[2] = {0, 0};
        int32_t pick_vals[2] = {1, 1};
        int pick_n = 0;
        const int max_picks = (rare_mode == 1) ? 2 : 1;
        for (int s = 7; s >= 0 && pick_n < max_picks; s--) {
            int32_t id = (int32_t)LD32(arr + 0xc0 + (uint64_t)s * 8);
            int32_t val = (int32_t)LD32(arr + 0xc4 + (uint64_t)s * 8);
            if (id <= 0) continue;
            if (pick_n > 0 && pick_ids[0] == id) continue;
            pick_ids[pick_n] = id;
            pick_vals[pick_n] = (val > 0) ? val : 1;
            pick_n++;
        }
        if (pick_n > 0) {
            static uint32_t s_drop_rr = 0;
            int idx = (pick_n == 1) ? 0 : (int)((s_drop_rr++) % (uint32_t)pick_n);
            ST32(res + 0x10, (uint32_t)pick_ids[idx]);
            ST32(res + 0x14, (uint32_t)pick_vals[idx]);
        }
        return;
    }
    if (cur_id != 0) return;
    for (int s = 0; s < 8; s++) {
        int32_t id = (int32_t)LD32(arr + 0xc0 + (uint64_t)s * 8);
        int32_t val = (int32_t)LD32(arr + 0xc4 + (uint64_t)s * 8);
        if (id > 0) {
            ST32(res + 0x10, (uint32_t)id);
            ST32(res + 0x14, (uint32_t)(val > 0 ? val : 1));
            break;
        }
    }
}

__attribute__((visibility("default"))) void f_7102eb4110(Cpu *c) { ff_drop_rate_hook(c, 0x7102eb4110ull); }  // FF1
__attribute__((visibility("default"))) void f_7103078e40(Cpu *c) { ff_drop_rate_hook(c, 0x7103078e40ull); }  // FF2
__attribute__((visibility("default"))) void f_7103027800(Cpu *c) { ff_drop_rate_hook(c, 0x7103027800ull); }  // FF3
__attribute__((visibility("default"))) void f_7102e15540(Cpu *c) { ff_drop_rate_hook(c, 0x7102e15540ull); }  // FF4
__attribute__((visibility("default"))) void f_71032396d0(Cpu *c) { ff_drop_rate_hook(c, 0x71032396d0ull); }  // FF5
__attribute__((visibility("default"))) void f_7102e95bd0(Cpu *c) { ff_drop_rate_hook(c, 0x7102e95bd0ull); }  // FF6

__attribute__((visibility("default"))) void f_7102ee8ee0(Cpu *c) { ff_drop_lot_hook(c, 0x7102ee8ee0ull); }  // FF1
__attribute__((visibility("default"))) void f_710308b7d0(Cpu *c) { ff_drop_lot_hook(c, 0x710308b7d0ull); }  // FF2
__attribute__((visibility("default"))) void f_7102f4f380(Cpu *c) { ff_drop_lot_hook(c, 0x7102f4f380ull); }  // FF3
__attribute__((visibility("default"))) void f_7102fef460(Cpu *c) { ff_drop_lot_hook(c, 0x7102fef460ull); }  // FF4
__attribute__((visibility("default"))) void f_71031a6f10(Cpu *c) { ff_drop_lot_hook(c, 0x71031a6f10ull); }  // FF5
__attribute__((visibility("default"))) void f_7103277170(Cpu *c) { ff_drop_lot_hook(c, 0x7103277170ull); }  // FF6

// Global Always Steal (100%) hooks (FF3 - FF6)
extern int ff5_in_control_catch_active(void);
static __thread int g_in_steal = 0;
static __thread int g_steal_missed = 0;

static void ff_steal_item_hook(Cpu *c, uint64_t addr) {
    GuestFn orig = ff_resolve_addr(addr);
    if (!orig) return;
    if (g_game_profile && ff_pr_active_profile()->steal_item_fn == addr) {
        uint64_t raw_x0 = c->x[0], raw_x2 = c->x[2], raw_x3 = c->x[3];
        if (prism_menu_steal_100()) {
            // Static signature (if any): (bool isSuccess, ...) -> x0 is 0 or 1.
            // Instance signature (FF3-FF5 verified in Il2CppDumper): private void StealItem()
            // takes 0 args (x0 = this; x1 is caller garbage and must not be touched/read).
            if (c->x[0] <= 1u) {
                c->x[0] = 1u;
            }
        }
        uint64_t steal_target = (raw_x3 >= 0x10000ull) ? raw_x3 : raw_x2;
        g_in_steal++;
        g_steal_missed = 0;
        orig(c);
        g_in_steal--;
        int ok = (raw_x0 <= 1u)
            ? (prism_menu_steal_100() || raw_x0 != 0)
            : !g_steal_missed;
        if (ok && steal_target >= 0x10000ull) {
            ff_stolen_add(steal_target);
        }
        return;
    }
    orig(c);
}

static void ff_steal_ismiss_hook(Cpu *c, uint64_t addr, const char *game_id) {
    GuestFn orig = ff_resolve_addr(addr);
    if (!orig) return;
    if (g_game_profile && strcmp(g_game_profile->id, game_id) == 0) {
        if (g_in_steal > 0) {
            if (prism_menu_steal_100()) {
                c->x[0] = 0u;  // 0 = NOT miss (steal succeeds)
                return;
            }
            orig(c);
            if (c->x[0] != 0) g_steal_missed = 1;
            return;
        }
    }
    orig(c);
}

__attribute__((visibility("default"))) void f_7103007710(Cpu *c) { ff_steal_ismiss_hook(c, 0x7103007710ull, "ff3"); }  // FF3 BattleBaseFunction::IsMiss
__attribute__((visibility("default"))) void f_7102980500(Cpu *c) { ff_steal_ismiss_hook(c, 0x7102980500ull, "ff4"); }  // FF4 BattleBaseFunction::IsMiss
__attribute__((visibility("default"))) void f_7102ae92a0(Cpu *c) { ff_steal_ismiss_hook(c, 0x7102ae92a0ull, "ff5"); }  // FF5 BattleBaseFunction::IsMiss

static void ff_random_range_int_hook(Cpu *c, uint64_t addr) {
    GuestFn orig = ff_resolve_addr(addr);
    if (!orig) return;
    if (g_game_profile && ff_pr_active_profile()->random_range_int == addr) {
        if (g_in_steal > 0 && prism_menu_steal_100()) {
            c->x[0] = 0u;  // always pass hit/rare steal check
            return;
        }
        if (ff_pr_is_game(FF_PR_GAME_FF5) && ff5_in_control_catch_active() &&
            prism_menu_ff5_always_control_catch()) {
            c->x[0] = 0u;  // always pass hit/control check
            return;
        }
    }
    orig(c);
}

static void ff_steal_hit_hook(Cpu *c, uint64_t addr) {
    GuestFn orig = ff_resolve_addr(addr);
    if (!orig) return;
    if (g_game_profile && prism_menu_steal_100()) {
        g_in_steal++;
        orig(c);
        g_in_steal--;
        return;
    }
    orig(c);
}

__attribute__((visibility("default"))) void f_7102e392e0(Cpu *c) { ff_steal_hit_hook(c, 0x7102e392e0ull); }  // FF3 HitCalc
__attribute__((visibility("default"))) void f_7102ae1740(Cpu *c) { ff_steal_hit_hook(c, 0x7102ae1740ull); }  // FF4 HitCalc
__attribute__((visibility("default"))) void f_71031f32d0(Cpu *c) { ff_steal_hit_hook(c, 0x71031f32d0ull); }  // FF5 HitCalc
__attribute__((visibility("default"))) void f_7102a8e1b0(Cpu *c) { ff_steal_hit_hook(c, 0x7102a8e1b0ull); }  // FF6 HitCalc

__attribute__((visibility("default"))) void f_7102e395b0(Cpu *c) { ff_steal_item_hook(c, 0x7102e395b0ull); }  // FF3
__attribute__((visibility("default"))) void f_7102ae1a10(Cpu *c) { ff_steal_item_hook(c, 0x7102ae1a10ull); }  // FF4
__attribute__((visibility("default"))) void f_71031f3630(Cpu *c) { ff_steal_item_hook(c, 0x71031f3630ull); }  // FF5
__attribute__((visibility("default"))) void f_7102a8e2d0(Cpu *c) { ff_steal_item_hook(c, 0x7102a8e2d0ull); }  // FF6

__attribute__((visibility("default"))) void f_7103401010(Cpu *c) { ff_random_range_int_hook(c, 0x7103401010ull); }  // FF3
__attribute__((visibility("default"))) void f_71026a1620(Cpu *c) { ff_random_range_int_hook(c, 0x71026a1620ull); }  // FF4
__attribute__((visibility("default"))) void f_71026b09e0(Cpu *c) { ff_random_range_int_hook(c, 0x71026b09e0ull); }  // FF5
__attribute__((visibility("default"))) void f_71026f43f0(Cpu *c) { ff_random_range_int_hook(c, 0x71026f43f0ull); }  // FF6

// Global Skip Intro Logos hooks (FF1 - FF6; Last.UI.SplashController::InitializePlaySplash)
// IL2CPP inlines SplashLogoDatas field reads, so we clear data->isEnableImage (+0x18) directly before orig().
static void ff_splash_init_play_hook(Cpu *c, uint64_t addr, const char *game_id) {
    GuestFn orig = ff_resolve_addr(addr);
    if (!orig) return;
    if (g_game_profile && strcmp(g_game_profile->id, game_id) == 0 &&
        prism_menu_skip_logos() && c->x[0] >= 0x10000ull) {
        uint64_t list = LD64(c->x[0] + 0x38);  // List<SplashLogoView>
        uint64_t items = (list >= 0x10000ull) ? LD64(list + 0x10) : 0;
        int32_t count = (list >= 0x10000ull) ? (int32_t)LD32(list + 0x18) : 0;
        if (items >= 0x10000ull && count > 0 && count <= 32) {
            for (int32_t i = 0; i < count; i++) {
                uint64_t view = LD64(items + 0x20 + (uint64_t)i * 8);
                uint64_t data = (view >= 0x10000ull) ? LD64(view + 0x18) : 0;
                if (data >= 0x10000ull) {
                    ST8(data + 0x18, 1u);   // let InitializePlaySplash call SetActive(false)
                    ST8(data + 0x19, 0u);   // IsFade = false
                    ST8(data + 0x1c, 1u);   // IsHiddenWait = true (hides PS4 autosave placeholder)
                    ST32(data + 0x20, 0u);  // WaitTime = 0.0f
                    ST32(data + 0x24, 0u);  // SkipTime = 0.0f
                }
            }
        }
    }
    orig(c);
}

__attribute__((visibility("default"))) void f_7102ba6c30(Cpu *c) { ff_splash_init_play_hook(c, 0x7102ba6c30ull, "ff1"); }
__attribute__((visibility("default"))) void f_7102b65680(Cpu *c) { ff_splash_init_play_hook(c, 0x7102b65680ull, "ff2"); }
__attribute__((visibility("default"))) void f_7102a8d4b0(Cpu *c) { ff_splash_init_play_hook(c, 0x7102a8d4b0ull, "ff3"); }
__attribute__((visibility("default"))) void f_7102bfad60(Cpu *c) { ff_splash_init_play_hook(c, 0x7102bfad60ull, "ff4"); }
__attribute__((visibility("default"))) void f_7102d62ce0(Cpu *c) { ff_splash_init_play_hook(c, 0x7102d62ce0ull, "ff5"); }
__attribute__((visibility("default"))) void f_7102d0fe10(Cpu *c) { ff_splash_init_play_hook(c, 0x7102d0fe10ull, "ff6"); }

// Area treasure chest tracker (FF1 - FF6)
static int32_t g_treasure_last_area = -1;
static uint64_t g_treasure_last_ms = 0;

static const TreasureEntry *ff_treasure_table(int *out_count) {
    if (!g_game_profile || !g_game_profile->id) { *out_count = 0; return NULL; }
    const char *id = g_game_profile->id;
    if (strcmp(id, "ff1") == 0) { *out_count = (int)(sizeof(k_ff1_treasures) / sizeof(k_ff1_treasures[0])); return k_ff1_treasures; }
    if (strcmp(id, "ff2") == 0) { *out_count = (int)(sizeof(k_ff2_treasures) / sizeof(k_ff2_treasures[0])); return k_ff2_treasures; }
    if (strcmp(id, "ff3") == 0) { *out_count = (int)(sizeof(k_ff3_treasures) / sizeof(k_ff3_treasures[0])); return k_ff3_treasures; }
    if (strcmp(id, "ff4") == 0) { *out_count = (int)(sizeof(k_ff4_treasures) / sizeof(k_ff4_treasures[0])); return k_ff4_treasures; }
    if (strcmp(id, "ff5") == 0) { *out_count = (int)(sizeof(k_ff5_treasures) / sizeof(k_ff5_treasures[0])); return k_ff5_treasures; }
    if (strcmp(id, "ff6") == 0) { *out_count = (int)(sizeof(k_ff6_treasures) / sizeof(k_ff6_treasures[0])); return k_ff6_treasures; }
    *out_count = 0;
    return NULL;
}

static const GameProfile *g_area_cache_profile = NULL;
static struct { int32_t area_id; char name[64]; } g_area_cache[96];
static int g_area_cache_count = 0;

static int ff_resolve_area_name(Cpu *c, int32_t area_id, char *out, size_t out_cap) {
    if (!out || out_cap == 0 || area_id <= 0 || !g_game_profile ||
        !ff_pr_active_profile()->master_get_inst_fn || !ff_pr_active_profile()->master_get_inst_mi_slot ||
        !ff_pr_active_profile()->master_get_data_fn || !ff_pr_active_profile()->area_get_data_mi_slot ||
        !ff_pr_active_profile()->msg_mgr_get_message || g_msg_mgr < 0x10000ull) {
        if (out && out_cap) out[0] = '\0';
        return 0;
    }
    if (g_area_cache_profile != g_game_profile) {
        g_area_cache_profile = g_game_profile;
        g_area_cache_count = 0;
    }
    for (int i = 0; i < g_area_cache_count; i++) {
        if (g_area_cache[i].area_id == area_id) {
            snprintf(out, out_cap, "%s", g_area_cache[i].name);
            return out[0] != '\0';
        }
    }
    GuestFn get_inst = ff_resolve_addr(ff_pr_active_profile()->master_get_inst_fn);
    GuestFn get_data = ff_resolve_addr(ff_pr_active_profile()->master_get_data_fn);
    GuestFn get_msg  = ff_resolve_addr(ff_pr_active_profile()->msg_mgr_get_message);
    if (!get_inst || !get_data || !get_msg) {
        out[0] = '\0';
        return 0;
    }
    uint64_t inst_mi_p = LD64(ff_pr_active_profile()->master_get_inst_mi_slot);
    uint64_t inst_mi   = (inst_mi_p >= 0x10000ull) ? LD64(inst_mi_p) : 0;
    uint64_t data_mi_p = LD64(ff_pr_active_profile()->area_get_data_mi_slot);
    uint64_t data_mi   = (data_mi_p >= 0x10000ull) ? LD64(data_mi_p) : 0;
    if (data_mi < 0x1000000000ull && ff_pr_active_profile()->il2cpp_init_meta_fn) {
        GuestFn init_meta = ff_resolve_addr(ff_pr_active_profile()->il2cpp_init_meta_fn);
        if (init_meta) {
            Cpu sv = *c;
            c->x[0] = ff_pr_active_profile()->area_get_data_mi_slot;
            c->pc = ff_pr_active_profile()->il2cpp_init_meta_fn;
            init_meta(c);
            *c = sv;
            data_mi_p = LD64(ff_pr_active_profile()->area_get_data_mi_slot);
            data_mi   = (data_mi_p >= 0x10000ull) ? LD64(data_mi_p) : 0;
        }
    }
    if (inst_mi < 0x1000000000ull || data_mi < 0x1000000000ull) {
        out[0] = '\0';
        return 0;
    }
    char tmp[64] = {0};
    Cpu sv = *c;
    c->x[0] = inst_mi;
    c->pc = ff_pr_active_profile()->master_get_inst_fn;
    get_inst(c);
    uint64_t master_mgr = c->x[0];
    if (master_mgr >= 0x10000ull) {
        c->x[0] = master_mgr;
        c->x[1] = (uint64_t)(uint32_t)area_id;
        c->x[2] = data_mi;
        c->pc = ff_pr_active_profile()->master_get_data_fn;
        get_data(c);
        uint64_t area = c->x[0];
        if (area >= 0x10000ull) {
            uint64_t str_arr = LD64(area + 0x10);
            uint32_t str_len = (str_arr >= 0x10000ull) ? LD32(str_arr + 0x18) : 0;
            uint64_t mes_id  = (str_len > 0) ? LD64(str_arr + 0x20) : 0;
            if (mes_id >= 0x10000ull) {
                c->x[0] = g_msg_mgr;
                c->x[1] = mes_id;
                c->x[2] = 0;
                c->x[3] = 0;
                c->pc = ff_pr_active_profile()->msg_mgr_get_message;
                get_msg(c);
                uint64_t name_str = c->x[0];
                ff_il2cpp_str_to_utf8(name_str, tmp, sizeof(tmp));
            }
        }
    }
    *c = sv;
    if (tmp[0] != '\0' && g_area_cache_count < 96) {
        g_area_cache[g_area_cache_count].area_id = area_id;
        snprintf(g_area_cache[g_area_cache_count].name, sizeof(g_area_cache[0].name), "%s", tmp);
        g_area_cache_count++;
    }
    snprintf(out, out_cap, "%s", tmp);
    return out[0] != '\0';
}

static void ff_treasure_refresh(Cpu *c, uint64_t udm, int force) {
    if (!prism_menu_treasure_overlay() || !g_game_profile || udm < 0x10000ull ||
        !ff_pr_active_profile()->map_ui_get_treasure_flag) {
        return;
    }
    int32_t area_id = (int32_t)LD32(udm + 0x7c);
    if (area_id <= 0) {
        if (g_treasure_last_area != 0) {
            g_treasure_last_area = 0;
            prism_treasure_clear();
        }
        return;
    }
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    uint64_t now_ms = (uint64_t)ts.tv_sec * 1000ull + (uint64_t)(ts.tv_nsec / 1000000ull);
    if (!force && area_id == g_treasure_last_area && now_ms - g_treasure_last_ms < 250ull) {
        return;
    }
    g_treasure_last_area = area_id;
    g_treasure_last_ms = now_ms;

    int count = 0;
    const TreasureEntry *tbl = ff_treasure_table(&count);
    GuestFn get_flag = ff_resolve_addr(ff_pr_active_profile()->map_ui_get_treasure_flag);
    if (!tbl || count <= 0 || !get_flag) return;

    PrismTreasureSnapshot snap;
    memset(&snap, 0, sizeof(snap));
    snap.area_id = area_id;

    Cpu sv = *c;
    for (int i = 0; i < count; i++) {
        if ((int32_t)tbl[i].area_id != area_id) continue;
        int32_t w = (tbl[i].count > 0) ? (int32_t)tbl[i].count : 1;
        c->x[0] = (uint64_t)tbl[i].flag;
        c->pc = ff_pr_active_profile()->map_ui_get_treasure_flag;
        get_flag(c);
        int opened = (c->x[0] & 1ull) != 0;
        if (tbl[i].type == 2) {
            snap.hidden_total += w;
            if (opened) snap.hidden_opened += w;
        } else {
            snap.chests_total += w;
            if (opened) snap.chests_opened += w;
        }
    }
    *c = sv;

    ff_resolve_area_name(c, area_id, snap.area_name, sizeof(snap.area_name));
    snap.valid = (snap.chests_total > 0 || snap.hidden_total > 0) ? 1u : 0u;
    prism_treasure_set_snapshot(&snap);
}

static int32_t g_extras_last_area = -1;
static int32_t g_extras_last_map = -1;
static uint64_t g_extras_last_ms = 0;

static uint8_t ff5_world_bit_for_map(int32_t map_id) {
    // From master_assets_all.bundle map.csv encount_area_grid_id:
    //   grid 1 (W1 Bartz): map 1, 2 (map_10010)
    //   grid 2 (W2 Galuf): map 12 (map_10020), 18 (map_10030)
    //   grid 3 (W3 Merged): map 19 (map_10040), 29 (map_10050)
    if (map_id == 1 || map_id == 2) return 0x1u;
    if (map_id == 12 || map_id == 18) return 0x2u;
    if (map_id == 19 || map_id == 29) return 0x4u;
    return 0x7u;
}

static void ff_area_extras_eval_table(Cpu *c, GuestFn get_flag, uint64_t fn_addr,
                                      int32_t area_id, uint8_t world_bit, int is_world_map,
                                      const AreaExtraFlagEntry *tbl, int count,
                                      const char *label_singular, const char *label_plural,
                                      uint8_t color_kind,
                                      PrismAreaExtraEntry *out_entries, int32_t *io_cnt) {
    if (!tbl || count <= 0 || !out_entries || !io_cnt || *io_cnt >= PRISM_MAX_AREA_EXTRAS) return;

    int32_t match_total = 0;
    for (int i = 0; i < count; i++) {
        int match = is_world_map ? ((tbl[i].world_mask & world_bit) != 0)
                                 : ((int32_t)tbl[i].area_id == area_id);
        if (match) match_total++;
    }
    if (match_total <= 0) return;

    int32_t match_done = 0;
    Cpu sv = *c;
    for (int i = 0; i < count; i++) {
        int match = is_world_map ? ((tbl[i].world_mask & world_bit) != 0)
                                 : ((int32_t)tbl[i].area_id == area_id);
        if (!match) continue;
        c->x[0] = (uint64_t)tbl[i].scenario_flag;
        c->x[1] = 0ull; // DataStorage.Category.kScenarioFlag1
        c->pc = fn_addr;
        get_flag(c);
        if ((c->x[0] & 1ull) != 0) match_done++;
    }
    *c = sv;

    PrismAreaExtraEntry *e = &out_entries[(*io_cnt)++];
    if (is_world_map) {
        snprintf(e->label, sizeof(e->label), "%s", label_plural);
        e->current = match_done;
        e->total = match_total;
        e->is_checkbox = 0u;
    } else {
        snprintf(e->label, sizeof(e->label), "%s", match_total == 1 ? label_singular : label_plural);
        e->current = match_done;
        e->total = match_total;
        e->is_checkbox = 1u;
    }
    e->done = (uint8_t)(match_done >= match_total ? 1u : 0u);
    e->color_kind = color_kind;
}

static void ff_area_extras_populate_ff5(Cpu *c, GuestFn get_flag, uint64_t fn_addr,
                                        int32_t area_id, uint8_t world_bit, int is_world_map,
                                        PrismAreaExtraEntry *out_entries, int32_t *io_cnt) {
    ff_area_extras_eval_table(c, get_flag, fn_addr, area_id, world_bit, is_world_map,
                               k_ff5_pianos, (int)(sizeof(k_ff5_pianos) / sizeof(k_ff5_pianos[0])),
                               "Piano", "Pianos", 0u, out_entries, io_cnt);
    ff_area_extras_eval_table(c, get_flag, fn_addr, area_id, world_bit, is_world_map,
                               k_ff5_songs, (int)(sizeof(k_ff5_songs) / sizeof(k_ff5_songs[0])),
                               "Song", "Songs", 0u, out_entries, io_cnt);
}

static void ff_area_extras_refresh(Cpu *c, uint64_t udm, int force) {
    const FfPrProfile *prof = ff_pr_active_profile();
    if (!g_game_profile || !prof || udm < 0x10000ull || !prof->map_ui_get_flag) {
        return;
    }
    if (!prism_menu_extras_overlay()) {
        if (g_extras_last_area != -1 || g_extras_last_map != -1) {
            g_extras_last_area = -1;
            g_extras_last_map = -1;
            prism_area_extras_clear();
        }
        return;
    }
    int32_t area_id = (int32_t)LD32(udm + 0x7c);
    int32_t map_id  = (int32_t)LD32(udm + 0x80);
    if (area_id <= 0) {
        if (g_extras_last_area != 0 || g_extras_last_map != 0) {
            g_extras_last_area = 0;
            g_extras_last_map = 0;
            prism_area_extras_clear();
        }
        return;
    }
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    uint64_t now_ms = (uint64_t)ts.tv_sec * 1000ull + (uint64_t)(ts.tv_nsec / 1000000ull);
    if (!force && area_id == g_extras_last_area && map_id == g_extras_last_map &&
        now_ms - g_extras_last_ms < 250ull) {
        return;
    }
    g_extras_last_area = area_id;
    g_extras_last_map = map_id;
    g_extras_last_ms = now_ms;

    GuestFn get_flag = ff_resolve_addr(prof->map_ui_get_flag);
    if (!get_flag) return;

    PrismAreaExtrasSnapshot snap;
    memset(&snap, 0, sizeof(snap));
    snap.area_id = area_id;

    if (strcmp(g_game_profile->id, "ff5") == 0) {
        int is_world_map = (area_id == 1);
        uint8_t world_bit = ff5_world_bit_for_map(map_id);
        ff_area_extras_populate_ff5(c, get_flag, prof->map_ui_get_flag, area_id, world_bit, is_world_map,
                                    snap.entries, &snap.count);
    }

    if (snap.count > 0) {
        ff_resolve_area_name(c, area_id, snap.area_name, sizeof(snap.area_name));
        snap.valid = 1u;
        prism_area_extras_set_snapshot(&snap);
    } else {
        prism_area_extras_clear();
    }
}

static void ff_area_extras_update_preview(Cpu *c, int32_t preview_area_id, int32_t preview_map_id) {
    const FfPrProfile *prof = ff_pr_active_profile();
    if (!g_game_profile || !prof || !prof->map_ui_get_flag) return;
    if (!prism_menu_extras_overlay()) {
        prism_area_extras_clear_preview();
        return;
    }
    if (strcmp(g_game_profile->id, "ff5") != 0) return;
    GuestFn get_flag = ff_resolve_addr(prof->map_ui_get_flag);
    if (!get_flag) return;

    PrismAreaExtrasSnapshot snap;
    memset(&snap, 0, sizeof(snap));
    snap.area_id = preview_area_id;
    int is_world_map = (preview_area_id == 1);
    uint8_t world_bit = is_world_map ? ff5_world_bit_for_map(preview_map_id) : 0x7u;
    ff_area_extras_populate_ff5(c, get_flag, prof->map_ui_get_flag, preview_area_id, world_bit, is_world_map,
                                snap.entries, &snap.count);
    if (snap.count > 0) {
        snap.valid = 1u;
        prism_area_extras_set_preview(&snap);
    } else {
        prism_area_extras_clear_preview();
    }
}

static const BestiaryEntry *ff_bestiary_maps_table(int *out_count) {
    if (!g_game_profile || !g_game_profile->id) { *out_count = 0; return NULL; }
    const char *id = g_game_profile->id;
    if (strcmp(id, "ff1") == 0) { *out_count = (int)(sizeof(k_ff1_bestiary_maps) / sizeof(k_ff1_bestiary_maps[0])); return k_ff1_bestiary_maps; }
    if (strcmp(id, "ff2") == 0) { *out_count = (int)(sizeof(k_ff2_bestiary_maps) / sizeof(k_ff2_bestiary_maps[0])); return k_ff2_bestiary_maps; }
    if (strcmp(id, "ff3") == 0) { *out_count = (int)(sizeof(k_ff3_bestiary_maps) / sizeof(k_ff3_bestiary_maps[0])); return k_ff3_bestiary_maps; }
    if (strcmp(id, "ff4") == 0) { *out_count = (int)(sizeof(k_ff4_bestiary_maps) / sizeof(k_ff4_bestiary_maps[0])); return k_ff4_bestiary_maps; }
    if (strcmp(id, "ff5") == 0) { *out_count = (int)(sizeof(k_ff5_bestiary_maps) / sizeof(k_ff5_bestiary_maps[0])); return k_ff5_bestiary_maps; }
    if (strcmp(id, "ff6") == 0) { *out_count = (int)(sizeof(k_ff6_bestiary_maps) / sizeof(k_ff6_bestiary_maps[0])); return k_ff6_bestiary_maps; }
    *out_count = 0;
    return NULL;
}

static const BestiaryEntry *ff_bestiary_areas_table(int *out_count) {
    if (!g_game_profile || !g_game_profile->id) { *out_count = 0; return NULL; }
    const char *id = g_game_profile->id;
    if (strcmp(id, "ff1") == 0) { *out_count = (int)(sizeof(k_ff1_bestiary_areas) / sizeof(k_ff1_bestiary_areas[0])); return k_ff1_bestiary_areas; }
    if (strcmp(id, "ff2") == 0) { *out_count = (int)(sizeof(k_ff2_bestiary_areas) / sizeof(k_ff2_bestiary_areas[0])); return k_ff2_bestiary_areas; }
    if (strcmp(id, "ff3") == 0) { *out_count = (int)(sizeof(k_ff3_bestiary_areas) / sizeof(k_ff3_bestiary_areas[0])); return k_ff3_bestiary_areas; }
    if (strcmp(id, "ff4") == 0) { *out_count = (int)(sizeof(k_ff4_bestiary_areas) / sizeof(k_ff4_bestiary_areas[0])); return k_ff4_bestiary_areas; }
    if (strcmp(id, "ff5") == 0) { *out_count = (int)(sizeof(k_ff5_bestiary_areas) / sizeof(k_ff5_bestiary_areas[0])); return k_ff5_bestiary_areas; }
    if (strcmp(id, "ff6") == 0) { *out_count = (int)(sizeof(k_ff6_bestiary_areas) / sizeof(k_ff6_bestiary_areas[0])); return k_ff6_bestiary_areas; }
    *out_count = 0;
    return NULL;
}

static void ff_bestiary_refresh(Cpu *c, uint64_t udm, int force) {
    if ((!prism_menu_bestiary_overlay() && !prism_menu_debug_overlay()) || !g_game_profile || udm < 0x10000ull) {
        if (g_bestiary_last_area != -1 || g_bestiary_last_map != -1) {
            g_bestiary_last_area = -1;
            g_bestiary_last_map = -1;
            prism_bestiary_clear();
        }
        return;
    }
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    uint64_t now_ms = (uint64_t)ts.tv_sec * 1000ull + (uint64_t)(ts.tv_nsec / 1000000ull);
    if (g_gps_bestiary_active) {
        if (now_ms - g_gps_bestiary_last_open_ms <= 250ull) {
            return;
        }
        // Watchdog: GPS menu stopped updating (e.g. closed via alternate path); restore current map.
        g_gps_bestiary_active = 0;
        g_gps_bestiary_last_idx = -1;
        g_gps_bestiary_last_area = -1;
        g_gps_bestiary_last_map = -1;
        g_gps_bestiary_last_content = 0;
        force = 1;
    }
    int32_t area_id = (int32_t)LD32(udm + 0x7c);
    int32_t map_id  = (int32_t)LD32(udm + 0x80);
    if (area_id <= 0 && map_id <= 0) {
        if (g_bestiary_last_area != 0 || g_bestiary_last_map != 0) {
            g_bestiary_last_area = 0;
            g_bestiary_last_map = 0;
            prism_bestiary_clear();
        }
        return;
    }
    if (!force && area_id == g_bestiary_last_area && map_id == g_bestiary_last_map &&
        now_ms - g_bestiary_last_ms < 500ull) {
        return;
    }
    int changed = (area_id != g_bestiary_last_area || map_id != g_bestiary_last_map);
    g_bestiary_last_area = area_id;
    g_bestiary_last_map = map_id;
    g_bestiary_last_ms = now_ms;

    // 1) Prefer world-map table keyed by map_id (separates FF4/FF5/FF6 worlds).
    int count = 0;
    uint16_t key = 0;
    const char *mode = "none";
    const BestiaryEntry *tbl = ff_bestiary_maps_table(&count);
    int32_t total = 0;
    if (tbl && count > 0 && map_id > 0) {
        for (int i = 0; i < count; i++) {
            if ((int32_t)tbl[i].key_id == map_id) total++;
        }
        if (total > 0) {
            key = (uint16_t)map_id;
            mode = "map";
        }
    }
    // 2) Fall back to dungeon-area table keyed by area_id.
    if (total <= 0 && area_id > 0) {
        tbl = ff_bestiary_areas_table(&count);
        if (tbl && count > 0) {
            for (int i = 0; i < count; i++) {
                if ((int32_t)tbl[i].key_id == area_id) total++;
            }
            if (total > 0) {
                key = (uint16_t)area_id;
                mode = "area";
            }
        }
    }
    if (total <= 0) {
        if (changed) {
            char area_name[64] = {0};
            ff_resolve_area_name(c, area_id, area_name, sizeof(area_name));
            prism_crash_set_location(area_id, map_id, area_name);
            LOG("[bestiary] map=%d area=%d -> no encounters\n", map_id, area_id);
        }
        prism_bestiary_clear();
        return;
    }

    int32_t released[512];
    int n_rel = ff_bestiary_collect_released(c, released, 512);

    int32_t found = 0;
    for (int i = 0; i < count; i++) {
        if (tbl[i].key_id != key) continue;
        int32_t mid = (int32_t)tbl[i].monster_id;
        for (int j = 0; j < n_rel; j++) {
            if (released[j] == mid) {
                found++;
                break;
            }
        }
    }

    if (changed) {
        LOG("[bestiary] map=%d area=%d mode=%s -> %d/%d (released=%d)\n",
            map_id, area_id, mode, found, total, n_rel);
    }

    PrismBestiarySnapshot snap;
    memset(&snap, 0, sizeof(snap));
    snap.area_id = area_id;
    snap.map_id = map_id;
    snap.found = found;
    snap.total = total;
    ff_resolve_area_name(c, area_id, snap.area_name, sizeof(snap.area_name));
    snap.valid = 1u;
    snap.preview = 0u;
    prism_crash_set_location(area_id, map_id, snap.area_name);
    prism_bestiary_set_snapshot(&snap);
}

static inline int ff_is_guest_ptr(uint64_t p);

static void ff_gps_bestiary_reset(Cpu *c) {
    if (!g_gps_bestiary_active) return;
    g_gps_bestiary_active = 0;
    g_gps_bestiary_last_idx = -1;
    g_gps_bestiary_last_area = -1;
    g_gps_bestiary_last_map = -1;
    g_gps_bestiary_last_content = 0;
    g_gps_bestiary_last_open_ms = 0;
    g_bestiary_last_area = -1;
    g_bestiary_last_map = -1;
    if (c && ff_is_guest_ptr(g_ff_pr_user_data_mgr)) {
        ff_bestiary_refresh(c, g_ff_pr_user_data_mgr, 1);
    } else {
        prism_bestiary_clear();
    }
    prism_area_extras_clear_preview();
}

static void ff_gps_bestiary_update(Cpu *c, uint64_t gps_mgr) {
    if (!prism_menu_bestiary_overlay() || !g_game_profile || !ff_is_guest_ptr(gps_mgr) || (gps_mgr & 7ull) != 0) {
        ff_gps_bestiary_reset(c);
        return;
    }
    uint64_t ctrl = LD64(gps_mgr + 0x28u); // GpsMenuController
    if (!ff_is_guest_ptr(ctrl) || (ctrl & 7ull) != 0 || LD8(ctrl + 0x18u) == 0u) {
        ff_gps_bestiary_reset(c);
        return;
    }
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    g_gps_bestiary_last_open_ms = (uint64_t)ts.tv_sec * 1000ull + (uint64_t)(ts.tv_nsec / 1000000ull);

    uint64_t list_ctrl = LD64(ctrl + 0x30u); // GpsMenuListController
    if (!ff_is_guest_ptr(list_ctrl) || (list_ctrl & 7ull) != 0) return;
    uint64_t cursor = LD64(list_ctrl + 0x48u); // Last.UI.Cursor
    uint64_t content_list = LD64(list_ctrl + 0x58u); // List<GpsMenuListContentController>
    if (!ff_is_guest_ptr(cursor) || (cursor & 7ull) != 0 ||
        !ff_is_guest_ptr(content_list) || (content_list & 7ull) != 0) {
        return;
    }
    int32_t cur_idx = (int32_t)LD32(cursor + 0x18u);
    uint64_t items = LD64(content_list + 0x10u);
    int32_t list_size = (int32_t)LD32(content_list + 0x18u);
    if (!ff_is_guest_ptr(items) || (items & 7ull) != 0 || list_size <= 0 || cur_idx < 0 || cur_idx >= list_size) {
        return;
    }
    uint32_t arr_len = LD32(items + 0x18u);
    if ((uint32_t)cur_idx >= arr_len) return;

    uint64_t content = LD64(items + 0x20u + (uint64_t)cur_idx * 8ull); // GpsMenuListContentController
    if (!ff_is_guest_ptr(content) || (content & 7ull) != 0) return;

    uint64_t gps_point = LD64(content + 0x38u); // Last.UI.GpsPoint
    uint64_t player_point = LD64(ctrl + 0x68u); // GpsMenuController.playerGpsPoint
    int has_point = (ff_is_guest_ptr(gps_point) && (gps_point & 7ull) == 0);
    int is_player_entry = (has_point && gps_point == player_point);

    int32_t area_id = has_point ? (int32_t)LD32(gps_point + 0x14u) : 0;
    int32_t map_id = 0;
    if (is_player_entry && ff_is_guest_ptr(g_ff_pr_user_data_mgr)) {
        int32_t cur_area_id = (int32_t)LD32(g_ff_pr_user_data_mgr + 0x7cu);
        int32_t cur_map_id  = (int32_t)LD32(g_ff_pr_user_data_mgr + 0x80u);
        if (area_id <= 0) area_id = cur_area_id;
        map_id = cur_map_id;
    }

    if (g_gps_bestiary_active &&
        cur_idx == g_gps_bestiary_last_idx &&
        content == g_gps_bestiary_last_content &&
        area_id == g_gps_bestiary_last_area &&
        map_id == g_gps_bestiary_last_map) {
        return;
    }
    g_gps_bestiary_active = 1;
    g_gps_bestiary_last_idx = cur_idx;
    g_gps_bestiary_last_content = content;
    g_gps_bestiary_last_area = area_id;
    g_gps_bestiary_last_map = map_id;

    uint16_t mids[256];
    int total = 0;

    // 1) If cursor is on player's current location on a World Map, use world-map table keyed by map_id.
    if (map_id > 0) {
        int count = 0;
        const BestiaryEntry *tbl = ff_bestiary_maps_table(&count);
        if (tbl && count > 0) {
            for (int i = 0; i < count && total < 256; i++) {
                if ((int32_t)tbl[i].key_id == map_id) {
                    mids[total++] = tbl[i].monster_id;
                }
            }
        }
    }

    // 2) Otherwise collect unique monsters across GpsPoint.AreaId + subPointList[*].AreaId.
    if (total == 0 && has_point) {
        int32_t area_ids[32];
        int n_areas = 0;
        if (area_id > 0) {
            area_ids[n_areas++] = area_id;
        }
        uint64_t sub_list = LD64(gps_point + 0x70u); // List<GpsPoint> subPointList
        if (ff_is_guest_ptr(sub_list) && (sub_list & 7ull) == 0) {
            uint64_t sub_items = LD64(sub_list + 0x10u);
            int32_t sub_size = (int32_t)LD32(sub_list + 0x18u);
            if (ff_is_guest_ptr(sub_items) && (sub_items & 7ull) == 0 && sub_size > 0) {
                uint32_t sub_len = LD32(sub_items + 0x18u);
                int lim = sub_size;
                if ((uint32_t)lim > sub_len) lim = (int)sub_len;
                if (lim > 32) lim = 32;
                for (int i = 0; i < lim && n_areas < 32; i++) {
                    uint64_t sub_pt = LD64(sub_items + 0x20u + (uint64_t)i * 8ull);
                    if (!ff_is_guest_ptr(sub_pt) || (sub_pt & 7ull) != 0) continue;
                    int32_t sub_aid = (int32_t)LD32(sub_pt + 0x14u);
                    if (sub_aid <= 0) continue;
                    int dup = 0;
                    for (int k = 0; k < n_areas; k++) {
                        if (area_ids[k] == sub_aid) { dup = 1; break; }
                    }
                    if (!dup) area_ids[n_areas++] = sub_aid;
                }
            }
        }
        if (n_areas > 0) {
            int count = 0;
            const BestiaryEntry *tbl = ff_bestiary_areas_table(&count);
            if (tbl && count > 0) {
                for (int i = 0; i < count && total < 256; i++) {
                    int match = 0;
                    for (int k = 0; k < n_areas; k++) {
                        if ((int32_t)tbl[i].key_id == area_ids[k]) { match = 1; break; }
                    }
                    if (!match) continue;
                    uint16_t mid = tbl[i].monster_id;
                    int dup = 0;
                    for (int m = 0; m < total; m++) {
                        if (mids[m] == mid) { dup = 1; break; }
                    }
                    if (!dup) mids[total++] = mid;
                }
            }
        }
    }

    int32_t found = 0;
    if (total > 0) {
        int32_t released[512];
        int n_rel = ff_bestiary_collect_released(c, released, 512);
        for (int i = 0; i < total; i++) {
            int32_t mid = (int32_t)mids[i];
            for (int j = 0; j < n_rel; j++) {
                if (released[j] == mid) {
                    found++;
                    break;
                }
            }
        }
    }

    PrismBestiarySnapshot snap;
    memset(&snap, 0, sizeof(snap));
    snap.area_id = area_id;
    snap.map_id = map_id;
    snap.found = found;
    snap.total = total;
    uint64_t area_msg = LD64(content + 0x30u); // GpsMenuListContentController.AreaMessage
    if (ff_is_guest_ptr(area_msg) && (area_msg & 7ull) == 0) {
        ff_il2cpp_str_to_utf8(area_msg, snap.area_name, sizeof(snap.area_name));
    }
    if (snap.area_name[0] == '\0' && area_id > 0) {
        ff_resolve_area_name(c, area_id, snap.area_name, sizeof(snap.area_name));
    }
    snap.valid = (snap.area_name[0] != '\0' || total > 0) ? 1u : 0u;
    snap.preview = 1u;
    prism_bestiary_set_snapshot(&snap);
    ff_area_extras_update_preview(c, area_id, map_id);
}

static void ff5_update_intro_turbo_pause(uint64_t udm) {
    extern void prism_menu_set_turbo_force_paused(bool paused);
    static int s_last_paused = -1;
    if (!ff_pr_is_game(FF_PR_GAME_FF5)) return;
    if (udm < 0x10000ull || (udm & 7ull) != 0) return;
    int32_t area_id = (int32_t)LD32(udm + 0x7c);
    int32_t map_id  = (int32_t)LD32(udm + 0x80);
    if (area_id <= 0 && map_id <= 0) return;
    uint64_t ch_list = LD64(udm + 0x30);
    int32_t ch_cnt = (ch_list >= 0x10000ull && (ch_list & 7ull) == 0) ? (int32_t)LD32(ch_list + 0x18) : 0;
    // FF5 New Game intro runs with a 1-character party across:
    //   Wind Shrine / Meteor (map=71, area=17), Castle Tycoon (map=198, area=7), Pirate ship (map=190, area=21).
    // Pausing turbo avoids a black-screen sync issue during the opening cutscenes
    // without affecting later revisits where party size >= 2.
    bool is_intro_map =
        (map_id == 71  && area_id == 17) ||
        (map_id == 198 && area_id == 7)  ||
        (map_id == 190 && area_id == 21);
    bool pause = (ch_cnt == 1) && is_intro_map;
    if ((int)pause != s_last_paused) {
        s_last_paused = (int)pause;
        LOG("[ff5-intro] turbo %s (map=%d area=%d party=%d)\n",
            pause ? "PAUSED" : "RESUMED", map_id, area_id, ch_cnt);
    }
    prism_menu_set_turbo_force_paused(pause);
}

static void ff_udm_area_id_hook(Cpu *c, uint64_t addr, const char *game_id) {
    GuestFn orig = ff_resolve_addr(addr);
    if (!orig) return;
    uint64_t udm = c->x[0];
    orig(c);
    if (g_game_profile && strcmp(g_game_profile->id, game_id) == 0 && udm >= 0x10000ull) {
        g_ff_pr_user_data_mgr = udm;
        if (strcmp(game_id, "ff5") == 0) {
            ff5_run_live_refresh(c);
            ff5_update_intro_turbo_pause(udm);
        }
        ff_treasure_refresh(c, udm, 0);
        ff_area_extras_refresh(c, udm, 0);
        ff_bestiary_refresh(c, udm, 0);
        if (strcmp(game_id, "ff6") == 0) {
            ff6_rage_refresh(c);
        }
    }
}

static void ff_udm_update_chest_hook(Cpu *c, uint64_t addr, const char *game_id) {
    GuestFn orig = ff_resolve_addr(addr);
    if (!orig) return;
    uint64_t udm = c->x[0];
    orig(c);
    if (g_game_profile && strcmp(g_game_profile->id, game_id) == 0 && udm >= 0x10000ull) {
        g_ff_pr_user_data_mgr = udm;
        ff_treasure_refresh(c, udm, 1);
        ff_area_extras_refresh(c, udm, 1);
        ff_bestiary_refresh(c, udm, 1);
    }
}

__attribute__((visibility("default"))) void f_7102c21140(Cpu *c) { ff_udm_area_id_hook(c, 0x7102c21140ull, "ff1"); }
__attribute__((visibility("default"))) void f_7102ae7fa0(Cpu *c) { ff_udm_area_id_hook(c, 0x7102ae7fa0ull, "ff2"); }
__attribute__((visibility("default"))) void f_71029c1c20(Cpu *c) { ff_udm_area_id_hook(c, 0x71029c1c20ull, "ff3"); }
__attribute__((visibility("default"))) void f_7102b46330(Cpu *c) { ff_udm_area_id_hook(c, 0x7102b46330ull, "ff4"); }
__attribute__((visibility("default"))) void f_7102bbd670(Cpu *c) { ff_udm_area_id_hook(c, 0x7102bbd670ull, "ff5"); }
__attribute__((visibility("default"))) void f_7102d473f0(Cpu *c) { ff_udm_area_id_hook(c, 0x7102d473f0ull, "ff6"); }

__attribute__((visibility("default"))) void f_7102c28030(Cpu *c) { ff_udm_update_chest_hook(c, 0x7102c28030ull, "ff1"); }
__attribute__((visibility("default"))) void f_7102aeece0(Cpu *c) { ff_udm_update_chest_hook(c, 0x7102aeece0ull, "ff2"); }
__attribute__((visibility("default"))) void f_71029c8960(Cpu *c) { ff_udm_update_chest_hook(c, 0x71029c8960ull, "ff3"); }
__attribute__((visibility("default"))) void f_7102b4d220(Cpu *c) { ff_udm_update_chest_hook(c, 0x7102b4d220ull, "ff4"); }
__attribute__((visibility("default"))) void f_7102bc51e0(Cpu *c) { ff_udm_update_chest_hook(c, 0x7102bc51e0ull, "ff5"); }
__attribute__((visibility("default"))) void f_7102d4f6e0(Cpu *c) { ff_udm_update_chest_hook(c, 0x7102d4f6e0ull, "ff6"); }

static void ff_encounter_check_hook(Cpu *c, uint64_t addr, const char *game_id) {
    GuestFn orig = ff_resolve_addr(addr);
    if (!orig) return;
    const uint64_t is_ff6 = (strcmp(game_id, "ff6") == 0);
    const uint64_t en_off = is_ff6 ? 0x28ull : 0x18ull;
    const uint64_t move_off = is_ff6 ? 0x38ull : 0x28ull;
    uint64_t lot = c->x[0];
    int32_t before = (lot >= 0x10000ull) ? (int32_t)LD32(lot + move_off) : 0;
    orig(c);
    if (!g_game_profile || strcmp(g_game_profile->id, game_id) != 0) return;
    if (lot < 0x10000ull || !LD8(lot + en_off)) return;  // respect in-game toggle OFF
    float mult = prism_menu_enc_mult();
    if (mult == 1.0f || mult <= 0.0f) return;
    int32_t after = (int32_t)LD32(lot + move_off);
    int32_t delta = after - before;
    // Pixel Remaster stores move_count in fixed-point hundredths (~100 per step).
    if (delta <= 0 || delta > 1000) return;
    static float s_accum = 0.0f;
    s_accum += (float)delta * mult;
    int32_t scaled = (int32_t)s_accum;
    s_accum -= (float)scaled;
    int32_t next = before + scaled;
    if (next < 0) next = 0;
    ST32(lot + move_off, (uint32_t)next);
}

__attribute__((visibility("default"))) void f_71030190f0(Cpu *c) { ff_encounter_check_hook(c, 0x71030190f0ull, "ff1"); }
__attribute__((visibility("default"))) void f_710313ef00(Cpu *c) { ff_encounter_check_hook(c, 0x710313ef00ull, "ff2"); }
__attribute__((visibility("default"))) void f_7102e52be0(Cpu *c) { ff_encounter_check_hook(c, 0x7102e52be0ull, "ff3"); }
__attribute__((visibility("default"))) void f_71031fce60(Cpu *c) { ff_encounter_check_hook(c, 0x71031fce60ull, "ff4"); }
__attribute__((visibility("default"))) void f_7102f10b20(Cpu *c) { ff_encounter_check_hook(c, 0x7102f10b20ull, "ff5"); }
__attribute__((visibility("default"))) void f_7102d4f730(Cpu *c) {  // FF5 Last.UI.MenuManager::Update
    GuestFn orig = ff_resolve_addr(0x7102d4f730ull);
    if (!orig) return;
    if (ff_pr_is_game(FF_PR_GAME_FF5)) {
        ff5_run_live_refresh(c);
    }
    orig(c);
}
__attribute__((visibility("default"))) void f_71032cff40(Cpu *c) { ff_encounter_check_hook(c, 0x71032cff40ull, "ff6"); }

static int ff_pick_rarest_party(uint64_t monster_set, int mode, int32_t *out_delta, int32_t *out_total) {
    if (monster_set < 0x10000ull || monster_set > 0x7fffffffffull || (monster_set & 7ull)) return -1;
    uint64_t dict = LD64(monster_set + 0x20ull);
    if (dict < 0x10000ull || dict > 0x7fffffffffull || (dict & 7ull)) return -1;
    uint64_t entries = LD64(dict + 0x18ull);
    int32_t count = (int32_t)LD32(dict + 0x20ull);
    if (entries < 0x10000ull || entries > 0x7fffffffffull || (entries & 7ull) || count <= 0) return -1;
    int32_t arr_len = (int32_t)LD32(entries + 0x18ull);
    if (arr_len <= 0 || arr_len > 256) return -1;
    if (count > arr_len) count = arr_len;
    if (count > 64) count = 64;

    struct { int32_t key; int32_t val; int32_t delta; } items[64];
    int n = 0;
    for (int32_t i = 0; i < count; i++) {
        uint64_t e = entries + 0x20ull + (uint64_t)i * 16ull;
        int32_t hash = (int32_t)LD32(e + 0x00ull);
        int32_t key  = (int32_t)LD32(e + 0x08ull);
        int32_t val  = (int32_t)LD32(e + 0x0cull);
        if (hash >= 0 && key > 0 && val > 0) {
            items[n].key = key;
            items[n].val = val;
            items[n].delta = 0;
            n++;
        }
    }
    if (n <= 0) return -1;

    for (int i = 1; i < n; i++) {
        int32_t tk = items[i].key, tv = items[i].val;
        int j = i - 1;
        while (j >= 0 && items[j].key > tk) {
            items[j + 1] = items[j];
            j--;
        }
        items[j + 1].key = tk;
        items[j + 1].val = tv;
    }

    int32_t prev = 0;
    int32_t min_delta = 0x7fffffff;
    int32_t max_delta = 0;
    int32_t best_val = -1;
    for (int i = 0; i < n; i++) {
        int32_t delta = items[i].key - prev;
        prev = items[i].key;
        items[i].delta = delta;
        if (delta > 0) {
            if (delta <= min_delta) {
                min_delta = delta;
                best_val = items[i].val;
            }
            if (delta > max_delta) max_delta = delta;
        }
    }
    if (out_total) *out_total = prev;
    if (mode != 1 || prev <= 0) {
        // Rarest Only: lock onto the single lowest-weight slot (last on tie).
        if (out_delta) *out_delta = min_delta;
        return best_val;
    }

    // Rare Pool: include the smallest weight tier, plus the 2nd-smallest tier
    // when it is strictly below max_delta and <= 10% of the total weight.
    // Cycles round-robin across matching slots so FF4 (62/16) & FF1 (30/40) hit all rare slots.
    int32_t second_delta = 0x7fffffff;
    for (int i = 0; i < n; i++) {
        int32_t d = items[i].delta;
        if (d > min_delta && d < max_delta && d < second_delta) {
            second_delta = d;
        }
    }
    int32_t cap_delta = min_delta;
    if (second_delta < 0x7fffffff && (int64_t)second_delta * 10 <= (int64_t)prev) {
        cap_delta = second_delta;
    }

    int pool_idx[64];
    int pool_n = 0;
    for (int i = 0; i < n; i++) {
        if (items[i].delta > 0 && items[i].delta <= cap_delta) {
            pool_idx[pool_n++] = i;
        }
    }
    if (pool_n <= 0) {
        if (out_delta) *out_delta = min_delta;
        return best_val;
    }
    static uint32_t s_rr_counter = 0;
    int pick = pool_idx[(s_rr_counter++) % (uint32_t)pool_n];
    if (out_delta) *out_delta = items[pick].delta;
    return items[pick].val;
}

static void ff_enc_lot_party_hook(Cpu *c, uint64_t addr, const char *game_id) {
    GuestFn orig = ff_resolve_addr(addr);
    if (!orig) return;
    int mode = prism_menu_rare_enc_mode();
    if (!g_game_profile || strcmp(g_game_profile->id, game_id) != 0 || mode <= 0) {
        orig(c);
        return;
    }
    uint64_t monster_set = c->x[0];
    int32_t delta = 0, total = 0;
    int32_t picked = ff_pick_rarest_party(monster_set, mode, &delta, &total);
    if (picked > 0) {
        static uint64_t s_last_set = 0;
        static int32_t s_last_picked = -1;
        static int s_last_mode = -1;
        if (monster_set != s_last_set || picked != s_last_picked || mode != s_last_mode) {
            s_last_set = monster_set;
            s_last_picked = picked;
            s_last_mode = mode;
            LOG("[rare-enc] %s mode=%d forced party_id=%d (weight=%d/%d)\n",
                game_id, mode, picked, delta, total);
        }
        c->x[0] = (uint32_t)picked;
        return;
    }
    orig(c);
}

__attribute__((visibility("default"))) void f_7103018a00(Cpu *c) { ff_enc_lot_party_hook(c, 0x7103018a00ull, "ff1"); }
__attribute__((visibility("default"))) void f_710313e810(Cpu *c) { ff_enc_lot_party_hook(c, 0x710313e810ull, "ff2"); }
__attribute__((visibility("default"))) void f_7102e524f0(Cpu *c) { ff_enc_lot_party_hook(c, 0x7102e524f0ull, "ff3"); }
__attribute__((visibility("default"))) void f_71031fc770(Cpu *c) { ff_enc_lot_party_hook(c, 0x71031fc770ull, "ff4"); }
__attribute__((visibility("default"))) void f_7102f10410(Cpu *c) { ff_enc_lot_party_hook(c, 0x7102f10410ull, "ff5"); }
__attribute__((visibility("default"))) void f_71032cf320(Cpu *c) { ff_enc_lot_party_hook(c, 0x71032cf320ull, "ff6"); }

// Last.Battle.BattlePopPlug::Calculation (FF1-FF6)
// PreeMptiveState: -1=Non, 0=Normal, 1=PreeMptive, 2=BackAttack, 3=EnemyPreeMptive, 4=EnemySideAttack, 5=SideAttack
static void ff_battle_pop_calc_hook(Cpu *c, uint64_t addr, const char *game_id) {
    GuestFn orig = ff_resolve_addr(addr);
    if (!orig) return;
    uint64_t self = c->x[0];
    orig(c);
    int mode = prism_menu_battle_start_mode();
    if (!g_game_profile || strcmp(g_game_profile->id, game_id) != 0 || mode <= 0) {
        return;
    }
    int32_t state = (int32_t)c->x[0];
    int32_t next = state;
    if (mode == 1 && (state == 2 || state == 3 || state == 4)) {
        next = 0;  // Normal
    } else if (mode == 2 && state != 1) {
        next = 1;  // PreeMptive (first strike)
    }
    if (next != state) {
        LOG("[battle-start] %s mode=%d state %d -> %d\n", game_id, mode, state, next);
        c->x[0] = (uint32_t)next;
        if (self >= 0x10000ull && self <= 0x7fffffffffull && !(self & 7ull)) {
            ST32(self + 0x14ull, (uint32_t)next);
        }
    }
}

__attribute__((visibility("default"))) void f_7102da1eb0(Cpu *c) { ff_battle_pop_calc_hook(c, 0x7102da1eb0ull, "ff1"); }
__attribute__((visibility("default"))) void f_7102b7e150(Cpu *c) { ff_battle_pop_calc_hook(c, 0x7102b7e150ull, "ff2"); }
__attribute__((visibility("default"))) void f_7102c65a90(Cpu *c) { ff_battle_pop_calc_hook(c, 0x7102c65a90ull, "ff3"); }
__attribute__((visibility("default"))) void f_7102be0d00(Cpu *c) { ff_battle_pop_calc_hook(c, 0x7102be0d00ull, "ff4"); }
__attribute__((visibility("default"))) void f_71030f6980(Cpu *c) { ff_battle_pop_calc_hook(c, 0x71030f6980ull, "ff5"); }
__attribute__((visibility("default"))) void f_7103324310(Cpu *c) { ff_battle_pop_calc_hook(c, 0x7103324310ull, "ff6"); }

// Last.Battle.Function.BattleFucntion16*::GetIsEscape(int randValue) (FF1-FF6)
// Forces randValue = 9999 (guaranteed pass: escapeRoll <= escapeThreshold) while letting
// native boss / not_escape / unrunnable checks remain intact.
static void ff_get_is_escape_hook(Cpu *c, uint64_t addr, const char *game_id) {
    GuestFn orig = ff_resolve_addr(addr);
    if (!orig) return;
    const bool active = g_game_profile && strcmp(g_game_profile->id, game_id) == 0 && prism_menu_always_run();
    if (active) {
        c->x[1] = 9999u;
    }
    orig(c);
    if (active) {
        LOG("[always-run] %s GetIsEscape -> %u\n", game_id, (uint32_t)(c->x[0] & 1u));
    }
}

__attribute__((visibility("default"))) void f_7102d31db0(Cpu *c) { ff_get_is_escape_hook(c, 0x7102d31db0ull, "ff1"); }
__attribute__((visibility("default"))) void f_7102d33b50(Cpu *c) { ff_get_is_escape_hook(c, 0x7102d33b50ull, "ff1"); }
__attribute__((visibility("default"))) void f_7102b02620(Cpu *c) { ff_get_is_escape_hook(c, 0x7102b02620ull, "ff2"); }
__attribute__((visibility("default"))) void f_7102b04390(Cpu *c) { ff_get_is_escape_hook(c, 0x7102b04390ull, "ff2"); }
__attribute__((visibility("default"))) void f_7102cd9050(Cpu *c) { ff_get_is_escape_hook(c, 0x7102cd9050ull, "ff3"); }
__attribute__((visibility("default"))) void f_7102cdb070(Cpu *c) { ff_get_is_escape_hook(c, 0x7102cdb070ull, "ff3"); }
__attribute__((visibility("default"))) void f_7102ace140(Cpu *c) { ff_get_is_escape_hook(c, 0x7102ace140ull, "ff4"); }
__attribute__((visibility("default"))) void f_7102ad0720(Cpu *c) { ff_get_is_escape_hook(c, 0x7102ad0720ull, "ff4"); }
__attribute__((visibility("default"))) void f_7102f9e290(Cpu *c) { ff_get_is_escape_hook(c, 0x7102f9e290ull, "ff5"); }
__attribute__((visibility("default"))) void f_7102fa0330(Cpu *c) { ff_get_is_escape_hook(c, 0x7102fa0330ull, "ff5"); }
__attribute__((visibility("default"))) void f_71031f8a80(Cpu *c) { ff_get_is_escape_hook(c, 0x71031f8a80ull, "ff6"); }
__attribute__((visibility("default"))) void f_71031fb530(Cpu *c) { ff_get_is_escape_hook(c, 0x71031fb530ull, "ff6"); }

// FF6: Last.Interpreter.Instructions.SystemCall.Current::IsShadowCanSecede()
// Returns false when "Shadow Never Leaves" is enabled so Shadow never randomly
// leaves after battles while scripted story exits (SecedeShadow) remain intact.
__attribute__((visibility("default"))) void f_71028c39b0(Cpu *c) {
    if (ff_pr_is_game(FF_PR_GAME_FF6) && prism_menu_ff6_keep_shadow()) {
        LOG("[ff6-mod] blocked Shadow random departure (IsShadowCanSecede -> 0)\n");
        c->x[0] = 0u;
        return;
    }
    GuestFn orig = ff_resolve_addr(0x71028c39b0ull);
    if (orig) orig(c);
}

// FF6: Serial.FF6.Management.SerialBattleUtility::IsForcedExitEffect(EffectReactionInspector)
// Guards against NullReferenceException when an async condition effect (e.g. battle-start
// Haste via StartConditionEffect) plays before EffectEntityController's ICalcResult or
// effectAssetLoader is initialized, or after battle teardown clears them.
__attribute__((visibility("default"))) void f_7102b767d0(Cpu *c) {
    if (ff_pr_is_game(FF_PR_GAME_FF6)) {
        GuestFn get_inst = ff_resolve_addr(0x7102efaef0ull); // BattlePlugManager::Instance
        if (get_inst) {
            Cpu tmp = *c;
            tmp.x[0] = 0;
            get_inst(&tmp);
            uint64_t bpm = tmp.x[0];
            uint64_t eec = (bpm >= GUEST_LO && bpm + 0xa8 <= GUEST_LO + GUEST_SIZE && !(bpm & 7))
                ? LD64(bpm + 0xa0) : 0;
            uint64_t calc = (eec >= GUEST_LO && eec + 0x50 <= GUEST_LO + GUEST_SIZE && !(eec & 7))
                ? LD64(eec + 0x10) : 0;
            uint64_t loader = (eec >= GUEST_LO && eec + 0x50 <= GUEST_LO + GUEST_SIZE && !(eec & 7))
                ? LD64(eec + 0x20) : 0;
            uint64_t act = (eec >= GUEST_LO && eec + 0x50 <= GUEST_LO + GUEST_SIZE && !(eec & 7))
                ? LD64(eec + 0x48) : 0;
            uint64_t act_targets = (act >= GUEST_LO && act + 0x20 <= GUEST_LO + GUEST_SIZE && !(act & 7))
                ? LD64(act + 0x18) : 0;
            if (!bpm || !eec || !calc || !loader || (act && !act_targets)) {
                LOG("[ff6] IsForcedExitEffect guarded null (bpm=0x%llx eec=0x%llx calc=0x%llx loader=0x%llx act=0x%llx targets=0x%llx) -> 0\n",
                    (unsigned long long)bpm, (unsigned long long)eec,
                    (unsigned long long)calc, (unsigned long long)loader,
                    (unsigned long long)act, (unsigned long long)act_targets);
                c->x[0] = 0u;
                return;
            }
        }
    }
    GuestFn orig = ff_resolve_addr(0x7102b767d0ull);
    if (orig) orig(c);
}

// ---------------------------------------------------------------------------
// Contextual Enemy Weakness Indicator (prototype: FF6)
// Tracks the elemental attribute of the currently highlighted/targeted skill
// so the UI overlay can show a Resonance-style "[icon] Weak" badge only when
// the selected skill matches an enemy's weakness.
// ---------------------------------------------------------------------------
static uint32_t g_ff_selected_attr_mask = 0;
static uint64_t g_ff_selected_cond_mask = 0;
enum { FF_SEL_NONE = 0, FF_SEL_ABILITY = 1, FF_SEL_ITEM = 2, FF_SEL_ATTACK = 3 };
static int g_ff_selected_src = FF_SEL_NONE;
static int g_ff_submenu_open = 0;

uint32_t ff_pr_get_selected_attr_mask(void) {
    return __atomic_load_n(&g_ff_selected_attr_mask, __ATOMIC_RELAXED);
}

uint64_t ff_pr_get_selected_cond_mask(void) {
    return __atomic_load_n(&g_ff_selected_cond_mask, __ATOMIC_RELAXED);
}

static void ff_set_selected_mask(uint32_t mask, const char *src) {
    uint32_t prev = __atomic_exchange_n(&g_ff_selected_attr_mask, mask, __ATOMIC_RELAXED);
    if (prev != mask) {
        fprintf(stderr, "[ff_pr] weak-select (%s): mask=0x%x\n", src, mask);
    }
}

static void ff_set_selected_cond_mask(uint64_t mask, const char *src) {
    uint64_t prev = __atomic_exchange_n(&g_ff_selected_cond_mask, mask, __ATOMIC_RELAXED);
    if (prev != mask) {
        fprintf(stderr, "[ff_pr] cond-select (%s): mask=0x%llx\n", src, (unsigned long long)mask);
    }
}

static inline int ff_is_guest_ptr(uint64_t p) {
    return p >= 0x7000000000ull && p < 0x8000000000ull && (p & 7ull) == 0;
}

static uint32_t ff_read_ability_weak_mask(uint64_t ability) {
    if (!ff_is_guest_ptr(ability)) return 0u;
    uint64_t arr = LD64(ability + 0x18ull);
    if (!ff_is_guest_ptr(arr)) return 0u;
    uint32_t len = LD32(arr + 0x18u);
    if (len <= 5u || len > 256u) return 0u;
    int32_t attr_id = (int32_t)LD32(arr + 0x34u);
    if (attr_id > 0 && attr_id < 24) {
        return 1u << (uint32_t)attr_id;
    }
    // HP-healing spells (Cure/Cura/Curaga, etc.) have _attribute_id == 0,
    // _system_id == 1 (Recovery), and _standard_value > 0 (e.g. Cure=15).
    // Status-cure spells (Poisona/Antidote/Esuna, etc.) have _standard_value == 0.
    if (len > 9u) {
        int32_t sys_id = (int32_t)LD32(arr + 0x3cu);
        int32_t std_val = (int32_t)LD32(arr + 0x44u);
        if (sys_id == 1 && std_val > 0) {
            return 1u << 24;
        }
    }
    return 0u;
}

static int ff_lookup_fg_entries(Cpu *c, const FfPrProfile *prof, int32_t bf_grp,
                                int32_t out_fid[3], int32_t out_v1[3], int32_t out_v2[3]) {
    for (int k = 0; k < 3; k++) { out_fid[k] = 0; out_v1[k] = 0; out_v2[k] = 0; }
    if (!prof || bf_grp <= 0 || !prof->fg_get_data_fn || !prof->fg_get_data_mi_slot) return 0;
    GuestFn get_inst = ff_resolve_addr(prof->master_get_inst_fn);
    GuestFn get_data = ff_resolve_addr(prof->fg_get_data_fn);
    uint64_t inst_mi_p = LD64(prof->master_get_inst_mi_slot);
    uint64_t inst_mi = ff_is_guest_ptr(inst_mi_p) ? LD64(inst_mi_p) : 0;
    uint64_t fg_mi_p = LD64(prof->fg_get_data_mi_slot);
    uint64_t fg_mi = ff_is_guest_ptr(fg_mi_p) ? LD64(fg_mi_p) : 0;
    if (!ff_is_guest_ptr(fg_mi) && prof->il2cpp_init_meta_fn) {
        GuestFn init_meta = ff_resolve_addr(prof->il2cpp_init_meta_fn);
        if (init_meta) {
            Cpu sv0 = *c;
            c->x[0] = prof->fg_get_data_mi_slot; c->pc = prof->il2cpp_init_meta_fn;
            init_meta(c);
            *c = sv0;
            fg_mi_p = LD64(prof->fg_get_data_mi_slot);
            fg_mi = ff_is_guest_ptr(fg_mi_p) ? LD64(fg_mi_p) : 0;
        }
    }
    if (!get_inst || !get_data || !ff_is_guest_ptr(inst_mi) || !ff_is_guest_ptr(fg_mi)) return 0;
    Cpu sv = *c;
    c->x[0] = inst_mi; c->pc = prof->master_get_inst_fn;
    get_inst(c);
    uint64_t mgr = c->x[0];
    *c = sv;
    if (!ff_is_guest_ptr(mgr)) return 0;
    c->x[0] = mgr; c->x[1] = (uint64_t)(uint32_t)bf_grp; c->x[2] = fg_mi;
    c->pc = prof->fg_get_data_fn;
    get_data(c);
    uint64_t fg = c->x[0];
    *c = sv;
    if (!ff_is_guest_ptr(fg)) return 0;
    uint64_t farr = LD64(fg + 0x18ull);
    uint32_t flen = ff_is_guest_ptr(farr) ? LD32(farr + 0x18u) : 0;
    if (flen < 13u) return 0;
    static const uint32_t kOff[3][3] = {
        {0x24u, 0x28u, 0x2cu},
        {0x34u, 0x38u, 0x3cu},
        {0x44u, 0x48u, 0x4cu},
    };
    for (int k = 0; k < 3; k++) {
        out_fid[k] = (int32_t)LD32(farr + kOff[k][0]);
        out_v1[k]  = (int32_t)LD32(farr + kOff[k][1]);
        out_v2[k]  = (int32_t)LD32(farr + kOff[k][2]);
    }
    return 1;
}

static uint64_t ff_lookup_fg_cond_mask(Cpu *c, const FfPrProfile *prof, int32_t bf_grp) {
    int32_t fid[3], v1[3], v2[3];
    if (!ff_lookup_fg_entries(c, prof, bf_grp, fid, v1, v2)) return 0u;
    uint64_t cmask = 0u;
    for (int k = 0; k < 3; k++) {
        // function_id == 9 means "Add Condition" (val1 = ConditionId)
        if (fid[k] == 9 && v1[k] >= 1 && v1[k] < 64) {
            cmask |= (1ull << (uint32_t)v1[k]);
        }
    }
    return cmask;
}

static int ff_item_is_undead_effective(Cpu *c, const FfPrProfile *prof,
                                       int32_t item_id, int32_t bf_grp, int32_t std_val) {
    if (!prof || bf_grp <= 0 || std_val <= 0) return 0;
    // In FF5, Potion(1), Hi-Potion(2), Phoenix Down(3), Ether(4), and Elixir(13)
    // all share bfg=24 (f1=23); Ether(4) only restores MP and does not harm Undead.
    if (prof->id && strcmp(prof->id, "ff5") == 0 && item_id == 4) return 0;
    int32_t fid[3], v1[3], v2[3];
    if (!ff_lookup_fg_entries(c, prof, bf_grp, fid, v1, v2)) return 1;
    // Skip status-cure items (Antidote/Eye Drops/Gold Needle/Maiden's Kiss/Mallet/Remedy).
    for (int k = 0; k < 3; k++) {
        if (fid[k] == 11) return 0;
    }
    // In FF6, fid=1 with v2=3 (and no v2=2) is MP-only (Ether/Turbo Ether).
    if (prof->id && strcmp(prof->id, "ff6") == 0) {
        int has_hp = 0, has_mp = 0;
        for (int k = 0; k < 3; k++) {
            if (fid[k] == 1 && v2[k] == 2) has_hp = 1;
            if (fid[k] == 1 && v2[k] == 3) has_mp = 1;
        }
        if (has_mp && !has_hp) return 0;
    }
    return 1;
}

static uint32_t ff6_rage_action_attr_mask(int32_t mid) {
    int lo = 0, hi = k_ff6_rage_info_count - 1;
    while (lo <= hi) {
        int m = (lo + hi) >> 1;
        int32_t cur = (int32_t)k_ff6_rage_info[m].mid;
        if (cur == mid) return k_ff6_rage_info[m].action_attr_mask;
        if (cur < mid) lo = m + 1;
        else hi = m - 1;
    }
    return 0u;
}

static void ff_ability_set_desc_hook(Cpu *c, uint64_t addr) {
    GuestFn orig = ff_resolve_addr(addr);
    if (!orig) return;
    extern void prism_menu_set_battle_ability_open(bool open);
    prism_menu_set_battle_ability_open(true);
    const FfPrProfile *prof = ff_pr_active_profile();
    if (prof && prof->ability_set_desc == addr && ff_is_guest_ptr(c->x[0])) {
        __atomic_store_n(&g_ff_submenu_open, 1, __ATOMIC_RELAXED);
        __atomic_store_n(&g_ff_selected_src, FF_SEL_ABILITY, __ATOMIC_RELAXED);
        uint64_t owned = 0;
        if (prof->ability_data_list_off == 0) {
            // FF3 passes OwnedAbility* directly in x1
            owned = c->x[1];
        } else {
            int32_t idx = (int32_t)c->x[1];
            uint64_t list = LD64(c->x[0] + prof->ability_data_list_off);
            if (idx >= 0 && ff_is_guest_ptr(list)) {
                int32_t size = (int32_t)LD32(list + 0x18u);
                uint64_t items = LD64(list + 0x10ull);
                if (idx < size && ff_is_guest_ptr(items)) {
                    uint64_t elem = LD64(items + 0x20ull + (uint64_t)idx * 8ull);
                    owned = (prof->ability_item_owned_off && ff_is_guest_ptr(elem))
                        ? LD64(elem + prof->ability_item_owned_off)
                        : elem;
                }
            }
        }
        uint64_t ability = ff_is_guest_ptr(owned) ? LD64(owned + 0x10ull) : 0;
        uint32_t mask = ff_read_ability_weak_mask(ability);
        uint64_t cmask = 0u;
        if (ff_is_guest_ptr(ability)) {
            uint64_t arr = LD64(ability + 0x18ull);
            uint32_t len = ff_is_guest_ptr(arr) ? LD32(arr + 0x18u) : 0;
            if (len > 29u) {
                int32_t sys_id = (int32_t)LD32(arr + 0x3cu);
                int32_t bf_grp = (int32_t)LD32(arr + 0x94u);
                // Only inspect non-Recovery, non-Support skills (debuffs/status attacks)
                if (sys_id != 1 && sys_id != 2 && bf_grp > 0) {
                    cmask = ff_lookup_fg_cond_mask(c, prof, bf_grp);
                }
            }
        }
        int32_t rage_mid = 0;
        if (ff_pr_is_game(FF_PR_GAME_FF6) &&
            ff_is_guest_ptr(owned)) {
            uint64_t sd = LD64(owned + 0x20ull);
            if (ff_is_guest_ptr(sd)) {
                int32_t aid = (int32_t)LD32(sd + 0x10ull);
                if (aid >= 800 && aid <= 1054) {
                    rage_mid = aid - 799;
                    mask |= ff6_rage_action_attr_mask(rage_mid);
                }
            }
        }
        ff_set_selected_mask(mask, "desc");
        ff_set_selected_cond_mask(cmask, "desc");
        prism_menu_set_selected_rage_mid(rage_mid);
    }
    orig(c);
}

static void ff_update_item_badge_from_owned(Cpu *c, const FfPrProfile *prof, uint64_t owned, const char *src) {
    uint32_t mask = 0u;
    uint64_t cmask = 0u;
    if (ff_is_guest_ptr(owned)) {
        // Verified identical across FF1-FF6 in Il2CppDumper:
        //   OwnedItemData.<BattleFunctionGroupId> @ +0x40
        //   OwnedItemData.<Item>                  @ +0x48
        //   OwnedItemData.<Weapon>                @ +0x50
        int32_t bf_grp = (int32_t)LD32(owned + 0x40u);
        uint64_t item_master = LD64(owned + 0x48ull);
        uint64_t weapon_master = LD64(owned + 0x50ull);
        if (ff_is_guest_ptr(item_master)) {
            uint64_t arr = LD64(item_master + 0x18ull);
            uint32_t len = ff_is_guest_ptr(arr) ? LD32(arr + 0x18u) : 0;
            if (len > 8u) {
                int32_t item_id = (int32_t)LD32(arr + 0x20u); // _index_ID = 0
                int32_t sys_id  = (int32_t)LD32(arr + 0x2cu); // _index_system_id = 3
                int32_t attr_id = (int32_t)LD32(arr + 0x34u); // _index_attribute_id = 5
                int32_t std_val = (int32_t)LD32(arr + 0x40u); // _index_standard_value = 8
                if (attr_id > 0 && attr_id < 24) {
                    mask = 1u << (uint32_t)attr_id;
                } else if (sys_id == 1 && ff_item_is_undead_effective(c, prof, item_id, bf_grp, std_val)) {
                    mask = 1u << 24; // HP-healing / Revive item vs. Undead
                }
                if (sys_id != 1 && sys_id != 2 && bf_grp > 0) {
                    cmask = ff_lookup_fg_cond_mask(c, prof, bf_grp);
                }
            }
        } else if (ff_is_guest_ptr(weapon_master)) {
            // Only show offensive elemental badges for weapons that can actually be
            // used as items to cast a spell (trigger_ability_id > 0, e.g. Fire/Ice/Thunder Rods).
            // Regular swords like Wightslayer (trigger_ability_id == 0) are not usable on enemies.
            uint64_t warr = LD64(weapon_master + 0x18ull);
            uint32_t wlen = ff_is_guest_ptr(warr) ? LD32(warr + 0x18u) : 0;
            if (wlen > 19u && wlen <= 256u) {
                int32_t trigger_ab = (int32_t)LD32(warr + 0x6cu); // _index_trigger_ability_id = 19
                if (trigger_ab > 0) {
                    int32_t attr_id = (int32_t)LD32(warr + 0x30u); // _index_attribute_id = 4
                    if (attr_id > 0 && attr_id < 24) {
                        mask = 1u << (uint32_t)attr_id;
                    }
                    if (bf_grp > 0) {
                        cmask = ff_lookup_fg_cond_mask(c, prof, bf_grp);
                    }
                }
            }
        }
    }
    ff_set_selected_mask(mask, src);
    ff_set_selected_cond_mask(cmask, src);
}

static void ff_item_equip_set_desc_idx_hook(Cpu *c, uint64_t addr) {
    GuestFn orig = ff_resolve_addr(addr);
    if (!orig) return;
    const FfPrProfile *prof = ff_pr_active_profile();
    if (prof && prof->item_equip_set_desc_idx == addr && prof->item_data_list_off && ff_is_guest_ptr(c->x[0])) {
        __atomic_store_n(&g_ff_submenu_open, 1, __ATOMIC_RELAXED);
        __atomic_store_n(&g_ff_selected_src, FF_SEL_ITEM, __ATOMIC_RELAXED);
        int32_t idx = (int32_t)c->x[1];
        // equipList is immediately after dataList (+8) across FF1-FF6 (0x90 FF1-4/6, 0x98 FF5).
        uint64_t list = LD64(c->x[0] + prof->item_data_list_off + 8u);
        uint64_t owned = 0;
        if (idx >= 0 && ff_is_guest_ptr(list)) {
            int32_t size = (int32_t)LD32(list + 0x18u);
            uint64_t items = LD64(list + 0x10ull);
            if (idx < size && ff_is_guest_ptr(items)) {
                owned = LD64(items + 0x20ull + (uint64_t)idx * 8ull);
            }
        }
        ff_update_item_badge_from_owned(c, prof, owned, "item_equip_idx");
    }
    orig(c);
}

static void ff_item_set_desc_idx_hook(Cpu *c, uint64_t addr) {
    GuestFn orig = ff_resolve_addr(addr);
    if (!orig) return;
    const FfPrProfile *prof = ff_pr_active_profile();
    if (prof && prof->item_set_desc_idx == addr && prof->item_data_list_off && ff_is_guest_ptr(c->x[0])) {
        __atomic_store_n(&g_ff_submenu_open, 1, __ATOMIC_RELAXED);
        __atomic_store_n(&g_ff_selected_src, FF_SEL_ITEM, __ATOMIC_RELAXED);
        int32_t idx = (int32_t)c->x[1];
        uint64_t list = LD64(c->x[0] + prof->item_data_list_off);
        uint64_t owned = 0;
        if (idx >= 0 && ff_is_guest_ptr(list)) {
            int32_t size = (int32_t)LD32(list + 0x18u);
            uint64_t items = LD64(list + 0x10ull);
            if (idx < size && ff_is_guest_ptr(items)) {
                owned = LD64(items + 0x20ull + (uint64_t)idx * 8ull);
            }
        }
        ff_update_item_badge_from_owned(c, prof, owned, "item_idx");
    }
    orig(c);
}

static void ff_item_set_desc_hook(Cpu *c, uint64_t addr) {
    GuestFn orig = ff_resolve_addr(addr);
    if (!orig) return;
    const FfPrProfile *prof = ff_pr_active_profile();
    if (prof && prof->item_set_desc == addr) {
        __atomic_store_n(&g_ff_submenu_open, 1, __ATOMIC_RELAXED);
        __atomic_store_n(&g_ff_selected_src, FF_SEL_ITEM, __ATOMIC_RELAXED);
        ff_update_item_badge_from_owned(c, prof, c->x[1], "item_desc");
    }
    orig(c);
}

static void ff_item_reset_hook(Cpu *c, uint64_t addr) {
    GuestFn orig = ff_resolve_addr(addr);
    if (!orig) return;
    const FfPrProfile *prof = ff_pr_active_profile();
    if (prof && prof->item_reset == addr) {
        __atomic_store_n(&g_ff_submenu_open, 0, __ATOMIC_RELAXED);
    prism_menu_set_selected_rage_mid(0);
        __atomic_store_n(&g_ff_selected_src, FF_SEL_NONE, __ATOMIC_RELAXED);
        ff_set_selected_mask(0u, "item_reset");
        ff_set_selected_cond_mask(0u, "item_reset");
    }
    orig(c);
}

static void ff_ability_close_hook(Cpu *c, uint64_t addr) {
    GuestFn orig = ff_resolve_addr(addr);
    if (!orig) return;
    extern void prism_menu_set_battle_ability_open(bool open);
    prism_menu_set_battle_ability_open(false);
    __atomic_store_n(&g_ff_submenu_open, 0, __ATOMIC_RELAXED);
    prism_menu_set_selected_rage_mid(0);
    // Do NOT clear g_ff_selected_attr_mask here: Close() fires when confirming
    // a skill to transition into enemy target selection, where we want the
    // Weak badge to remain visible. We clear in NormalInit / target Reset.
    orig(c);
}

static uint32_t ff_read_equipped_weapon_attr_mask(uint64_t char_data, const FfPrProfile *prof) {
    if (!prof || !prof->char_equip_dict_off || !ff_is_guest_ptr(char_data)) return 0u;
    uint64_t eq_dict = LD64(char_data + prof->char_equip_dict_off);
    if (!ff_is_guest_ptr(eq_dict)) return 0u;
    uint64_t entries = LD64(eq_dict + 0x18ull);
    int32_t count = (int32_t)LD32(eq_dict + 0x20u);
    if (!ff_is_guest_ptr(entries) || count <= 0 || count > 32) return 0u;
    uint32_t arr_len = LD32(entries + 0x18u);
    if ((uint32_t)count > arr_len) count = (int32_t)arr_len;
    uint32_t mask = 0u;
    for (int32_t i = 0; i < count; i++) {
        uint64_t ent = entries + 0x20ull + (uint64_t)i * 24ull;
        if ((int32_t)LD32(ent + 0x00u) < 0) continue; // unused slot
        uint64_t owned = LD64(ent + 0x10ull);
        if (!ff_is_guest_ptr(owned)) continue;
        // OwnedItemData.<Weapon> @ +0x50 across FF1-FF6.
        uint64_t weapon = LD64(owned + 0x50ull);
        if (!ff_is_guest_ptr(weapon)) continue;
        uint64_t warr = LD64(weapon + 0x18ull);
        if (!ff_is_guest_ptr(warr)) continue;
        uint32_t wlen = LD32(warr + 0x18u);
        if (wlen <= 5u || wlen > 256u) continue;
        int32_t attr_id = (int32_t)LD32(warr + 0x30u); // _index_attribute_id = 4
        if (attr_id > 0 && attr_id < 24) {
            mask |= (1u << (uint32_t)attr_id);
        }
    }
    return mask;
}

static uint32_t ff5_read_unit_magic_sword_attr_mask(uint64_t unit, const FfPrProfile *prof) {
    if (!prof || !prof->unit_info_off || !ff_is_guest_ptr(unit)) return 0u;
    // Verified in FF5 Il2CppDumper + IsUseMagicSwordEffectAct (0x7102ae1b00):
    //   BattleUnitData.<BattleUnitDataInfo>          @ +0x28 (prof->unit_info_off)
    //   BattleUnitDataInfo.<BattleConditionFunction> @ +0x28 (List<BattleConditionFunction>)
    //   BattleConditionFunction.<ConditionType>      @ +0x64 (ConditionType.MagicSword = 507)
    //   BattleConditionFunction.isRemove             @ +0x6A
    //   MagicSwordConditionFunction.MsAbility        @ +0xC0 (Ability*)
    uint64_t info = LD64(unit + prof->unit_info_off);
    if (!ff_is_guest_ptr(info)) return 0u;
    uint64_t list = LD64(info + 0x28ull);
    if (!ff_is_guest_ptr(list)) return 0u;
    uint64_t items = LD64(list + 0x10ull);
    int32_t size = (int32_t)LD32(list + 0x18u);
    if (!ff_is_guest_ptr(items) || size <= 0 || size > 64) return 0u;
    uint32_t arr_len = LD32(items + 0x18u);
    if ((uint32_t)size > arr_len) size = (int32_t)arr_len;
    uint32_t mask = 0u;
    for (int32_t i = 0; i < size; i++) {
        uint64_t cond = LD64(items + 0x20ull + (uint64_t)i * 8ull);
        if (!ff_is_guest_ptr(cond)) continue;
        if ((int32_t)LD32(cond + 0x64u) != 507) continue;
        if (LD8(cond + 0x6Au) != 0u) continue;
        uint64_t ms_ability = LD64(cond + 0xC0ull);
        mask |= ff_read_ability_weak_mask(ms_ability);
    }
    return mask;
}

static int32_t ff_read_hovered_cmd_id(uint64_t cmd_ctrl) {
    // Verified identical across FF1-FF6 in Il2CppDumper:
    //   KeyInput.BattleCommandSelectController.contentList  @ +0x40
    //   KeyInput.BattleCommandSelectController.selectCursor @ +0x68
    //   Cursor.<Index>                                      @ +0x18
    //   BattleCommandSelectContentController.<TargetCommand>@ +0x28
    if (!ff_is_guest_ptr(cmd_ctrl)) return -1;
    uint64_t cursor = LD64(cmd_ctrl + 0x68ull);
    uint64_t list   = LD64(cmd_ctrl + 0x40ull);
    if (!ff_is_guest_ptr(cursor) || !ff_is_guest_ptr(list)) return -1;
    int32_t idx  = (int32_t)LD32(cursor + 0x18u);
    int32_t size = (int32_t)LD32(list + 0x18u);
    uint64_t items = LD64(list + 0x10ull);
    if (idx < 0 || idx >= size || !ff_is_guest_ptr(items)) return -1;
    uint64_t content = LD64(items + 0x20ull + (uint64_t)idx * 8ull);
    if (!ff_is_guest_ptr(content)) return -1;
    uint64_t cmd = LD64(content + 0x28ull);
    if (!ff_is_guest_ptr(cmd)) return -1;
    uint64_t carr = LD64(cmd + 0x18ull);
    uint32_t clen = ff_is_guest_ptr(carr) ? LD32(carr + 0x18u) : 0;
    if (clen < 4u) return -1;
    return (int32_t)LD32(carr + 0x20u); // _index_ID = 0
}

static void ff_battle_cmd_set_selected_hook(Cpu *c, uint64_t addr) {
    GuestFn orig = ff_resolve_addr(addr);
    if (orig) orig(c);
}

static void ff_battle_cmd_normal_init_hook(Cpu *c, uint64_t addr) {
    GuestFn orig = ff_resolve_addr(addr);
    if (!orig) return;
    extern void prism_menu_set_battle_ability_open(bool open);
    prism_menu_set_battle_ability_open(false);
    const FfPrProfile *prof = ff_pr_active_profile();
    uint64_t self = c->x[0];
    orig(c);
    if (prof && prof->battle_cmd_normal_init == addr) {
        __atomic_store_n(&g_ff_submenu_open, 0, __ATOMIC_RELAXED);
    prism_menu_set_selected_rage_mid(0);
        int32_t hovered_id = ff_read_hovered_cmd_id(self);
        if (hovered_id == 1) {
            uint64_t char_data = ff_is_guest_ptr(self) ? LD64(self + 0x50ull) : 0;
            uint32_t wmask = ff_read_equipped_weapon_attr_mask(char_data, prof);
            if (ff_pr_is_game(FF_PR_GAME_FF5)) {
                wmask |= ff5_lookup_magic_sword_attr_mask(char_data);
            }
            __atomic_store_n(&g_ff_selected_src, FF_SEL_ATTACK, __ATOMIC_RELAXED);
            ff_set_selected_mask(wmask, "attack_init");
            ff_set_selected_cond_mask(0u, "attack_init");
        } else {
            __atomic_store_n(&g_ff_selected_src, FF_SEL_NONE, __ATOMIC_RELAXED);
            ff_set_selected_mask(0u, "cmd_init");
            ff_set_selected_cond_mask(0u, "cmd_init");
        }
    }
}

static void ff_target_set_ability_hook(Cpu *c, uint64_t addr) {
    GuestFn orig = ff_resolve_addr(addr);
    if (!orig) return;
    const FfPrProfile *prof = ff_pr_active_profile();
    if (prof && prof->target_set_ability == addr) {
        uint64_t ability = c->x[1];
        if (ff_is_guest_ptr(ability)) {
            uint32_t mask = ff_read_ability_weak_mask(ability);
            if (mask != 0u) {
                __atomic_store_n(&g_ff_selected_src, FF_SEL_ABILITY, __ATOMIC_RELAXED);
                ff_set_selected_mask(mask, "target");
            }
        }
    }
    orig(c);
}

static void ff_target_reset_hook(Cpu *c, uint64_t addr) {
    GuestFn orig = ff_resolve_addr(addr);
    if (!orig) return;
    extern void prism_menu_set_battle_ability_open(bool open);
    prism_menu_set_battle_ability_open(false);
    const FfPrProfile *prof = ff_pr_active_profile();
    if (prof && prof->target_reset == addr) {
        __atomic_store_n(&g_ff_submenu_open, 0, __ATOMIC_RELAXED);
    prism_menu_set_selected_rage_mid(0);
        __atomic_store_n(&g_ff_selected_src, FF_SEL_NONE, __ATOMIC_RELAXED);
        ff_set_selected_mask(0u, "target_reset");
        ff_set_selected_cond_mask(0u, "target_reset");
    }
    orig(c);
}

// ============================================================================
// Pause Turbo in Menus hooks (FF1-FF6)
// ============================================================================
static void ff_menu_mgr_update_hook(Cpu *c, uint64_t addr) {
    GuestFn orig = ff_resolve_addr(addr);
    if (!orig) return;
    const FfPrProfile *prof = ff_pr_active_profile();
    if (prof && prof->menu_mgr_update == addr && prof->menu_main_ctrl_off != 0u && ff_is_guest_ptr(c->x[0])) {
        extern void prism_menu_set_map_menu_open(bool open);
        uint64_t main_menu = LD64(c->x[0] + prof->menu_main_ctrl_off);
        bool is_open = ff_is_guest_ptr(main_menu) && (LD8(main_menu + 0x28u) != 0u);
        prism_menu_set_map_menu_open(is_open);
    }
    orig(c);
}

static void ff_shop_ctrl_update_hook(Cpu *c, uint64_t addr) {
    GuestFn orig = ff_resolve_addr(addr);
    if (!orig) return;
    const FfPrProfile *prof = ff_pr_active_profile();
    if (prof && prof->shop_ctrl_update == addr && ff_is_guest_ptr(c->x[0])) {
        extern void prism_menu_notify_shop_menu_open(void);
        if (LD8(c->x[0] + 0x18u) != 0u) {
            prism_menu_notify_shop_menu_open();
        }
    }
    orig(c);
}

static void ff_overlay_menu_update_hook(Cpu *c, uint64_t addr) {
    GuestFn orig = ff_resolve_addr(addr);
    if (!orig) return;
    const FfPrProfile *prof = ff_pr_active_profile();
    if (prof) {
        extern void prism_menu_notify_shop_menu_open(void);
        if (prof->title_menu_update == addr || prof->title_window_update == addr) {
            extern void prism_menu_set_load_game_open(bool open);
            extern void prism_menu_set_turbo_force_paused(bool paused);
            prism_menu_set_load_game_open(false);
            // Clear map/field overlays immediately when returning to the Title Screen.
            if (g_treasure_last_area != -1) {
                g_treasure_last_area = -1;
                prism_treasure_clear();
            }
            if (g_extras_last_area != -1 || g_extras_last_map != -1) {
                g_extras_last_area = -1;
                g_extras_last_map = -1;
                prism_area_extras_clear();
                prism_area_extras_clear_preview();
            }
            if (g_bestiary_last_area != -1 || g_bestiary_last_map != -1 || g_gps_bestiary_active) {
                g_bestiary_last_area = -1;
                g_bestiary_last_map = -1;
                g_gps_bestiary_active = 0;
                g_gps_bestiary_last_idx = -1;
                g_gps_bestiary_last_area = -1;
                g_gps_bestiary_last_map = -1;
                g_gps_bestiary_last_content = 0;
                g_gps_bestiary_last_open_ms = 0;
                prism_bestiary_clear();
            }
            prism_rage_clear();
            // In FF5, keep turbo paused from the title screen straight into the
            // New Game intro (map_20250 loads before user_data_get_area_id fires).
            // Cleared automatically once a non-intro map or party>=2 is active.
            prism_menu_set_turbo_force_paused(ff_pr_is_game(FF_PR_GAME_FF5));
            prism_menu_notify_shop_menu_open();
        } else if (prof->save_window_update == addr && ff_is_guest_ptr(c->x[0])) {
            if (LD8(c->x[0] + 0x20u) != 0u) {
                prism_menu_notify_shop_menu_open();
            }
        } else if (prof->party_setting_update == addr && ff_is_guest_ptr(c->x[0])) {
            if (LD8(c->x[0] + 0x29u) != 0u) {
                prism_menu_notify_shop_menu_open();
            }
        } else if (prof->gps_menu_update == addr && ff_is_guest_ptr(c->x[0])) {
            uint64_t gps_mgr = c->x[0];
            uint64_t ctrl = LD64(gps_mgr + 0x28u);
            if (ff_is_guest_ptr(ctrl) && LD8(ctrl + 0x18u) != 0u) {
                prism_menu_notify_shop_menu_open();
            }
            orig(c);
            ff_gps_bestiary_update(c, gps_mgr);
            return;
        } else if (prof->expand_minimap_update == addr && ff_is_guest_ptr(c->x[0])) {
            uint64_t ctrl = LD64(c->x[0] + 0x20u);
            if (ff_is_guest_ptr(ctrl) && LD8(ctrl + 0x38u) != 0u) {
                prism_menu_notify_shop_menu_open();
            }
        } else if (prof->field_help_update == addr && ff_is_guest_ptr(c->x[0])) {
            if (LD8(c->x[0] + 0x18u) != 0u) {
                prism_menu_notify_shop_menu_open();
            }
        } else if (prof->msg_select_update == addr && ff_is_guest_ptr(c->x[0])) {
            if (LD8(c->x[0] + 0x40u) != 0u) {
                prism_menu_notify_shop_menu_open();
            }
        } else if (prof->msg_choice_update == addr && prof->msg_choice_open_off != 0u && ff_is_guest_ptr(c->x[0])) {
            if (LD8(c->x[0] + prof->msg_choice_open_off) != 0u) {
                prism_menu_notify_shop_menu_open();
            }
        } else if (prof->select_field_content_update == addr && ff_is_guest_ptr(c->x[0])) {
            uint64_t sm = LD64(c->x[0] + 0x18u);
            uint64_t cur_st = ff_is_guest_ptr(sm) ? LD64(sm + 0x10u) : 0;
            int32_t st_tag = ff_is_guest_ptr(cur_st) ? (int32_t)LD32(cur_st + 0x10u) : 0;
            if (st_tag != 0) {
                prism_menu_notify_shop_menu_open();
            }
        }
    }
    orig(c);
}

static void ff_load_game_set_active_hook(Cpu *c, uint64_t addr) {
    GuestFn orig = ff_resolve_addr(addr);
    if (!orig) return;
    const FfPrProfile *prof = ff_pr_active_profile();
    if (prof && prof->load_game_set_active == addr) {
        extern void prism_menu_set_load_game_open(bool open);
        prism_menu_set_load_game_open((c->x[1] & 1u) != 0u);
    }
    orig(c);
}

// FF1 / FF3: Restore +1 spell charge per magic level after battle victory.
static void ff13_restore_spell_charges(Cpu *c) {
    if (!prism_menu_restore_spell_charges()) return;
    const int is_ff1 = ff_pr_is_game(FF_PR_GAME_FF1);
    const int is_ff3 = ff_pr_is_game(FF_PR_GAME_FF3);
    if (!is_ff1 && !is_ff3) return;

    uint64_t udm = g_ff_pr_user_data_mgr;
    if (!ff_pr_ptr_valid(udm)) return;
    uint64_t ch_list = LD64(udm + 0x30ull);  // UserDataManager.OwnedCharacterList
    if (!ff_pr_ptr_valid(ch_list)) return;
    uint64_t ch_items = LD64(ch_list + 0x10ull);
    int32_t ch_cnt = (int32_t)LD32(ch_list + 0x18ull);
    if (!ff_pr_ptr_valid(ch_items) || ch_cnt <= 0 || ch_cnt > 16) return;

    const uint64_t dict_off = is_ff1 ? 0x150ull : 0x158ull;  // PlayerCharacterParameter.CurrentMpCountList
    const uint64_t max_fn_addr = is_ff1 ? 0x7102af2d20ull : 0x7102aa4090ull;  // ConfirmedMaxMpCount(level)
    GuestFn fn_max_mp = ff_resolve_addr(max_fn_addr);
    if (!fn_max_mp) return;

    Cpu sv = *c;
    int restored = 0;
    for (int32_t ci = 0; ci < ch_cnt; ci++) {
        uint64_t owner = LD64(ch_items + 0x20ull + (uint64_t)ci * 8ull);
        if (!ff_pr_ptr_valid(owner)) continue;
        uint64_t param = LD64(owner + 0x78ull);  // OwnedCharacterData.parameter
        if (!ff_pr_ptr_valid(param)) continue;
        uint64_t dict = LD64(param + dict_off);
        if (!ff_pr_ptr_valid(dict)) continue;
        uint64_t entries = LD64(dict + 0x18ull);
        int32_t count = (int32_t)LD32(dict + 0x20ull);
        if (!ff_pr_ptr_valid(entries) || count <= 0 || count > 32) continue;
        for (int32_t i = 0; i < count; i++) {
            uint64_t ent = entries + 0x20ull + (uint64_t)i * 16ull;
            int32_t hc = (int32_t)LD32(ent + 0x00ull);
            if (hc < 0) continue;
            int32_t lv = (int32_t)LD32(ent + 0x08ull);
            int32_t cur = (int32_t)LD32(ent + 0x0cull);
            if (lv < 1 || lv > 8 || cur < 0) continue;
            *c = sv;
            c->x[0] = param;
            c->x[1] = (uint32_t)lv;
            c->x[2] = 0;
            c->pc = max_fn_addr;
            fn_max_mp(c);
            int32_t max_v = (int32_t)c->x[0];
            if (max_v > 0 && max_v <= 99 && cur < max_v) {
                ST32(ent + 0x0cull, (uint32_t)(cur + 1));
                restored++;
            }
        }
    }
    *c = sv;
    if (restored > 0) {
        LOG("[ff-mod] Restored +1 spell charge on %d slot(s) after battle\n", restored);
    }
}

static void ff_map_ui_update_hook(Cpu *c, uint64_t addr) {
    GuestFn orig = ff_resolve_addr(addr);
    if (!orig) return;
    const FfPrProfile *prof = ff_pr_active_profile();
    if (prof && prof->map_ui_update == addr) {
        extern void prism_menu_set_load_game_open(bool open);
        prism_menu_set_load_game_open(false);
        ff5_update_intro_turbo_pause(g_ff_pr_user_data_mgr);
        if ((ff_pr_is_game(FF_PR_GAME_FF1) || ff_pr_is_game(FF_PR_GAME_FF3)) &&
            __atomic_exchange_n(&g_ff13_spell_restore_pending, 0, __ATOMIC_ACQ_REL)) {
            ff13_restore_spell_charges(c);
        }
        if (ff_pr_is_game(FF_PR_GAME_FF5) &&
            __atomic_exchange_n(&g_ff5_job_check_pending, 0, __ATOMIC_ACQ_REL)) {
            ff5_check_job_mastered(c, 1);
        }
        if (__atomic_exchange_n(&g_bestiary_refresh_pending, 0, __ATOMIC_ACQ_REL) &&
            ff_is_guest_ptr(g_ff_pr_user_data_mgr)) {
            ff_bestiary_refresh(c, g_ff_pr_user_data_mgr, 1);
        }
        if (ff_pr_is_game(FF_PR_GAME_FF6)) {
            if (__atomic_exchange_n(&g_ff6_esper_check_pending, 0, __ATOMIC_ACQ_REL)) {
                ff6_check_esper_mastered(c, 1);
            }
            static uint32_t s_rage_tick = 0;
            if ((s_rage_tick++ % 15u) == 0u) {
                ff6_rage_refresh(c);
            }
        }
    }
    orig(c);
}

static void ff_battle_menu_update_hook(Cpu *c, uint64_t addr) {
    GuestFn orig = ff_resolve_addr(addr);
    if (!orig) return;
    const FfPrProfile *prof = ff_pr_active_profile();
    uint64_t self = c->x[0];
    if (prof && (prof->battle_cmd_update == addr || prof->battle_target_update == addr ||
                 prof->battle_item_update == addr ||
                 (prof->result_ui_update == addr && g_battle_se_stopped_for_battle))) {
        extern void prism_menu_notify_battle_menu_active(void);
        prism_menu_notify_battle_menu_active();
    }
    orig(c);
    // Read the currently *hovered* command (contentList[selectCursor.Index].TargetCommand)
    // instead of SelectedCommand (+0x20), because SelectedCommand stays stale after canceling
    // out of enemy target selection and isn't updated while simply moving the cursor.
    // Guard with stateMachine.current.Tag == Normal (1 in FF1-3, 2 in FF4-6; 0 = None/inactive)
    // so we never clobber an active spell/item/attack badge during submenus or target selection.
    if (prof && prof->battle_cmd_update == addr && ff_is_guest_ptr(self) &&
        !__atomic_load_n(&g_ff_submenu_open, __ATOMIC_RELAXED)) {
        uint64_t sm = LD64(self + 0x48ull);
        uint64_t cur_st = ff_is_guest_ptr(sm) ? LD64(sm + 0x10ull) : 0;
        int32_t st_tag = ff_is_guest_ptr(cur_st) ? (int32_t)LD32(cur_st + 0x10u) : 0;
        const int32_t normal_st = (prof->id && (strcmp(prof->id, "ff1") == 0 ||
                                                strcmp(prof->id, "ff2") == 0 ||
                                                strcmp(prof->id, "ff3") == 0)) ? 1 : 2;
        if (st_tag != normal_st) return;
        int32_t hovered_id = ff_read_hovered_cmd_id(self);
        if (hovered_id == 1) {
            uint64_t char_data = LD64(self + 0x50ull);
            uint32_t wmask = ff_read_equipped_weapon_attr_mask(char_data, prof);
            if (ff_pr_is_game(FF_PR_GAME_FF5)) {
                wmask |= ff5_lookup_magic_sword_attr_mask(char_data);
            }
            __atomic_store_n(&g_ff_selected_src, FF_SEL_ATTACK, __ATOMIC_RELAXED);
            ff_set_selected_mask(wmask, "attack_hover");
            ff_set_selected_cond_mask(0u, "attack_hover");
        } else if (hovered_id > 0) {
            int src = __atomic_load_n(&g_ff_selected_src, __ATOMIC_RELAXED);
            if (src == FF_SEL_ATTACK || g_ff_selected_attr_mask != 0u || g_ff_selected_cond_mask != 0u) {
                __atomic_store_n(&g_ff_selected_src, FF_SEL_NONE, __ATOMIC_RELAXED);
                ff_set_selected_mask(0u, "cmd_hover");
                ff_set_selected_cond_mask(0u, "cmd_hover");
            }
        }
    }
}

__attribute__((visibility("default"))) void f_7102b28a30(Cpu *c) { ff_menu_mgr_update_hook(c, 0x7102b28a30ull); }     // FF1 MenuManager::UpdateController
__attribute__((visibility("default"))) void f_7102b99290(Cpu *c) { ff_shop_ctrl_update_hook(c, 0x7102b99290ull); }    // FF1 ShopController::UpdateController
__attribute__((visibility("default"))) void f_7102d074f0(Cpu *c) { ff_battle_menu_update_hook(c, 0x7102d074f0ull); }  // FF1 BattleCommandSelectController::UpdateController
__attribute__((visibility("default"))) void f_7102a3fd00(Cpu *c) { ff_battle_menu_update_hook(c, 0x7102a3fd00ull); }  // FF1 BattleTargetSelectController::UpdateController
__attribute__((visibility("default"))) void f_7102eec6a0(Cpu *c) { ff_battle_menu_update_hook(c, 0x7102eec6a0ull); }  // FF1 BattleItemInfomationController::UpdateController

__attribute__((visibility("default"))) void f_7102bb5710(Cpu *c) { ff_menu_mgr_update_hook(c, 0x7102bb5710ull); }     // FF2
__attribute__((visibility("default"))) void f_7102972fa0(Cpu *c) { ff_shop_ctrl_update_hook(c, 0x7102972fa0ull); }    // FF2
__attribute__((visibility("default"))) void f_7102950d80(Cpu *c) { ff_battle_menu_update_hook(c, 0x7102950d80ull); }  // FF2
__attribute__((visibility("default"))) void f_7102fa1430(Cpu *c) { ff_battle_menu_update_hook(c, 0x7102fa1430ull); }  // FF2
__attribute__((visibility("default"))) void f_710308eec0(Cpu *c) { ff_battle_menu_update_hook(c, 0x710308eec0ull); }  // FF2

__attribute__((visibility("default"))) void f_7102af3bf0(Cpu *c) { ff_menu_mgr_update_hook(c, 0x7102af3bf0ull); }     // FF3
__attribute__((visibility("default"))) void f_7102ae38f0(Cpu *c) { ff_shop_ctrl_update_hook(c, 0x7102ae38f0ull); }    // FF3
__attribute__((visibility("default"))) void f_7102d4a320(Cpu *c) { ff_battle_menu_update_hook(c, 0x7102d4a320ull); }  // FF3
__attribute__((visibility("default"))) void f_7102b8c3c0(Cpu *c) { ff_battle_menu_update_hook(c, 0x7102b8c3c0ull); }  // FF3
__attribute__((visibility("default"))) void f_7102f52a70(Cpu *c) { ff_battle_menu_update_hook(c, 0x7102f52a70ull); }  // FF3

__attribute__((visibility("default"))) void f_710306be60(Cpu *c) { ff_menu_mgr_update_hook(c, 0x710306be60ull); }     // FF4
__attribute__((visibility("default"))) void f_7102a40e70(Cpu *c) { ff_shop_ctrl_update_hook(c, 0x7102a40e70ull); }    // FF4
__attribute__((visibility("default"))) void f_7102989c00(Cpu *c) { ff_battle_menu_update_hook(c, 0x7102989c00ull); }  // FF4
__attribute__((visibility("default"))) void f_7102df4e20(Cpu *c) { ff_battle_menu_update_hook(c, 0x7102df4e20ull); }  // FF4
__attribute__((visibility("default"))) void f_7102ff2bd0(Cpu *c) { ff_battle_menu_update_hook(c, 0x7102ff2bd0ull); }  // FF4

__attribute__((visibility("default"))) void f_7102d4f280(Cpu *c) { ff_menu_mgr_update_hook(c, 0x7102d4f280ull); }     // FF5
__attribute__((visibility("default"))) void f_7103067180(Cpu *c) { ff_shop_ctrl_update_hook(c, 0x7103067180ull); }    // FF5
__attribute__((visibility("default"))) void f_7102af3590(Cpu *c) { ff_battle_menu_update_hook(c, 0x7102af3590ull); }  // FF5
__attribute__((visibility("default"))) void f_7102a92950(Cpu *c) { ff_battle_menu_update_hook(c, 0x7102a92950ull); }  // FF5
__attribute__((visibility("default"))) void f_71031ab510(Cpu *c) { ff_battle_menu_update_hook(c, 0x71031ab510ull); }  // FF5

__attribute__((visibility("default"))) void f_7103298fe0(Cpu *c) { ff_menu_mgr_update_hook(c, 0x7103298fe0ull); }     // FF6
__attribute__((visibility("default"))) void f_7103353a90(Cpu *c) { ff_shop_ctrl_update_hook(c, 0x7103353a90ull); }    // FF6
__attribute__((visibility("default"))) void f_710309f2a0(Cpu *c) { ff_battle_menu_update_hook(c, 0x710309f2a0ull); }  // FF6
__attribute__((visibility("default"))) void f_710299edc0(Cpu *c) { ff_battle_menu_update_hook(c, 0x710299edc0ull); }  // FF6
__attribute__((visibility("default"))) void f_710327b310(Cpu *c) { ff_battle_menu_update_hook(c, 0x710327b310ull); }  // FF6

__attribute__((visibility("default"))) void f_710308c4b0(Cpu *c) { ff_battle_menu_update_hook(c, 0x710308c4b0ull); }  // FF1 ResultUIManager::UpdateController
__attribute__((visibility("default"))) void f_7103118760(Cpu *c) { ff_battle_menu_update_hook(c, 0x7103118760ull); }  // FF2 ResultUIManager::UpdateController
__attribute__((visibility("default"))) void f_7103080030(Cpu *c) { ff_battle_menu_update_hook(c, 0x7103080030ull); }  // FF3 ResultUIManager::UpdateController
__attribute__((visibility("default"))) void f_71030d6bd0(Cpu *c) { ff_battle_menu_update_hook(c, 0x71030d6bd0ull); }  // FF4 ResultUIManager::UpdateController
__attribute__((visibility("default"))) void f_7103010010(Cpu *c) { ff_battle_menu_update_hook(c, 0x7103010010ull); }  // FF5 ResultUIManager::UpdateController
__attribute__((visibility("default"))) void f_7103020a90(Cpu *c) { ff_battle_menu_update_hook(c, 0x7103020a90ull); }  // FF6 ResultUIManager::UpdateController

static void ff_battle_pause_update_hook(Cpu *c, uint64_t addr) {
    GuestFn orig = ff_resolve_addr(addr);
    if (!orig) return;
    const FfPrProfile *prof = ff_pr_active_profile();
    uint64_t self = c->x[0];
    if (prof && prof->battle_pause_update == addr && ff_is_guest_ptr(self)) {
        extern void prism_menu_notify_battle_pause_active(bool active);
        prism_menu_notify_battle_pause_active(LD8(self + 0x71) != 0);
    }
    orig(c);
}

__attribute__((visibility("default"))) void f_7102d90830(Cpu *c) { ff_battle_pause_update_hook(c, 0x7102d90830ull); }  // FF1 BattlePauseController::UpdateSelect
__attribute__((visibility("default"))) void f_7102cdd210(Cpu *c) { ff_battle_pause_update_hook(c, 0x7102cdd210ull); }  // FF2 BattlePauseController::UpdateSelect
__attribute__((visibility("default"))) void f_7102ca3650(Cpu *c) { ff_battle_pause_update_hook(c, 0x7102ca3650ull); }  // FF3 BattlePauseController::UpdateSelect
__attribute__((visibility("default"))) void f_7102ccd760(Cpu *c) { ff_battle_pause_update_hook(c, 0x7102ccd760ull); }  // FF4 BattlePauseController::UpdateSelect
__attribute__((visibility("default"))) void f_7102ff0170(Cpu *c) { ff_battle_pause_update_hook(c, 0x7102ff0170ull); }  // FF5 BattlePauseController::UpdateSelect
__attribute__((visibility("default"))) void f_7102ef9f40(Cpu *c) { ff_battle_pause_update_hook(c, 0x7102ef9f40ull); }  // FF6 BattlePauseController::UpdateSelect

// Guard EntityMeshRenderer::get_material() against destroyed native Renderer objects
// during battle-to-title teardown (prevents uncaught NullReferenceException in EffectReaction::End).
static void ff_entity_get_material_hook(Cpu *c, uint64_t addr) {
    GuestFn orig = ff_resolve_addr(addr);
    if (!orig) return;
    const FfPrProfile *prof = ff_pr_active_profile();
    if (prof && prof->entity_get_material == addr && prof->entity_renderer_off) {
        uint64_t self = c->x[0];
        if (!ff_is_guest_ptr(self)) {
            c->x[0] = 0;
            return;
        }
        uint64_t renderer = LD64(self + prof->entity_renderer_off);
        if (!ff_is_guest_ptr(renderer) || LD64(renderer + 0x10) == 0) {
            c->x[0] = 0;
            return;
        }
    }
    orig(c);
}

__attribute__((visibility("default"))) void f_7103021970(Cpu *c) { ff_entity_get_material_hook(c, 0x7103021970ull); }  // FF1 EntityMeshRenderer::get_material
__attribute__((visibility("default"))) void f_7102f19050(Cpu *c) { ff_entity_get_material_hook(c, 0x7102f19050ull); }  // FF2 EntityMeshRenderer::get_material
__attribute__((visibility("default"))) void f_7102e5c2f0(Cpu *c) { ff_entity_get_material_hook(c, 0x7102e5c2f0ull); }  // FF3 EntityMeshRenderer::get_material
__attribute__((visibility("default"))) void f_7102c59de0(Cpu *c) { ff_entity_get_material_hook(c, 0x7102c59de0ull); }  // FF4 EntityMeshRenderer::get_material
__attribute__((visibility("default"))) void f_7102f1d660(Cpu *c) { ff_entity_get_material_hook(c, 0x7102f1d660ull); }  // FF5 EntityMeshRenderer::get_material
__attribute__((visibility("default"))) void f_7102cc6e80(Cpu *c) { ff_entity_get_material_hook(c, 0x7102cc6e80ull); }  // FF6 EntityMeshRenderer::get_material

static int ff_emr_is_dead(uint64_t emr, uint32_t renderer_off) {
    if (!ff_is_guest_ptr(emr)) return 0;
    if (LD64(emr + 0x10) == 0) return 1;
    uint64_t renderer = LD64(emr + renderer_off);
    if (ff_is_guest_ptr(renderer) && LD64(renderer + 0x10) == 0) return 1;
    return 0;
}

static int ff_emr_array_has_dead(uint64_t arr, uint32_t renderer_off) {
    if (!ff_is_guest_ptr(arr)) return 0;
    uint32_t len = LD32(arr + 0x18);
    if (len > 64u) return 0;
    for (uint32_t i = 0; i < len; i++) {
        if (ff_emr_is_dead(LD64(arr + 0x20 + (uint64_t)i * 8u), renderer_off)) return 1;
    }
    return 0;
}

// Guard EffectReaction::End() when target renderers are already destroyed during
// battle-to-title teardown (avoids StopDamageColorShader(null) / get_material crash).
static void ff_effect_reaction_end_hook(Cpu *c, uint64_t addr) {
    GuestFn orig = ff_resolve_addr(addr);
    if (!orig) return;
    const FfPrProfile *prof = ff_pr_active_profile();
    if (prof && prof->effect_reaction_end == addr &&
        prof->effect_attack_renderer_off && prof->entity_renderer_off) {
        uint64_t self = c->x[0];
        if (!ff_is_guest_ptr(self)) return;
        uint32_t ar_off = prof->effect_attack_renderer_off;
        uint32_t r_off = prof->entity_renderer_off;
        if (ff_emr_is_dead(LD64(self + ar_off), r_off) ||
            ff_emr_array_has_dead(LD64(self + ar_off + 8u), r_off) ||
            ff_emr_array_has_dead(LD64(self + ar_off + 16u), r_off)) {
            return;
        }
    }
    orig(c);
}

__attribute__((visibility("default"))) void f_710317b540(Cpu *c) { ff_effect_reaction_end_hook(c, 0x710317b540ull); }  // FF1 EffectReaction::End
__attribute__((visibility("default"))) void f_7102fd3ac0(Cpu *c) { ff_effect_reaction_end_hook(c, 0x7102fd3ac0ull); }  // FF2 EffectReaction::End
__attribute__((visibility("default"))) void f_71032ce130(Cpu *c) { ff_effect_reaction_end_hook(c, 0x71032ce130ull); }  // FF3 EffectReaction::End
__attribute__((visibility("default"))) void f_7102eee620(Cpu *c) { ff_effect_reaction_end_hook(c, 0x7102eee620ull); }  // FF4 EffectReaction::End
__attribute__((visibility("default"))) void f_71036486d0(Cpu *c) { ff_effect_reaction_end_hook(c, 0x71036486d0ull); }  // FF5 EffectReaction::End
__attribute__((visibility("default"))) void f_71036300c0(Cpu *c) { ff_effect_reaction_end_hook(c, 0x71036300c0ull); }  // FF6 EffectReaction::End

__attribute__((visibility("default"))) void f_7102d79100(Cpu *c) { ff_overlay_menu_update_hook(c, 0x7102d79100ull); }  // FF1 TitleMenuCommandController::UpdateController
__attribute__((visibility("default"))) void f_7102f55730(Cpu *c) { ff_overlay_menu_update_hook(c, 0x7102f55730ull); }  // FF1 SaveWindowManager::UpdateController
__attribute__((visibility("default"))) void f_7102fb0ee0(Cpu *c) { ff_overlay_menu_update_hook(c, 0x7102fb0ee0ull); }  // FF2
__attribute__((visibility("default"))) void f_7102c376e0(Cpu *c) { ff_overlay_menu_update_hook(c, 0x7102c376e0ull); }  // FF2
__attribute__((visibility("default"))) void f_7102fbe250(Cpu *c) { ff_overlay_menu_update_hook(c, 0x7102fbe250ull); }  // FF3
__attribute__((visibility("default"))) void f_7102d3bca0(Cpu *c) { ff_overlay_menu_update_hook(c, 0x7102d3bca0ull); }  // FF3
__attribute__((visibility("default"))) void f_7102f15920(Cpu *c) { ff_overlay_menu_update_hook(c, 0x7102f15920ull); }  // FF4
__attribute__((visibility("default"))) void f_7102d71a10(Cpu *c) { ff_overlay_menu_update_hook(c, 0x7102d71a10ull); }  // FF4
__attribute__((visibility("default"))) void f_7102ea2820(Cpu *c) { ff_overlay_menu_update_hook(c, 0x7102ea2820ull); }  // FF5
__attribute__((visibility("default"))) void f_7102ecfc10(Cpu *c) { ff_overlay_menu_update_hook(c, 0x7102ecfc10ull); }  // FF5
__attribute__((visibility("default"))) void f_7102e114f0(Cpu *c) { ff_overlay_menu_update_hook(c, 0x7102e114f0ull); }  // FF6
__attribute__((visibility("default"))) void f_7103115de0(Cpu *c) { ff_overlay_menu_update_hook(c, 0x7103115de0ull); }  // FF6

__attribute__((visibility("default"))) void f_7102d7d210(Cpu *c) { ff_overlay_menu_update_hook(c, 0x7102d7d210ull); }  // FF1 TitleWindowController::Update
__attribute__((visibility("default"))) void f_7102fb4ff0(Cpu *c) { ff_overlay_menu_update_hook(c, 0x7102fb4ff0ull); }  // FF2
__attribute__((visibility("default"))) void f_7102fc2360(Cpu *c) { ff_overlay_menu_update_hook(c, 0x7102fc2360ull); }  // FF3
__attribute__((visibility("default"))) void f_7102f19900(Cpu *c) { ff_overlay_menu_update_hook(c, 0x7102f19900ull); }  // FF4
__attribute__((visibility("default"))) void f_7102ea6ca0(Cpu *c) { ff_overlay_menu_update_hook(c, 0x7102ea6ca0ull); }  // FF5
__attribute__((visibility("default"))) void f_7102e15970(Cpu *c) { ff_overlay_menu_update_hook(c, 0x7102e15970ull); }  // FF6

__attribute__((visibility("default"))) void f_7102facd20(Cpu *c) { ff_overlay_menu_update_hook(c, 0x7102facd20ull); }  // FF1 PartySettingManager::UpdateController
__attribute__((visibility("default"))) void f_7102f2df40(Cpu *c) { ff_overlay_menu_update_hook(c, 0x7102f2df40ull); }  // FF2
__attribute__((visibility("default"))) void f_7102e5e670(Cpu *c) { ff_overlay_menu_update_hook(c, 0x7102e5e670ull); }  // FF3
__attribute__((visibility("default"))) void f_71030a96f0(Cpu *c) { ff_overlay_menu_update_hook(c, 0x71030a96f0ull); }  // FF4
__attribute__((visibility("default"))) void f_710317d520(Cpu *c) { ff_overlay_menu_update_hook(c, 0x710317d520ull); }  // FF5
__attribute__((visibility("default"))) void f_710316e240(Cpu *c) { ff_overlay_menu_update_hook(c, 0x710316e240ull); }  // FF6

__attribute__((visibility("default"))) void f_7102cc4c90(Cpu *c) { ff_overlay_menu_update_hook(c, 0x7102cc4c90ull); }  // FF1 GpsMenuUIManager::UpdateController
__attribute__((visibility("default"))) void f_7102dc3c50(Cpu *c) { ff_overlay_menu_update_hook(c, 0x7102dc3c50ull); }  // FF2
__attribute__((visibility("default"))) void f_710296e570(Cpu *c) { ff_overlay_menu_update_hook(c, 0x710296e570ull); }  // FF3
__attribute__((visibility("default"))) void f_7102d0bbb0(Cpu *c) { ff_overlay_menu_update_hook(c, 0x7102d0bbb0ull); }  // FF4
__attribute__((visibility("default"))) void f_7102f66310(Cpu *c) { ff_overlay_menu_update_hook(c, 0x7102f66310ull); }  // FF5
__attribute__((visibility("default"))) void f_7102c556b0(Cpu *c) { ff_overlay_menu_update_hook(c, 0x7102c556b0ull); }  // FF6

__attribute__((visibility("default"))) void f_7102ad2eb0(Cpu *c) { ff_overlay_menu_update_hook(c, 0x7102ad2eb0ull); }  // FF1 ExpandMinimapUIManager::UpdateController
__attribute__((visibility("default"))) void f_7102c45350(Cpu *c) { ff_overlay_menu_update_hook(c, 0x7102c45350ull); }  // FF2
__attribute__((visibility("default"))) void f_7102949680(Cpu *c) { ff_overlay_menu_update_hook(c, 0x7102949680ull); }  // FF3
__attribute__((visibility("default"))) void f_7102d2ea90(Cpu *c) { ff_overlay_menu_update_hook(c, 0x7102d2ea90ull); }  // FF4
__attribute__((visibility("default"))) void f_7102d95a70(Cpu *c) { ff_overlay_menu_update_hook(c, 0x7102d95a70ull); }  // FF5
__attribute__((visibility("default"))) void f_7102b99100(Cpu *c) { ff_overlay_menu_update_hook(c, 0x7102b99100ull); }  // FF6

__attribute__((visibility("default"))) void f_7102df3aa0(Cpu *c) { ff_overlay_menu_update_hook(c, 0x7102df3aa0ull); }  // FF1 FieldHelpController::UpdateController
__attribute__((visibility("default"))) void f_7102e42440(Cpu *c) { ff_overlay_menu_update_hook(c, 0x7102e42440ull); }  // FF2
__attribute__((visibility("default"))) void f_7102dc6950(Cpu *c) { ff_overlay_menu_update_hook(c, 0x7102dc6950ull); }  // FF3
__attribute__((visibility("default"))) void f_7102e62cc0(Cpu *c) { ff_overlay_menu_update_hook(c, 0x7102e62cc0ull); }  // FF4
__attribute__((visibility("default"))) void f_7102f86cb0(Cpu *c) { ff_overlay_menu_update_hook(c, 0x7102f86cb0ull); }  // FF5
__attribute__((visibility("default"))) void f_71030571c0(Cpu *c) { ff_overlay_menu_update_hook(c, 0x71030571c0ull); }  // FF6

__attribute__((visibility("default"))) void f_7102b388b0(Cpu *c) { ff_overlay_menu_update_hook(c, 0x7102b388b0ull); }  // FF1 MessageSelectWindowManager::UpdateController
__attribute__((visibility("default"))) void f_7102bc5590(Cpu *c) { ff_overlay_menu_update_hook(c, 0x7102bc5590ull); }  // FF2
__attribute__((visibility("default"))) void f_7102b03ae0(Cpu *c) { ff_overlay_menu_update_hook(c, 0x7102b03ae0ull); }  // FF3
__attribute__((visibility("default"))) void f_7102e03fd0(Cpu *c) { ff_overlay_menu_update_hook(c, 0x7102e03fd0ull); }  // FF4
__attribute__((visibility("default"))) void f_7103226020(Cpu *c) { ff_overlay_menu_update_hook(c, 0x7103226020ull); }  // FF5
__attribute__((visibility("default"))) void f_7102e813e0(Cpu *c) { ff_overlay_menu_update_hook(c, 0x7102e813e0ull); }  // FF6

__attribute__((visibility("default"))) void f_7102b2bed0(Cpu *c) { ff_overlay_menu_update_hook(c, 0x7102b2bed0ull); }  // FF1 MessageChoiceWindowManager::UpdateController
__attribute__((visibility("default"))) void f_7102bb8bb0(Cpu *c) { ff_overlay_menu_update_hook(c, 0x7102bb8bb0ull); }  // FF2
__attribute__((visibility("default"))) void f_7102af7070(Cpu *c) { ff_overlay_menu_update_hook(c, 0x7102af7070ull); }  // FF3
__attribute__((visibility("default"))) void f_710306f5a0(Cpu *c) { ff_overlay_menu_update_hook(c, 0x710306f5a0ull); }  // FF4
__attribute__((visibility("default"))) void f_7102d52f60(Cpu *c) { ff_overlay_menu_update_hook(c, 0x7102d52f60ull); }  // FF5
__attribute__((visibility("default"))) void f_710329ce90(Cpu *c) { ff_overlay_menu_update_hook(c, 0x710329ce90ull); }  // FF6

__attribute__((visibility("default"))) void f_7102b8c100(Cpu *c) { ff_overlay_menu_update_hook(c, 0x7102b8c100ull); }  // FF1 SelectFieldContentControllerBase::UpdateStateMachine
__attribute__((visibility("default"))) void f_7102964fd0(Cpu *c) { ff_overlay_menu_update_hook(c, 0x7102964fd0ull); }  // FF2
__attribute__((visibility("default"))) void f_7102ad60e0(Cpu *c) { ff_overlay_menu_update_hook(c, 0x7102ad60e0ull); }  // FF3
__attribute__((visibility("default"))) void f_7102a335c0(Cpu *c) { ff_overlay_menu_update_hook(c, 0x7102a335c0ull); }  // FF4
__attribute__((visibility("default"))) void f_7102c34030(Cpu *c) { ff_overlay_menu_update_hook(c, 0x7102c34030ull); }  // FF5
__attribute__((visibility("default"))) void f_7102b6f500(Cpu *c) { ff_overlay_menu_update_hook(c, 0x7102b6f500ull); }  // FF6

__attribute__((visibility("default"))) void f_7102821b50(Cpu *c) { ff_load_game_set_active_hook(c, 0x7102821b50ull); }  // FF1 LoadGameWindowController::SetActive
__attribute__((visibility("default"))) void f_710287aa60(Cpu *c) { ff_load_game_set_active_hook(c, 0x710287aa60ull); }  // FF2
__attribute__((visibility("default"))) void f_71028e4f90(Cpu *c) { ff_load_game_set_active_hook(c, 0x71028e4f90ull); }  // FF3
__attribute__((visibility("default"))) void f_7102d1c240(Cpu *c) { ff_load_game_set_active_hook(c, 0x7102d1c240ull); }  // FF4
__attribute__((visibility("default"))) void f_7102d86800(Cpu *c) { ff_load_game_set_active_hook(c, 0x7102d86800ull); }  // FF5
__attribute__((visibility("default"))) void f_7102f52410(Cpu *c) { ff_load_game_set_active_hook(c, 0x7102f52410ull); }  // FF6

__attribute__((visibility("default"))) void f_7102e56840(Cpu *c) { ff_map_ui_update_hook(c, 0x7102e56840ull); }  // FF1 MapUIManager::UpdateController
__attribute__((visibility("default"))) void f_7102e5cc50(Cpu *c) { ff_map_ui_update_hook(c, 0x7102e5cc50ull); }  // FF2
__attribute__((visibility("default"))) void f_7102ce3a30(Cpu *c) { ff_map_ui_update_hook(c, 0x7102ce3a30ull); }  // FF3
__attribute__((visibility("default"))) void f_7102962920(Cpu *c) { ff_map_ui_update_hook(c, 0x7102962920ull); }  // FF4
__attribute__((visibility("default"))) void f_7102e33e40(Cpu *c) { ff_map_ui_update_hook(c, 0x7102e33e40ull); }  // FF5
__attribute__((visibility("default"))) void f_7102e31e80(Cpu *c) { ff_map_ui_update_hook(c, 0x7102e31e80ull); }  // FF6

__attribute__((visibility("default"))) void f_7102d2b8d0(Cpu *c) { ff_ability_set_desc_hook(c, 0x7102d2b8d0ull); }        // FF1
__attribute__((visibility("default"))) void f_7102daa4d0(Cpu *c) { ff_ability_close_hook(c, 0x7102daa4d0ull); }           // FF1
__attribute__((visibility("default"))) void f_7102d07ff0(Cpu *c) { ff_battle_cmd_normal_init_hook(c, 0x7102d07ff0ull); }  // FF1
__attribute__((visibility("default"))) void f_7102a3da80(Cpu *c) { ff_target_set_ability_hook(c, 0x7102a3da80ull); }      // FF1
__attribute__((visibility("default"))) void f_7102a3e860(Cpu *c) { ff_target_reset_hook(c, 0x7102a3e860ull); }            // FF1

__attribute__((visibility("default"))) void f_7102b893f0(Cpu *c) { ff_ability_set_desc_hook(c, 0x7102b893f0ull); }        // FF2
__attribute__((visibility("default"))) void f_710293a6a0(Cpu *c) { ff_ability_close_hook(c, 0x710293a6a0ull); }           // FF2
__attribute__((visibility("default"))) void f_7102951880(Cpu *c) { ff_battle_cmd_normal_init_hook(c, 0x7102951880ull); }  // FF2
__attribute__((visibility("default"))) void f_7102f9f050(Cpu *c) { ff_target_set_ability_hook(c, 0x7102f9f050ull); }      // FF2
__attribute__((visibility("default"))) void f_7102f9fe30(Cpu *c) { ff_target_reset_hook(c, 0x7102f9fe30ull); }            // FF2

__attribute__((visibility("default"))) void f_7102cd1d00(Cpu *c) { ff_ability_set_desc_hook(c, 0x7102cd1d00ull); }        // FF3
__attribute__((visibility("default"))) void f_7102eafb70(Cpu *c) { ff_ability_close_hook(c, 0x7102eafb70ull); }           // FF3
__attribute__((visibility("default"))) void f_7102d4ae20(Cpu *c) { ff_battle_cmd_normal_init_hook(c, 0x7102d4ae20ull); }  // FF3
__attribute__((visibility("default"))) void f_7102b89fe0(Cpu *c) { ff_target_set_ability_hook(c, 0x7102b89fe0ull); }      // FF3
__attribute__((visibility("default"))) void f_7102b8ae00(Cpu *c) { ff_target_reset_hook(c, 0x7102b8ae00ull); }            // FF3

__attribute__((visibility("default"))) void f_7102becab0(Cpu *c) { ff_ability_set_desc_hook(c, 0x7102becab0ull); }        // FF4
__attribute__((visibility("default"))) void f_71029727d0(Cpu *c) { ff_ability_close_hook(c, 0x71029727d0ull); }           // FF4
__attribute__((visibility("default"))) void f_710298a900(Cpu *c) { ff_battle_cmd_normal_init_hook(c, 0x710298a900ull); }  // FF4
__attribute__((visibility("default"))) void f_7102df2870(Cpu *c) { ff_target_set_ability_hook(c, 0x7102df2870ull); }      // FF4
__attribute__((visibility("default"))) void f_7102df37f0(Cpu *c) { ff_target_reset_hook(c, 0x7102df37f0ull); }            // FF4

__attribute__((visibility("default"))) void f_7103105350(Cpu *c) { ff_ability_set_desc_hook(c, 0x7103105350ull); }        // FF5 BQAI::SetDescriptionText
__attribute__((visibility("default"))) void f_7102ca77b0(Cpu *c) { ff_ability_close_hook(c, 0x7102ca77b0ull); }           // FF5 BattleAbilityInfomationControllerBase::Close
__attribute__((visibility("default"))) void f_7102af43a0(Cpu *c) { ff_battle_cmd_normal_init_hook(c, 0x7102af43a0ull); }  // FF5 BattleCommandSelectController::NormalInit
__attribute__((visibility("default"))) void f_7102a90410(Cpu *c) { ff_target_set_ability_hook(c, 0x7102a90410ull); }      // FF5 BattleTargetSelectController::set_TargetAbility
__attribute__((visibility("default"))) void f_7102a911b0(Cpu *c) { ff_target_reset_hook(c, 0x7102a911b0ull); }            // FF5 BattleTargetSelectController::Reset

__attribute__((visibility("default"))) void f_71033346a0(Cpu *c) { ff_ability_set_desc_hook(c, 0x71033346a0ull); }        // FF6 BQAI::SetDescriptionText
__attribute__((visibility("default"))) void f_71033387c0(Cpu *c) { ff_ability_close_hook(c, 0x71033387c0ull); }           // FF6 BQAI::Close
__attribute__((visibility("default"))) void f_71030a0060(Cpu *c) { ff_battle_cmd_normal_init_hook(c, 0x71030a0060ull); }  // FF6 BattleCommandSelectController::NormalInit
__attribute__((visibility("default"))) void f_710299c120(Cpu *c) { ff_target_set_ability_hook(c, 0x710299c120ull); }      // FF6 BattleTargetSelectController::set_TargetAbility
__attribute__((visibility("default"))) void f_710299d340(Cpu *c) { ff_target_reset_hook(c, 0x710299d340ull); }            // FF6 BattleTargetSelectController::Reset

__attribute__((visibility("default"))) void f_7102eedae0(Cpu *c) { ff_item_set_desc_idx_hook(c, 0x7102eedae0ull); }       // FF1 BattleItemInfomationController::SetDescription
__attribute__((visibility("default"))) void f_7102eee280(Cpu *c) { ff_item_equip_set_desc_idx_hook(c, 0x7102eee280ull); } // FF1 BattleItemInfomationController::SetEquipDescription
__attribute__((visibility("default"))) void f_7103090a60(Cpu *c) { ff_item_equip_set_desc_idx_hook(c, 0x7103090a60ull); } // FF2 BattleItemInfomationController::SetEquipDescription
__attribute__((visibility("default"))) void f_7102f546a0(Cpu *c) { ff_item_equip_set_desc_idx_hook(c, 0x7102f546a0ull); } // FF3 BattleItemInfomationController::SetEquipDescription
__attribute__((visibility("default"))) void f_7102ff47f0(Cpu *c) { ff_item_equip_set_desc_idx_hook(c, 0x7102ff47f0ull); } // FF4 BattleItemInfomationController::SetEquipDescription
__attribute__((visibility("default"))) void f_71031ad2b0(Cpu *c) { ff_item_equip_set_desc_idx_hook(c, 0x71031ad2b0ull); } // FF5 BattleItemInfomationController::SetEquipDescription
__attribute__((visibility("default"))) void f_710327d100(Cpu *c) { ff_item_equip_set_desc_idx_hook(c, 0x710327d100ull); } // FF6 BattleItemInfomationController::SetEquipDescription

__attribute__((visibility("default"))) void f_7102eee370(Cpu *c) { ff_item_set_desc_hook(c, 0x7102eee370ull); }           // FF1 BattleItemInfomationController::SetDescriptionMessage
__attribute__((visibility("default"))) void f_7102eeb8a0(Cpu *c) { ff_item_reset_hook(c, 0x7102eeb8a0ull); }              // FF1 BattleItemInfomationController::Reset
__attribute__((visibility("default"))) void f_71030902c0(Cpu *c) { ff_item_set_desc_idx_hook(c, 0x71030902c0ull); }       // FF2 BattleItemInfomationController::SetDescription
__attribute__((visibility("default"))) void f_7103090b40(Cpu *c) { ff_item_set_desc_hook(c, 0x7103090b40ull); }           // FF2 BattleItemInfomationController::SetDescriptionMessage
__attribute__((visibility("default"))) void f_710308e0e0(Cpu *c) { ff_item_reset_hook(c, 0x710308e0e0ull); }              // FF2 BattleItemInfomationController::Reset
__attribute__((visibility("default"))) void f_7102f53f00(Cpu *c) { ff_item_set_desc_idx_hook(c, 0x7102f53f00ull); }       // FF3 BattleItemInfomationController::SetDescription
__attribute__((visibility("default"))) void f_7102f54780(Cpu *c) { ff_item_set_desc_hook(c, 0x7102f54780ull); }           // FF3 BattleItemInfomationController::SetDescriptionMessage
__attribute__((visibility("default"))) void f_7102f51c90(Cpu *c) { ff_item_reset_hook(c, 0x7102f51c90ull); }              // FF3 BattleItemInfomationController::Reset
__attribute__((visibility("default"))) void f_7102ff4050(Cpu *c) { ff_item_set_desc_idx_hook(c, 0x7102ff4050ull); }       // FF4 BattleItemInfomationController::SetDescription
__attribute__((visibility("default"))) void f_7102ff48d0(Cpu *c) { ff_item_set_desc_hook(c, 0x7102ff48d0ull); }           // FF4 BattleItemInfomationController::SetDescriptionMessage
__attribute__((visibility("default"))) void f_7102ff1d70(Cpu *c) { ff_item_reset_hook(c, 0x7102ff1d70ull); }              // FF4 BattleItemInfomationController::Reset
__attribute__((visibility("default"))) void f_71031acae0(Cpu *c) { ff_item_set_desc_idx_hook(c, 0x71031acae0ull); }       // FF5 BattleItemInfomationController::SetDescription
__attribute__((visibility("default"))) void f_71031ad390(Cpu *c) { ff_item_set_desc_hook(c, 0x71031ad390ull); }           // FF5 BattleItemInfomationController::SetDescriptionMessage
__attribute__((visibility("default"))) void f_71031a9ec0(Cpu *c) { ff_item_reset_hook(c, 0x71031a9ec0ull); }              // FF5 BattleItemInfomationController::Reset
__attribute__((visibility("default"))) void f_710327c930(Cpu *c) { ff_item_set_desc_idx_hook(c, 0x710327c930ull); }       // FF6 BattleItemInfomationController::SetDescription
__attribute__((visibility("default"))) void f_710327d1e0(Cpu *c) { ff_item_set_desc_hook(c, 0x710327d1e0ull); }           // FF6 BattleItemInfomationController::SetDescriptionMessage
__attribute__((visibility("default"))) void f_7103279ca0(Cpu *c) { ff_item_reset_hook(c, 0x7103279ca0ull); }              // FF6 BattleItemInfomationController::Reset

__attribute__((visibility("default"))) void f_7102d056a0(Cpu *c) { ff_battle_cmd_set_selected_hook(c, 0x7102d056a0ull); } // FF1 BattleCommandSelectController::set_SelectedCommand
__attribute__((visibility("default"))) void f_710294ef90(Cpu *c) { ff_battle_cmd_set_selected_hook(c, 0x710294ef90ull); } // FF2 BattleCommandSelectController::set_SelectedCommand
__attribute__((visibility("default"))) void f_7102d484d0(Cpu *c) { ff_battle_cmd_set_selected_hook(c, 0x7102d484d0ull); } // FF3 BattleCommandSelectController::set_SelectedCommand
__attribute__((visibility("default"))) void f_7102987b90(Cpu *c) { ff_battle_cmd_set_selected_hook(c, 0x7102987b90ull); } // FF4 BattleCommandSelectController::set_SelectedCommand
__attribute__((visibility("default"))) void f_7102af1380(Cpu *c) { ff_battle_cmd_set_selected_hook(c, 0x7102af1380ull); } // FF5 BattleCommandSelectController::set_SelectedCommand
__attribute__((visibility("default"))) void f_710309d020(Cpu *c) { ff_battle_cmd_set_selected_hook(c, 0x710309d020ull); } // FF6 BattleCommandSelectController::set_SelectedCommand

// ---------------------------------------------------------------------------
// FF3 default character names (Luneth, Arc, Refia, Ingus)
//
// Hooks Last.Management.KeyboardManager::ShowKeyboard(
//     string descriptionValue,  // x1
//     string defaultValue,      // x2
//     int    charMax,           // w3
//     int    characterId,       // w4
//     Action<string> doneCb,    // x5
//     Action cancelCb           // x6
// )
// Only fills defaultValue when it is null/empty, so reopening the keyboard
// preserves whatever custom name the player already typed.
// ---------------------------------------------------------------------------
typedef struct __attribute__((aligned(8))) {
    uint64_t klass;
    uint64_t monitor;
    int32_t  length;
    uint16_t chars[16];
} Ff3StaticIl2CppStr;

static Ff3StaticIl2CppStr g_ff3_default_name_strs[4];

static uint64_t ff3_build_default_name_str(uint64_t str_klass, int slot, const char *ascii) {
    if (slot < 0 || slot >= 4 || !ascii || str_klass < 0x10000ull || (str_klass & 7ull) != 0)
        return 0;
    Ff3StaticIl2CppStr *s = &g_ff3_default_name_strs[slot];
    int len = 0;
    while (ascii[len] && len < 15) {
        s->chars[len] = (uint16_t)(unsigned char)ascii[len];
        len++;
    }
    s->chars[len] = 0;
    s->klass = str_klass;
    s->monitor = 0;
    s->length = len;
    return (uint64_t)(uintptr_t)s;
}

__attribute__((visibility("default"))) void f_71029e15f0(Cpu *c) {
    FF_PR_CACHE_ORIG(orig, "f_71029e15f0");
    if (orig && ff_pr_is_game(FF_PR_GAME_FF3)) {
        static const char *const kFf3Names[4] = { "Luneth", "Arc", "Refia", "Ingus" };
        int32_t char_id = (int32_t)c->x[4];
        uint64_t desc_str = c->x[1];
        uint64_t def_str = c->x[2];
        int32_t orig_len = -1;
        uint64_t str_klass = 0;

        if (def_str >= 0x10000ull && (def_str & 7ull) == 0) {
            str_klass = LD64(def_str);
            orig_len = (int32_t)LD32(def_str + 0x10);
        } else if (desc_str >= 0x10000ull && (desc_str & 7ull) == 0) {
            str_klass = LD64(desc_str);
            orig_len = 0;
        }

        if (char_id >= 1 && char_id <= 4 && orig_len <= 0 && str_klass >= 0x10000ull) {
            int slot = char_id - 1;
            uint64_t repl = ff3_build_default_name_str(str_klass, slot, kFf3Names[slot]);
            if (repl) {
                c->x[2] = repl;
                LOG("[ff3-name] ShowKeyboard characterId=%d orig_len=%d -> \"%s\"\n",
                    char_id, orig_len, kFf3Names[slot]);
            }
        } else {
            LOG("[ff3-name] ShowKeyboard characterId=%d orig_len=%d (kept)\n",
                char_id, orig_len);
        }
    }
    if (orig) orig(c);
}

