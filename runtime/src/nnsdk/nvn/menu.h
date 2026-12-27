#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Thread-safe C API for hle_nn_hid.c and hle_nn_os.c
bool crystal_menu_is_open(void);
void crystal_menu_toggle(void);
void crystal_menu_close(void);
void crystal_menu_push_event(const void* sdl_event);
float crystal_menu_master_volume(void);
int crystal_menu_operation_mode(void);
bool crystal_menu_fullscreen(void);
void crystal_menu_set_fullscreen(bool fullscreen);
int crystal_menu_window_width(void);
int crystal_menu_window_height(void);
void crystal_menu_set_window_size(int width, int height);
int crystal_menu_render_scale(void);
float crystal_menu_fsr_sharpness(void);
int crystal_menu_turbo_factor(void);
int crystal_menu_turbo_pad_bind(void);
int crystal_menu_auto_turbo_pad_bind(void);
int crystal_menu_pad_bind(void);
int crystal_menu_screenshot_pad_bind(void);
void crystal_menu_set_turbo_held(bool held);
void crystal_menu_toggle_turbo(void);
void crystal_menu_toggle_auto_turbo(void);
bool crystal_menu_ff5_master_passives(void);
bool crystal_menu_ff5_master_stats(void);
bool crystal_menu_ff5_all_equip(void);
bool crystal_menu_ff5_free_commands(void);
bool crystal_menu_ff5_any_job_blue(void);
bool crystal_menu_enemy_atb(void);
bool crystal_menu_enemy_hp(void);
bool crystal_menu_enemy_hp_text(void);
bool crystal_menu_require_libra(void);
bool crystal_menu_libra_bestiary(void);
bool crystal_menu_enemy_weak(void);
bool crystal_menu_enemy_loot(void);
bool crystal_menu_enemy_blue(void);
bool crystal_menu_enemy_status(void);
bool crystal_menu_skip_logos(void);
bool crystal_menu_treasure_overlay(void);
bool crystal_menu_bestiary_overlay(void);
bool crystal_menu_debug_overlay(void);
float crystal_menu_enc_mult(void);
bool crystal_menu_drop_100(void);
bool crystal_menu_rare_drop_only(void);
bool crystal_menu_steal_100(void);

#define CRYSTAL_MAX_ENEMY_ATB 16
#define CRYSTAL_MAX_ENEMY_STATUS 8

// Compact enemy status icon kinds (drawn as vector icons via ImDrawList).
enum {
    CRYSTAL_ST_NONE      = 0,
    CRYSTAL_ST_POISON    = 1,
    CRYSTAL_ST_BLIND     = 2,
    CRYSTAL_ST_SILENCE   = 3,
    CRYSTAL_ST_SLEEP     = 4,
    CRYSTAL_ST_PARALYSIS = 5,
    CRYSTAL_ST_STOP      = 6,
    CRYSTAL_ST_SLOW      = 7,
    CRYSTAL_ST_PETRIFY   = 8,
    CRYSTAL_ST_CONFUSE   = 9,
    CRYSTAL_ST_BERSERK   = 10,
    CRYSTAL_ST_TOAD      = 11,
    CRYSTAL_ST_MINI      = 12,
    CRYSTAL_ST_OLD       = 13,
    CRYSTAL_ST_ZOMBIE    = 14,
    CRYSTAL_ST_HASTE     = 15,
    CRYSTAL_ST_PROTECT   = 16,
    CRYSTAL_ST_SHELL     = 17,
    CRYSTAL_ST_REFLECT   = 18,
    CRYSTAL_ST_REGEN     = 19,
    CRYSTAL_ST_BLINK     = 20,
    CRYSTAL_ST_FLOAT     = 21,
    CRYSTAL_ST_DEBUFF_OTHER = 22,
    CRYSTAL_ST_BUFF_OTHER   = 23,
};
typedef struct {
    float ratio;      // 0.0f .. 1.0f
    float screen_x;   // normalized 0.0f .. 1.0f (left to right)
    float screen_y;   // normalized 0.0f .. 1.0f (top to bottom, feet anchor)
    float screen_top_y; // normalized 0.0f .. 1.0f (sprite top; 0 = unavailable/fallback)
    int32_t hp;       // current HP
    int32_t max_hp;   // max HP
    int32_t monster_id; // monster ID (0 if unavailable)
    uint32_t weak_mask; // bitmask of weak Last.Defaine.AttributeType values
    int32_t steal_id[2]; // StealContentId1/2 (0 = none)
    char steal_text[64]; // resolved localized steal name(s)
    char drop_text[4][48]; // up to 4 distinct resolved drop item names
    uint8_t drop_count;
    uint8_t drop_rate;   // overall DropRate (0..100, or 100 when Always Drop is ON)
    uint8_t ready;    // ATB >= 100
    uint8_t chanting; // currently chanting/casting
    uint8_t scanned;  // 1 if revealed (or require_libra is OFF)
    uint8_t has_blue_magic; // 1 if enemy can teach Blue Magic (FF5) / Lore (FF6)
    uint8_t stolen;   // 1 if Steal already succeeded on this enemy in the current battle
    uint8_t status_count;
    uint8_t status_icons[CRYSTAL_MAX_ENEMY_STATUS];
} CrystalEnemyAtbEntry;

typedef struct {
    int32_t area_id;
    int32_t chests_opened;
    int32_t chests_total;
    int32_t hidden_opened;
    int32_t hidden_total;
    char area_name[64];
    uint8_t valid;
} CrystalTreasureSnapshot;

typedef struct {
    int32_t area_id;
    int32_t map_id;
    int32_t found;
    int32_t total;
    char area_name[64];
    uint8_t valid;
} CrystalBestiarySnapshot;

void crystal_treasure_set_snapshot(const CrystalTreasureSnapshot *snap);
void crystal_treasure_clear(void);
void crystal_bestiary_set_snapshot(const CrystalBestiarySnapshot *snap);
void crystal_bestiary_clear(void);

void crystal_enemy_atb_set_snapshot(const CrystalEnemyAtbEntry *entries, int count);
void crystal_enemy_atb_clear(void);
void crystal_set_in_battle(bool in_battle);
uint64_t crystal_game_ticks(uint64_t real_ticks);
int crystal_swkbd_prompt(const char* initial, char* out, size_t out_cap);

#ifdef __cplusplus
}  // extern "C"

#include "nnsdk/nvn/vk.h"

namespace nvn::menu {

// Render thread: draws the ImGui overlay onto the swapchain image (expected in
// TRANSFER_DST_OPTIMAL on entry and left in TRANSFER_DST_OPTIMAL on exit).
// No-op when the menu is closed.
void record(VkCommandBuffer cmd, VkImage image, VkExtent2D extent, VkFormat format);

// Destroys swapchain-dependent framebuffers/image views (safe to call on resize or finalize).
void reset();

// Shuts down ImGui and Vulkan resources.
void shutdown();

}  // namespace nvn::menu
#endif
