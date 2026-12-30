#pragma once

#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "game_profile.h"
#include "gamelib.h"
#include "hle.h"

#ifdef __cplusplus
extern "C" {
#endif

// Shared internal helpers for the FF I-VI Pixel Remaster plugin hook files.

typedef enum FfPrGame {
    FF_PR_GAME_UNKNOWN = 0,
    FF_PR_GAME_FF1     = 1,
    FF_PR_GAME_FF2     = 2,
    FF_PR_GAME_FF3     = 3,
    FF_PR_GAME_FF4     = 4,
    FF_PR_GAME_FF5     = 5,
    FF_PR_GAME_FF6     = 6,
} FfPrGame;

static inline FfPrGame ff_pr_active_game(void) {
    if (!g_game_profile || !g_game_profile->id) return FF_PR_GAME_UNKNOWN;
    const char *id = g_game_profile->id;
    if (id[0] == 'f' && id[1] == 'f' && id[2] >= '1' && id[2] <= '6' && id[3] == '\0') {
        return (FfPrGame)(id[2] - '0');
    }
    return FF_PR_GAME_UNKNOWN;
}

static inline int ff_pr_is_game(FfPrGame game) {
    return game != FF_PR_GAME_UNKNOWN && ff_pr_active_game() == game;
}

static inline int ff_pr_ptr_valid_unaligned(uint64_t p) {
    return p >= 0x10000ull && p < 0x8000000000ull;
}

static inline int ff_pr_ptr_valid(uint64_t p) {
    return ff_pr_ptr_valid_unaligned(p) && (p & 7ull) == 0;
}

static inline GuestFn ff_pr_resolve_orig(const char *sym_name) {
    void *h = gamelib_handle();
    return h ? (GuestFn)dlsym(h, sym_name) : NULL;
}

static inline GuestFn ff_pr_resolve_addr(uint64_t addr) {
    char sym[32];
    snprintf(sym, sizeof(sym), "f_%llx", (unsigned long long)addr);
    return ff_pr_resolve_orig(sym);
}

#define FF_PR_CACHE_ORIG(var, sym_name)           \
    static GuestFn var = NULL;                    \
    if (!var) var = ff_pr_resolve_orig(sym_name)

#define FF_PR_CACHE_ADDR(var, addr)               \
    static GuestFn var = NULL;                    \
    if (!var) var = ff_pr_resolve_addr(addr)

// Shared plugin runtime state defined in ff_pr_hooks.c.
extern uint64_t g_ff_pr_user_data_mgr;

// Defined in ff_pr_hooks_ff5.c.
void ff5_run_live_refresh(Cpu *c);
void prism_ff5_request_live_refresh(void);

#ifdef __cplusplus
}
#endif
