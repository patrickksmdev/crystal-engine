#include "plugins/ff_pr/ff_pr_api.h"
#include "plugins/ff_pr/ff_pr_internal.h"
#include "plugins/ff_pr/ff_pr_profile.h"

// ---------------------------------------------------------------------------
// FF5 Gameplay Mod Hooks (ELF PLT/GOT interposition)
//
// Direct ARM64 BL/B calls inside libprism_game.so compile to PLT32 calls
// against the exported f_71xxxxxxxx symbols (bypassing rt_dispatch). Defining
// matching symbols here intercepts BOTH direct calls and indirect calls via
// main_table.c, without editing generated/*.c or rebuilding libprism_game.so.
// ---------------------------------------------------------------------------

// Safe fresh-pointer live refresh for FF V gameplay mods.
// Never caches raw OwnedCharacterData* pointers across frames — instead, reads
// the live OwnedCharacterList directly from g_ff_pr_user_data_mgr and validates classes.
static uint64_t g_ff5_job_info = 0;
static uint64_t g_ff5_job_info_klass = 0;
static uint64_t g_ff5_owner_klass = 0;
static volatile int g_ff5_live_refresh_pending = 0;
static __thread int g_ff5_in_passive_hook = 0;
static __thread int g_ff5_in_stat_hook = 0;

void prism_ff5_request_live_refresh(void) {
    __atomic_store_n(&g_ff5_live_refresh_pending, 1, __ATOMIC_RELEASE);
}

static void ff5_capture_types(uint64_t job_info, uint64_t owner_ref) {
    int had_all = (g_ff5_job_info >= 0x10000ull &&
                   g_ff5_job_info_klass >= 0x10000ull &&
                   g_ff5_owner_klass >= 0x10000ull);
    if (job_info >= 0x10000ull) {
        uint64_t k = LD64(job_info);
        if (k >= 0x10000ull) {
            g_ff5_job_info = job_info;
            g_ff5_job_info_klass = k;
        }
    }
    if (owner_ref >= 0x10000ull) {
        uint64_t owner = LD64(owner_ref);
        if (owner >= 0x10000ull) {
            uint64_t ok = LD64(owner);
            if (ok >= 0x10000ull) g_ff5_owner_klass = ok;
        }
    }
    if (!had_all &&
        g_ff5_job_info >= 0x10000ull &&
        g_ff5_job_info_klass >= 0x10000ull &&
        g_ff5_owner_klass >= 0x10000ull &&
        (prism_menu_ff5_any_job_blue() || prism_menu_ff5_master_passives())) {
        prism_ff5_request_live_refresh();
    }
}

static int ff5_ptr_ok(uint64_t p) {
    return p >= 0x10000ull && p <= 0x7fffffffffull && (p & 7ull) == 0;
}

static void ff5_ensure_all_jobs_unlocked(Cpu *c) {
    static __thread int in_unlock = 0;
    if (in_unlock || !prism_menu_ff5_all_jobs()) return;
    if (!g_game_profile || ff_pr_active_profile()->ff5_add_release_job != 0x7102bbb3c0ull) return;
    uint64_t udm = g_ff_pr_user_data_mgr;
    if (!ff5_ptr_ok(udm)) return;

    // Require an active party (avoid running on title screen before save/new-game init).
    uint64_t ch_list = LD64(udm + 0x30);
    if (!ff5_ptr_ok(ch_list)) return;
    uint64_t ch_items = LD64(ch_list + 0x10);
    int32_t ch_cnt = (int32_t)LD32(ch_list + 0x18);
    if (!ff5_ptr_ok(ch_items) || ch_cnt <= 0 || ch_cnt > 16) return;

    uint64_t rel_list = LD64(udm + 0x60);  // UserDataManager.ReleasedJobs (List<Job>)
    if (!ff5_ptr_ok(rel_list)) return;
    int32_t rel_cnt = (int32_t)LD32(rel_list + 0x18);
    if (rel_cnt < 0 || rel_cnt > 64) return;

    // Fast path: already unlocked all 22 jobs globally and on every current character.
    int need_unlock = (rel_cnt < 22);
    if (!need_unlock) {
        for (int32_t ci = 0; ci < ch_cnt; ci++) {
            uint64_t owner = LD64(ch_items + 0x20 + (uint64_t)ci * 8);
            if (!ff5_ptr_ok(owner)) continue;
            uint64_t job_list = LD64(owner + 0x30);  // OwnedCharacterData.OwnedJobDataList
            if (!ff5_ptr_ok(job_list)) continue;
            int32_t jcnt = (int32_t)LD32(job_list + 0x18);
            if (jcnt >= 0 && jcnt < 22) {
                need_unlock = 1;
                break;
            }
        }
    }
    if (!need_unlock) return;

    FF_PR_CACHE_ORIG(fn_add_job, "f_7102bbb3c0");
    if (!fn_add_job) return;

    Cpu saved = *c;
    in_unlock = 1;
    // Current.JobId: 1 (Freelancer/NoMake) .. 22 (Mime).
    // UserDataClient::AddReleaseJob does not use `this` (x0), checks ReleasedJobs.Contains,
    // and calls OwnedCharacterClient::ReleaseJob (also idempotent) without touching crystal flags.
    for (uint32_t jid = 1u; jid <= 22u; jid++) {
        *c = saved;
        c->x[0] = 0;
        c->x[1] = jid;
        c->x[2] = 0;
        c->pc = 0x7102bbb3c0ull;
        fn_add_job(c);
    }
    *c = saved;
    in_unlock = 0;

    int32_t rel_after = (int32_t)LD32(rel_list + 0x18);
    LOG("[ff5-mod] All Jobs Unlocked (Job Fiesta): released %d -> %d (chars=%d)\n",
        rel_cnt, rel_after, ch_cnt);
}

void ff5_run_live_refresh(Cpu *c) {
    if (!ff_pr_is_game(FF_PR_GAME_FF5)) return;
    ff5_ensure_all_jobs_unlocked(c);
    if (!__atomic_load_n(&g_ff5_live_refresh_pending, __ATOMIC_ACQUIRE)) return;
    if (g_ff_pr_user_data_mgr < 0x10000ull || g_ff5_job_info < 0x10000ull ||
        g_ff5_job_info_klass < 0x10000ull || g_ff5_owner_klass < 0x10000ull) {
        // Keep pending so it applies automatically once save/job types are ready.
        return;
    }
    if (!__atomic_exchange_n(&g_ff5_live_refresh_pending, 0, __ATOMIC_ACQ_REL)) return;
    if (LD64(g_ff5_job_info) != g_ff5_job_info_klass) {
        LOG("[ff5-mod] live refresh skipped: job_info class changed\n");
        return;
    }
    FF_PR_CACHE_ORIG(fn_rm, "f_7102b21d90");
    FF_PR_CACHE_ORIG(fn_add, "f_7102b229b0");
    FF_PR_CACHE_ORIG(fn_stat, "f_7102b23600");
    if (!fn_rm || !fn_add) return;

    uint64_t ch_list = LD64(g_ff_pr_user_data_mgr + 0x30);
    if (ch_list < 0x10000ull) return;
    uint64_t ch_items = LD64(ch_list + 0x10);
    int32_t ch_cnt = (int32_t)LD32(ch_list + 0x18);
    if (ch_items < 0x10000ull || ch_cnt <= 0 || ch_cnt > 16) return;

    const bool want_master = prism_menu_ff5_master_passives();
    const bool want_blue = prism_menu_ff5_any_job_blue();
    const bool want_stats = prism_menu_ff5_master_stats();
    GuestFn get_param = ff_pr_active_profile()->ff5_get_param_helper
                            ? ff_pr_resolve_orig("f_7102c94cc0")
                            : NULL;
    static const uint64_t kStatOffsets[4] = {0x28, 0x2c, 0x30, 0x50};

    Cpu saved = *c;
    uint64_t ref_sp = (saved.sp - 32ull) & ~15ull;
    uint64_t ref_slot = ref_sp + 8ull;
    int refreshed = 0;

    g_ff5_in_passive_hook = 1;
    g_ff5_in_stat_hook = 1;
    for (int32_t ci = 0; ci < ch_cnt; ci++) {
        uint64_t owner = LD64(ch_items + 0x20 + (uint64_t)ci * 8);
        if (owner < 0x10000ull || LD64(owner) != g_ff5_owner_klass) continue;
        uint64_t jparam = LD64(owner + 0x88);
        uint32_t jid = (jparam >= 0x10000ull) ? LD32(jparam + 0x1c) : 0;
        if (jid < 1u || jid > 22u) continue;

        ST64(ref_slot, owner);
        // Same sequence as the game's own ChangeJobPassive wrapper (0x7102b21d60):
        // RemovePassive(jid) then AddPassive(jid), plus any enabled extra passives.
        *c = saved; c->sp = ref_sp; c->x[0] = g_ff5_job_info; c->x[1] = ref_slot; c->x[2] = jid; c->x[3] = 0;
        c->pc = 0x7102b21d90ull; fn_rm(c);
        if (jid != 1u && jid != 22u) {
            *c = saved; c->sp = ref_sp; c->x[0] = g_ff5_job_info; c->x[1] = ref_slot; c->x[2] = 1u; c->x[3] = 0;
            c->pc = 0x7102b21d90ull; fn_rm(c);
        }
        if (jid != 19u) {
            *c = saved; c->sp = ref_sp; c->x[0] = g_ff5_job_info; c->x[1] = ref_slot; c->x[2] = 19u; c->x[3] = 0;
            c->pc = 0x7102b21d90ull; fn_rm(c);
        }
        *c = saved; c->sp = ref_sp; c->x[0] = g_ff5_job_info; c->x[1] = ref_slot; c->x[2] = jid; c->x[3] = 0;
        c->pc = 0x7102b229b0ull; fn_add(c);
        if (want_master && jid != 1u && jid != 22u) {
            *c = saved; c->sp = ref_sp; c->x[0] = g_ff5_job_info; c->x[1] = ref_slot; c->x[2] = 1u; c->x[3] = 0;
            c->pc = 0x7102b229b0ull; fn_add(c);
        }
        if (want_blue && jid != 19u) {
            *c = saved; c->sp = ref_sp; c->x[0] = g_ff5_job_info; c->x[1] = ref_slot; c->x[2] = 19u; c->x[3] = 0;
            c->pc = 0x7102b229b0ull; fn_add(c);
        }
        if (fn_stat) {
            *c = saved; c->sp = ref_sp; c->x[0] = g_ff5_job_info; c->x[1] = ref_slot; c->x[2] = jid; c->x[3] = 0;
            c->pc = 0x7102b23600ull; fn_stat(c);
            if (want_stats && jid != 1u && jid != 22u && get_param) {
                uint64_t param_container = LD64(owner + 0x80);
                if (param_container >= 0x10000ull) {
                    *c = saved; c->sp = ref_sp; c->x[0] = param_container; c->x[1] = 0;
                    c->pc = ff_pr_active_profile()->ff5_get_param_helper; get_param(c);
                    uint64_t param_obj = c->x[0];
                    if (param_obj >= 0x10000ull) {
                        int32_t job_stats[4];
                        for (int k = 0; k < 4; k++) job_stats[k] = (int32_t)LD32(param_obj + kStatOffsets[k]);
                        *c = saved; c->sp = ref_sp; c->x[0] = g_ff5_job_info; c->x[1] = ref_slot; c->x[2] = 1u; c->x[3] = 0;
                        c->pc = 0x7102b23600ull; fn_stat(c);
                        for (int k = 0; k < 4; k++) {
                            int32_t cur = (int32_t)LD32(param_obj + kStatOffsets[k]);
                            if (job_stats[k] > cur) ST32(param_obj + kStatOffsets[k], (uint32_t)job_stats[k]);
                        }
                    }
                }
            }
        }
        refreshed++;
    }
    g_ff5_in_passive_hook = 0;
    g_ff5_in_stat_hook = 0;
    *c = saved;
    LOG("[ff5-mod] fresh live refresh applied for %d/%d character(s) (master=%d blue=%d stats=%d)\n",
        refreshed, ch_cnt, want_master ? 1 : 0, want_blue ? 1 : 0, want_stats ? 1 : 0);
}

static void ff5_passive_hook(Cpu *c, uint64_t addr, GuestFn orig, const char *label) {
    static int log_count = 0;
    if (!orig) return;

    if (!g_game_profile || ff_pr_active_profile()->ff5_add_passive == 0 || g_ff5_in_passive_hook) {
        orig(c);
        return;
    }
    ff5_capture_types(c->x[0], c->x[1]);
    uint32_t job_id = (uint32_t)c->x[2];
    const bool do_master = (job_id != 1u && job_id != 22u && prism_menu_ff5_master_passives());
    const bool do_blue = (job_id != 19u && prism_menu_ff5_any_job_blue());
    if (!do_master && !do_blue) {
        orig(c);
        return;
    }

    uint64_t orig_x0 = c->x[0];
    uint64_t orig_x1 = c->x[1];
    uint64_t orig_x30 = c->x[30];
    uint64_t orig_sp = c->sp;
    uint64_t owner = orig_x1 ? LD64(orig_x1) : 0;
    uint64_t eq_list = owner ? LD64(owner + 0x20) : 0;
    int32_t cnt_before = eq_list ? (int32_t)LD32(eq_list + 0x18) : -1;
    g_ff5_in_passive_hook = 1;
    orig(c);
    eq_list = owner ? LD64(owner + 0x20) : 0;
    int32_t cnt_after_job = eq_list ? (int32_t)LD32(eq_list + 0x18) : -1;
    if (do_master) {
        c->x[0] = orig_x0;
        c->x[1] = orig_x1;
        c->x[2] = 1u;  // Freelancer (Suppin): apply/remove all mastered job passives
        c->x[30] = orig_x30;
        c->sp = orig_sp;
        c->pc = addr;
        orig(c);
    }
    if (do_blue) {
        c->x[0] = orig_x0;
        c->x[1] = orig_x1;
        c->x[2] = 19u;  // Blue Mage (MSG_JOB_NAME_15): apply/remove innate Learning passive
        c->x[30] = orig_x30;
        c->sp = orig_sp;
        c->pc = addr;
        orig(c);
    }
    eq_list = owner ? LD64(owner + 0x20) : 0;
    int32_t cnt_after_master = eq_list ? (int32_t)LD32(eq_list + 0x18) : -1;
    c->x[30] = orig_x30;
    c->sp = orig_sp;
    g_ff5_in_passive_hook = 0;
    if (log_count++ < 20) {
        LOG("[ff5-mod] %s passives for job %u (master=%d blue=%d eq_abilities: %d -> %d -> %d)\n",
            label, job_id, do_master ? 1 : 0, do_blue ? 1 : 0,
            cnt_before, cnt_after_job, cnt_after_master);
    }
}

__attribute__((visibility("default")))
void f_7102b229b0(Cpu *c) {  // JobInfomationData::AddPassive
    FF_PR_CACHE_ORIG(orig, "f_7102b229b0");
    if (!g_game_profile || ff_pr_active_profile()->ff5_add_passive != 0x7102b229b0ull) {
        if (orig) orig(c);
        return;
    }
    ff5_passive_hook(c, 0x7102b229b0ull, orig, "Add");
}

__attribute__((visibility("default")))
void f_7102b21d90(Cpu *c) {  // JobInfomationData::RemovePassive
    FF_PR_CACHE_ORIG(orig, "f_7102b21d90");
    if (!g_game_profile || ff_pr_active_profile()->ff5_remove_passive != 0x7102b21d90ull) {
        if (orig) orig(c);
        return;
    }
    ff5_passive_hook(c, 0x7102b21d90ull, orig, "Remove");
}

__attribute__((visibility("default")))
void f_7102b23600(Cpu *c) {  // JobInfomationData::ChangeParameter
    static int stat_log_count = 0;
    static GuestFn get_param = NULL;
    FF_PR_CACHE_ORIG(orig, "f_7102b23600");
    if (!orig) return;

    if (!g_game_profile || ff_pr_active_profile()->ff5_change_parameter != 0x7102b23600ull || g_ff5_in_stat_hook) {
        orig(c);
        return;
    }
    ff5_capture_types(c->x[0], c->x[1]);
    uint32_t job_id = (uint32_t)c->x[2];
    if (job_id == 1u || job_id == 22u || !prism_menu_ff5_master_stats()) {
        orig(c);
        return;
    }

    uint64_t orig_x0 = c->x[0];
    uint64_t orig_x1 = c->x[1];
    uint64_t orig_x30 = c->x[30];
    uint64_t orig_sp = c->sp;
    g_ff5_in_stat_hook = 1;
    // 1) Apply current job's stat corrections normally.
    orig(c);
    // 2) Read the 4 job-stat correction ints via the game's Parameter helper.
    static const uint64_t kStatOffsets[4] = {0x28, 0x2c, 0x30, 0x50};
    int32_t saved_stats[4] = {0, 0, 0, 0};
    int have_param = 0;
    uint64_t param_obj = 0;
    if (!get_param && ff_pr_active_profile()->ff5_get_param_helper) {
        get_param = ff_pr_resolve_orig("f_7102c94cc0");
    }
    if (get_param && orig_x1) {
        uint64_t owner = LD64(orig_x1);
        uint64_t param_container = owner ? LD64(owner + 0x80) : 0;
        if (param_container) {
            c->x[0] = param_container;
            c->x[1] = 0;
            c->x[30] = orig_x30;
            c->sp = orig_sp;
            c->pc = ff_pr_active_profile()->ff5_get_param_helper;
            get_param(c);
            param_obj = c->x[0];
            if (param_obj) {
                for (int i = 0; i < 4; i++) {
                    saved_stats[i] = (int32_t)LD32(param_obj + kStatOffsets[i]);
                }
                have_param = 1;
            }
        }
    }
    if (have_param) {
        // 3) Re-run as Freelancer (jobId=1) to compute max(mastered jobs) corrections.
        c->x[0] = orig_x0;
        c->x[1] = orig_x1;
        c->x[2] = 1u;
        c->x[30] = orig_x30;
        c->sp = orig_sp;
        c->pc = 0x7102b23600ull;
        orig(c);
        // 4) Keep the maximum of current job vs mastered jobs for each stat.
        for (int i = 0; i < 4; i++) {
            int32_t cur = (int32_t)LD32(param_obj + kStatOffsets[i]);
            if (saved_stats[i] > cur) {
                ST32(param_obj + kStatOffsets[i], (uint32_t)saved_stats[i]);
            }
        }
        if (stat_log_count++ < 20) {
            LOG("[ff5-mod] Applied mastered stat bonuses for job %u (job=%d/%d/%d/%d -> final=%d/%d/%d/%d)\n",
                job_id,
                saved_stats[0], saved_stats[1], saved_stats[2], saved_stats[3],
                (int32_t)LD32(param_obj + kStatOffsets[0]),
                (int32_t)LD32(param_obj + kStatOffsets[1]),
                (int32_t)LD32(param_obj + kStatOffsets[2]),
                (int32_t)LD32(param_obj + kStatOffsets[3]));
        }
    }
    c->x[30] = orig_x30;
    c->sp = orig_sp;
    g_ff5_in_stat_hook = 0;
}

__attribute__((visibility("default")))
void f_7102b26950(Cpu *c) {  // JobInfomationData::CanEquipped
    FF_PR_CACHE_ORIG(orig, "f_7102b26950");
    if (g_game_profile && ff_pr_active_profile()->ff5_can_equipped == 0x7102b26950ull &&
        prism_menu_ff5_all_equip()) {
        c->x[0] = 1u;
        return;
    }
    if (orig) orig(c);
}

__attribute__((visibility("default")))
void f_7102bfd130(Cpu *c) {  // CommandSortData::IsPossibleMultiAbilityJob
    static int multi_log_count = 0;
    FF_PR_CACHE_ORIG(orig, "f_7102bfd130");
    // When called from SortBattleCommand (0x7102bfcea4), keep vanilla sorting to
    // avoid comparator exceptions / HLE_HEAP exhaustion when loading saves with
    // custom or duplicated command lists.
    if (c->x[30] == 0x7102bfcea8ull) {
        if (orig) orig(c);
        return;
    }
    if (g_game_profile && ff_pr_active_profile()->ff5_free_cmd_enabled &&
        prism_menu_ff5_free_commands()) {
        if (multi_log_count++ < 10) {
            LOG("[ff5-mod] IsPossibleMultiAbilityJob(job=%u) -> 1\n", (uint32_t)c->x[1]);
        }
        c->x[0] = 1u;
        return;
    }
    if (orig) orig(c);
}

static __thread int g_ff5_in_remove_job_cmd = 0;

__attribute__((visibility("default")))
void f_7102d25920(Cpu *c) {  // OwnedCharacterClient::RemoveJobCommand
    FF_PR_CACHE_ORIG(orig, "f_7102d25920");
    if (!orig) return;
    g_ff5_in_remove_job_cmd++;
    orig(c);
    g_ff5_in_remove_job_cmd--;
}

static void ff5_list_add_unique_int(Cpu *c, uint64_t list_ptr, int32_t value, const char *label) {
    static int add_log_count = 0;
    if (!list_ptr) return;
    uint64_t items = LD64(list_ptr + 0x10);
    int32_t size = (int32_t)LD32(list_ptr + 0x18);
    if (!items || size < 0 || size > 4096) return;
    int32_t cap = (int32_t)LD32(items + 0x18);
    for (int32_t i = 0; i < size; i++) {
        if ((int32_t)LD32(items + 0x20 + (uint64_t)i * 4) == value) return;
    }
    if (size < cap) {
        ST32(items + 0x20 + (uint64_t)size * 4, (uint32_t)value);
        ST32(list_ptr + 0x18, (uint32_t)(size + 1));
        if (add_log_count++ < 10) {
            LOG("[ff5-mod] Injected %d into %s (size %d -> %d, cap %d)\n",
                value, label, size, size + 1, cap);
        }
        return;
    }
    // Slow path: list is full, grow via List<int>.Add(value, MethodInfo*).
    // 0x7105394928 is a GOT slot holding the MethodInfo** metadata pointer.
    FF_PR_CACHE_ORIG(list_add, "f_7103b28430");
    uint64_t mi_slot = LD64(0x7105394928ull);
    uint64_t mi = (mi_slot >= 0x10000ull) ? LD64(mi_slot) : 0;
    if (mi_slot >= 0x10000ull && (mi < 0x10000ull || (mi >> 28) == 0xaull)) {
        FF_PR_CACHE_ORIG(init_meta, "f_710110c380");
        if (init_meta) {
            uint64_t orig_x0 = c->x[0];
            uint64_t orig_x30 = c->x[30];
            uint64_t orig_sp = c->sp;
            c->x[0] = mi_slot;
            c->pc = 0x710110c380ull;
            init_meta(c);
            c->x[0] = orig_x0;
            c->x[30] = orig_x30;
            c->sp = orig_sp;
            mi = LD64(mi_slot);
        }
    }
    uint64_t klass = (mi >= 0x10000ull) ? LD64(mi + 0x18) : 0;
    uint64_t rgctx = (klass >= 0x10000ull) ? LD64(klass + 0xc0) : 0;
    if (list_add && mi >= 0x10000ull && rgctx >= 0x10000ull) {
        uint64_t orig_x0 = c->x[0];
        uint64_t orig_x30 = c->x[30];
        uint64_t orig_sp = c->sp;
        c->x[0] = list_ptr;
        c->x[1] = (uint32_t)value;
        c->x[2] = mi;
        c->x[30] = orig_x30;
        c->sp = orig_sp;
        c->pc = 0x7103b28430ull;
        list_add(c);
        c->x[0] = orig_x0;
        c->x[30] = orig_x30;
        c->sp = orig_sp;
        if (add_log_count++ < 10) {
            LOG("[ff5-mod] Grew & injected %d into %s (size %d -> %d)\n",
                value, label, size, (int32_t)LD32(list_ptr + 0x18));
        }
    }
}

// FF V job_id -> intrinsic change_command_2 content_id (873 + cmd_id).
// Used so Free Command Slots still exposes a job's signature command at job Lv.0.
static const int32_t kFf5JobPrimaryCmdContent[23] = {
    0,   // 0
    0,   // 1  Freelancer
    885, // 2  Knight (cmd 12)
    881, // 3  Monk (cmd 8)
    949, // 4  Thief (cmd 76)
    929, // 5  White Mage (cmd 56)
    935, // 6  Black Mage (cmd 62)
    880, // 7  Blue Mage (cmd 7)
    891, // 8  Red Mage (cmd 18)
    896, // 9  Time Mage (cmd 23)
    909, // 10 Summoner (cmd 36)
    887, // 11 Berserker (cmd 14)
    914, // 12 Mystic Knight (cmd 41)
    946, // 13 Beastmaster (cmd 73)
    0,   // 14 Geomancer (cmd 0)
    893, // 15 Ninja (cmd 20)
    941, // 16 Bard (cmd 68)
    906, // 17 Dragoon (cmd 33)
    916, // 18 Dancer (cmd 43)
    951, // 19 Samurai (cmd 78)
    923, // 20 Chemist (cmd 50)
    903, // 21 Ranger (cmd 30)
    0,   // 22 Mime
};

static int32_t ff5_get_char_job_primary_cmd(Cpu *c, uint64_t ch) {
    if (!ch) return 0;
    FF_PR_CACHE_ORIG(get_job_id, "f_7102e60530");
    if (!get_job_id) return 0;
    uint64_t orig_x0 = c->x[0];
    uint64_t orig_x1 = c->x[1];
    uint64_t orig_x30 = c->x[30];
    uint64_t orig_sp = c->sp;
    c->x[0] = ch;
    c->x[1] = 0;
    c->pc = 0x7102e60530ull;
    get_job_id(c);
    uint32_t job_id = (uint32_t)c->x[0];
    c->x[0] = orig_x0;
    c->x[1] = orig_x1;
    c->x[30] = orig_x30;
    c->sp = orig_sp;
    if (job_id < 23u) return kFf5JobPrimaryCmdContent[job_id];
    return 0;
}

static int ff5_list_contains_int(uint64_t list_ptr, int32_t value) {
    if (!list_ptr) return 0;
    uint64_t items = LD64(list_ptr + 0x10);
    int32_t size = (int32_t)LD32(list_ptr + 0x18);
    if (!items || size <= 0 || size > 4096) return 0;
    for (int32_t i = 0; i < size; i++) {
        if ((int32_t)LD32(items + 0x20 + (uint64_t)i * 4) == value) return 1;
    }
    return 0;
}

__attribute__((visibility("default")))
void f_71029a3a30(Cpu *c) {  // JobInfomationProvider::GetLearnedAbilityAllIds
    FF_PR_CACHE_ORIG(orig, "f_71029a3a30");
    if (!orig) return;
    uint64_t ch = c->x[1];
    orig(c);
    if (g_game_profile && ff_pr_active_profile()->ff5_free_cmd_enabled &&
        prism_menu_ff5_free_commands()) {
        uint64_t list_ptr = c->x[0];
        // Mark Item (876) as learned so AbilityChangeController enables it.
        ff5_list_add_unique_int(c, list_ptr, 876, "GetLearnedAbilityAllIds");
        // Also include the current job's primary command (e.g. Black Magic at Lv.0).
        int32_t primary_cmd = ff5_get_char_job_primary_cmd(c, ch);
        if (primary_cmd > 0) {
            ff5_list_add_unique_int(c, list_ptr, primary_cmd, "GetLearnedAbilityAllIds(job)");
        }
        c->x[0] = list_ptr;
    }
}

__attribute__((visibility("default")))
void f_71029a3910(Cpu *c) {  // JobInfomationProvider::GetLearnedJobAbilitys
    FF_PR_CACHE_ORIG(orig, "f_71029a3910");
    if (!orig) return;
    uint64_t ch = c->x[1];
    orig(c);
    if (g_game_profile && ff_pr_active_profile()->ff5_free_cmd_enabled &&
        prism_menu_ff5_free_commands()) {
        uint64_t list_ptr = c->x[0];
        // Ensure Item (876, type=7, cmd=3) is in the selectable ability list.
        ff5_list_add_unique_int(c, list_ptr, 876, "GetLearnedJobAbilitys");
        // Also include the current job's primary command (e.g. Black Magic at Lv.0).
        int32_t primary_cmd = ff5_get_char_job_primary_cmd(c, ch);
        if (primary_cmd > 0) {
            ff5_list_add_unique_int(c, list_ptr, primary_cmd, "GetLearnedJobAbilitys(job)");
        }
        c->x[0] = list_ptr;
    }
}

__attribute__((visibility("default")))
void f_7102d26dc0(Cpu *c) {  // OwnedCharacterClient::SetJobAbility(this, charId, slotIndex, contentId)
    static GuestFn add_ability = NULL;
    FF_PR_CACHE_ORIG(orig, "f_7102d26dc0");
    if (!orig) return;
    if (g_game_profile && ff_pr_active_profile()->ff5_free_cmd_enabled &&
        prism_menu_ff5_free_commands()) {
        uint32_t char_id = (uint32_t)c->x[1];
        uint32_t content_id = (uint32_t)c->x[3];
        if (content_id == 876u && char_id > 0u && char_id < 64u) {
            if (!add_ability) add_ability = ff_pr_resolve_orig("f_7102d11b70");
            if (add_ability) {
                uint64_t orig_x0 = c->x[0];
                uint64_t orig_x1 = c->x[1];
                uint64_t orig_x2 = c->x[2];
                uint64_t orig_x3 = c->x[3];
                uint64_t orig_x30 = c->x[30];
                uint64_t orig_sp = c->sp;
                c->x[0] = orig_x0;
                c->x[1] = char_id;
                c->x[2] = content_id;
                c->x[3] = 0;
                c->x[30] = orig_x30;
                c->sp = orig_sp;
                c->pc = 0x7102d11b70ull;
                add_ability(c);
                c->x[0] = orig_x0;
                c->x[1] = orig_x1;
                c->x[2] = orig_x2;
                c->x[3] = orig_x3;
                c->x[30] = orig_x30;
                c->sp = orig_sp;
                c->pc = 0x7102d26dc0ull;
            }
        }
    }
    orig(c);
}

__attribute__((visibility("default")))
void f_710294f610(Cpu *c) {  // <>c__DisplayClass34_0::<SelectListInit>b__1 (A-button confirm)
    FF_PR_CACHE_ORIG(orig, "f_710294f610");
    if (!orig) return;
    uint64_t temp_ab_list = 0;
    int32_t temp_content_id = 0;
    if (g_game_profile && ff_pr_active_profile()->ff5_free_cmd_enabled &&
        prism_menu_ff5_free_commands()) {
        uint64_t self = c->x[0];
        uint64_t ctrl = self ? LD64(self + 0x10) : 0;
        uint64_t ch = self ? LD64(self + 0x18) : 0;
        uint64_t cursor = ctrl ? LD64(ctrl + 0x88) : 0;
        uint64_t list = ctrl ? LD64(ctrl + 0x60) : 0;
        if (ch && cursor && list) {
            uint32_t idx = LD32(cursor + 0x18);
            uint32_t len = LD32(list + 0x18);
            if (idx < len) {
                uint64_t item = LD64(list + 0x20 + (uint64_t)idx * 8);
                int32_t content_id = item ? (int32_t)LD32(item + 0x14) : 0;
                uint64_t ab_list = LD64(ch + 0x68);
                if (content_id == 876) {
                    // Mimic-style check at 0x710294f6e0 only allows 876 (Item) for JobId 22
                    // unless it is in character.OwnedAbilityIdList (ch + 0x68).
                    ff5_list_add_unique_int(c, ab_list, 876, "char.abilityIds");
                    c->x[0] = self;
                } else if (content_id > 0 && ab_list &&
                           content_id == ff5_get_char_job_primary_cmd(c, ch) &&
                           !ff5_list_contains_int(ab_list, content_id)) {
                    // Temporarily allow equipping the current job's intrinsic command at Lv.0
                    // without permanently unlocking it for other jobs.
                    ff5_list_add_unique_int(c, ab_list, content_id, "char.abilityIds(temp)");
                    temp_ab_list = ab_list;
                    temp_content_id = content_id;
                    c->x[0] = self;
                }
            }
        }
    }
    orig(c);
    if (temp_ab_list && temp_content_id > 0) {
        int32_t size = (int32_t)LD32(temp_ab_list + 0x18);
        uint64_t items = LD64(temp_ab_list + 0x10);
        if (items && size > 0 && (int32_t)LD32(items + 0x20 + (uint64_t)(size - 1) * 4) == temp_content_id) {
            ST32(temp_ab_list + 0x18, (uint32_t)(size - 1));
        }
    }
}

static void ff5_change_cmd_hook(Cpu *c, GuestFn orig, int slot) {
    static int cmd_log_count = 0;
    if (!orig) return;
    orig(c);
    if (g_ff5_in_remove_job_cmd) return;
    if (g_game_profile && ff_pr_active_profile()->ff5_free_cmd_enabled &&
        prism_menu_ff5_free_commands()) {
        uint32_t orig_cmd = (uint32_t)c->x[0];
        if (orig_cmd != 0u) {
            if (cmd_log_count++ < 20) {
                LOG("[ff5-mod] Job.get_ChangeCommand%d: %u -> 0\n", slot, orig_cmd);
            }
            c->x[0] = 0u;
        }
    }
}

__attribute__((visibility("default")))
void f_7102b0cdd0(Cpu *c) {  // Last.Data.Master.Job::get_ChangeCommand2
    FF_PR_CACHE_ORIG(orig, "f_7102b0cdd0");
    ff5_change_cmd_hook(c, orig, 2);
}

__attribute__((visibility("default")))
void f_7102b0ce50(Cpu *c) {  // Last.Data.Master.Job::get_ChangeCommand3
    FF_PR_CACHE_ORIG(orig, "f_7102b0ce50");
    ff5_change_cmd_hook(c, orig, 3);
}

__attribute__((visibility("default")))
void f_7102b0ced0(Cpu *c) {  // Last.Data.Master.Job::get_ChangeCommand4
    FF_PR_CACHE_ORIG(orig, "f_7102b0ced0");
    ff5_change_cmd_hook(c, orig, 4);
}

__attribute__((visibility("default")))
void f_7102d6d5e0(Cpu *c) {  // StatusDetailsController::GetCommandInsertInfo(jobId) -> (insertIdx, slotCount)
    FF_PR_CACHE_ORIG(orig, "f_7102d6d5e0");
    if (!orig) return;
    uint32_t job_id = (uint32_t)c->x[0];
    if (g_game_profile && ff_pr_active_profile()->ff5_free_cmd_enabled &&
        prism_menu_ff5_free_commands() && job_id != 22u) {
        // With Free Command Slots, all 3 non-Attack slots come from ch+0x70:
        // item1 = insert_index = 1, item2 = 3 so RemoveRange(1, 3 + Count - 4)
        // removes everything after Attack (including the trailing Item).
        c->x[0] = 1ull | (3ull << 32);
        return;
    }
    orig(c);
}

__attribute__((visibility("default")))
void f_7102dc3ce0(Cpu *c) {  // Serial.FF5.Management.FieldData::IsUsableCommand(MenuCommandId id)
    FF_PR_CACHE_ORIG(orig, "f_7102dc3ce0");
    if (g_game_profile && ff_pr_active_profile()->ff5_is_usable_command == 0x7102dc3ce0ull &&
        prism_menu_ff5_all_jobs()) {
        uint32_t id = (uint32_t)c->x[1];
        if (id == 11u || id == 12u) {  // MenuCommandId.Job (11) / MenuCommandId.Ability (12)
            c->x[0] = 1u;
            return;
        }
    }
    if (orig) orig(c);
}

// FF5: Always Control & Catch (100%)
// - !Control (ability_id 28 in FunctionGroupInfo::HitCalc): wrap HitCalc with
//   g_ff5_in_control_catch so GetRandPlus(100) checks in ClacExecuteFF5::MainExecution
//   always pass (while respecting NotManipulateMonsterList boss immunities).
// - !Catch (ability_id 29): AddCalcCapture::execute (0x71032eb440) compares
//   current_hp / max_hp against 0.5f (Kornago Gourd) or 0.125f and stores
//   result = 2 (success) or 3 (fail / "too strong") at res + 0x10.
static __thread int g_ff5_in_control_catch = 0;

int ff5_in_control_catch_active(void) {
    return g_ff5_in_control_catch > 0;
}

static int ff5_act_is_control(Cpu *c, uint64_t fgi) {
    if (!ff5_ptr_ok(fgi)) return 0;
    uint64_t act = LD64(fgi + 0x28);  // FunctionGroupInfo.battleActData
    if (!ff5_ptr_ok(act)) return 0;
    uint64_t ab_list = LD64(act + 0x58);  // BattleActData.abilityList (List<Ability>)
    if (!ff5_ptr_ok(ab_list)) return 0;
    uint64_t items = LD64(ab_list + 0x10);
    int32_t cnt = (int32_t)LD32(ab_list + 0x18);
    if (!ff5_ptr_ok(items) || cnt <= 0 || cnt > 16) return 0;

    FF_PR_CACHE_ORIG(fn_ab_get_id, "f_710312a670");  // Last.Data.Master.Ability::get_Id
    if (!fn_ab_get_id) return 0;

    Cpu saved = *c;
    int match = 0;
    for (int32_t i = 0; i < cnt; i++) {
        uint64_t ab = LD64(items + 0x20 + (uint64_t)i * 8);
        if (!ff5_ptr_ok(ab)) continue;
        *c = saved;
        c->x[0] = ab;
        c->x[1] = 0;
        c->pc = 0x710312a670ull;
        fn_ab_get_id(c);
        int32_t id = (int32_t)c->x[0];
        if (id == 28) {  // !Control
            match = id;
            break;
        }
    }
    *c = saved;
    return match;
}

__attribute__((visibility("default")))
void f_7102f35c00(Cpu *c) {  // Last.Battle.Function.FunctionGroupInfo::HitCalc
    FF_PR_CACHE_ORIG(orig, "f_7102f35c00");
    if (!orig) return;
    if (ff_pr_is_game(FF_PR_GAME_FF5) && prism_menu_ff5_always_control_catch()) {
        if (ff5_act_is_control(c, c->x[0]) != 0) {
            g_ff5_in_control_catch++;
            orig(c);
            g_ff5_in_control_catch--;
            return;
        }
    }
    orig(c);
}

__attribute__((visibility("default")))
void f_7102859620(Cpu *c) {  // CommonUtility::GetRandPlus(int max)
    FF_PR_CACHE_ORIG(orig, "f_7102859620");
    if (!orig) return;
    if (ff_pr_is_game(FF_PR_GAME_FF5) && g_ff5_in_control_catch > 0 &&
        prism_menu_ff5_always_control_catch()) {
        uint64_t lr = c->x[30];
        if (lr == 0x7102be1cf4ull) {
            // ClacExecuteFF5: if (roll > accuracy) goto MISS (HitType=2)
            c->x[0] = 0u;
            return;
        }
        if (lr == 0x7102be1d24ull || lr == 0x7102be1d54ull) {
            // ClacExecuteFF5: if (roll < evade) goto MISS; if (roll >= magic_evade) goto HIT
            c->x[0] = (uint32_t)c->x[0];  // return max (100)
            return;
        }
    }
    orig(c);
}

__attribute__((visibility("default")))
void f_71032eb440(Cpu *c) {  // Last.Battle.Calc.AddCalcCapture::execute
    FF_PR_CACHE_ORIG(orig, "f_71032eb440");
    if (!orig) return;
    orig(c);
    if (ff_pr_is_game(FF_PR_GAME_FF5) && prism_menu_ff5_always_control_catch()) {
        uint64_t res = c->x[0];
        if (ff5_ptr_ok(res) && LD32(res + 0x10) == 3u) {
            // AddStatusCalcResultData.result: 2 = success, 3 = fail ("too strong").
            ST32(res + 0x10, 2u);
        }
    }
}

// FF5: Always Sword Dance (Dancer !Dance)
// AbilityRandomGroup::get_InvocationRate (0x71030d58b0)
// - Group 39 (normal !Dance): 552, 553, 554, 556 (Sword Dance) at 25% each
// - Group 57 (dance gear):    552, 553, 556, 556 (Sword Dance) at 25/25/50%
__attribute__((visibility("default")))
void f_71030d58b0(Cpu *c) {  // Last.Data.Master.AbilityRandomGroup::get_InvocationRate
    FF_PR_CACHE_ORIG(orig, "f_71030d58b0");
    if (!orig) return;
    uint64_t self = c->x[0];
    orig(c);
    if (!ff_pr_is_game(FF_PR_GAME_FF5) || !prism_menu_ff5_always_sword_dance() ||
        !ff5_ptr_ok(self)) {
        return;
    }
    FF_PR_CACHE_ORIG(get_grp, "f_71030d57b0");  // AbilityRandomGroup::get_GroupId
    FF_PR_CACHE_ORIG(get_ab,  "f_71030d5830");  // AbilityRandomGroup::get_AbilityId
    if (!get_grp || !get_ab) return;

    Cpu sv = *c;
    c->x[0] = self; c->x[1] = 0; c->pc = 0x71030d57b0ull;
    get_grp(c);
    int32_t grp = (int32_t)c->x[0];
    if (grp == 39 || grp == 57) {
        c->x[0] = self; c->x[1] = 0; c->pc = 0x71030d5830ull;
        get_ab(c);
        int32_t ab = (int32_t)c->x[0];
        *c = sv;
        c->x[0] = (ab == 556) ? 100u : 0u;  // 556 = Sword Dance
        return;
    }
    *c = sv;
}
