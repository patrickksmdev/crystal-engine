#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Thread-safe C API for hle_nn_hid.c and hle_nn_os.c
bool prism_menu_is_open(void);
void prism_menu_toggle(void);
void prism_menu_close(void);
void prism_menu_push_event(const void* sdl_event);
float prism_menu_master_volume(void);
int prism_menu_operation_mode(void);
bool prism_menu_fullscreen(void);
void prism_menu_set_fullscreen(bool fullscreen);
int prism_menu_window_width(void);
int prism_menu_window_height(void);
void prism_menu_set_window_size(int width, int height);
int prism_menu_render_scale(void);
float prism_menu_fsr_sharpness(void);
int prism_menu_turbo_factor(void);
int prism_menu_turbo_pad_bind(void);
int prism_menu_auto_turbo_pad_bind(void);
int prism_menu_pad_bind(void);
int prism_menu_screenshot_pad_bind(void);
void prism_menu_set_turbo_held(bool held);
void prism_menu_toggle_turbo(void);
void prism_menu_toggle_auto_turbo(void);
void prism_menu_set_map_menu_open(bool open);
void prism_menu_notify_shop_menu_open(void);
void prism_menu_set_load_game_open(bool open);
void prism_menu_notify_battle_menu_active(void);
void prism_menu_notify_battle_pause_active(bool active);
void prism_menu_set_battle_ability_open(bool open);
void prism_menu_set_turbo_force_paused(bool paused);
bool prism_menu_ff5_master_passives(void);
bool prism_menu_ff5_master_stats(void);
bool prism_menu_ff5_all_equip(void);
bool prism_menu_ff5_free_commands(void);
bool prism_menu_ff5_any_job_blue(void);
bool prism_menu_enemy_atb(void);
bool prism_menu_enemy_hp(void);
bool prism_menu_enemy_hp_text(void);
bool prism_menu_require_libra(void);
bool prism_menu_libra_bestiary(void);
bool prism_menu_enemy_weak(void);
bool prism_menu_enemy_loot(void);
bool prism_menu_enemy_blue(void);
bool prism_menu_enemy_rage(void);
bool prism_menu_ff6_veldt_skip_done(void);
bool prism_menu_ff6_veldt_learn_all(void);
bool prism_menu_ff6_veldt_instant_return(void);
bool prism_menu_ff6_rage_preview(void);
bool prism_menu_ff6_instant_blitz(void);
bool prism_menu_ff6_runic_indicator(void);
bool prism_menu_ff6_instant_bushido(void);
bool prism_menu_ff6_runic_ignore_allies(void);
bool prism_menu_ff6_runic_keep_on_act(void);
bool prism_menu_ff6_runic_any_weapon(void);
void prism_menu_set_ff6_runic_active(bool active);
void prism_menu_set_ff6_runic_state(bool active, float norm_x, float norm_y);
int32_t prism_menu_get_selected_rage_mid(void);
void prism_menu_set_selected_rage_mid(int32_t mid);
bool prism_menu_enemy_status(void);
bool prism_menu_skip_logos(void);
bool prism_menu_treasure_overlay(void);
bool prism_menu_bestiary_overlay(void);
bool prism_menu_debug_overlay(void);
float prism_menu_enc_mult(void);
int prism_menu_rare_enc_mode(void);  // 0=Off, 1=Rare Pool, 2=Rarest Only
int prism_menu_battle_start_mode(void);  // 0=Normal, 1=No Ambush, 2=Always Preemptive
bool prism_menu_always_run(void);
bool prism_menu_ff6_keep_shadow(void);
bool prism_menu_drop_100(void);
int prism_menu_rare_drop_mode(void);  // 0=Off, 1=Rare Pool, 2=Rarest Only
bool prism_menu_steal_100(void);

#define PRISM_MAX_ENEMY_ATB 16
#define PRISM_MAX_ENEMY_STATUS 8

// Compact enemy status icon kinds (drawn as vector icons via ImDrawList).
enum {
    PRISM_ST_NONE      = 0,
    PRISM_ST_POISON    = 1,
    PRISM_ST_BLIND     = 2,
    PRISM_ST_SILENCE   = 3,
    PRISM_ST_SLEEP     = 4,
    PRISM_ST_PARALYSIS = 5,
    PRISM_ST_STOP      = 6,
    PRISM_ST_SLOW      = 7,
    PRISM_ST_PETRIFY   = 8,
    PRISM_ST_CONFUSE   = 9,
    PRISM_ST_BERSERK   = 10,
    PRISM_ST_TOAD      = 11,
    PRISM_ST_MINI      = 12,
    PRISM_ST_OLD       = 13,
    PRISM_ST_ZOMBIE    = 14,
    PRISM_ST_HASTE     = 15,
    PRISM_ST_PROTECT   = 16,
    PRISM_ST_SHELL     = 17,
    PRISM_ST_REFLECT   = 18,
    PRISM_ST_REGEN     = 19,
    PRISM_ST_BLINK     = 20,
    PRISM_ST_FLOAT     = 21,
    PRISM_ST_DEBUFF_OTHER = 22,
    PRISM_ST_BUFF_OTHER   = 23,
    PRISM_ST_INVISIBLE    = 24,
    PRISM_ST_RERAISE      = 25,
    PRISM_ST_KAPPA        = 26,
};
typedef struct {
    float ratio;      // 0.0f .. 1.0f
    float screen_x;   // normalized 0.0f .. 1.0f (left to right)
    float screen_y;   // normalized 0.0f .. 1.0f (top to bottom, feet anchor)
    float screen_top_y; // normalized 0.0f .. 1.0f (sprite top; 0 = unavailable/fallback)
    int32_t hp;       // current HP
    int32_t max_hp;   // max HP
    int32_t monster_id; // monster ID (0 if unavailable)
    uint32_t weak_mask;   // bitmask of weak Last.Defaine.AttributeType values (+ bit 24 undead)
    uint32_t resist_mask; // bitmask of half-damage resistances
    uint32_t immune_mask; // bitmask of null/immune resistances
    uint32_t absorb_mask; // bitmask of absorbed elements
    uint64_t cond_resist_mask; // bitmask of resisted/immune ConditionIds (ConfirmedResistanceCondtionList)
    int32_t steal_id[2]; // StealContentId1/2 (0 = none)
    char steal_text[64]; // resolved localized steal name(s)
    char drop_text[4][48]; // up to 4 distinct resolved drop item names
    uint8_t drop_count;
    uint8_t drop_rate;   // overall DropRate (0..100, or 100 when Always Drop is ON)
    uint8_t ready;    // ATB >= 100
    uint8_t chanting; // currently chanting/casting
    uint8_t scanned;  // 1 if revealed (or require_libra is OFF)
    uint8_t has_blue_magic; // 1 if enemy can teach Blue Magic (FF5) / Lore (FF6)
    uint8_t has_rage;       // FF6: 1 if Rage not yet learned by Gau, 2 if learned, 0 otherwise
    uint8_t in_bestiary; // 1 if enemy is already registered in PictureBook/Bestiary
    uint8_t stolen;   // 1 if Steal already succeeded on this enemy in the current battle
    uint8_t status_count;
    uint8_t status_icons[PRISM_MAX_ENEMY_STATUS];
} PrismEnemyAtbEntry;

typedef struct {
    int32_t area_id;
    int32_t chests_opened;
    int32_t chests_total;
    int32_t hidden_opened;
    int32_t hidden_total;
    char area_name[64];
    uint8_t valid;
} PrismTreasureSnapshot;

typedef struct {
    int32_t area_id;
    int32_t map_id;
    int32_t found;
    int32_t total;
    char area_name[64];
    uint8_t valid;
} PrismBestiarySnapshot;

typedef struct {
    int32_t learned;
    int32_t available;  // FF6: distinct Rages unlocked in BeastFieldEncount (0 if unavailable)
    int32_t total;
    uint8_t in_veldt;
    uint8_t valid;
} PrismRageSnapshot;

void prism_treasure_set_snapshot(const PrismTreasureSnapshot *snap);
void prism_treasure_clear(void);
void prism_bestiary_set_snapshot(const PrismBestiarySnapshot *snap);
void prism_bestiary_clear(void);
void prism_rage_set_snapshot(const PrismRageSnapshot *snap);
void prism_rage_clear(void);

void prism_enemy_atb_set_snapshot(const PrismEnemyAtbEntry *entries, int count);
void prism_enemy_atb_clear(void);
void prism_set_in_battle(bool in_battle);
uint64_t prism_game_ticks(uint64_t real_ticks);
int prism_swkbd_prompt(const char* initial, char* out, size_t out_cap);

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
