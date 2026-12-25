#include "hle.h"
#include "game_profile.h"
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
    if (g_game_profile && g_game_profile->gc_push_current_stack && pc == g_game_profile->gc_push_current_stack) {
        extern uint64_t hle_nn_os_stack_top(uint64_t addr);
        extern void hle_nn_os_gc_mark_other_threads(Cpu *c, uint64_t least, uint64_t greatest, uint64_t mark_fn);
        uint64_t orig = c->x[0];
        uint64_t top = hle_nn_os_stack_top(orig);
        if (top) c->x[0] = top;
        if (g_game_profile->gc_heap_hi_ptr && g_game_profile->gc_heap_lo_ptr && g_game_profile->gc_mark_fn) {
            uint64_t p_hi = LD64(g_game_profile->gc_heap_hi_ptr);
            uint64_t p_lo = LD64(g_game_profile->gc_heap_lo_ptr);
            if (p_hi && p_lo) {
                uint64_t greatest = LD64(p_hi);
                uint64_t least = LD64(p_lo);
                hle_nn_os_gc_mark_other_threads(c, least, greatest, g_game_profile->gc_mark_fn);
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
