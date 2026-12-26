#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct GameProfile {
    const char *id;          // Short identifier: "ff1" .. "ff6"
    const char *name;        // Display name
    const char *title_id;    // Switch Title ID (hex)
    const char *build_id;    // Main NSO build ID (lowercase hex, trailing zeros stripped)

    // Boehm GC stack/register marking hook (0 = disabled until discovered for this build)
    uint64_t gc_push_current_stack;
    uint64_t gc_heap_lo_ptr;
    uint64_t gc_heap_hi_ptr;
    uint64_t gc_mark_fn;

    // Optional gameplay mod hooks (0 = not applicable / disabled)
    uint64_t ff5_add_passive;       // Serial.FF5.Management.JobInfomationData::AddPassive
    uint64_t ff5_remove_passive;    // Serial.FF5.Management.JobInfomationData::RemovePassive
    uint64_t ff5_change_parameter;  // Serial.FF5.Management.JobInfomationData::ChangeParameter
    uint64_t ff5_get_param_helper;  // OwnedCharacterData.Parameter helper (used by ResetCorrectionParameter)
    uint64_t ff5_get_result_abp;    // Last.Management.CheatSettingsClient::GetResultAbp
    uint64_t ff5_can_equipped;      // Serial.FF5.Management.JobInfomationData::CanEquipped
    uint64_t ff5_free_cmd_enabled;  // non-zero when FF5 free-command-slots hooks are mapped for this build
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
