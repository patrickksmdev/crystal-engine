#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// C-compatible state/snapshot API owned by the FF I-VI Pixel Remaster plugin.
// Kept out of generic host headers (nnsdk/nvn/menu.h) so the host runtime stays
// independent of game-specific overlays, mechanics, and settings.

// Plugin settings getters (implemented in ff_pr_ui.cpp).
bool prism_menu_ff5_master_passives(void);
bool prism_menu_ff5_master_stats(void);
bool prism_menu_ff5_all_equip(void);
bool prism_menu_ff5_free_commands(void);
bool prism_menu_ff5_any_job_blue(void);
bool prism_menu_ff5_all_jobs(void);
bool prism_menu_ff5_job_mastered_toast(void);
bool prism_menu_ff5_always_control_catch(void);
bool prism_menu_ff5_always_sword_dance(void);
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
bool prism_menu_ff6_unlimited_esper(void);
bool prism_menu_ff6_esper_mastered_toast(void);
int prism_menu_ff6_retro_esper_lv(void); // 0=Off, 10, 15, 20, 25
bool prism_menu_ff4_edward_no_auto_hide(void);
bool prism_menu_ff4_edward_sing_100(void);
bool prism_menu_ff4_darkness_no_hp_cost(void);
bool prism_menu_ff4_recall_no_fail(void);
bool prism_menu_ff4_instant_cast(void);
bool prism_menu_ff4_fast_jump(void);
bool prism_menu_ff4_rosa_pray_100(void);
bool prism_menu_ff6_runic_ignore_allies(void);
bool prism_menu_ff6_runic_keep_on_act(void);
bool prism_menu_ff6_runic_any_weapon(void);
bool prism_menu_ff6_no_joker_death(void);
bool prism_menu_restore_spell_charges(void);
void prism_menu_set_ff6_runic_active(bool active);
void prism_menu_set_ff6_runic_state(bool active, float norm_x, float norm_y);
int32_t prism_menu_get_selected_rage_mid(void);
void prism_menu_set_selected_rage_mid(int32_t mid);
bool prism_menu_enemy_status(void);
bool prism_menu_treasure_overlay(void);
bool prism_menu_bestiary_overlay(void);
bool prism_menu_extras_overlay(void);
bool prism_menu_debug_overlay(void);
float prism_menu_enc_mult(void);
int prism_menu_rare_enc_mode(void);      // 0=Off, 1=Rare Pool, 2=Rarest Only
int prism_menu_battle_start_mode(void);  // 0=Normal, 1=No Ambush, 2=Always Preemptive
bool prism_menu_always_run(void);
bool prism_menu_ff6_keep_shadow(void);
bool prism_menu_drop_100(void);
int prism_menu_rare_drop_mode(void);     // 0=Off, 1=Rare Pool, 2=Rarest Only
bool prism_menu_steal_100(void);

#define PRISM_MAX_ENEMY_ATB 16
#define PRISM_MAX_ENEMY_STATUS 8

// Compact enemy status icon kinds (drawn as vector icons via ImDrawList).
enum {
    PRISM_ST_NONE         = 0,
    PRISM_ST_POISON       = 1,
    PRISM_ST_BLIND        = 2,
    PRISM_ST_SILENCE      = 3,
    PRISM_ST_SLEEP        = 4,
    PRISM_ST_PARALYSIS    = 5,
    PRISM_ST_STOP         = 6,
    PRISM_ST_SLOW         = 7,
    PRISM_ST_PETRIFY      = 8,
    PRISM_ST_CONFUSE      = 9,
    PRISM_ST_BERSERK      = 10,
    PRISM_ST_TOAD         = 11,
    PRISM_ST_MINI         = 12,
    PRISM_ST_OLD          = 13,
    PRISM_ST_ZOMBIE       = 14,
    PRISM_ST_HASTE        = 15,
    PRISM_ST_PROTECT      = 16,
    PRISM_ST_SHELL        = 17,
    PRISM_ST_REFLECT      = 18,
    PRISM_ST_REGEN        = 19,
    PRISM_ST_BLINK        = 20,
    PRISM_ST_FLOAT        = 21,
    PRISM_ST_DEBUFF_OTHER = 22,
    PRISM_ST_BUFF_OTHER   = 23,
    PRISM_ST_INVISIBLE    = 24,
    PRISM_ST_RERAISE      = 25,
    PRISM_ST_KAPPA        = 26,
};

typedef struct {
    float ratio;               // 0.0f .. 1.0f
    float screen_x;            // normalized 0.0f .. 1.0f (left to right)
    float screen_y;            // normalized 0.0f .. 1.0f (top to bottom, feet anchor)
    float screen_top_y;        // normalized 0.0f .. 1.0f (sprite top; 0 = unavailable/fallback)
    int32_t hp;                // current HP
    int32_t max_hp;            // max HP
    int32_t monster_id;        // monster ID (0 if unavailable)
    uint32_t weak_mask;        // bitmask of weak Last.Defaine.AttributeType values (+ bit 24 undead)
    uint32_t resist_mask;      // bitmask of half-damage resistances
    uint32_t immune_mask;      // bitmask of null/immune resistances
    uint32_t absorb_mask;      // bitmask of absorbed elements
    uint64_t cond_resist_mask; // bitmask of resisted/immune ConditionIds (ConfirmedResistanceCondtionList)
    int32_t steal_id[2];       // StealContentId1/2 (0 = none)
    char steal_text[64];       // resolved localized steal name(s)
    char drop_text[4][48];     // up to 4 distinct resolved drop item names
    uint8_t drop_count;
    uint8_t drop_rate;         // overall DropRate (0..100, or 100 when Always Drop is ON)
    uint8_t ready;             // ATB >= 100
    uint8_t chanting;          // currently chanting/casting
    uint8_t scanned;           // 1 if revealed (or require_libra is OFF)
    uint8_t has_blue_magic;    // 1 if enemy can teach Blue Magic (FF5) / Lore (FF6)
    uint8_t has_rage;          // FF6: 1 if Rage not yet learned by Gau, 2 if learned, 0 otherwise
    uint8_t in_bestiary;       // 1 if enemy is already registered in PictureBook/Bestiary
    uint8_t stolen;            // 1 if Steal already succeeded on this enemy in the current battle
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
    uint8_t preview;    // 1 when previewing cursor-selected area in GPS Map Selection menu
} PrismBestiarySnapshot;

typedef struct {
    int32_t learned;
    int32_t available;  // FF6: distinct Rages unlocked in BeastFieldEncount (0 if unavailable)
    int32_t total;
    uint8_t in_veldt;
    uint8_t valid;
} PrismRageSnapshot;

#define PRISM_MAX_AREA_EXTRAS 4

typedef struct {
    char label[24];       // e.g. "Piano", "Song" (checkbox) or "Pianos", "Songs" (counter)
    int32_t current;      // count done (local in towns, global on world map / GPS)
    int32_t total;        // count total (local in towns, global on world map / GPS)
    uint8_t is_checkbox;  // 1 = draw vector checkbox instead of "current/total"
    uint8_t done;         // 1 = completed (green), 0 = pending (amber/gold)
    uint8_t color_kind;   // 0=amber, 1=sky, 2=violet, 3=mint
} PrismAreaExtraEntry;

typedef struct {
    int32_t area_id;
    char area_name[64];
    int32_t count;
    PrismAreaExtraEntry entries[PRISM_MAX_AREA_EXTRAS];
    uint8_t valid;
} PrismAreaExtrasSnapshot;

void prism_treasure_set_snapshot(const PrismTreasureSnapshot *snap);
void prism_treasure_clear(void);
void prism_bestiary_set_snapshot(const PrismBestiarySnapshot *snap);
void prism_bestiary_clear(void);
void prism_rage_set_snapshot(const PrismRageSnapshot *snap);
void prism_rage_clear(void);
void prism_area_extras_set_snapshot(const PrismAreaExtrasSnapshot *snap);
void prism_area_extras_clear(void);
void prism_area_extras_set_preview(const PrismAreaExtrasSnapshot *snap);
void prism_area_extras_clear_preview(void);

void prism_enemy_atb_set_snapshot(const PrismEnemyAtbEntry *entries, int count);
void prism_enemy_atb_clear(void);

#ifdef __cplusplus
}
#endif
