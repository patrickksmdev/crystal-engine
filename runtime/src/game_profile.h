#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Generic per-build profile owned by the host runtime.
// Game-specific hook addresses and offsets belong inside plugins (e.g. FfPrProfile).
typedef struct GameProfile {
    const char *id;               // Short identifier: e.g. "ff1" .. "ff6"
    const char *name;             // Display name
    const char *title_id;         // Switch Title ID (hex)
    const char *required_version; // Required Switch update, e.g. "1.2.0 (v196608)"
    const char *build_id;         // Main NSO build ID (lowercase hex, trailing zeros stripped)

    // Boehm GC stack/register marking hook (0 = disabled until discovered for this build)
    uint64_t gc_push_current_stack;
    uint64_t gc_heap_lo_ptr;
    uint64_t gc_heap_hi_ptr;
    uint64_t gc_mark_fn;
} GameProfile;

// Currently active profile (NULL if unknown build_id).
extern const GameProfile *g_game_profile;

// Active Boehm GC hook addresses (resolved via runtime signature scan or profile fallback).
extern uint64_t g_gc_push_current_stack;
extern uint64_t g_gc_heap_lo_ptr;
extern uint64_t g_gc_heap_hi_ptr;
extern uint64_t g_gc_mark_fn;

// Look up a profile by main NSO build_id and activate it.
const GameProfile *game_profile_select_by_build_id(const char *build_id);

// Find a profile by short id (e.g., "ff6"), or NULL.
const GameProfile *game_profile_find_by_id(const char *id);

// Iterate over all registered profiles.
const GameProfile *game_profile_all(int *out_count);

#ifdef __cplusplus
}
#endif
