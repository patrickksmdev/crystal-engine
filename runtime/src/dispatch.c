#include "hle.h"
#include "game_profile.h"
#include "gamelib.h"
#include <dlfcn.h>
#include <string.h>
#include <time.h>

extern const HleImplEntry __start_hle_impls[] __attribute__((weak));
extern const HleImplEntry __stop_hle_impls[] __attribute__((weak));

typedef struct {
    const uint64_t *addrs;
    const GuestFn *fns;
    uint64_t count, lo, hi;
} FnTable;

static FnTable tables[4];
static int ntables = 0;

#define MAX_HLE 4096
typedef struct {
    const char *name;
    HostFn fn;
} HleSlot;

static HleSlot hle_slots[MAX_HLE];
static int hle_count = 0;

volatile int g_fnprof = 0;
void fnprof_hit(uint64_t addr, uint64_t lr, uint64_t x0) {
    (void)addr; (void)lr; (void)x0;
}

static __thread uint64_t unimpl_pc;
__thread Cpu *g_tls_cpu = NULL;
static int unimpl_counts[MAX_HLE];

static void hle_unimplemented(Cpu *c) {
    int i = (int)((unimpl_pc - HLE_BASE) / 16);
    if (i >= 0 && i < hle_count && unimpl_counts[i]++ < 5) {
        LOG("[hle] UNIMPLEMENTED %s (x0=0x%llx x1=0x%llx lr=0x%llx) -> 0\n",
            hle_slots[i].name, (unsigned long long)c->x[0],
            (unsigned long long)c->x[1], (unsigned long long)c->x[30]);
    }
    c->x[0] = 0;
}

HostFn hle_lookup_impl(const char *name) {
    if (!__start_hle_impls || !__stop_hle_impls) return NULL;
    const HleImplEntry *start = __start_hle_impls, *stop = __stop_hle_impls;
    __asm__("" : "+r"(start), "+r"(stop));
    for (const HleImplEntry *p = start; p < stop; p++) {
        if (p->name && !strcmp(p->name, name)) return p->fn;
    }
    return NULL;
}

uint64_t hle_register(const char *name, HostFn fn) {
    for (int i = 0; i < hle_count; i++) {
        if (!strcmp(hle_slots[i].name, name)) return HLE_BASE + 16ull * i;
    }
    if (hle_count == MAX_HLE) FATAL("too many HLE stubs\n");
    hle_slots[hle_count].name = strdup(name);
    hle_slots[hle_count].fn = fn ? fn : hle_unimplemented;
    return HLE_BASE + 16ull * hle_count++;
}

const char *hle_name_at(uint64_t pc) {
    if (pc < HLE_BASE || pc >= HLE_BASE + HLE_SIZE) return NULL;
    int i = (int)((pc - HLE_BASE) / 16);
    return i < hle_count ? hle_slots[i].name : NULL;
}

void dispatch_add_table(const uint64_t *addrs, const GuestFn *fns, uint64_t count) {
    if (ntables >= 4 || count == 0) return;
    tables[ntables++] = (FnTable){
        .addrs = addrs,
        .fns = fns,
        .count = count,
        .lo = addrs[0],
        .hi = addrs[count - 1],
    };
}

void dispatch_init(void) {
    LOG("[dispatch] initialized with %d tables\n", ntables);
}

GuestFn dispatch_lookup(uint64_t addr) {
    for (int t = 0; t < ntables; t++) {
        FnTable *tb = &tables[t];
        if (addr < tb->lo || addr > tb->hi) continue;
        uint64_t lo = 0, hi = tb->count;
        while (lo < hi) {
            uint64_t mid = lo + (hi - lo) / 2;
            if (tb->addrs[mid] < addr) lo = mid + 1;
            else hi = mid;
        }
        if (lo < tb->count && tb->addrs[lo] == addr) return tb->fns[lo];
    }
    return NULL;
}

void rt_dispatch(Cpu *c) {
    uint64_t pc = c->pc;
    if (pc >= HLE_BASE && pc < HLE_BASE + HLE_SIZE) {
        int i = (int)((pc - HLE_BASE) / 16);
        if (i >= 0 && i < hle_count) {
            unimpl_pc = pc;
            Cpu *prev_cpu = g_tls_cpu;
            g_tls_cpu = c;
            hle_slots[i].fn(c);
            g_tls_cpu = prev_cpu;
            return;
        }
    }
    // HLE movie::Decoder (subsdk0) via FFmpeg libavcodec
    extern int hle_movie_dispatch(uint64_t pc, Cpu *c);
    if (hle_movie_dispatch(pc, c)) return;
    if (g_gc_push_current_stack && pc == g_gc_push_current_stack) {
        extern uint64_t hle_nn_os_stack_top(uint64_t addr);
        extern void hle_nn_os_gc_mark_other_threads(Cpu *c, uint64_t least, uint64_t greatest, uint64_t mark_fn);
        uint64_t orig = c->x[0];
        uint64_t top = hle_nn_os_stack_top(orig);
        if (top) c->x[0] = top;
        if (g_gc_heap_hi_ptr && g_gc_heap_lo_ptr && g_gc_mark_fn) {
            uint64_t p_hi = LD64(g_gc_heap_hi_ptr);
            uint64_t p_lo = LD64(g_gc_heap_lo_ptr);
            if (p_hi && p_lo) {
                uint64_t greatest = LD64(p_hi);
                uint64_t least = LD64(p_lo);
                hle_nn_os_gc_mark_other_threads(c, least, greatest, g_gc_mark_fn);
            }
        }
    }
    GuestFn fn = dispatch_lookup(pc);
    if (!fn) {
        uint64_t off = 0;
        const char *sym = loader_symbol_at(pc, &off);
        FATAL("rt_dispatch: unknown target 0x%llx (%s+0x%llx) lr=0x%llx\n",
              (unsigned long long)pc, sym ? sym : "?", (unsigned long long)off,
              (unsigned long long)c->x[30]);
    }
    fn(c);
}

// ---------------------------------------------------------------------------
// FF5 Gameplay Mod Hooks (ELF PLT/GOT interposition)
//
// Direct ARM64 BL/B calls inside libcrystal_game.so compile to PLT32 calls
// against the exported f_71xxxxxxxx symbols (bypassing rt_dispatch). Defining
// matching symbols here intercepts BOTH direct calls and indirect calls via
// main_table.c, without editing generated/*.c or rebuilding libcrystal_game.so.
// ---------------------------------------------------------------------------

extern bool crystal_menu_ff5_master_passives(void);
extern bool crystal_menu_ff5_master_stats(void);
extern bool crystal_menu_ff5_abp_100(void);
extern bool crystal_menu_ff5_all_equip(void);

static GuestFn ff5_resolve_orig(const char *sym_name) {
    void *h = gamelib_handle();
    GuestFn fn = h ? (GuestFn)dlsym(h, sym_name) : NULL;
    return fn;
}

static void ff5_passive_hook(Cpu *c, uint64_t addr, const char *sym_name, const char *label) {
    static __thread int in_hook = 0;
    static int log_count = 0;
    GuestFn orig = ff5_resolve_orig(sym_name);
    if (!orig) return;

    if (!g_game_profile || g_game_profile->ff5_add_passive == 0 || in_hook) {
        orig(c);
        return;
    }
    uint32_t job_id = (uint32_t)c->x[2];
    if (job_id == 1u || job_id == 22u || !crystal_menu_ff5_master_passives()) {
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
    in_hook = 1;
    orig(c);
    eq_list = owner ? LD64(owner + 0x20) : 0;
    int32_t cnt_after_job = eq_list ? (int32_t)LD32(eq_list + 0x18) : -1;
    c->x[0] = orig_x0;
    c->x[1] = orig_x1;
    c->x[2] = 1u;  // Freelancer (Suppin): apply/remove all mastered job passives
    c->x[30] = orig_x30;
    c->sp = orig_sp;
    c->pc = addr;
    orig(c);
    eq_list = owner ? LD64(owner + 0x20) : 0;
    int32_t cnt_after_master = eq_list ? (int32_t)LD32(eq_list + 0x18) : -1;
    c->x[30] = orig_x30;
    c->sp = orig_sp;
    in_hook = 0;
    if (log_count++ < 20) {
        LOG("[ff5-mod] %s mastered passives for job %u (eq_abilities: %d -> %d -> %d)\n",
            label, job_id, cnt_before, cnt_after_job, cnt_after_master);
    }
}

__attribute__((visibility("default")))
void f_7102b229b0(Cpu *c) {  // JobInfomationData::AddPassive
    static GuestFn orig = NULL;
    if (!orig) orig = ff5_resolve_orig("f_7102b229b0");
    if (!g_game_profile || g_game_profile->ff5_add_passive != 0x7102b229b0ull) {
        if (orig) orig(c);
        return;
    }
    ff5_passive_hook(c, 0x7102b229b0ull, "f_7102b229b0", "Add");
}

__attribute__((visibility("default")))
void f_7102b21d90(Cpu *c) {  // JobInfomationData::RemovePassive
    static GuestFn orig = NULL;
    if (!orig) orig = ff5_resolve_orig("f_7102b21d90");
    if (!g_game_profile || g_game_profile->ff5_remove_passive != 0x7102b21d90ull) {
        if (orig) orig(c);
        return;
    }
    ff5_passive_hook(c, 0x7102b21d90ull, "f_7102b21d90", "Remove");
}

__attribute__((visibility("default")))
void f_7102b23600(Cpu *c) {  // JobInfomationData::ChangeParameter
    static __thread int in_hook = 0;
    static int stat_log_count = 0;
    static GuestFn orig = NULL;
    static GuestFn get_param = NULL;
    if (!orig) orig = ff5_resolve_orig("f_7102b23600");
    if (!orig) return;

    if (!g_game_profile || g_game_profile->ff5_change_parameter != 0x7102b23600ull || in_hook) {
        orig(c);
        return;
    }
    uint32_t job_id = (uint32_t)c->x[2];
    if (job_id == 1u || job_id == 22u || !crystal_menu_ff5_master_stats()) {
        orig(c);
        return;
    }

    uint64_t orig_x0 = c->x[0];
    uint64_t orig_x1 = c->x[1];
    uint64_t orig_x30 = c->x[30];
    uint64_t orig_sp = c->sp;
    in_hook = 1;
    // 1) Apply current job's stat corrections normally.
    orig(c);
    // 2) Read the 4 job-stat correction ints via the game's Parameter helper.
    static const uint64_t kStatOffsets[4] = {0x28, 0x2c, 0x30, 0x50};
    int32_t saved_stats[4] = {0, 0, 0, 0};
    int have_param = 0;
    uint64_t param_obj = 0;
    if (!get_param && g_game_profile->ff5_get_param_helper) {
        get_param = ff5_resolve_orig("f_7102c94cc0");
    }
    if (get_param && orig_x1) {
        uint64_t owner = LD64(orig_x1);
        uint64_t param_container = owner ? LD64(owner + 0x80) : 0;
        if (param_container) {
            c->x[0] = param_container;
            c->x[1] = 0;
            c->x[30] = orig_x30;
            c->sp = orig_sp;
            c->pc = g_game_profile->ff5_get_param_helper;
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
    in_hook = 0;
}

__attribute__((visibility("default")))
void f_7102bde750(Cpu *c) {  // Last.Management.CheatSettingsClient::GetResultAbp
    static GuestFn orig = NULL;
    static int abp_log_count = 0;
    if (!orig) orig = ff5_resolve_orig("f_7102bde750");
    if (g_game_profile && g_game_profile->ff5_get_result_abp == 0x7102bde750ull &&
        crystal_menu_ff5_abp_100()) {
        uint32_t orig_abp = (uint32_t)c->x[1];
        if (abp_log_count++ < 20) {
            LOG("[ff5-mod] ABP override: %u -> 100\n", orig_abp);
        }
        c->x[0] = 100u;
        return;
    }
    if (orig) orig(c);
}

__attribute__((visibility("default")))
void f_7102b26950(Cpu *c) {  // JobInfomationData::CanEquipped
    static GuestFn orig = NULL;
    if (!orig) orig = ff5_resolve_orig("f_7102b26950");
    if (g_game_profile && g_game_profile->ff5_can_equipped == 0x7102b26950ull &&
        crystal_menu_ff5_all_equip()) {
        c->x[0] = 1u;
        return;
    }
    if (orig) orig(c);
}

int rt_hook(Cpu *c, uint64_t site) {
    (void)c;
    (void)site;
    return 0;
}

void rt_svc(Cpu *c, uint32_t imm, uint64_t pc) {
    FATAL("unhandled svc #0x%x at 0x%llx\n", imm, (unsigned long long)pc);
}

void rt_brk(Cpu *c, uint32_t imm, uint64_t pc) {
    (void)c;
    FATAL("guest brk #0x%x at 0x%llx\n", imm, (unsigned long long)pc);
}

void rt_udf(Cpu *c, uint64_t pc) {
    (void)c;
    FATAL("guest udf/trap at 0x%llx\n", (unsigned long long)pc);
}

uint64_t rt_ticks(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    // Switch cntpct_el0 runs at 19.2 MHz
    return (uint64_t)ts.tv_sec * 19200000ull + ((uint64_t)ts.tv_nsec * 192ull) / 10000ull;
}
