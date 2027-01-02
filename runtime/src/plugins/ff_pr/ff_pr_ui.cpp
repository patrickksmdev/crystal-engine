#include "plugins/ff_pr/ff_pr_api.h"
#include "plugins/ff_pr/ff_pr_ui.h"
#include "plugins/ff_pr/ff_pr_profile.h"
#include "prism_plugin.h"

#include "game_profile.h"
#include "plugins/ff_pr/missable_data.h"
#include "plugins/ff_pr/missable_monsters.h"
#include "plugins/ff_pr/ff6_rage_info.h"
#include "nnsdk/nvn/menu.h"

#include <algorithm>
#include <atomic>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>

#include "imgui.h"

// Defined in plugins/ff_pr/ff_pr_hooks.c
extern "C" void prism_ff5_request_live_refresh(void);
extern "C" uint32_t ff_pr_get_selected_attr_mask(void);
extern "C" uint64_t ff_pr_get_selected_cond_mask(void);

namespace {

std::atomic<bool> g_ff5_master_passives{false};  // FF5: keep mastered job passives on all jobs
std::atomic<bool> g_ff5_master_stats{false};     // FF5: keep mastered job stat bonuses on all jobs
std::atomic<bool> g_ff5_all_equip{false};        // FF5: allow all equipment on all jobs
std::atomic<bool> g_ff5_free_commands{false};    // FF5: free command slots (experimental)
std::atomic<bool> g_ff5_any_job_blue{false};     // FF5: learn Blue Magic on any job
std::atomic<bool> g_ff5_all_jobs{false};         // FF5: unlock all 22 jobs from start (Job Fiesta)
std::atomic<bool> g_ff5_job_mastered_toast{false}; // FF5: show toast after battle when equipped Job reaches ★
std::atomic<bool> g_ff5_always_control_catch{false}; // FF5: 100% success rate for !Control and !Catch
std::atomic<bool> g_ff5_always_sword_dance{false};   // FF5: always trigger Sword Dance when using !Dance
std::atomic<bool> g_ff6_keep_shadow{false};      // FF6: prevent Shadow from randomly leaving after battles
std::atomic<bool> g_enemy_atb{false};            // FF4/FF5/FF6: show world-space enemy ATB bars
std::atomic<bool> g_enemy_hp{false};             // FF1-FF6: show world-space enemy HP bars
std::atomic<bool> g_enemy_hp_text{false};        // FF1-FF6: show enemy HP numbers above bar
std::atomic<bool> g_require_libra{false};        // FF2-FF6: hide HP info until Libra/Scan is used
std::atomic<bool> g_libra_bestiary{false};       // FF2-FF6: also reveal monsters unlocked in Bestiary
std::atomic<bool> g_enemy_weak{false};           // FF1-FF6: show enemy elemental weaknesses
std::atomic<bool> g_enemy_status{false};         // FF1-FF6: show enemy active status icons
std::atomic<bool> g_enemy_loot{false};           // FF1-FF6: show enemy steal/drop items
std::atomic<bool> g_enemy_blue{false};           // FF5/FF6: indicate Blue Magic / Lore enemies
std::atomic<bool> g_enemy_rage{false};           // FF6: indicate unlearned Gau Rage enemies + Veldt counter
std::atomic<bool> g_ff6_veldt_skip_done{false};  // FF6: skip Veldt packs with no unlearned Rages
std::atomic<bool> g_ff6_veldt_learn_all{false};  // FF6: learn Rages from all Veldt fights while Gau is away
std::atomic<bool> g_ff6_veldt_instant_return{false}; // FF6: fill Gau ATB instantly when he returns on the Veldt
std::atomic<bool> g_ff6_rage_preview{false};     // FF6: show compact Rage action/element tooltip in battle
std::atomic<bool> g_ff6_instant_blitz{false};    // FF6: auto-complete Sabin Blitz directional input
std::atomic<bool> g_ff6_runic_indicator{false};  // FF6: show RUNIC ACTIVE badge when Celes Runic is up
std::atomic<bool> g_ff6_instant_bushido{false};  // FF6: skip Cyan Bushido charge wait time
std::atomic<bool> g_ff6_unlimited_esper{false};  // FF6: allow summoning the same Esper multiple times per battle
std::atomic<bool> g_ff6_no_joker_death{false};   // FF6: replace Setzer's party-wipe Joker's Death with Airship
std::atomic<bool> g_ff6_esper_mastered_toast{false}; // FF6: show toast after battle when equipped Esper is 100% mastered
std::atomic<int> g_ff6_retro_esper_lv{0};            // FF6: virtual retroactive Esper stat floor (0=Off, 10, 15, 20, 25)
std::atomic<bool> g_ff4_edward_no_auto_hide{false};  // FF4: prevent Edward from auto-hiding at low HP
std::atomic<bool> g_ff4_edward_sing_100{false};      // FF4: remove Sing dud & boost song accuracy to 100%
std::atomic<bool> g_ff4_darkness_no_hp_cost{false};  // FF4: remove HP cost from Dark Knight Cecil's Darkness
std::atomic<bool> g_ff4_recall_no_fail{false};       // FF4: remove 20% failure chance from Tellah's Recall
std::atomic<bool> g_ff4_instant_cast{false};         // FF4: skip player spell/skill charge wait time
std::atomic<bool> g_ff4_fast_jump{false};            // FF4: skip Kain's Jump air-time wait
std::atomic<bool> g_restore_spell_charges{false};    // FF1/FF3: restore +1 spell charge per level after battle victory
std::atomic<bool> g_ff4_rosa_pray_100{false};        // FF4: remove 50% failure chance from Rosa's Pray
std::atomic<bool> g_ff6_runic_ignore_allies{false}; // FF6: Runic ignores ally spells
std::atomic<bool> g_ff6_runic_keep_on_act{false};   // FF6: keep Runic active when Celes acts
std::atomic<bool> g_ff6_runic_any_weapon{false};    // FF6: allow Runic without a sword equipped
std::atomic<bool> g_ff6_runic_active{false};
std::atomic<float> g_ff6_runic_norm_x{-1.0f};
std::atomic<float> g_ff6_runic_norm_y{-1.0f};
std::atomic<int32_t> g_ff6_selected_rage_mid{0};
std::atomic<bool> g_enemy_missable{false};       // FF2-FF6: indicate missable Bestiary enemies
std::atomic<bool> g_drop_100{false};             // FF1-FF6: force 100% monster drop rate
std::atomic<int> g_rare_drop_mode{0};            // FF1-FF6: 0=Off, 1=Rare Pool, 2=Rarest Only
std::atomic<int> g_rare_enc_mode{0};             // FF1-FF6: 0=Off, 1=Rare Pool, 2=Rarest Only
std::atomic<int> g_battle_start_mode{0};         // FF1-FF6: 0=Normal, 1=No Ambush, 2=Always Preemptive
std::atomic<bool> g_always_run{false};           // FF1-FF6: force 100% flee roll (respects unrunnable fights)
std::atomic<bool> g_steal_100{false};            // FF3-FF6: force 100% steal success rate
std::atomic<float> g_enc_mult{1.0f};             // FF1-FF6: random encounter rate (0.5x .. 4.0x)
std::atomic<bool> g_treasure_overlay{false};     // FF1-FF6: show area chest counter mini-overlay
std::atomic<bool> g_bestiary_overlay{false};     // FF1-FF6: show area bestiary counter mini-overlay
std::atomic<bool> g_extras_overlay{false};       // FF5: show area pianos & bard songs overlay
std::atomic<bool> g_debug_overlay{false};        // Modder/Debug info overlay (AreaId, MapId, Monsters, FPS)

std::mutex g_treasure_mu;
PrismTreasureSnapshot g_treasure_snap{};
std::mutex g_bestiary_mu;
PrismBestiarySnapshot g_bestiary_snap{};
std::mutex g_rage_mu;
PrismRageSnapshot g_rage_snap{};
std::mutex g_area_extras_mu;
PrismAreaExtrasSnapshot g_area_extras_snap{};
PrismAreaExtrasSnapshot g_area_extras_preview_snap{};
std::mutex g_atb_mu;
PrismEnemyAtbEntry g_atb_entries[PRISM_MAX_ENEMY_ATB];
int g_atb_count = 0;

void draw_section_label(const char* title, const prism_ui::UiFonts& fonts, float scale, bool restart_all = false) {
    prism_ui::push_bold(fonts);
    ImGui::SetWindowFontScale(0.86f);
    ImGui::TextColored(prism_ui::kAccent, "%s", title);
    ImGui::SetWindowFontScale(1.0f);
    prism_ui::pop_bold(fonts);
    if (restart_all) {
        ImGui::SameLine(0.0f, 8.0f * scale);
        prism_ui::draw_badge("Restart", IM_COL32(238, 175, 62, 42), IM_COL32(246, 198, 102, 240), scale, 0.76f);
    }
    ImGui::Spacing();
    prism_ui::draw_row_divider(0.24f);
    ImGui::Dummy(ImVec2(0, 6.0f * scale));
}

void draw_status_icon(ImDrawList* dl, float cx, float cy, float r, uint8_t kind) {
    const float t = std::max(1.1f, r * 0.22f);
    ImU32 bg = IM_COL32(14, 16, 26, 225);
    ImU32 fg = IM_COL32(235, 235, 240, 255);
    ImU32 rim = IM_COL32(110, 120, 145, 210);
    bool is_buff = (kind >= PRISM_ST_HASTE && kind <= PRISM_ST_FLOAT) ||
                   kind == PRISM_ST_BUFF_OTHER || kind == PRISM_ST_INVISIBLE ||
                   kind == PRISM_ST_RERAISE;
    switch (kind) {
    case PRISM_ST_POISON:    fg = IM_COL32(120, 236, 70, 255);  rim = IM_COL32(95, 195, 55, 230); break;
    case PRISM_ST_BLIND:     fg = IM_COL32(190, 178, 225, 255); rim = IM_COL32(130, 118, 170, 230); break;
    case PRISM_ST_SILENCE:   fg = IM_COL32(124, 200, 255, 255); rim = IM_COL32(82, 145, 205, 230); break;
    case PRISM_ST_SLEEP:     fg = IM_COL32(196, 158, 255, 255); rim = IM_COL32(145, 108, 210, 230); break;
    case PRISM_ST_PARALYSIS: fg = IM_COL32(255, 224, 85, 255);  rim = IM_COL32(215, 175, 45, 230); break;
    case PRISM_ST_STOP:      fg = IM_COL32(255, 112, 72, 255);  rim = IM_COL32(215, 75, 45, 230); break;
    case PRISM_ST_SLOW:      fg = IM_COL32(255, 166, 62, 255);  rim = IM_COL32(210, 122, 35, 230); break;
    case PRISM_ST_PETRIFY:   fg = IM_COL32(182, 190, 202, 255); rim = IM_COL32(125, 132, 144, 230); break;
    case PRISM_ST_CONFUSE:   fg = IM_COL32(255, 110, 199, 255); rim = IM_COL32(205, 70, 150, 230); break;
    case PRISM_ST_BERSERK:   fg = IM_COL32(255, 78, 78, 255);   rim = IM_COL32(210, 48, 48, 230); break;
    case PRISM_ST_TOAD:      fg = IM_COL32(95, 225, 185, 255);  rim = IM_COL32(60, 170, 140, 230); break;
    case PRISM_ST_KAPPA:     fg = IM_COL32(115, 215, 110, 255); rim = IM_COL32(72, 165, 68, 230); break;
    case PRISM_ST_MINI:      fg = IM_COL32(255, 155, 195, 255); rim = IM_COL32(205, 108, 150, 230); break;
    case PRISM_ST_OLD:       fg = IM_COL32(210, 170, 125, 255); rim = IM_COL32(160, 120, 80, 230); break;
    case PRISM_ST_ZOMBIE:    fg = IM_COL32(160, 205, 95, 255);  rim = IM_COL32(115, 155, 62, 230); break;
    case PRISM_ST_HASTE:     fg = IM_COL32(74, 235, 255, 255);  rim = IM_COL32(55, 190, 220, 240); break;
    case PRISM_ST_PROTECT:   fg = IM_COL32(92, 184, 255, 255);  rim = IM_COL32(65, 142, 225, 240); break;
    case PRISM_ST_SHELL:     fg = IM_COL32(198, 125, 255, 255); rim = IM_COL32(150, 88, 220, 240); break;
    case PRISM_ST_REFLECT:   fg = IM_COL32(212, 248, 255, 255); rim = IM_COL32(125, 212, 240, 240); break;
    case PRISM_ST_REGEN:     fg = IM_COL32(79, 240, 139, 255);  rim = IM_COL32(52, 195, 105, 240); break;
    case PRISM_ST_BLINK:     fg = IM_COL32(152, 228, 255, 255); rim = IM_COL32(95, 182, 225, 240); break;
    case PRISM_ST_FLOAT:     fg = IM_COL32(125, 225, 255, 255); rim = IM_COL32(82, 185, 230, 240); break;
    case PRISM_ST_INVISIBLE: fg = IM_COL32(205, 225, 250, 220); rim = IM_COL32(130, 165, 215, 220); break;
    case PRISM_ST_RERAISE:   fg = IM_COL32(255, 224, 110, 255); rim = IM_COL32(235, 182, 58, 240); break;
    default:
        fg = is_buff ? IM_COL32(90, 235, 155, 255) : IM_COL32(255, 108, 92, 255);
        rim = fg;
        break;
    }

    dl->AddCircleFilled(ImVec2(cx, cy), r, bg, 16);
    dl->AddCircle(ImVec2(cx, cy), r, rim, 16, std::max(1.0f, r * 0.16f));

    const float s = r * 0.64f;
    switch (kind) {
    case PRISM_ST_POISON:
        dl->AddCircleFilled(ImVec2(cx - s * 0.35f, cy + s * 0.25f), s * 0.38f, fg, 10);
        dl->AddCircleFilled(ImVec2(cx + s * 0.35f, cy + s * 0.15f), s * 0.26f, fg, 10);
        dl->AddCircleFilled(ImVec2(cx + s * 0.02f, cy - s * 0.42f), s * 0.22f, fg, 10);
        break;
    case PRISM_ST_BLIND:
        dl->AddEllipse(ImVec2(cx, cy), ImVec2(s * 0.95f, s * 0.52f), fg, 0.0f, 12, t);
        dl->AddCircleFilled(ImVec2(cx, cy), s * 0.24f, fg, 8);
        dl->AddLine(ImVec2(cx - s * 0.8f, cy + s * 0.7f), ImVec2(cx + s * 0.8f, cy - s * 0.7f), fg, t * 1.1f);
        break;
    case PRISM_ST_SILENCE:
        dl->AddCircle(ImVec2(cx, cy - s * 0.08f), s * 0.62f, fg, 12, t);
        dl->AddLine(ImVec2(cx - s * 0.65f, cy + s * 0.65f), ImVec2(cx + s * 0.65f, cy - s * 0.65f), fg, t * 1.1f);
        break;
    case PRISM_ST_SLEEP:
        dl->AddLine(ImVec2(cx - s * 0.55f, cy - s * 0.55f), ImVec2(cx + s * 0.55f, cy - s * 0.55f), fg, t);
        dl->AddLine(ImVec2(cx + s * 0.55f, cy - s * 0.55f), ImVec2(cx - s * 0.55f, cy + s * 0.55f), fg, t);
        dl->AddLine(ImVec2(cx - s * 0.55f, cy + s * 0.55f), ImVec2(cx + s * 0.55f, cy + s * 0.55f), fg, t);
        break;
    case PRISM_ST_PARALYSIS:
        dl->AddLine(ImVec2(cx + s * 0.25f, cy - s * 0.78f), ImVec2(cx - s * 0.35f, cy + s * 0.05f), fg, t);
        dl->AddLine(ImVec2(cx - s * 0.35f, cy + s * 0.05f), ImVec2(cx + s * 0.35f, cy + s * 0.05f), fg, t);
        dl->AddLine(ImVec2(cx + s * 0.35f, cy + s * 0.05f), ImVec2(cx - s * 0.25f, cy + s * 0.78f), fg, t);
        break;
    case PRISM_ST_STOP:
        dl->AddRectFilled(ImVec2(cx - s * 0.52f, cy - s * 0.62f), ImVec2(cx - s * 0.14f, cy + s * 0.62f), fg);
        dl->AddRectFilled(ImVec2(cx + s * 0.14f, cy - s * 0.62f), ImVec2(cx + s * 0.52f, cy + s * 0.62f), fg);
        break;
    case PRISM_ST_SLOW:
        dl->AddTriangleFilled(ImVec2(cx - s * 0.55f, cy - s * 0.45f), ImVec2(cx + s * 0.55f, cy - s * 0.45f), ImVec2(cx, cy + s * 0.10f), fg);
        dl->AddTriangleFilled(ImVec2(cx - s * 0.55f, cy + s * 0.05f), ImVec2(cx + s * 0.55f, cy + s * 0.05f), ImVec2(cx, cy + s * 0.60f), fg);
        break;
    case PRISM_ST_HASTE:
        dl->AddTriangleFilled(ImVec2(cx - s * 0.55f, cy + s * 0.45f), ImVec2(cx + s * 0.55f, cy + s * 0.45f), ImVec2(cx, cy - s * 0.10f), fg);
        dl->AddTriangleFilled(ImVec2(cx - s * 0.55f, cy - s * 0.05f), ImVec2(cx + s * 0.55f, cy - s * 0.05f), ImVec2(cx, cy - s * 0.60f), fg);
        break;
    case PRISM_ST_PETRIFY: {
        ImVec2 pts[4] = {ImVec2(cx, cy - s * 0.78f), ImVec2(cx + s * 0.72f, cy), ImVec2(cx, cy + s * 0.78f), ImVec2(cx - s * 0.72f, cy)};
        dl->AddConvexPolyFilled(pts, 4, fg);
        dl->AddLine(ImVec2(cx - s * 0.25f, cy - s * 0.35f), ImVec2(cx + s * 0.22f, cy + s * 0.35f), bg, t * 0.9f);
        break;
    }
    case PRISM_ST_CONFUSE: {
        // Question mark (?) drawn as vector stroke + dot for crisp readability at any scale
        const float qt = std::max(1.3f, r * 0.24f);
        dl->PathArcTo(ImVec2(cx, cy - s * 0.28f), s * 0.34f, -3.14159f * 0.95f, 3.14159f * 0.28f, 10);
        dl->PathStroke(fg, ImDrawFlags_None, qt);
        dl->AddLine(ImVec2(cx + s * 0.22f, cy - s * 0.02f), ImVec2(cx, cy + s * 0.20f), fg, qt);
        dl->AddLine(ImVec2(cx, cy + s * 0.20f), ImVec2(cx, cy + s * 0.34f), fg, qt);
        dl->AddCircleFilled(ImVec2(cx, cy + s * 0.64f), std::max(1.1f, qt * 0.62f), fg, 8);
        break;
    }
    case PRISM_ST_BERSERK: {
        // Crossed swords (⚔): unmistakably reads as Berserk / physical rage at small sizes
        const float bt = std::max(1.35f, r * 0.22f);
        const float a = s * 0.68f;
        const float g0 = s * 0.16f;
        const float g1 = s * 0.56f;
        // Blade 1 (bottom-left -> top-right) + crossguard
        dl->AddLine(ImVec2(cx - a, cy + a), ImVec2(cx + a, cy - a), fg, bt);
        dl->AddLine(ImVec2(cx - g1, cy + g0), ImVec2(cx - g0, cy + g1), fg, bt * 0.9f);
        // Blade 2 (bottom-right -> top-left) + crossguard
        dl->AddLine(ImVec2(cx + a, cy + a), ImVec2(cx - a, cy - a), fg, bt);
        dl->AddLine(ImVec2(cx + g1, cy + g0), ImVec2(cx + g0, cy + g1), fg, bt * 0.9f);
        break;
    }
    case PRISM_ST_PROTECT: {
        ImVec2 pts[5] = {
            ImVec2(cx - s * 0.60f, cy - s * 0.62f),
            ImVec2(cx + s * 0.60f, cy - s * 0.62f),
            ImVec2(cx + s * 0.52f, cy + s * 0.15f),
            ImVec2(cx, cy + s * 0.76f),
            ImVec2(cx - s * 0.52f, cy + s * 0.15f),
        };
        dl->AddConvexPolyFilled(pts, 5, fg);
        break;
    }
    case PRISM_ST_SHELL:
        dl->AddCircle(ImVec2(cx, cy + s * 0.15f), s * 0.62f, fg, 14, t);
        dl->AddCircle(ImVec2(cx, cy + s * 0.15f), s * 0.32f, fg, 10, t);
        break;
    case PRISM_ST_REFLECT: {
        ImVec2 pts[4] = {ImVec2(cx, cy - s * 0.75f), ImVec2(cx + s * 0.68f, cy), ImVec2(cx, cy + s * 0.75f), ImVec2(cx - s * 0.68f, cy)};
        dl->AddPolyline(pts, 4, fg, ImDrawFlags_Closed, t);
        dl->AddLine(ImVec2(cx - s * 0.32f, cy + s * 0.32f), ImVec2(cx + s * 0.32f, cy - s * 0.32f), fg, t * 0.9f);
        break;
    }
    case PRISM_ST_REGEN:
        dl->AddRectFilled(ImVec2(cx - s * 0.20f, cy - s * 0.68f), ImVec2(cx + s * 0.20f, cy + s * 0.68f), fg);
        dl->AddRectFilled(ImVec2(cx - s * 0.68f, cy - s * 0.20f), ImVec2(cx + s * 0.68f, cy + s * 0.20f), fg);
        break;
    case PRISM_ST_BLINK:
        dl->AddCircle(ImVec2(cx - s * 0.25f, cy), s * 0.45f, rim, 10, t * 0.9f);
        dl->AddCircleFilled(ImVec2(cx + s * 0.25f, cy), s * 0.42f, fg, 10);
        break;
    case PRISM_ST_FLOAT: {
        ImVec2 wing[6] = {
            ImVec2(cx - s * 0.70f, cy + s * 0.45f),
            ImVec2(cx - s * 0.42f, cy - s * 0.08f),
            ImVec2(cx + s * 0.05f, cy - s * 0.56f),
            ImVec2(cx + s * 0.72f, cy - s * 0.72f),
            ImVec2(cx + s * 0.46f, cy + s * 0.02f),
            ImVec2(cx - s * 0.08f, cy + s * 0.46f),
        };
        dl->AddConvexPolyFilled(wing, 6, fg);
        dl->AddLine(ImVec2(cx + s * 0.06f, cy - s * 0.05f), ImVec2(cx + s * 0.48f, cy - s * 0.24f), bg, t * 0.75f);
        dl->AddLine(ImVec2(cx - s * 0.16f, cy + s * 0.18f), ImVec2(cx + s * 0.28f, cy + s * 0.02f), bg, t * 0.75f);
        break;
    }
    case PRISM_ST_MINI:
        dl->AddCircle(ImVec2(cx, cy), s * 0.68f, rim, 10, t * 0.8f);
        dl->AddCircleFilled(ImVec2(cx, cy), s * 0.24f, fg, 8);
        break;
    case PRISM_ST_TOAD:
        dl->AddCircleFilled(ImVec2(cx, cy + s * 0.14f), s * 0.56f, fg, 12);
        dl->AddCircleFilled(ImVec2(cx - s * 0.26f, cy - s * 0.30f), s * 0.22f, bg, 8);
        dl->AddCircleFilled(ImVec2(cx + s * 0.26f, cy - s * 0.30f), s * 0.22f, bg, 8);
        break;
    case PRISM_ST_KAPPA: {
        // Kappa/Imp head silhouette with signature flat dish on top + small beak
        dl->AddCircleFilled(ImVec2(cx, cy + s * 0.12f), s * 0.46f, fg, 12);
        dl->AddEllipseFilled(ImVec2(cx, cy - s * 0.34f), ImVec2(s * 0.48f, s * 0.18f), fg, 0.0f, 12);
        dl->AddEllipseFilled(ImVec2(cx, cy - s * 0.34f), ImVec2(s * 0.30f, s * 0.09f), bg, 0.0f, 10);
        dl->AddCircleFilled(ImVec2(cx - s * 0.18f, cy + s * 0.04f), s * 0.10f, bg, 8);
        dl->AddCircleFilled(ImVec2(cx + s * 0.18f, cy + s * 0.04f), s * 0.10f, bg, 8);
        ImVec2 beak[3] = {
            ImVec2(cx, cy + s * 0.16f),
            ImVec2(cx + s * 0.18f, cy + s * 0.34f),
            ImVec2(cx - s * 0.18f, cy + s * 0.34f),
        };
        dl->AddConvexPolyFilled(beak, 3, IM_COL32(240, 210, 90, 255));
        break;
    }
    case PRISM_ST_OLD: {
        // Walking cane (curved top hook + vertical shaft)
        const float ct = std::max(1.3f, r * 0.23f);
        dl->PathArcTo(ImVec2(cx + s * 0.05f, cy - s * 0.34f), s * 0.28f, -3.14159f, 0.0f, 8);
        dl->PathStroke(fg, ImDrawFlags_None, ct);
        dl->AddLine(ImVec2(cx + s * 0.33f, cy - s * 0.34f), ImVec2(cx + s * 0.33f, cy + s * 0.62f), fg, ct);
        dl->AddLine(ImVec2(cx - s * 0.23f, cy - s * 0.34f), ImVec2(cx - s * 0.23f, cy - s * 0.12f), fg, ct);
        break;
    }
    case PRISM_ST_ZOMBIE: {
        // Simple skull (cranium + jaw + two dark eye sockets)
        dl->AddCircleFilled(ImVec2(cx, cy - s * 0.12f), s * 0.50f, fg, 12);
        dl->AddRectFilled(ImVec2(cx - s * 0.30f, cy + s * 0.18f), ImVec2(cx + s * 0.30f, cy + s * 0.56f), fg, s * 0.10f);
        dl->AddCircleFilled(ImVec2(cx - s * 0.19f, cy - s * 0.12f), s * 0.14f, bg, 8);
        dl->AddCircleFilled(ImVec2(cx + s * 0.19f, cy - s * 0.12f), s * 0.14f, bg, 8);
        break;
    }
    case PRISM_ST_INVISIBLE:
        // Dashed hollow circle representing a faded/vanished body.
        for (int k = 0; k < 6; k++) {
            const float a0 = (float)k * (6.2831853f / 6.0f);
            const float a1 = a0 + 0.62f;
            dl->PathArcTo(ImVec2(cx, cy), s * 0.68f, a0, a1, 4);
            dl->PathStroke(fg, ImDrawFlags_None, t * 0.95f);
        }
        dl->AddCircle(ImVec2(cx, cy), s * 0.26f, rim, 10, t * 0.7f);
        break;
    case PRISM_ST_RERAISE:
        // Golden halo over a small revival diamond.
        dl->AddEllipse(ImVec2(cx, cy - s * 0.36f), ImVec2(s * 0.62f, s * 0.22f), fg, 0.0f, 14, t);
        {
            ImVec2 dia[4] = {
                ImVec2(cx, cy - s * 0.02f),
                ImVec2(cx + s * 0.32f, cy + s * 0.34f),
                ImVec2(cx, cy + s * 0.70f),
                ImVec2(cx - s * 0.32f, cy + s * 0.34f),
            };
            dl->AddConvexPolyFilled(dia, 4, fg);
        }
        break;
    default:
        dl->AddCircleFilled(ImVec2(cx, cy), s * 0.42f, fg, 10);
        break;
    }
}

void draw_element_icon(ImDrawList* dl, float icx, float icy, float icon_r, int elem, ImU32 acol, float scale) {
    dl->AddCircleFilled(ImVec2(icx, icy), icon_r, (acol & 0x00FFFFFFu) | 0x44000000u, 16);
    dl->AddCircle(ImVec2(icx, icy), icon_r, acol, 16, 1.1f * scale);
    switch (elem) {
        case 0: { // Flame
            ImVec2 outer[4] = {
                ImVec2(icx, icy - icon_r * 0.68f),
                ImVec2(icx + icon_r * 0.50f, icy + icon_r * 0.16f),
                ImVec2(icx, icy + icon_r * 0.64f),
                ImVec2(icx - icon_r * 0.50f, icy + icon_r * 0.16f),
            };
            dl->AddConvexPolyFilled(outer, 4, acol);
            ImVec2 inner[3] = {
                ImVec2(icx, icy - icon_r * 0.12f),
                ImVec2(icx + icon_r * 0.22f, icy + icon_r * 0.36f),
                ImVec2(icx - icon_r * 0.22f, icy + icon_r * 0.36f),
            };
            dl->AddConvexPolyFilled(inner, 3, IM_COL32(255, 238, 175, 245));
            break;
        }
        case 1: { // Ice / Cold crystal
            float arm = icon_r * 0.62f;
            float d = arm * 0.707f;
            dl->AddLine(ImVec2(icx, icy - arm), ImVec2(icx, icy + arm), acol, 1.3f * scale);
            dl->AddLine(ImVec2(icx - arm, icy), ImVec2(icx + arm, icy), acol, 1.3f * scale);
            dl->AddLine(ImVec2(icx - d, icy - d), ImVec2(icx + d, icy + d), acol, 1.1f * scale);
            dl->AddLine(ImVec2(icx - d, icy + d), ImVec2(icx + d, icy - d), acol, 1.1f * scale);
            break;
        }
        case 2: { // Thunder bolt
            ImVec2 p1(icx + icon_r * 0.16f, icy - icon_r * 0.70f);
            ImVec2 p2(icx - icon_r * 0.42f, icy + icon_r * 0.08f);
            ImVec2 p3(icx + icon_r * 0.08f, icy + icon_r * 0.08f);
            ImVec2 p4(icx - icon_r * 0.18f, icy + icon_r * 0.72f);
            dl->AddLine(p1, p2, acol, 1.6f * scale);
            dl->AddLine(p2, p3, acol, 1.6f * scale);
            dl->AddLine(p3, p4, acol, 1.6f * scale);
            break;
        }
        case 3: { // Earth / Ground peak
            ImVec2 tri[3] = {
                ImVec2(icx, icy - icon_r * 0.56f),
                ImVec2(icx + icon_r * 0.60f, icy + icon_r * 0.48f),
                ImVec2(icx - icon_r * 0.60f, icy + icon_r * 0.48f),
            };
            dl->AddConvexPolyFilled(tri, 3, acol);
            break;
        }
        case 4: { // Water droplet
            ImVec2 top[3] = {
                ImVec2(icx, icy - icon_r * 0.66f),
                ImVec2(icx + icon_r * 0.46f, icy + icon_r * 0.10f),
                ImVec2(icx - icon_r * 0.46f, icy + icon_r * 0.10f),
            };
            dl->AddConvexPolyFilled(top, 3, acol);
            dl->AddCircleFilled(ImVec2(icx, icy + icon_r * 0.18f), icon_r * 0.42f, acol, 12);
            break;
        }
        case 5: { // Poison bubbles
            dl->AddCircleFilled(ImVec2(icx - icon_r * 0.22f, icy + icon_r * 0.18f), icon_r * 0.30f, acol, 10);
            dl->AddCircleFilled(ImVec2(icx + icon_r * 0.26f, icy - icon_r * 0.06f), icon_r * 0.24f, acol, 10);
            dl->AddCircleFilled(ImVec2(icx - icon_r * 0.06f, icy - icon_r * 0.36f), icon_r * 0.16f, acol, 8);
            break;
        }
        case 6: { // Holy 4-point star
            ImVec2 v[4] = {
                ImVec2(icx, icy - icon_r * 0.70f),
                ImVec2(icx + icon_r * 0.22f, icy),
                ImVec2(icx, icy + icon_r * 0.70f),
                ImVec2(icx - icon_r * 0.22f, icy),
            };
            ImVec2 h[4] = {
                ImVec2(icx, icy - icon_r * 0.22f),
                ImVec2(icx + icon_r * 0.70f, icy),
                ImVec2(icx, icy + icon_r * 0.22f),
                ImVec2(icx - icon_r * 0.70f, icy),
            };
            dl->AddConvexPolyFilled(v, 4, acol);
            dl->AddConvexPolyFilled(h, 4, acol);
            break;
        }
        case 7: { // Wind lines
            dl->AddLine(ImVec2(icx - icon_r * 0.56f, icy - icon_r * 0.22f),
                        ImVec2(icx + icon_r * 0.44f, icy - icon_r * 0.22f), acol, 1.3f * scale);
            dl->AddLine(ImVec2(icx - icon_r * 0.44f, icy + icon_r * 0.12f),
                        ImVec2(icx + icon_r * 0.56f, icy + icon_r * 0.12f), acol, 1.3f * scale);
            dl->AddLine(ImVec2(icx - icon_r * 0.26f, icy + icon_r * 0.42f),
                        ImVec2(icx + icon_r * 0.26f, icy + icon_r * 0.42f), acol, 1.1f * scale);
            break;
        }
        default: {
            ImVec2 pts[4] = {
                ImVec2(icx, icy - icon_r * 0.56f),
                ImVec2(icx + icon_r * 0.50f, icy),
                ImVec2(icx, icy + icon_r * 0.56f),
                ImVec2(icx - icon_r * 0.50f, icy),
            };
            dl->AddConvexPolyFilled(pts, 4, acol);
            break;
        }
    }
}

}  // namespace

namespace ff_pr::ui {

bool has_battle_hooks() {
    const FfPrProfile* fp = ff_pr_active_profile();
    return fp && (fp->atb_update_gauge != 0 || fp->turn_update != 0);
}

void load_setting(const std::string& key, const char* val) {
    if (key == "ff5_master_passives") {
        g_ff5_master_passives.store(atoi(val) != 0, std::memory_order_relaxed);
    } else if (key == "ff5_master_stats") {
        g_ff5_master_stats.store(atoi(val) != 0, std::memory_order_relaxed);
    } else if (key == "ff5_all_equip") {
        g_ff5_all_equip.store(atoi(val) != 0, std::memory_order_relaxed);
    } else if (key == "ff5_free_commands") {
        g_ff5_free_commands.store(atoi(val) != 0, std::memory_order_relaxed);
    } else if (key == "ff5_any_job_blue") {
        g_ff5_any_job_blue.store(atoi(val) != 0, std::memory_order_relaxed);
    } else if (key == "ff5_all_jobs") {
        g_ff5_all_jobs.store(atoi(val) != 0, std::memory_order_relaxed);
    } else if (key == "ff5_job_mastered_toast") {
        g_ff5_job_mastered_toast.store(atoi(val) != 0, std::memory_order_relaxed);
    } else if (key == "ff5_always_control_catch") {
        g_ff5_always_control_catch.store(atoi(val) != 0, std::memory_order_relaxed);
    } else if (key == "ff5_always_sword_dance") {
        g_ff5_always_sword_dance.store(atoi(val) != 0, std::memory_order_relaxed);
    } else if (key == "ff6_keep_shadow") {
        g_ff6_keep_shadow.store(atoi(val) != 0, std::memory_order_relaxed);
    } else if (key == "enemy_atb") {
        g_enemy_atb.store(atoi(val) != 0, std::memory_order_relaxed);
    } else if (key == "enemy_hp") {
        g_enemy_hp.store(atoi(val) != 0, std::memory_order_relaxed);
    } else if (key == "enemy_hp_text") {
        g_enemy_hp_text.store(atoi(val) != 0, std::memory_order_relaxed);
    } else if (key == "require_libra") {
        g_require_libra.store(atoi(val) != 0, std::memory_order_relaxed);
    } else if (key == "libra_bestiary") {
        g_libra_bestiary.store(atoi(val) != 0, std::memory_order_relaxed);
    } else if (key == "enemy_weak") {
        g_enemy_weak.store(atoi(val) != 0, std::memory_order_relaxed);
    } else if (key == "enemy_status") {
        g_enemy_status.store(atoi(val) != 0, std::memory_order_relaxed);
    } else if (key == "enemy_loot") {
        g_enemy_loot.store(atoi(val) != 0, std::memory_order_relaxed);
    } else if (key == "enemy_blue") {
        g_enemy_blue.store(atoi(val) != 0, std::memory_order_relaxed);
    } else if (key == "enemy_rage") {
        g_enemy_rage.store(atoi(val) != 0, std::memory_order_relaxed);
    } else if (key == "ff6_veldt_skip_done") {
        g_ff6_veldt_skip_done.store(atoi(val) != 0, std::memory_order_relaxed);
    } else if (key == "ff6_veldt_learn_all") {
        g_ff6_veldt_learn_all.store(atoi(val) != 0, std::memory_order_relaxed);
    } else if (key == "ff6_veldt_instant_return") {
        g_ff6_veldt_instant_return.store(atoi(val) != 0, std::memory_order_relaxed);
    } else if (key == "ff6_rage_preview") {
        g_ff6_rage_preview.store(atoi(val) != 0, std::memory_order_relaxed);
    } else if (key == "ff6_instant_blitz") {
        g_ff6_instant_blitz.store(atoi(val) != 0, std::memory_order_relaxed);
    } else if (key == "ff6_runic_indicator") {
        g_ff6_runic_indicator.store(atoi(val) != 0, std::memory_order_relaxed);
    } else if (key == "ff6_instant_bushido") {
        g_ff6_instant_bushido.store(atoi(val) != 0, std::memory_order_relaxed);
    } else if (key == "ff6_unlimited_esper") {
        g_ff6_unlimited_esper.store(atoi(val) != 0, std::memory_order_relaxed);
    } else if (key == "ff6_no_joker_death") {
        g_ff6_no_joker_death.store(atoi(val) != 0, std::memory_order_relaxed);
    } else if (key == "ff6_esper_mastered_toast") {
        g_ff6_esper_mastered_toast.store(atoi(val) != 0, std::memory_order_relaxed);
    } else if (key == "ff6_retro_esper_lv") {
        int lv = atoi(val);
        if (lv != 10 && lv != 15 && lv != 20 && lv != 25) lv = 0;
        g_ff6_retro_esper_lv.store(lv, std::memory_order_relaxed);
    } else if (key == "ff4_edward_no_auto_hide") {
        g_ff4_edward_no_auto_hide.store(atoi(val) != 0, std::memory_order_relaxed);
    } else if (key == "ff4_edward_sing_100") {
        g_ff4_edward_sing_100.store(atoi(val) != 0, std::memory_order_relaxed);
    } else if (key == "ff4_darkness_no_hp_cost") {
        g_ff4_darkness_no_hp_cost.store(atoi(val) != 0, std::memory_order_relaxed);
    } else if (key == "ff4_recall_no_fail") {
        g_ff4_recall_no_fail.store(atoi(val) != 0, std::memory_order_relaxed);
    } else if (key == "ff4_instant_cast") {
        g_ff4_instant_cast.store(atoi(val) != 0, std::memory_order_relaxed);
    } else if (key == "ff4_fast_jump") {
        g_ff4_fast_jump.store(atoi(val) != 0, std::memory_order_relaxed);
    } else if (key == "restore_spell_charges") {
        g_restore_spell_charges.store(atoi(val) != 0, std::memory_order_relaxed);
    } else if (key == "ff4_rosa_pray_100") {
        g_ff4_rosa_pray_100.store(atoi(val) != 0, std::memory_order_relaxed);
    } else if (key == "ff6_runic_ignore_allies") {
        g_ff6_runic_ignore_allies.store(atoi(val) != 0, std::memory_order_relaxed);
    } else if (key == "ff6_runic_keep_on_act") {
        g_ff6_runic_keep_on_act.store(atoi(val) != 0, std::memory_order_relaxed);
    } else if (key == "ff6_runic_any_weapon") {
        g_ff6_runic_any_weapon.store(atoi(val) != 0, std::memory_order_relaxed);
    } else if (key == "enemy_missable") {
        g_enemy_missable.store(atoi(val) != 0, std::memory_order_relaxed);
    } else if (key == "treasure_overlay") {
        g_treasure_overlay.store(atoi(val) != 0, std::memory_order_relaxed);
    } else if (key == "bestiary_overlay") {
        g_bestiary_overlay.store(atoi(val) != 0, std::memory_order_relaxed);
    } else if (key == "extras_overlay") {
        g_extras_overlay.store(atoi(val) != 0, std::memory_order_relaxed);
    } else if (key == "debug_overlay") {
        g_debug_overlay.store(atoi(val) != 0, std::memory_order_relaxed);
    } else if (key == "drop_100") {
        g_drop_100.store(atoi(val) != 0, std::memory_order_relaxed);
    } else if (key == "rare_drop_only") {
        g_rare_drop_mode.store(std::clamp(atoi(val), 0, 2), std::memory_order_relaxed);
    } else if (key == "steal_100") {
        g_steal_100.store(atoi(val) != 0, std::memory_order_relaxed);
    } else if (key == "enc_mult") {
        g_enc_mult.store(std::clamp((float)atof(val), 0.5f, 4.0f), std::memory_order_relaxed);
    } else if (key == "rare_enc_only") {
        g_rare_enc_mode.store(std::clamp(atoi(val), 0, 2), std::memory_order_relaxed);
    } else if (key == "no_ambush") {
        g_battle_start_mode.store(std::clamp(atoi(val), 0, 2), std::memory_order_relaxed);
    } else if (key == "always_run") {
        g_always_run.store(atoi(val) != 0, std::memory_order_relaxed);
    }
}

void save_settings(FILE* f) {
    if (!f) return;
    fprintf(f, "ff5_master_passives=%d\n", g_ff5_master_passives.load(std::memory_order_relaxed) ? 1 : 0);
    fprintf(f, "ff5_master_stats=%d\n", g_ff5_master_stats.load(std::memory_order_relaxed) ? 1 : 0);
    fprintf(f, "ff5_all_equip=%d\n", g_ff5_all_equip.load(std::memory_order_relaxed) ? 1 : 0);
    fprintf(f, "ff5_free_commands=%d\n", g_ff5_free_commands.load(std::memory_order_relaxed) ? 1 : 0);
    fprintf(f, "ff5_any_job_blue=%d\n", g_ff5_any_job_blue.load(std::memory_order_relaxed) ? 1 : 0);
    fprintf(f, "ff5_all_jobs=%d\n", g_ff5_all_jobs.load(std::memory_order_relaxed) ? 1 : 0);
    fprintf(f, "ff5_job_mastered_toast=%d\n", g_ff5_job_mastered_toast.load(std::memory_order_relaxed) ? 1 : 0);
    fprintf(f, "ff5_always_control_catch=%d\n", g_ff5_always_control_catch.load(std::memory_order_relaxed) ? 1 : 0);
    fprintf(f, "ff5_always_sword_dance=%d\n", g_ff5_always_sword_dance.load(std::memory_order_relaxed) ? 1 : 0);
    fprintf(f, "ff6_keep_shadow=%d\n", g_ff6_keep_shadow.load(std::memory_order_relaxed) ? 1 : 0);
    fprintf(f, "enemy_atb=%d\n", g_enemy_atb.load(std::memory_order_relaxed) ? 1 : 0);
    fprintf(f, "enemy_hp=%d\n", g_enemy_hp.load(std::memory_order_relaxed) ? 1 : 0);
    fprintf(f, "enemy_hp_text=%d\n", g_enemy_hp_text.load(std::memory_order_relaxed) ? 1 : 0);
    fprintf(f, "require_libra=%d\n", g_require_libra.load(std::memory_order_relaxed) ? 1 : 0);
    fprintf(f, "libra_bestiary=%d\n", g_libra_bestiary.load(std::memory_order_relaxed) ? 1 : 0);
    fprintf(f, "enemy_weak=%d\n", g_enemy_weak.load(std::memory_order_relaxed) ? 1 : 0);
    fprintf(f, "enemy_status=%d\n", g_enemy_status.load(std::memory_order_relaxed) ? 1 : 0);
    fprintf(f, "enemy_loot=%d\n", g_enemy_loot.load(std::memory_order_relaxed) ? 1 : 0);
    fprintf(f, "enemy_blue=%d\n", g_enemy_blue.load(std::memory_order_relaxed) ? 1 : 0);
    fprintf(f, "enemy_rage=%d\n", g_enemy_rage.load(std::memory_order_relaxed) ? 1 : 0);
    fprintf(f, "ff6_veldt_skip_done=%d\n", g_ff6_veldt_skip_done.load(std::memory_order_relaxed) ? 1 : 0);
    fprintf(f, "ff6_veldt_learn_all=%d\n", g_ff6_veldt_learn_all.load(std::memory_order_relaxed) ? 1 : 0);
    fprintf(f, "ff6_veldt_instant_return=%d\n", g_ff6_veldt_instant_return.load(std::memory_order_relaxed) ? 1 : 0);
    fprintf(f, "ff6_rage_preview=%d\n", g_ff6_rage_preview.load(std::memory_order_relaxed) ? 1 : 0);
    fprintf(f, "ff6_instant_blitz=%d\n", g_ff6_instant_blitz.load(std::memory_order_relaxed) ? 1 : 0);
    fprintf(f, "ff6_runic_indicator=%d\n", g_ff6_runic_indicator.load(std::memory_order_relaxed) ? 1 : 0);
    fprintf(f, "ff6_instant_bushido=%d\n", g_ff6_instant_bushido.load(std::memory_order_relaxed) ? 1 : 0);
    fprintf(f, "ff6_unlimited_esper=%d\n", g_ff6_unlimited_esper.load(std::memory_order_relaxed) ? 1 : 0);
    fprintf(f, "ff6_no_joker_death=%d\n", g_ff6_no_joker_death.load(std::memory_order_relaxed) ? 1 : 0);
    fprintf(f, "ff6_esper_mastered_toast=%d\n", g_ff6_esper_mastered_toast.load(std::memory_order_relaxed) ? 1 : 0);
    fprintf(f, "ff6_retro_esper_lv=%d\n", g_ff6_retro_esper_lv.load(std::memory_order_relaxed));
    fprintf(f, "ff4_edward_no_auto_hide=%d\n", g_ff4_edward_no_auto_hide.load(std::memory_order_relaxed) ? 1 : 0);
    fprintf(f, "ff4_edward_sing_100=%d\n", g_ff4_edward_sing_100.load(std::memory_order_relaxed) ? 1 : 0);
    fprintf(f, "ff4_darkness_no_hp_cost=%d\n", g_ff4_darkness_no_hp_cost.load(std::memory_order_relaxed) ? 1 : 0);
    fprintf(f, "ff4_recall_no_fail=%d\n", g_ff4_recall_no_fail.load(std::memory_order_relaxed) ? 1 : 0);
    fprintf(f, "ff4_instant_cast=%d\n", g_ff4_instant_cast.load(std::memory_order_relaxed) ? 1 : 0);
    fprintf(f, "ff4_fast_jump=%d\n", g_ff4_fast_jump.load(std::memory_order_relaxed) ? 1 : 0);
    fprintf(f, "restore_spell_charges=%d\n", g_restore_spell_charges.load(std::memory_order_relaxed) ? 1 : 0);
    fprintf(f, "ff4_rosa_pray_100=%d\n", g_ff4_rosa_pray_100.load(std::memory_order_relaxed) ? 1 : 0);
    fprintf(f, "ff6_runic_ignore_allies=%d\n", g_ff6_runic_ignore_allies.load(std::memory_order_relaxed) ? 1 : 0);
    fprintf(f, "ff6_runic_keep_on_act=%d\n", g_ff6_runic_keep_on_act.load(std::memory_order_relaxed) ? 1 : 0);
    fprintf(f, "ff6_runic_any_weapon=%d\n", g_ff6_runic_any_weapon.load(std::memory_order_relaxed) ? 1 : 0);
    fprintf(f, "enemy_missable=%d\n", g_enemy_missable.load(std::memory_order_relaxed) ? 1 : 0);
    fprintf(f, "treasure_overlay=%d\n", g_treasure_overlay.load(std::memory_order_relaxed) ? 1 : 0);
    fprintf(f, "bestiary_overlay=%d\n", g_bestiary_overlay.load(std::memory_order_relaxed) ? 1 : 0);
    fprintf(f, "extras_overlay=%d\n", g_extras_overlay.load(std::memory_order_relaxed) ? 1 : 0);
    fprintf(f, "debug_overlay=%d\n", g_debug_overlay.load(std::memory_order_relaxed) ? 1 : 0);
    fprintf(f, "drop_100=%d\n", g_drop_100.load(std::memory_order_relaxed) ? 1 : 0);
    fprintf(f, "rare_drop_only=%d\n", g_rare_drop_mode.load(std::memory_order_relaxed));
    fprintf(f, "steal_100=%d\n", g_steal_100.load(std::memory_order_relaxed) ? 1 : 0);
    fprintf(f, "enc_mult=%.2f\n", g_enc_mult.load(std::memory_order_relaxed));
    fprintf(f, "rare_enc_only=%d\n", g_rare_enc_mode.load(std::memory_order_relaxed));
    fprintf(f, "no_ambush=%d\n", g_battle_start_mode.load(std::memory_order_relaxed));
    fprintf(f, "always_run=%d\n", g_always_run.load(std::memory_order_relaxed) ? 1 : 0);
}

void draw_mods_tab_cards(const prism_ui::UiFonts& fonts, float scale, void (*save_fn)()) {
    if (!g_game_profile) return;

    {
        const bool has_atb = ff_pr_active_profile()->atb_update_gauge != 0;
        const bool has_libra = ff_pr_active_profile()->scan_add_hp_msg != 0;
        const bool has_weak = ff_pr_active_profile()->weak_vtable_off != 0;
        const bool has_status = ff_pr_active_profile()->weak_vtable_off >= 0x20u;
        const bool has_loot = ff_pr_active_profile()->master_get_data_fn != 0;
        const bool has_blue = g_game_profile->id &&
                              (strcmp(g_game_profile->id, "ff5") == 0 ||
                               strcmp(g_game_profile->id, "ff6") == 0);
        const bool has_treasure = ff_pr_active_profile()->map_ui_get_treasure_flag != 0;
        const bool has_bestiary = ff_pr_active_profile()->picbook_instance != 0 &&
                                  ff_pr_active_profile()->picbook_get_books != 0 &&
                                  ff_pr_active_profile()->monster_get_id != 0;

        auto reset_all_mods = [&]() {
            g_ff5_master_passives.store(false, std::memory_order_release);
            g_ff5_master_stats.store(false, std::memory_order_release);
            g_ff5_all_equip.store(false, std::memory_order_release);
            g_ff5_free_commands.store(false, std::memory_order_release);
            g_ff5_any_job_blue.store(false, std::memory_order_release);
            g_ff5_all_jobs.store(false, std::memory_order_release);
            g_ff5_always_control_catch.store(false, std::memory_order_release);
            g_ff5_always_sword_dance.store(false, std::memory_order_release);
            g_ff6_keep_shadow.store(false, std::memory_order_release);
            g_ff6_no_joker_death.store(false, std::memory_order_release);
            g_ff4_fast_jump.store(false, std::memory_order_release);
            g_restore_spell_charges.store(false, std::memory_order_release);
            g_enemy_atb.store(false, std::memory_order_release);
            g_enemy_hp.store(false, std::memory_order_release);
            g_enemy_hp_text.store(false, std::memory_order_release);
            g_require_libra.store(false, std::memory_order_release);
            g_libra_bestiary.store(false, std::memory_order_release);
            g_enemy_weak.store(false, std::memory_order_release);
            g_enemy_status.store(false, std::memory_order_release);
            g_enemy_loot.store(false, std::memory_order_release);
            g_enemy_blue.store(false, std::memory_order_release);
            g_enemy_rage.store(false, std::memory_order_release);
            g_enemy_missable.store(false, std::memory_order_release);
            g_treasure_overlay.store(false, std::memory_order_release);
            g_bestiary_overlay.store(false, std::memory_order_release);
            g_extras_overlay.store(false, std::memory_order_release);
            prism_enemy_atb_clear();
        };

        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18.0f * scale, 14.0f * scale));
        ImGui::BeginChild("##card_mod_presets", ImVec2(0, 0),
                          ImGuiChildFlags_Border | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_NavFlattened);
        draw_section_label("MOD PRESETS", fonts, scale, false);
        ImGui::TextColored(prism_ui::kTextDim, "Quickly apply QoL / overlay presets for %s (does not modify Cheats).", g_game_profile->name);
        ImGui::Dummy(ImVec2(0, 4.0f * scale));
        const float gap = 8.0f * scale;
        const float btn_w = std::max(84.0f * scale, (ImGui::GetContentRegionAvail().x - gap * 3.0f) * 0.25f);
        const float btn_h = 30.0f * scale;
        if (prism_ui::secondary_button("Vanilla##preset", ImVec2(btn_w, btn_h))) {
            reset_all_mods();
            if (save_fn) save_fn();
        }
        ImGui::SameLine(0.0f, gap);
        if (prism_ui::secondary_button("QoL Light##preset", ImVec2(btn_w, btn_h))) {
            g_enemy_atb.store(has_atb, std::memory_order_release);
            g_enemy_hp.store(true, std::memory_order_release);
            g_enemy_hp_text.store(true, std::memory_order_release);
            g_require_libra.store(has_libra, std::memory_order_release);
            g_libra_bestiary.store(false, std::memory_order_release);
            g_enemy_weak.store(has_weak, std::memory_order_release);
            g_enemy_status.store(has_status, std::memory_order_release);
            g_enemy_loot.store(has_loot, std::memory_order_release);
            g_enemy_blue.store(has_blue, std::memory_order_release);
            g_enemy_rage.store(false, std::memory_order_release);
            g_enemy_missable.store(false, std::memory_order_release);
            g_treasure_overlay.store(false, std::memory_order_release);
            g_bestiary_overlay.store(false, std::memory_order_release);
            g_extras_overlay.store(false, std::memory_order_release);
            if (save_fn) save_fn();
        }
        ImGui::SameLine(0.0f, gap);
        if (prism_ui::secondary_button("Completionist##preset", ImVec2(btn_w, btn_h))) {
            const bool has_missable = strcmp(g_game_profile->id, "ff1") != 0;
            g_enemy_atb.store(has_atb, std::memory_order_release);
            g_enemy_hp.store(true, std::memory_order_release);
            g_enemy_hp_text.store(true, std::memory_order_release);
            g_require_libra.store(false, std::memory_order_release);
            g_libra_bestiary.store(false, std::memory_order_release);
            g_enemy_weak.store(has_weak, std::memory_order_release);
            g_enemy_status.store(has_status, std::memory_order_release);
            g_enemy_loot.store(has_loot, std::memory_order_release);
            g_enemy_blue.store(has_blue, std::memory_order_release);
            g_enemy_rage.store(strcmp(g_game_profile->id, "ff6") == 0, std::memory_order_release);
            g_enemy_missable.store(has_missable, std::memory_order_release);
            g_treasure_overlay.store(has_treasure, std::memory_order_release);
            g_bestiary_overlay.store(has_bestiary, std::memory_order_release);
            g_extras_overlay.store(ff_pr_active_profile()->map_ui_get_flag != 0, std::memory_order_release);
            if (save_fn) save_fn();
        }
        ImGui::SameLine(0.0f, gap);
        if (prism_ui::secondary_button("Reset Mods##preset", ImVec2(btn_w, btn_h))) {
            reset_all_mods();
            if (save_fn) save_fn();
        }
        ImGui::EndChild();
        ImGui::PopStyleVar();
        ImGui::Spacing();
    }

    if (ff_pr_active_profile()->atb_update_gauge != 0 || ff_pr_active_profile()->turn_update != 0) {
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18.0f * scale, 14.0f * scale));
        ImGui::BeginChild("##card_battle_ui", ImVec2(0, 0),
                          ImGuiChildFlags_Border | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_NavFlattened);
        draw_section_label("UI OVERLAYS", fonts, scale, false);
        if (ff_pr_active_profile()->atb_update_gauge != 0) {
            bool enemy_atb = g_enemy_atb.load(std::memory_order_relaxed);
            if (prism_ui::setting_toggle_row(
                    "##enemy_atb",
                    "Show Enemy ATB Bars",
                    "Display an ATB gauge beneath each enemy in battle (FF IV / V / VI).",
                    &enemy_atb, false, fonts, scale, true)) {
                g_enemy_atb.store(enemy_atb, std::memory_order_release);
                if (!enemy_atb && !g_enemy_hp.load(std::memory_order_relaxed)) prism_enemy_atb_clear();
                if (save_fn) save_fn();
            }
        }
        bool enemy_hp = g_enemy_hp.load(std::memory_order_relaxed);
        if (prism_ui::setting_toggle_row(
                "##enemy_hp",
                "Show Enemy HP Bars",
                "Display an HP gauge beneath each enemy in battle (FF I - VI).",
                &enemy_hp, false, fonts, scale, enemy_hp || (ff_pr_active_profile()->weak_vtable_off != 0))) {
            g_enemy_hp.store(enemy_hp, std::memory_order_release);
            if (!enemy_hp && !g_enemy_atb.load(std::memory_order_relaxed) &&
                !g_enemy_weak.load(std::memory_order_relaxed)) {
                prism_enemy_atb_clear();
            }
            if (save_fn) save_fn();
        }
        if (enemy_hp) {
            ImGui::Indent(20.0f * scale);
            bool enemy_hp_text = g_enemy_hp_text.load(std::memory_order_relaxed);
            if (prism_ui::setting_toggle_row(
                    "##enemy_hp_text",
                    "Show Enemy HP Numbers",
                    "Display numeric HP / MaxHP above enemy HP bars.",
                    &enemy_hp_text, false, fonts, scale, true)) {
                g_enemy_hp_text.store(enemy_hp_text, std::memory_order_release);
                if (save_fn) save_fn();
            }
            ImGui::Unindent(20.0f * scale);
        }
        const bool has_libra = ff_pr_active_profile()->scan_add_hp_msg != 0;
        const bool has_blue = g_game_profile->id &&
                              (strcmp(g_game_profile->id, "ff5") == 0 ||
                               strcmp(g_game_profile->id, "ff6") == 0);
        if (ff_pr_active_profile()->weak_vtable_off != 0) {
            bool enemy_weak = g_enemy_weak.load(std::memory_order_relaxed);
            if (prism_ui::setting_toggle_row(
                    "##enemy_weak",
                    "Show Enemy Weaknesses",
                    "Display elemental weakness tags beneath enemies in battle (FF I - VI; respects Require Libra on II-VI).",
                    &enemy_weak, false, fonts, scale, true)) {
                g_enemy_weak.store(enemy_weak, std::memory_order_release);
                if (save_fn) save_fn();
            }
        }
        if (ff_pr_active_profile()->weak_vtable_off >= 0x20u) {
            bool enemy_status = g_enemy_status.load(std::memory_order_relaxed);
            if (prism_ui::setting_toggle_row(
                    "##enemy_status",
                    "Show Enemy Status Icons",
                    "Display active buff and debuff vector icons beneath enemies in battle (FF I - VI).",
                    &enemy_status, false, fonts, scale, false)) {
                g_enemy_status.store(enemy_status, std::memory_order_release);
                if (save_fn) save_fn();
            }
            if (prism_ui::secondary_button("Icon Legend##open_legend", ImVec2(140.0f * scale, 26.0f * scale))) {
                ImGui::OpenPopup("Icon Legend##status_legend_modal");
            }
            ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
            ImGui::SetNextWindowSize(ImVec2(520.0f * scale, 0.0f), ImGuiCond_Always);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(20.0f * scale, 18.0f * scale));
            ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 12.0f * scale);
            if (ImGui::BeginPopupModal("Icon Legend##status_legend_modal", nullptr,
                                       ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                                           ImGuiWindowFlags_NoScrollbar)) {
                struct LegendEntry { uint8_t kind; const char* name; };
                static const LegendEntry kDebuffs[] = {
                    {PRISM_ST_POISON,    "Poison"},
                    {PRISM_ST_BLIND,     "Blind"},
                    {PRISM_ST_SILENCE,   "Silence"},
                    {PRISM_ST_SLEEP,     "Sleep"},
                    {PRISM_ST_PARALYSIS, "Paralysis"},
                    {PRISM_ST_STOP,      "Stop"},
                    {PRISM_ST_SLOW,      "Slow"},
                    {PRISM_ST_PETRIFY,   "Petrify"},
                    {PRISM_ST_CONFUSE,   "Confuse"},
                    {PRISM_ST_BERSERK,   "Berserk"},
                    {PRISM_ST_TOAD,      "Toad"},
                    {PRISM_ST_KAPPA,     "Kappa / Imp"},
                    {PRISM_ST_MINI,      "Mini"},
                    {PRISM_ST_OLD,       "Old"},
                    {PRISM_ST_ZOMBIE,    "Zombie"},
                };
                static const LegendEntry kBuffs[] = {
                    {PRISM_ST_HASTE,     "Haste"},
                    {PRISM_ST_PROTECT,   "Protect"},
                    {PRISM_ST_SHELL,     "Shell"},
                    {PRISM_ST_REFLECT,   "Reflect"},
                    {PRISM_ST_REGEN,     "Regen"},
                    {PRISM_ST_BLINK,     "Blink"},
                    {PRISM_ST_FLOAT,     "Float"},
                    {PRISM_ST_INVISIBLE, "Invisible"},
                    {PRISM_ST_RERAISE,   "Reraise"},
                };
                auto draw_grid = [&](const char* hdr, const LegendEntry* items, int n) {
                    prism_ui::push_bold(fonts);
                    ImGui::SetWindowFontScale(0.86f);
                    ImGui::TextColored(prism_ui::kAccent, "%s", hdr);
                    ImGui::SetWindowFontScale(1.0f);
                    prism_ui::pop_bold(fonts);
                    ImGui::Dummy(ImVec2(0.0f, 3.0f * scale));
                    if (ImGui::BeginTable(hdr, 3, ImGuiTableFlags_SizingStretchSame)) {
                        const float icon_r = 9.0f * scale;
                        ImDrawList* dl = ImGui::GetWindowDrawList();
                        for (int i = 0; i < n; i++) {
                            ImGui::TableNextColumn();
                            ImVec2 p = ImGui::GetCursorScreenPos();
                            float row_h = std::max(icon_r * 2.0f + 4.0f * scale, ImGui::GetTextLineHeight());
                            draw_status_icon(dl, p.x + icon_r, p.y + row_h * 0.5f, icon_r, items[i].kind);
                            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + icon_r * 2.0f + 8.0f * scale);
                            ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (row_h - ImGui::GetTextLineHeight()) * 0.5f);
                            ImGui::TextUnformatted(items[i].name);
                            ImGui::Dummy(ImVec2(0.0f, 2.0f * scale));
                        }
                        ImGui::EndTable();
                    }
                };
                draw_grid("DEBUFFS", kDebuffs, (int)(sizeof(kDebuffs) / sizeof(kDebuffs[0])));
                ImGui::Dummy(ImVec2(0.0f, 6.0f * scale));
                prism_ui::draw_row_divider(0.22f);
                ImGui::Dummy(ImVec2(0.0f, 6.0f * scale));
                draw_grid("BUFFS", kBuffs, (int)(sizeof(kBuffs) / sizeof(kBuffs[0])));
                ImGui::Dummy(ImVec2(0.0f, 6.0f * scale));
                prism_ui::draw_row_divider(0.22f);
                ImGui::Dummy(ImVec2(0.0f, 6.0f * scale));

                struct ElemEntry { int elem; const char* name; ImU32 col; };
                static const ElemEntry kElems[] = {
                    {0, "Fire",    IM_COL32(255, 105,  60, 255)},
                    {1, "Ice",     IM_COL32(105, 215, 255, 255)},
                    {2, "Thunder", IM_COL32(255, 225,  65, 255)},
                    {3, "Earth",   IM_COL32(205, 150,  85, 255)},
                    {4, "Water",   IM_COL32( 75, 165, 255, 255)},
                    {5, "Poison",  IM_COL32(185, 110, 255, 255)},
                    {6, "Holy",    IM_COL32(255, 248, 200, 255)},
                    {7, "Wind",    IM_COL32(120, 240, 160, 255)},
                };
                prism_ui::push_bold(fonts);
                ImGui::SetWindowFontScale(0.86f);
                ImGui::TextColored(prism_ui::kAccent, "ELEMENTS");
                ImGui::SetWindowFontScale(1.0f);
                prism_ui::pop_bold(fonts);
                ImGui::Dummy(ImVec2(0.0f, 3.0f * scale));
                if (ImGui::BeginTable("ELEMENTS", 4, ImGuiTableFlags_SizingStretchSame)) {
                    const float icon_r = 8.0f * scale;
                    ImDrawList* dl = ImGui::GetWindowDrawList();
                    for (int i = 0; i < (int)(sizeof(kElems) / sizeof(kElems[0])); i++) {
                        ImGui::TableNextColumn();
                        ImVec2 p = ImGui::GetCursorScreenPos();
                        float row_h = std::max(icon_r * 2.0f + 4.0f * scale, ImGui::GetTextLineHeight());
                        draw_element_icon(dl, p.x + icon_r, p.y + row_h * 0.5f, icon_r, kElems[i].elem, kElems[i].col, scale);
                        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + icon_r * 2.0f + 7.0f * scale);
                        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (row_h - ImGui::GetTextLineHeight()) * 0.5f);
                        ImGui::TextUnformatted(kElems[i].name);
                        ImGui::Dummy(ImVec2(0.0f, 2.0f * scale));
                    }
                    ImGui::EndTable();
                }

                ImGui::Dummy(ImVec2(0.0f, 6.0f * scale));
                prism_ui::draw_row_divider(0.22f);
                ImGui::Dummy(ImVec2(0.0f, 6.0f * scale));
                prism_ui::push_bold(fonts);
                ImGui::SetWindowFontScale(0.86f);
                ImGui::TextColored(prism_ui::kAccent, "AFFINITY BADGES");
                ImGui::SetWindowFontScale(1.0f);
                prism_ui::pop_bold(fonts);
                ImGui::Dummy(ImVec2(0.0f, 4.0f * scale));
                prism_ui::draw_badge("Weak",     IM_COL32(28, 12, 16, 228), IM_COL32(255, 195, 175, 255), scale, 0.88f);
                ImGui::SameLine(0.0f, 8.0f * scale);
                prism_ui::draw_badge("Resisted", IM_COL32(14, 28, 48, 228), IM_COL32(165, 212, 255, 255), scale, 0.88f);
                ImGui::SameLine(0.0f, 8.0f * scale);
                prism_ui::draw_badge("Null",     IM_COL32(26, 22, 34, 228), IM_COL32(215, 200, 240, 255), scale, 0.88f);
                ImGui::SameLine(0.0f, 8.0f * scale);
                prism_ui::draw_badge("Absorb",   IM_COL32(12, 34, 22, 228), IM_COL32(145, 240, 175, 255), scale, 0.88f);

                ImGui::Dummy(ImVec2(0.0f, 10.0f * scale));
                if (prism_ui::secondary_button("Close (Esc)##close_legend", ImVec2(-1.0f, 32.0f * scale)) ||
                    ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
                    ImGui::CloseCurrentPopup();
                }
                ImGui::EndPopup();
            }
            ImGui::PopStyleVar(2);
            if ((ff_pr_active_profile()->master_get_data_fn != 0) || has_libra || has_blue) {
                ImGui::Dummy(ImVec2(0.0f, 4.0f * scale));
                prism_ui::draw_row_divider(0.18f);
                ImGui::Dummy(ImVec2(0.0f, 4.0f * scale));
            }
        }
        if (ff_pr_active_profile()->master_get_data_fn != 0) {
            bool enemy_loot = g_enemy_loot.load(std::memory_order_relaxed);
            bool has_steal = ff_pr_active_profile()->steal_item_fn != 0;
            if (prism_ui::setting_toggle_row(
                    "##enemy_loot",
                    has_steal ? "Show Enemy Steal / Drop" : "Show Enemy Drop",
                    has_steal
                        ? "Display localized Steal and Drop items with exact drop % beneath enemies in battle."
                        : "Display localized Drop items with exact drop % beneath enemies in battle.",
                    &enemy_loot, false, fonts, scale, has_libra || has_blue)) {
                g_enemy_loot.store(enemy_loot, std::memory_order_release);
                if (save_fn) save_fn();
            }
        }
        if (has_libra) {
            bool req_libra = g_require_libra.load(std::memory_order_relaxed);
            if (prism_ui::setting_toggle_row(
                    "##require_libra",
                    "Require Libra (Scan)",
                    "Hide enemy HP, Weaknesses, and Steal/Drop until Libra/Scan is cast on that monster.",
                    &req_libra, false, fonts, scale, req_libra || has_blue)) {
                g_require_libra.store(req_libra, std::memory_order_release);
                if (save_fn) save_fn();
            }
            if (req_libra) {
                ImGui::Indent(20.0f * scale);
                bool libra_best = g_libra_bestiary.load(std::memory_order_relaxed);
                if (prism_ui::setting_toggle_row(
                        "##libra_bestiary",
                        "Also Reveal Bestiary Monsters",
                        "Automatically reveal enemies already unlocked in your Bestiary.",
                        &libra_best, false, fonts, scale, has_blue)) {
                    g_libra_bestiary.store(libra_best, std::memory_order_release);
                    if (save_fn) save_fn();
                }
                ImGui::Unindent(20.0f * scale);
            }
        }
        if (has_blue) {
            bool enemy_blue = g_enemy_blue.load(std::memory_order_relaxed);
            bool is_ff6 = strcmp(g_game_profile->id, "ff6") == 0;
            if (prism_ui::setting_toggle_row(
                    "##enemy_blue",
                    is_ff6 ? "Show Lore (Strago) Indicator" : "Show Blue Magic Indicator",
                    is_ff6
                        ? "Display a blue/gray diamond icon on enemies that can teach a Strago Lore."
                        : "Display a blue/gray diamond icon on enemies that can teach a Blue Magic spell.",
                    &enemy_blue, false, fonts, scale,
                    strcmp(g_game_profile->id, "ff1") != 0 || ff_pr_active_profile()->map_ui_get_treasure_flag != 0)) {
                g_enemy_blue.store(enemy_blue, std::memory_order_release);
                if (save_fn) save_fn();
            }
        }
        if (strcmp(g_game_profile->id, "ff5") == 0) {
            bool job_toast = g_ff5_job_mastered_toast.load(std::memory_order_relaxed);
            if (prism_ui::setting_toggle_row(
                    "##ff5_job_mastered_toast",
                    "Job Mastered Notification",
                    "Show a post-battle toast when a character finishes mastering their equipped Job.",
                    &job_toast, false, fonts, scale, false)) {
                g_ff5_job_mastered_toast.store(job_toast, std::memory_order_release);
                if (save_fn) save_fn();
            }
        }
        if (strcmp(g_game_profile->id, "ff6") == 0) {
            bool enemy_rage = g_enemy_rage.load(std::memory_order_relaxed);
            if (prism_ui::setting_toggle_row(
                    "##enemy_rage",
                    "Show Rage (Gau) Indicator & Veldt Counter",
                    "Display an emerald marker on enemies whose Rage Gau has not learned yet, and show Rages X/252 when on the Veldt.",
                    &enemy_rage, false, fonts, scale, ff_pr_active_profile()->beast_field_instance != 0)) {
                g_enemy_rage.store(enemy_rage, std::memory_order_release);
                if (save_fn) save_fn();
            }
            bool rage_prev = g_ff6_rage_preview.load(std::memory_order_relaxed);
            if (prism_ui::setting_toggle_row(
                    "##ff6_rage_preview",
                    "Show Rage Preview Tooltip",
                    "Display a compact card with the highlighted Rage's actions and elemental profile in battle.",
                    &rage_prev, false, fonts, scale, false)) {
                g_ff6_rage_preview.store(rage_prev, std::memory_order_release);
                if (save_fn) save_fn();
            }
            bool runic_ind = g_ff6_runic_indicator.load(std::memory_order_relaxed);
            if (prism_ui::setting_toggle_row(
                    "##ff6_runic_indicator",
                    "Show Runic Active Indicator (Celes)",
                    "Display a compact RUNIC ACTIVE badge in battle while Celes's Runic stance is active.",
                    &runic_ind, false, fonts, scale, false)) {
                g_ff6_runic_indicator.store(runic_ind, std::memory_order_release);
                if (save_fn) save_fn();
            }
            bool esper_toast = g_ff6_esper_mastered_toast.load(std::memory_order_relaxed);
            if (prism_ui::setting_toggle_row(
                    "##ff6_esper_mastered_toast",
                    "Esper Mastered Notification",
                    "Show a post-battle toast when a character finishes learning all spells from their equipped Esper.",
                    &esper_toast, false, fonts, scale, false)) {
                g_ff6_esper_mastered_toast.store(esper_toast, std::memory_order_release);
                if (save_fn) save_fn();
            }
        }
        if (strcmp(g_game_profile->id, "ff1") != 0) {
            bool enemy_missable = g_enemy_missable.load(std::memory_order_relaxed);
            if (prism_ui::setting_toggle_row(
                    "##enemy_missable",
                    "Show Missable Enemy Indicator",
                    "Display an amber '!' warning triangle on Bestiary enemies exclusive to missable areas until registered (FF II - VI).",
                    &enemy_missable, false, fonts, scale, ff_pr_active_profile()->map_ui_get_treasure_flag != 0)) {
                g_enemy_missable.store(enemy_missable, std::memory_order_release);
                if (save_fn) save_fn();
            }
        }
        if (ff_pr_active_profile()->map_ui_get_treasure_flag != 0) {
            bool tr_ov = g_treasure_overlay.load(std::memory_order_relaxed);
            bool has_picbook = ff_pr_active_profile()->picbook_instance != 0 &&
                               ff_pr_active_profile()->picbook_get_books != 0 &&
                               ff_pr_active_profile()->monster_get_id != 0;
            if (prism_ui::setting_toggle_row(
                    "##treasure_overlay",
                    "Show Area Chest Counter",
                    "Display a compact mini-overlay on the map with opened/total chests for the current area.",
                    &tr_ov, false, fonts, scale, has_picbook)) {
                g_treasure_overlay.store(tr_ov, std::memory_order_release);
                if (save_fn) save_fn();
            }
        }
        if (ff_pr_active_profile()->picbook_instance != 0 &&
            ff_pr_active_profile()->picbook_get_books != 0 &&
            ff_pr_active_profile()->monster_get_id != 0) {
            bool bs_ov = g_bestiary_overlay.load(std::memory_order_relaxed);
            if (prism_ui::setting_toggle_row(
                    "##bestiary_overlay",
                    "Show Area Bestiary Counter",
                    "Display discovered/total Bestiary monsters for the current area on the map mini-overlay.",
                    &bs_ov, false, fonts, scale, true)) {
                g_bestiary_overlay.store(bs_ov, std::memory_order_release);
                if (save_fn) save_fn();
            }
        }
        if (ff_pr_active_profile()->map_ui_get_flag != 0 &&
            strcmp(g_game_profile->id, "ff5") == 0) {
            bool ex_ov = g_extras_overlay.load(std::memory_order_relaxed);
            if (prism_ui::setting_toggle_row(
                    "##extras_overlay",
                    "Show Area Pianos & Songs",
                    "Display local Piano/Song checkboxes in towns and per-world totals on the FF5 World Map.",
                    &ex_ov, false, fonts, scale, true)) {
                g_extras_overlay.store(ex_ov, std::memory_order_release);
                if (save_fn) save_fn();
            }
        }
        {
            bool dbg_ov = g_debug_overlay.load(std::memory_order_relaxed);
            if (prism_ui::setting_toggle_row(
                    "##debug_overlay",
                    "Show Modder / Debug Overlay",
                    "Display AreaId, MapId, active monster IDs, and FPS / frame-time in the bottom-left corner.",
                    &dbg_ov, false, fonts, scale, false)) {
                g_debug_overlay.store(dbg_ov, std::memory_order_release);
                if (save_fn) save_fn();
            }
        }
        ImGui::EndChild();
        ImGui::PopStyleVar();
        ImGui::Spacing();
    }

    if (g_game_profile->id &&
        (strcmp(g_game_profile->id, "ff1") == 0 || strcmp(g_game_profile->id, "ff3") == 0)) {
        const bool is_ff1 = strcmp(g_game_profile->id, "ff1") == 0;
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18.0f * scale, 14.0f * scale));
        ImGui::BeginChild("##card_ff13_mods", ImVec2(0, 0),
                          ImGuiChildFlags_Border | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_NavFlattened);
        draw_section_label(is_ff1 ? "FF I GAMEPLAY MODS" : "FF III GAMEPLAY MODS", fonts, scale, false);
        bool restore_sc = g_restore_spell_charges.load(std::memory_order_relaxed);
        if (prism_ui::setting_toggle_row(
                "##restore_spell_charges",
                "Restore Spell Charges After Battle",
                "Recover +1 spell charge per magic level for each party member after winning a battle.",
                &restore_sc, false, fonts, scale, false)) {
            g_restore_spell_charges.store(restore_sc, std::memory_order_release);
            if (save_fn) save_fn();
        }
        ImGui::EndChild();
        ImGui::PopStyleVar();
        ImGui::Spacing();
    }

    if (g_game_profile->id && strcmp(g_game_profile->id, "ff4") == 0) {
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18.0f * scale, 14.0f * scale));
        ImGui::BeginChild("##card_ff4_mods", ImVec2(0, 0),
                          ImGuiChildFlags_Border | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_NavFlattened);
        draw_section_label("FF IV GAMEPLAY MODS", fonts, scale, false);
        bool no_auto_hide = g_ff4_edward_no_auto_hide.load(std::memory_order_relaxed);
        if (prism_ui::setting_toggle_row(
                "##ff4_edward_no_auto_hide",
                "Edward: No Auto-Hide",
                "Prevent Edward from automatically hiding when his HP drops low (manual Hide still works).",
                &no_auto_hide, false, fonts, scale, false)) {
            g_ff4_edward_no_auto_hide.store(no_auto_hide, std::memory_order_release);
            if (save_fn) save_fn();
        }
        bool sing_100 = g_ff4_edward_sing_100.load(std::memory_order_relaxed);
        if (prism_ui::setting_toggle_row(
                "##ff4_edward_sing_100",
                "Edward: Sing 100%",
                "Remove the dud Sing result and raise song accuracy to 100%.",
                &sing_100, false, fonts, scale, false)) {
            g_ff4_edward_sing_100.store(sing_100, std::memory_order_release);
            if (save_fn) save_fn();
        }
        bool dark_no_hp = g_ff4_darkness_no_hp_cost.load(std::memory_order_relaxed);
        if (prism_ui::setting_toggle_row(
                "##ff4_darkness_no_hp_cost",
                "Cecil DK: Darkness No HP Cost",
                "Remove the self-HP sacrifice when using Dark Knight Cecil's Darkness command.",
                &dark_no_hp, false, fonts, scale, false)) {
            g_ff4_darkness_no_hp_cost.store(dark_no_hp, std::memory_order_release);
            if (save_fn) save_fn();
        }
        bool recall_no_fail = g_ff4_recall_no_fail.load(std::memory_order_relaxed);
        if (prism_ui::setting_toggle_row(
                "##ff4_recall_no_fail",
                "Tellah: Recall No-Fail",
                "Remove the 20% failure chance from Tellah's Recall command so it always casts a spell.",
                &recall_no_fail, false, fonts, scale, false)) {
            g_ff4_recall_no_fail.store(recall_no_fail, std::memory_order_release);
            if (save_fn) save_fn();
        }
        bool instant_cast = g_ff4_instant_cast.load(std::memory_order_relaxed);
        if (prism_ui::setting_toggle_row(
                "##ff4_instant_cast",
                "Instant Spell & Skill Cast",
                "Skip the ATB charge/chant wait time on party spells and skills (does not affect enemies).",
                &instant_cast, false, fonts, scale, false)) {
            g_ff4_instant_cast.store(instant_cast, std::memory_order_release);
            if (save_fn) save_fn();
        }
        bool fast_jump = g_ff4_fast_jump.load(std::memory_order_relaxed);
        if (prism_ui::setting_toggle_row(
                "##ff4_fast_jump",
                "Kain: Fast Jump",
                "Skip Kain's Jump air-time wait so Jump lands immediately.",
                &fast_jump, false, fonts, scale, false)) {
            g_ff4_fast_jump.store(fast_jump, std::memory_order_release);
            if (save_fn) save_fn();
        }
        bool rosa_pray = g_ff4_rosa_pray_100.load(std::memory_order_relaxed);
        if (prism_ui::setting_toggle_row(
                "##ff4_rosa_pray_100",
                "Rosa: Pray 100%",
                "Remove the 50% failure chance from Rosa's Pray command so it always heals the party.",
                &rosa_pray, false, fonts, scale, false)) {
            g_ff4_rosa_pray_100.store(rosa_pray, std::memory_order_release);
            if (save_fn) save_fn();
        }
        ImGui::EndChild();
        ImGui::PopStyleVar();
        ImGui::Spacing();
    }

    if (g_game_profile->id && strcmp(g_game_profile->id, "ff5") == 0) {
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18.0f * scale, 14.0f * scale));
        ImGui::BeginChild("##card_ff5_mods", ImVec2(0, 0),
                          ImGuiChildFlags_Border | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_NavFlattened);
        draw_section_label("FF V GAMEPLAY MODS", fonts, scale, false);
        bool mp = g_ff5_master_passives.load(std::memory_order_relaxed);
        if (prism_ui::setting_toggle_row(
                "##ff5_master_passives",
                "Mastered Job Passives on All Jobs",
                "Keep passive abilities from mastered jobs active regardless of current job.",
                &mp, false, fonts, scale, true)) {
            g_ff5_master_passives.store(mp, std::memory_order_release);
            prism_ff5_request_live_refresh();
            if (save_fn) save_fn();
        }
        bool ms = g_ff5_master_stats.load(std::memory_order_relaxed);
        if (prism_ui::setting_toggle_row(
                "##ff5_master_stats",
                "Mastered Job Stat Bonuses on All Jobs",
                "Keep highest Strength/Agility/Vitality/Magic bonuses from mastered jobs on any job.",
                &ms, false, fonts, scale, true)) {
            g_ff5_master_stats.store(ms, std::memory_order_release);
            prism_ff5_request_live_refresh();
            if (save_fn) save_fn();
        }
        bool all_eq = g_ff5_all_equip.load(std::memory_order_relaxed);
        if (prism_ui::setting_toggle_row(
                "##ff5_all_equip",
                "Allow All Equipment on All Jobs",
                "Allow every job to equip any weapon, shield, or armor.",
                &all_eq, false, fonts, scale, true)) {
            g_ff5_all_equip.store(all_eq, std::memory_order_release);
            if (save_fn) save_fn();
        }
        bool free_cmd = g_ff5_free_commands.load(std::memory_order_relaxed);
        if (prism_ui::setting_toggle_row(
                "##ff5_free_commands",
                "Free Command Slots (Experimental)",
                "Unlock job command slots 2-4 and enable multi-ability slot mode. Switch job to refresh.",
                &free_cmd, false, fonts, scale, true)) {
            g_ff5_free_commands.store(free_cmd, std::memory_order_release);
            if (save_fn) save_fn();
        }
        bool any_blue = g_ff5_any_job_blue.load(std::memory_order_relaxed);
        if (prism_ui::setting_toggle_row(
                "##ff5_any_job_blue",
                "Learn Blue Magic on Any Job",
                "Grant the Blue Mage innate Learning passive to every job.",
                &any_blue, false, fonts, scale, true)) {
            g_ff5_any_job_blue.store(any_blue, std::memory_order_release);
            prism_ff5_request_live_refresh();
            if (save_fn) save_fn();
        }
        bool all_jobs = g_ff5_all_jobs.load(std::memory_order_relaxed);
        if (prism_ui::setting_toggle_row(
                "##ff5_all_jobs",
                "All Jobs Unlocked (Job Fiesta)",
                "Unlock all 22 jobs and the Job/Ability menus from the start (no crystal flags changed). Permanent once saved.",
                &all_jobs, false, fonts, scale, true)) {
            g_ff5_all_jobs.store(all_jobs, std::memory_order_release);
            prism_ff5_request_live_refresh();
            if (save_fn) save_fn();
        }
        bool always_cc = g_ff5_always_control_catch.load(std::memory_order_relaxed);
        if (prism_ui::setting_toggle_row(
                "##ff5_always_control_catch",
                "Always Control & Catch (100%)",
                "Make Beastmaster's !Control and !Catch always succeed (respects boss immunities).",
                &always_cc, false, fonts, scale, true)) {
            g_ff5_always_control_catch.store(always_cc, std::memory_order_release);
            if (save_fn) save_fn();
        }
        bool always_sd = g_ff5_always_sword_dance.load(std::memory_order_relaxed);
        if (prism_ui::setting_toggle_row(
                "##ff5_always_sword_dance",
                "Always Sword Dance",
                "Always perform Sword Dance when using Dancer's !Dance command (with or without dance gear).",
                &always_sd, false, fonts, scale, false)) {
            g_ff5_always_sword_dance.store(always_sd, std::memory_order_release);
            if (save_fn) save_fn();
        }
        ImGui::EndChild();
        ImGui::PopStyleVar();
        ImGui::Spacing();
    }

    if (g_game_profile->id && strcmp(g_game_profile->id, "ff6") == 0) {
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18.0f * scale, 14.0f * scale));
        ImGui::BeginChild("##card_ff6_mods", ImVec2(0, 0),
                          ImGuiChildFlags_Border | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_NavFlattened);
        draw_section_label("FF VI GAMEPLAY MODS", fonts, scale, false);
        bool keep_shadow = g_ff6_keep_shadow.load(std::memory_order_relaxed);
        if (prism_ui::setting_toggle_row(
                "##ff6_keep_shadow",
                "Shadow Never Leaves",
                "Prevent Shadow from randomly leaving the party after battles (scripted story exits remain intact).",
                &keep_shadow, false, fonts, scale, false)) {
            g_ff6_keep_shadow.store(keep_shadow, std::memory_order_release);
            if (save_fn) save_fn();
        }
        bool instant_blitz = g_ff6_instant_blitz.load(std::memory_order_relaxed);
        if (prism_ui::setting_toggle_row(
                "##ff6_instant_blitz",
                "Instant Blitz (Sabin)",
                "Skip the directional input sequence so pressing Confirm once executes the selected Blitz immediately.",
                &instant_blitz, false, fonts, scale, false)) {
            g_ff6_instant_blitz.store(instant_blitz, std::memory_order_release);
            if (save_fn) save_fn();
        }
        bool instant_bushido = g_ff6_instant_bushido.load(std::memory_order_relaxed);
        if (prism_ui::setting_toggle_row(
                "##ff6_instant_bushido",
                "Instant Bushido (Cyan)",
                "Skip the charge wait timer on Cyan's Bushido techniques so they execute immediately.",
                &instant_bushido, false, fonts, scale, false)) {
            g_ff6_instant_bushido.store(instant_bushido, std::memory_order_release);
            if (save_fn) save_fn();
        }
        bool unlimited_esper = g_ff6_unlimited_esper.load(std::memory_order_relaxed);
        if (prism_ui::setting_toggle_row(
                "##ff6_unlimited_esper",
                "Unlimited Esper Summons",
                "Allow summoning Espers more than once per battle instead of locking them after the first use.",
                &unlimited_esper, false, fonts, scale, false)) {
            g_ff6_unlimited_esper.store(unlimited_esper, std::memory_order_release);
            if (save_fn) save_fn();
        }
        bool no_joker = g_ff6_no_joker_death.load(std::memory_order_relaxed);
        if (prism_ui::setting_toggle_row(
                "##ff6_no_joker_death",
                "Setzer: No Joker's Death",
                "Replace the party-wipe Joker's Death result from Slots with Airship (Dive Bomb).",
                &no_joker, false, fonts, scale, false)) {
            g_ff6_no_joker_death.store(no_joker, std::memory_order_release);
            if (save_fn) save_fn();
        }
        {
            static const char* kRetroEsperLabels[] = {"Off", "From Lv 10", "From Lv 15", "From Lv 20", "From Lv 25"};
            static const int kRetroEsperLevels[] = {0, 10, 15, 20, 25};
            int cur_lv = g_ff6_retro_esper_lv.load(std::memory_order_relaxed);
            int idx = 0;
            for (int i = 1; i < 5; i++) {
                if (kRetroEsperLevels[i] == cur_lv) { idx = i; break; }
            }
            const float avail_w = ImGui::GetContentRegionAvail().x;
            const float ctrl_w = std::min(150.0f * scale, avail_w * 0.42f);
            prism_ui::draw_setting_label_col(
                "Retroactive Esper Bonus",
                "Virtually applies the equipped Esper's Str/Spd/Sta/Mag bonus from the selected level onward without stacking duplicates or modifying saves.",
                false, fonts, avail_w - ctrl_w - 12.0f * scale, scale);
            ImGui::SameLine(avail_w - ctrl_w);
            ImGui::SetNextItemWidth(ctrl_w);
            if (ImGui::Combo("##ff6_retro_esper_lv", &idx, kRetroEsperLabels, 5)) {
                g_ff6_retro_esper_lv.store(kRetroEsperLevels[std::clamp(idx, 0, 4)], std::memory_order_release);
                if (save_fn) save_fn();
            }
            ImGui::Spacing();
        }
        ImGui::EndChild();
        ImGui::PopStyleVar();
        ImGui::Spacing();

        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18.0f * scale, 14.0f * scale));
        ImGui::BeginChild("##card_ff6_celes_mods", ImVec2(0, 0),
                          ImGuiChildFlags_Border | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_NavFlattened);
        draw_section_label("CELES / RUNIC MODS", fonts, scale, false);
        bool runic_no_ally = g_ff6_runic_ignore_allies.load(std::memory_order_relaxed);
        if (prism_ui::setting_toggle_row(
                "##ff6_runic_ignore_allies",
                "Runic Ignores Ally Spells",
                "Only absorb enemy spells with Runic so party heals and buffs work normally.",
                &runic_no_ally, false, fonts, scale, false)) {
            g_ff6_runic_ignore_allies.store(runic_no_ally, std::memory_order_release);
            if (save_fn) save_fn();
        }
        bool runic_keep = g_ff6_runic_keep_on_act.load(std::memory_order_relaxed);
        if (prism_ui::setting_toggle_row(
                "##ff6_runic_keep_on_act",
                "Keep Runic When Acting",
                "Prevent Celes's normal attacks or other actions from canceling her active Runic stance.",
                &runic_keep, false, fonts, scale, false)) {
            g_ff6_runic_keep_on_act.store(runic_keep, std::memory_order_release);
            if (save_fn) save_fn();
        }
        bool runic_any_wpn = g_ff6_runic_any_weapon.load(std::memory_order_relaxed);
        if (prism_ui::setting_toggle_row(
                "##ff6_runic_any_weapon",
                "Runic Without Sword",
                "Allow Celes to activate Runic regardless of equipped weapon (or unarmed).",
                &runic_any_wpn, false, fonts, scale, false)) {
            g_ff6_runic_any_weapon.store(runic_any_wpn, std::memory_order_release);
            if (save_fn) save_fn();
        }
        ImGui::EndChild();
        ImGui::PopStyleVar();
        ImGui::Spacing();

        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18.0f * scale, 14.0f * scale));
        ImGui::BeginChild("##card_ff6_gau_mods", ImVec2(0, 0),
                          ImGuiChildFlags_Border | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_NavFlattened);
        draw_section_label("GAU / VELDT MODS", fonts, scale, false);
        bool skip_done = g_ff6_veldt_skip_done.load(std::memory_order_relaxed);
        if (prism_ui::setting_toggle_row(
                "##ff6_veldt_skip_done",
                "Skip Completed Veldt Packs",
                "Skip already-completed Veldt packs and reroll formations within a pack until one with an unlearned Rage is selected.",
                &skip_done, false, fonts, scale, ff_pr_active_profile()->beast_field_create_party != 0)) {
            g_ff6_veldt_skip_done.store(skip_done, std::memory_order_release);
            if (save_fn) save_fn();
        }
        bool veldt_learn_all = g_ff6_veldt_learn_all.load(std::memory_order_relaxed);
        if (prism_ui::setting_toggle_row(
                "##ff6_veldt_learn_all",
                "Learn All Rages While Gau Is Away",
                "When Gau returns from Leap on the Veldt, learn Rages from all monsters fought while he was away.",
                &veldt_learn_all, false, fonts, scale, false)) {
            g_ff6_veldt_learn_all.store(veldt_learn_all, std::memory_order_release);
            if (save_fn) save_fn();
        }
        bool veldt_inst_ret = g_ff6_veldt_instant_return.load(std::memory_order_relaxed);
        if (prism_ui::setting_toggle_row(
                "##ff6_veldt_instant_return",
                "Instant Gau Return (Full ATB)",
                "Fill Gau's ATB bar immediately when he returns from Leap on the Veldt so he rejoins before you can accidentally attack him.",
                &veldt_inst_ret, false, fonts, scale, false)) {
            g_ff6_veldt_instant_return.store(veldt_inst_ret, std::memory_order_release);
            if (save_fn) save_fn();
        }
        ImGui::EndChild();
        ImGui::PopStyleVar();
        ImGui::Spacing();
    }
}

void draw_cheats_tab_cards(const prism_ui::UiFonts& fonts, float scale, void (*save_fn)()) {
    if (!g_game_profile || ff_pr_active_profile()->cheat_get_exp == 0) return;

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18.0f * scale, 14.0f * scale));
    ImGui::BeginChild("##card_reward_mults", ImVec2(0, 0),
                      ImGuiChildFlags_Border | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_NavFlattened);
    draw_section_label("CHEATS", fonts, scale, false);
    {
        static const float kEncSteps[] = {0.5f, 1.0f, 2.0f, 4.0f};
        static const char* kEncLabels[] = {"0.5x", "1x", "2x", "4x"};
        float cur_enc = g_enc_mult.load(std::memory_order_relaxed);
        int eidx = 1;
        for (int i = 0; i < 4; i++) {
            if (std::fabs(cur_enc - kEncSteps[i]) < 0.05f) { eidx = i; break; }
        }
        const float avail_w = ImGui::GetContentRegionAvail().x;
        const float ctrl_w = 110.0f * scale;
        prism_ui::draw_setting_label_col(
            "Encounter Rate",
            "Scale random encounter rate when in-game encounters are ON (FF I - VI).",
            false, fonts, avail_w - ctrl_w - 12.0f * scale, scale);
        ImGui::SameLine(avail_w - ctrl_w);
        ImGui::SetNextItemWidth(ctrl_w);
        if (ImGui::Combo("##enc_mult", &eidx, kEncLabels, 4)) {
            g_enc_mult.store(kEncSteps[std::clamp(eidx, 0, 3)], std::memory_order_release);
            if (save_fn) save_fn();
        }
        ImGui::Separator();
    }
    {
        const bool is_ff5 = (g_game_profile && g_game_profile->id &&
                             strcmp(g_game_profile->id, "ff5") == 0);
        if (is_ff5) {
            // Every FF5 monster_set (256/256) uses fixed weights 350/350/230/70 (single 7% rare slot),
            // so a simple toggle avoids a redundant Rare Pool vs. Rarest Only choice.
            bool rare_on = g_rare_enc_mode.load(std::memory_order_relaxed) != 0;
            if (prism_ui::setting_toggle_row(
                    "##rare_enc_ff5",
                    "Rare Encounters Only",
                    "Lock encounters to each area's single rare slot (7% tier in FF V).",
                    &rare_on, false, fonts, scale, true)) {
                g_rare_enc_mode.store(rare_on ? 2 : 0, std::memory_order_release);
                if (save_fn) save_fn();
            }
        } else {
            static const char* kRareEncLabels[] = {"Off", "Rare Pool", "Rarest Only"};
            int rmode = std::clamp(g_rare_enc_mode.load(std::memory_order_relaxed), 0, 2);
            const float avail_w = ImGui::GetContentRegionAvail().x;
            const float ctrl_w = std::min(150.0f * scale, avail_w * 0.42f);
            prism_ui::draw_setting_label_col(
                "Rare Encounters",
                "Off = normal; Rare Pool = cycle the rarest tier(s) (<=10%); Rarest Only = lock lowest-rate slot (Veldt unaffected).",
                false, fonts, avail_w - ctrl_w - 12.0f * scale, scale);
            ImGui::SameLine(avail_w - ctrl_w);
            ImGui::SetNextItemWidth(ctrl_w);
            if (ImGui::Combo("##rare_enc_mode", &rmode, kRareEncLabels, 3)) {
                g_rare_enc_mode.store(std::clamp(rmode, 0, 2), std::memory_order_release);
                if (save_fn) save_fn();
            }
            ImGui::Separator();
        }
    }
    {
        static const char* kBattleStartLabels[] = {"Normal", "No Ambush", "Preemptive"};
        int bmode = std::clamp(g_battle_start_mode.load(std::memory_order_relaxed), 0, 2);
        const float avail_w = ImGui::GetContentRegionAvail().x;
        const float ctrl_w = std::min(150.0f * scale, avail_w * 0.42f);
        prism_ui::draw_setting_label_col(
            "Battle Start",
            "Normal = vanilla; No Ambush = block enemy Back Attack/Ambush/Pincer; Preemptive = always strike first (FF I - VI).",
            false, fonts, avail_w - ctrl_w - 12.0f * scale, scale);
        ImGui::SameLine(avail_w - ctrl_w);
        ImGui::SetNextItemWidth(ctrl_w);
        if (ImGui::Combo("##battle_start_mode", &bmode, kBattleStartLabels, 3)) {
            g_battle_start_mode.store(std::clamp(bmode, 0, 2), std::memory_order_release);
            if (save_fn) save_fn();
        }
        ImGui::Separator();
    }
    {
        bool always_run = g_always_run.load(std::memory_order_relaxed);
        if (prism_ui::setting_toggle_row(
                "##always_run",
                "Always Run (100% Flee)",
                "Guarantee escape roll succeeds in runnable battles (boss/scripted unrunnable flags respected; FF I - VI).",
                &always_run, false, fonts, scale, true)) {
            g_always_run.store(always_run, std::memory_order_release);
            if (save_fn) save_fn();
        }
    }
    bool drop_100 = g_drop_100.load(std::memory_order_relaxed);
    if (prism_ui::setting_toggle_row(
            "##drop_100",
            "Always Drop Items (100%)",
            "Guarantee item drops from defeated monsters that have a drop table (FF I - VI).",
            &drop_100, false, fonts, scale, true)) {
        g_drop_100.store(drop_100, std::memory_order_release);
        if (save_fn) save_fn();
    }
    {
        static const char* kRareDropLabels[] = {"Off", "Rare Pool", "Rarest Only"};
        int dmode = std::clamp(g_rare_drop_mode.load(std::memory_order_relaxed), 0, 2);
        const float avail_w = ImGui::GetContentRegionAvail().x;
        const float ctrl_w = std::min(150.0f * scale, avail_w * 0.42f);
        prism_ui::draw_setting_label_col(
            "Rare Drops",
            "Off = normal; Rare Pool = cycle top 2 distinct rare drop slots; Rarest Only = lock rarest slot (FF I - VI).",
            false, fonts, avail_w - ctrl_w - 12.0f * scale, scale);
        ImGui::SameLine(avail_w - ctrl_w);
        ImGui::SetNextItemWidth(ctrl_w);
        if (ImGui::Combo("##rare_drop_mode", &dmode, kRareDropLabels, 3)) {
            g_rare_drop_mode.store(std::clamp(dmode, 0, 2), std::memory_order_release);
            if (save_fn) save_fn();
        }
        if (ff_pr_active_profile()->steal_item_fn != 0) ImGui::Separator();
    }
    if (ff_pr_active_profile()->steal_item_fn != 0) {
        bool steal_100 = g_steal_100.load(std::memory_order_relaxed);
        bool steal_exp = strcmp(g_game_profile->id, "ff3") == 0;
        const char* steal_label = steal_exp
            ? "Always Steal (100%) [Experimental]"
            : "Always Steal (100%)";
        const char* steal_desc = steal_exp
            ? "Guarantee Steal success and prioritize rare steals (experimental / pending Thief unlock in FF III)."
            : "Guarantee Steal success and prioritize rare steals when available (FF III - VI).";
        if (prism_ui::setting_toggle_row(
                "##steal_100",
                steal_label,
                steal_desc,
                &steal_100, false, fonts, scale, false)) {
            g_steal_100.store(steal_100, std::memory_order_release);
            if (save_fn) save_fn();
        }
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::Spacing();
}

bool has_treasure_overlay(bool in_battle, bool field_menu_active) {
    if (in_battle) return false;
    if (g_bestiary_overlay.load(std::memory_order_relaxed)) {
        std::lock_guard lock(g_bestiary_mu);
        if (g_bestiary_snap.valid && g_bestiary_snap.preview) return true;
        if (!field_menu_active && g_bestiary_snap.valid && g_bestiary_snap.total > 0) return true;
    }
    if (field_menu_active) return false;
    if (g_treasure_overlay.load(std::memory_order_relaxed)) {
        std::lock_guard lock(g_treasure_mu);
        if (g_treasure_snap.valid) return true;
    }
    if (g_extras_overlay.load(std::memory_order_relaxed)) {
        std::lock_guard lock(g_area_extras_mu);
        if (g_area_extras_snap.valid && g_area_extras_snap.count > 0) return true;
    }
    return false;
}

bool has_enemy_overlay() {
    if (!g_enemy_atb.load(std::memory_order_relaxed) &&
        !g_enemy_hp.load(std::memory_order_relaxed) &&
        !g_enemy_weak.load(std::memory_order_relaxed) &&
        !g_enemy_status.load(std::memory_order_relaxed) &&
        !g_enemy_loot.load(std::memory_order_relaxed) &&
        !g_enemy_blue.load(std::memory_order_relaxed) &&
        !g_enemy_rage.load(std::memory_order_relaxed) &&
        !g_enemy_missable.load(std::memory_order_relaxed)) {
        return false;
    }
    std::lock_guard lock(g_atb_mu);
    return g_atb_count > 0;
}

bool has_debug_overlay() {
    return g_debug_overlay.load(std::memory_order_relaxed);
}

void draw_debug_overlay(VkExtent2D extent, bool in_battle) {
    if (!g_debug_overlay.load(std::memory_order_relaxed)) return;
    PrismTreasureSnapshot tr{};
    PrismBestiarySnapshot bs{};
    PrismEnemyAtbEntry enemies[PRISM_MAX_ENEMY_ATB];
    int enemy_n = 0;
    {
        std::lock_guard lock(g_treasure_mu);
        tr = g_treasure_snap;
    }
    {
        std::lock_guard lock(g_bestiary_mu);
        bs = g_bestiary_snap;
    }
    if (in_battle) {
        std::lock_guard lock(g_atb_mu);
        enemy_n = g_atb_count;
        if (enemy_n > 0) memcpy(enemies, g_atb_entries, (size_t)enemy_n * sizeof(PrismEnemyAtbEntry));
    }
    const float scale = std::clamp(extent.height / 720.0f, 1.0f, 2.5f);
    const float pad = 16.0f * scale;
    ImGui::SetNextWindowPos(ImVec2(pad, (float)extent.height - pad), ImGuiCond_Always, ImVec2(0.0f, 1.0f));
    ImGui::SetNextWindowBgAlpha(0.75f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.05f, 0.06f, 0.09f, 0.84f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.35f, 0.72f, 0.98f, 0.70f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 7.0f * scale);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f * scale, 6.0f * scale));
    if (ImGui::Begin("##prism_debug_overlay", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                         ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                         ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoMove)) {
        const ImGuiIO& io = ImGui::GetIO();
        const float fps = io.Framerate;
        const float ms = (fps > 0.01f) ? (1000.0f / fps) : 0.0f;
        const int32_t area_id = tr.valid ? tr.area_id : (bs.valid ? bs.area_id : -1);
        const int32_t map_id = bs.valid ? bs.map_id : -1;
        const char* gid = (g_game_profile && g_game_profile->id) ? g_game_profile->id : "?";
        ImGui::TextColored(ImVec4(0.55f, 0.86f, 1.0f, 1.0f), "%s  |  %.1f FPS (%.1f ms)", gid, fps, ms);
        ImGui::TextColored(ImVec4(0.88f, 0.91f, 0.95f, 0.95f),
                           "Area: %d  |  Map: %d  |  Battle: %s",
                           area_id, map_id, in_battle ? "YES" : "NO");
        if (in_battle && enemy_n > 0) {
            char mline[192];
            int pos = snprintf(mline, sizeof(mline), "Monsters:");
            for (int i = 0; i < enemy_n && pos < (int)sizeof(mline) - 16; i++) {
                pos += snprintf(mline + pos, sizeof(mline) - (size_t)pos, "%s%d",
                                i == 0 ? " " : ", ", enemies[i].monster_id);
            }
            ImGui::TextColored(ImVec4(0.95f, 0.82f, 0.48f, 1.0f), "%s", mline);
        }
    }
    ImGui::End();
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor(2);
}

static void draw_area_extra_entry(const PrismAreaExtraEntry& e, float scale, bool inline_mode = false) {
    const ImVec4 col_done(0.42f, 0.92f, 0.52f, 1.0f);
    const ImVec4 col_pending(0.96f, 0.78f, 0.36f, 1.0f);
    const ImVec4 text_col = e.done ? col_done : col_pending;
    if (e.is_checkbox) {
        const float line_h = ImGui::GetTextLineHeight();
        const float box = std::max(10.0f * scale, line_h * 0.72f);
        const ImVec2 pos = ImGui::GetCursorScreenPos();
        const float y0 = pos.y + (line_h - box) * 0.5f;
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 p0(pos.x, y0);
        const ImVec2 p1(pos.x + box, y0 + box);
        if (e.done) {
            dl->AddRectFilled(p0, p1, IM_COL32(60, 195, 95, 65), 2.5f * scale);
            dl->AddRect(p0, p1, IM_COL32(107, 235, 132, 245), 2.5f * scale, 0, 1.4f * scale);
            // Crisp vector checkmark
            const ImVec2 c0(p0.x + box * 0.22f, p0.y + box * 0.52f);
            const ImVec2 c1(p0.x + box * 0.44f, p0.y + box * 0.75f);
            const ImVec2 c2(p0.x + box * 0.80f, p0.y + box * 0.27f);
            dl->AddLine(c0, c1, IM_COL32(125, 250, 150, 255), 1.8f * scale);
            dl->AddLine(c1, c2, IM_COL32(125, 250, 150, 255), 1.8f * scale);
        } else {
            dl->AddRectFilled(p0, p1, IM_COL32(20, 22, 28, 160), 2.5f * scale);
            dl->AddRect(p0, p1, IM_COL32(245, 198, 92, 235), 2.5f * scale, 0, 1.4f * scale);
        }
        ImGui::Dummy(ImVec2(box + 5.0f * scale, line_h));
        ImGui::SameLine(0.0f, 0.0f);
        if (e.total > 1) {
            ImGui::TextColored(text_col, "%s: %d/%d", e.label, e.current, e.total);
        } else {
            ImGui::TextColored(text_col, "%s", e.label);
        }
    } else if (inline_mode) {
        ImGui::TextColored(text_col, "%s: %d/%d", e.label, e.current, e.total);
    } else {
        ImGui::TextColored(text_col, "%s: %d/%d", e.label, e.current, e.total);
    }
}

void draw_treasure_badge(VkExtent2D extent, bool field_menu_active) {
    PrismTreasureSnapshot snap;
    PrismBestiarySnapshot bsnap;
    PrismRageSnapshot rsnap;
    PrismAreaExtrasSnapshot exsnap;
    PrismAreaExtrasSnapshot expsnap;
    const bool show_tr = g_treasure_overlay.load(std::memory_order_relaxed);
    const bool show_bs = g_bestiary_overlay.load(std::memory_order_relaxed);
    const bool show_ex = g_extras_overlay.load(std::memory_order_relaxed);
    const bool show_rage = g_enemy_rage.load(std::memory_order_relaxed) &&
                           g_game_profile && g_game_profile->id &&
                           strcmp(g_game_profile->id, "ff6") == 0;
    {
        std::lock_guard lock(g_treasure_mu);
        snap = g_treasure_snap;
    }
    {
        std::lock_guard lock(g_bestiary_mu);
        bsnap = g_bestiary_snap;
    }
    {
        std::lock_guard lock(g_rage_mu);
        rsnap = g_rage_snap;
    }
    {
        std::lock_guard lock(g_area_extras_mu);
        exsnap = g_area_extras_snap;
        expsnap = g_area_extras_preview_snap;
    }
    const bool bs_preview = show_bs && bsnap.valid && (bsnap.preview != 0);
    if (field_menu_active && !bs_preview) return;
    const bool tr_ok = !bs_preview && show_tr && snap.valid;
    const bool bs_ok = bs_preview || (show_bs && bsnap.valid && bsnap.total > 0);
    const bool veldt_ok = !bs_preview && show_rage && rsnap.valid && rsnap.in_veldt && rsnap.total > 0;
    const bool ex_ok = !bs_preview && show_ex && exsnap.valid && exsnap.count > 0;
    const bool ex_preview_ok = bs_preview && show_ex && expsnap.valid && expsnap.count > 0;
    if (!tr_ok && !bs_ok && !veldt_ok && !ex_ok) return;
    const float scale = std::clamp(extent.height / 720.0f, 1.0f, 2.5f);
    const float pad = 16.0f * scale;
    if (bs_preview) {
        ImGui::SetNextWindowPos(ImVec2(extent.width * 0.5f, extent.height - pad * 0.75f),
                                ImGuiCond_Always, ImVec2(0.5f, 1.0f));
    } else {
        ImGui::SetNextWindowPos(ImVec2(pad, pad), ImGuiCond_Always, ImVec2(0.0f, 0.0f));
    }
    ImGui::SetNextWindowBgAlpha(0.72f);
    const bool tr_done = !tr_ok || ((snap.chests_opened >= snap.chests_total) &&
                                    (snap.hidden_opened >= snap.hidden_total));
    const bool bs_has_monsters = bs_ok && bsnap.total > 0;
    const bool bs_done = !bs_has_monsters || (bsnap.found >= bsnap.total);
    bool ex_done = true;
    if (ex_ok) {
        int n = std::min<int>(exsnap.count, PRISM_MAX_AREA_EXTRAS);
        for (int i = 0; i < n; ++i) {
            if (!exsnap.entries[i].done) { ex_done = false; break; }
        }
    }
    const bool all_done = tr_done && bs_done && ex_done;
    const int32_t cur_area_id = tr_ok ? snap.area_id : (bs_ok ? bsnap.area_id : exsnap.area_id);
    const char* gid = (g_game_profile && g_game_profile->id) ? g_game_profile->id : nullptr;
    const bool is_missable = (tr_ok || bs_has_monsters || ex_ok) && !all_done && ff_is_missable_area(gid, cur_area_id);
    ImVec4 border_col = (bs_preview && !bs_has_monsters) ? ImVec4(0.55f, 0.62f, 0.72f, 0.65f)
                      : all_done                         ? ImVec4(0.35f, 0.85f, 0.45f, 0.80f)
                      : is_missable                      ? ImVec4(1.00f, 0.62f, 0.16f, 0.92f)
                                                         : ImVec4(0.95f, 0.76f, 0.34f, 0.75f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.06f, 0.07f, 0.10f, 0.82f));
    ImGui::PushStyleColor(ImGuiCol_Border, border_col);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 8.0f * scale);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(11.0f * scale, 6.0f * scale));
    if (ImGui::Begin("##prism_treasure_badge", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                         ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                         ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoMove)) {
        const char* area_name = (tr_ok && snap.area_name[0]) ? snap.area_name
                              : (bs_ok && bsnap.area_name[0]) ? bsnap.area_name
                              : (ex_ok && exsnap.area_name[0]) ? exsnap.area_name
                              : "";
        if (area_name[0]) {
            ImGui::TextColored(ImVec4(0.86f, 0.89f, 0.94f, 0.95f), "%s", area_name);
            if (veldt_ok) {
                ImGui::SameLine(0.0f, 6.0f * scale);
                prism_ui::draw_badge("VELDT", IM_COL32(42, 200, 145, 52),
                                       IM_COL32(110, 240, 190, 255), scale, 0.78f);
            }
            if (is_missable) {
                ImGui::SameLine(0.0f, 6.0f * scale);
                prism_ui::draw_badge("! MISSABLE", IM_COL32(255, 158, 42, 48),
                                       IM_COL32(255, 198, 92, 255), scale, 0.78f);
            }
        } else if (veldt_ok || is_missable) {
            if (veldt_ok) {
                prism_ui::draw_badge("VELDT", IM_COL32(42, 200, 145, 52),
                                       IM_COL32(110, 240, 190, 255), scale, 0.78f);
                if (is_missable) ImGui::SameLine(0.0f, 6.0f * scale);
            }
            if (is_missable) {
                prism_ui::draw_badge("! MISSABLE", IM_COL32(255, 158, 42, 48),
                                       IM_COL32(255, 198, 92, 255), scale, 0.78f);
            }
        }
        if (tr_ok && snap.chests_total > 0) {
            bool done = snap.chests_opened >= snap.chests_total;
            ImGui::TextColored(done ? ImVec4(0.42f, 0.92f, 0.52f, 1.0f)
                                    : ImVec4(0.95f, 0.78f, 0.36f, 1.0f),
                               "Chests: %d/%d", snap.chests_opened, snap.chests_total);
        }
        if (tr_ok && snap.hidden_total > 0) {
            bool done = snap.hidden_opened >= snap.hidden_total;
            ImGui::TextColored(done ? ImVec4(0.42f, 0.92f, 0.52f, 1.0f)
                                    : ImVec4(0.70f, 0.84f, 0.98f, 1.0f),
                               "Hidden: %d/%d", snap.hidden_opened, snap.hidden_total);
        }
        if (bs_ok) {
            if (bsnap.total > 0) {
                bool done = bsnap.found >= bsnap.total;
                ImGui::TextColored(done ? ImVec4(0.42f, 0.92f, 0.52f, 1.0f)
                                        : ImVec4(0.76f, 0.68f, 0.98f, 1.0f),
                                   "Bestiary: %d/%d", bsnap.found, bsnap.total);
            } else if (bs_preview) {
                ImGui::TextColored(ImVec4(0.62f, 0.67f, 0.74f, 0.90f), "No encounters");
            }
        }
        if (ex_preview_ok) {
            int n = std::min<int>(expsnap.count, PRISM_MAX_AREA_EXTRAS);
            for (int i = 0; i < n; ++i) {
                draw_area_extra_entry(expsnap.entries[i], scale);
            }
        }
        if (ex_ok) {
            int n = std::min<int>(exsnap.count, PRISM_MAX_AREA_EXTRAS);
            for (int i = 0; i < n; ++i) {
                draw_area_extra_entry(exsnap.entries[i], scale);
            }
        }
        if (veldt_ok) {
            if (rsnap.available > 0 && rsnap.available < rsnap.total) {
                bool done = rsnap.learned >= rsnap.available;
                ImGui::TextColored(done ? ImVec4(0.42f, 0.92f, 0.52f, 1.0f)
                                        : ImVec4(0.42f, 0.92f, 0.74f, 1.0f),
                                   "Rages: %d/%d (%d)", rsnap.learned, rsnap.available, rsnap.total);
            } else {
                bool done = rsnap.learned >= rsnap.total;
                ImGui::TextColored(done ? ImVec4(0.42f, 0.92f, 0.52f, 1.0f)
                                        : ImVec4(0.42f, 0.92f, 0.74f, 1.0f),
                                   "Rages: %d/%d", rsnap.learned, rsnap.total);
            }
        }
    }
    ImGui::End();
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor(2);
}

static const Ff6RageInfoEntry* ff6_find_rage_info(int32_t mid) {
    int lo = 0, hi = k_ff6_rage_info_count - 1;
    while (lo <= hi) {
        int m = (lo + hi) >> 1;
        int32_t cur = (int32_t)k_ff6_rage_info[m].mid;
        if (cur == mid) return &k_ff6_rage_info[m];
        if (cur < mid) lo = m + 1;
        else hi = m - 1;
    }
    return nullptr;
}

static void draw_ff6_rage_preview(VkExtent2D extent) {
    if (!g_game_profile || !g_game_profile->id || strcmp(g_game_profile->id, "ff6") != 0) return;
    if (!g_ff6_rage_preview.load(std::memory_order_relaxed)) return;
    const int32_t mid = g_ff6_selected_rage_mid.load(std::memory_order_relaxed);
    if (mid <= 0) return;
    const Ff6RageInfoEntry* info = ff6_find_rage_info(mid);
    if (!info) return;

    const float scale = std::clamp(extent.height / 720.0f, 1.0f, 2.5f);
    ImGui::SetNextWindowPos(ImVec2(extent.width * 0.5f, 16.0f * scale),
                            ImGuiCond_Always, ImVec2(0.5f, 0.0f));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.06f, 0.08f, 0.11f, 0.88f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.24f, 0.80f, 0.58f, 0.85f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 8.0f * scale);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f * scale, 7.0f * scale));
    if (ImGui::Begin("##prism_ff6_rage_preview", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                         ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                         ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoMove)) {
        ImGui::TextColored(ImVec4(0.45f, 0.94f, 0.74f, 1.0f), "Rage: %s", info->name);
        ImGui::TextColored(ImVec4(0.92f, 0.94f, 0.98f, 0.96f), "%s", info->actions);
        if (info->statuses[0]) {
            ImGui::TextColored(ImVec4(0.45f, 0.86f, 1.00f, 0.98f), "Status: %s", info->statuses);
        }
        if (info->weak[0]) {
            ImGui::TextColored(ImVec4(1.00f, 0.72f, 0.34f, 0.98f), "Weak: %s", info->weak);
        }
        if (info->resist[0]) {
            ImGui::TextColored(ImVec4(0.56f, 0.80f, 1.00f, 0.95f), "Resist: %s", info->resist);
        }
        if (info->immune[0]) {
            ImGui::TextColored(ImVec4(0.76f, 0.80f, 0.88f, 0.95f), "Immune: %s", info->immune);
        }
        if (info->absorb[0]) {
            ImGui::TextColored(ImVec4(0.42f, 0.92f, 0.52f, 0.98f), "Absorb: %s", info->absorb);
        }
    }
    ImGui::End();
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor(2);
}

static void draw_ff6_runic_badge(VkExtent2D extent) {
    if (!g_game_profile || !g_game_profile->id || strcmp(g_game_profile->id, "ff6") != 0) return;
    if (!g_ff6_runic_indicator.load(std::memory_order_relaxed)) return;
    if (!g_ff6_runic_active.load(std::memory_order_relaxed)) return;
    const float scale = std::clamp(extent.height / 720.0f, 1.0f, 2.5f);
    const float nx = g_ff6_runic_norm_x.load(std::memory_order_relaxed);
    const float ny = g_ff6_runic_norm_y.load(std::memory_order_relaxed);
    float cx = extent.width * 0.5f;
    float cy = 58.0f * scale;
    if (nx >= 0.0f && nx <= 1.0f && ny >= 0.0f && ny <= 1.0f) {
        cx = nx * extent.width;
        cy = std::max(16.0f * scale, ny * extent.height - 84.0f * scale);
    }

    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const float r = 11.0f * scale;
    // Soft outer halo
    dl->AddCircleFilled(ImVec2(cx, cy), r * 1.18f, IM_COL32(150, 105, 255, 70), 20);
    // Shield silhouette (violet crystal shield)
    ImVec2 shield6[6] = {
        ImVec2(cx,             cy - r * 0.95f),
        ImVec2(cx + r * 0.78f, cy - r * 0.45f),
        ImVec2(cx + r * 0.60f, cy + r * 0.36f),
        ImVec2(cx,             cy + r * 0.95f),
        ImVec2(cx - r * 0.60f, cy + r * 0.36f),
        ImVec2(cx - r * 0.78f, cy - r * 0.45f),
    };
    dl->AddConvexPolyFilled(shield6, 6, IM_COL32(62, 34, 128, 235));
    dl->AddPolyline(shield6, 6, IM_COL32(210, 178, 255, 255), ImDrawFlags_Closed, 1.5f * scale);
    // Inner glowing rune blade + crossguard
    const float t = std::max(1.4f, 1.7f * scale);
    dl->AddLine(ImVec2(cx, cy - r * 0.56f), ImVec2(cx, cy + r * 0.56f),
                IM_COL32(236, 224, 255, 255), t);
    dl->AddLine(ImVec2(cx - r * 0.32f, cy + r * 0.14f), ImVec2(cx + r * 0.32f, cy + r * 0.14f),
                IM_COL32(190, 220, 255, 255), t * 0.85f);
}

void draw_enemy_overlays(VkExtent2D extent) {
    draw_ff6_rage_preview(extent);
    draw_ff6_runic_badge(extent);
    const bool show_atb = g_enemy_atb.load(std::memory_order_relaxed) &&
                          g_game_profile && ff_pr_active_profile()->atb_update_gauge != 0;
    const bool show_hp = g_enemy_hp.load(std::memory_order_relaxed);
    const bool show_hp_text = show_hp && g_enemy_hp_text.load(std::memory_order_relaxed);
    const bool show_weak = g_enemy_weak.load(std::memory_order_relaxed) &&
                           g_game_profile && ff_pr_active_profile()->weak_vtable_off != 0;
    const bool has_skill_weak = g_game_profile && ff_pr_active_profile() &&
                                ff_pr_active_profile()->ability_set_desc != 0;
    const uint32_t sel_attr_mask = has_skill_weak ? ff_pr_get_selected_attr_mask() : 0u;
    const uint64_t sel_cond_mask = has_skill_weak ? ff_pr_get_selected_cond_mask() : 0u;
    const bool show_status = g_enemy_status.load(std::memory_order_relaxed) &&
                             g_game_profile && ff_pr_active_profile()->weak_vtable_off >= 0x20u;
    const bool show_loot = g_enemy_loot.load(std::memory_order_relaxed) &&
                           g_game_profile && ff_pr_active_profile()->master_get_data_fn != 0;
    const bool show_blue = g_enemy_blue.load(std::memory_order_relaxed) &&
                           g_game_profile && g_game_profile->id &&
                           (strcmp(g_game_profile->id, "ff5") == 0 ||
                            strcmp(g_game_profile->id, "ff6") == 0);
    const bool show_rage = g_enemy_rage.load(std::memory_order_relaxed) &&
                           g_game_profile && g_game_profile->id &&
                           strcmp(g_game_profile->id, "ff6") == 0;
    const bool show_missable = g_enemy_missable.load(std::memory_order_relaxed) &&
                               g_game_profile && g_game_profile->id &&
                               strcmp(g_game_profile->id, "ff1") != 0;
    if (!show_atb && !show_hp && !show_weak && !show_status && !show_loot && !show_blue && !show_rage && !show_missable) return;
    PrismEnemyAtbEntry local[PRISM_MAX_ENEMY_ATB];
    int count = 0;
    {
        std::lock_guard lock(g_atb_mu);
        count = g_atb_count;
        if (count > 0) {
            memcpy(local, g_atb_entries, (size_t)count * sizeof(PrismEnemyAtbEntry));
        }
    }
    if (count <= 0) return;
    const float scale = std::clamp(extent.height / 720.0f, 0.75f, 2.5f);
    const float bar_w = 56.0f * scale;
    const float hp_h = 6.0f * scale;
    const float atb_h = 5.0f * scale;
    const float pad = 1.5f * scale;
    const float gap = 2.0f * scale;
    const float rounding = 2.0f * scale;
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    ImFont* font = ImGui::GetFont();
    const float font_sz = 12.0f * scale;

    struct Box { float x0, y0, x1, y1; };
    Box placed_boxes[PRISM_MAX_ENEMY_ATB * 8];
    int placed_box_count = 0;
    auto push_box = [&](float x0, float y0, float x1, float y1) {
        if (y1 > y0 && x1 > x0 && placed_box_count < PRISM_MAX_ENEMY_ATB * 8) {
            placed_boxes[placed_box_count++] = Box{x0, y0, x1, y1};
        }
    };

    // Pass 1: draw top groups (HP numbers + HP bar + ATB bar + Blue Magic diamond)
    // and record their screen rects so bottom groups avoid overlapping them.
    for (int i = 0; i < count; i++) {
        const auto& e = local[i];
        float cx = e.screen_x * (float)extent.width;
        float foot_y = e.screen_y * (float)extent.height;
        if (cx < -bar_w || cx > (float)extent.width + bar_w ||
            foot_y < -hp_h - 96.0f * scale || foot_y > (float)extent.height + hp_h + atb_h + 24.0f * scale) {
            continue;
        }
        float top_h = 0.0f;
        if (show_hp && e.max_hp > 0 && e.scanned) top_h += hp_h + pad + gap;
        if (show_atb) top_h += atb_h + pad + gap;
        float top_y = (e.screen_top_y > 0.0f)
                          ? std::max((show_hp && show_hp_text) ? 16.0f * scale : 2.0f * scale,
                                     e.screen_top_y * (float)extent.height - 2.0f * scale - top_h)
                          : std::max((show_hp && show_hp_text) ? 16.0f * scale : 2.0f * scale,
                                     foot_y - 145.0f * scale - top_h);
        float blue_anchor_y = top_y;
        float bx0 = cx - bar_w * 0.5f - pad;
        float bx1 = cx + bar_w * 0.5f + pad;
        float by0 = top_y - pad;
        float by1 = top_y;

        if (show_hp && e.max_hp > 0 && e.scanned) {
            float hp_ratio = std::clamp((float)e.hp / (float)e.max_hp, 0.0f, 1.0f);
            if (show_hp_text) {
                char buf[32];
                snprintf(buf, sizeof(buf), "%d/%d", e.hp, e.max_hp);
                ImVec2 ts = font ? font->CalcTextSizeA(font_sz, FLT_MAX, 0.0f, buf) : ImGui::CalcTextSize(buf);
                ImVec2 tp(cx - ts.x * 0.5f, top_y - ts.y - 1.0f * scale);
                dl->AddText(font, font_sz, ImVec2(tp.x + 1.0f, tp.y + 1.0f), IM_COL32(0, 0, 0, 220), buf);
                dl->AddText(font, font_sz, tp, IM_COL32(245, 248, 255, 240), buf);
                bx0 = std::min(bx0, tp.x);
                bx1 = std::max(bx1, tp.x + ts.x);
                by0 = std::min(by0, tp.y);
            }
            ImVec2 bg_min(cx - bar_w * 0.5f - pad, top_y - pad);
            ImVec2 bg_max(cx + bar_w * 0.5f + pad, top_y + hp_h + pad);
            dl->AddRectFilled(bg_min, bg_max, IM_COL32(8, 10, 18, 210), rounding);
            dl->AddRect(bg_min, bg_max, IM_COL32(210, 220, 240, 180), rounding, 0, 1.0f);
            if (hp_ratio > 0.0f) {
                ImU32 hp_col = hp_ratio > 0.5f  ? IM_COL32(65, 220, 115, 240)
                             : hp_ratio > 0.25f ? IM_COL32(245, 195, 65, 240)
                                                : IM_COL32(235, 75, 75, 245);
                ImVec2 f_min(cx - bar_w * 0.5f, top_y);
                ImVec2 f_max(cx - bar_w * 0.5f + bar_w * hp_ratio, top_y + hp_h);
                dl->AddRectFilled(f_min, f_max, hp_col, rounding * 0.6f);
            }
            top_y += hp_h + pad + gap;
            by1 = bg_max.y;
        }
        if (show_atb) {
            float ratio = std::clamp(e.ratio, 0.0f, 1.0f);
            ImVec2 bg_min(cx - bar_w * 0.5f - pad, top_y - pad);
            ImVec2 bg_max(cx + bar_w * 0.5f + pad, top_y + atb_h + pad);
            dl->AddRectFilled(bg_min, bg_max, IM_COL32(8, 10, 18, 200), rounding);
            dl->AddRect(bg_min, bg_max, IM_COL32(210, 220, 240, 180), rounding, 0, 1.0f);
            if (ratio > 0.0f) {
                ImU32 fill_col = e.chanting ? IM_COL32(225, 110, 255, 240)
                                 : e.ready  ? IM_COL32(250, 205, 80, 245)
                                            : IM_COL32(75, 195, 255, 235);
                ImVec2 f_min(cx - bar_w * 0.5f, top_y);
                ImVec2 f_max(cx - bar_w * 0.5f + bar_w * ratio, top_y + atb_h);
                dl->AddRectFilled(f_min, f_max, fill_col, rounding * 0.6f);
            }
            top_y += atb_h + pad + gap;
            by1 = std::max(by1, bg_max.y);
        }
        if (show_blue && e.has_blue_magic != 0) {
            const bool unlearned = (e.has_blue_magic == 1);
            const float r = 5.5f * scale;
            const float ox = cx - bar_w * 0.5f - pad - r - 4.0f * scale;
            const float oy = blue_anchor_y + (hp_h * 0.5f);
            ImVec2 pts[4] = {
                ImVec2(ox,     oy - r),
                ImVec2(ox + r, oy),
                ImVec2(ox,     oy + r),
                ImVec2(ox - r, oy),
            };
            ImU32 fill = unlearned ? IM_COL32(45, 160, 255, 245) : IM_COL32(115, 120, 130, 210);
            ImU32 edge = unlearned ? IM_COL32(215, 242, 255, 255) : IM_COL32(175, 180, 190, 200);
            dl->AddConvexPolyFilled(pts, 4, fill);
            dl->AddPolyline(pts, 4, edge, ImDrawFlags_Closed, 1.25f * scale);
        }
        if (show_rage && e.has_rage != 0) {
            const bool unlearned = (e.has_rage == 1);
            const float r = 5.0f * scale;
            const float left_shift = (show_blue && e.has_blue_magic != 0) ? (14.0f * scale) : 0.0f;
            const float ox = cx - bar_w * 0.5f - pad - r - 4.0f * scale - left_shift;
            const float oy = blue_anchor_y + (hp_h * 0.5f);
            ImVec2 bmin(ox - r, oy - r);
            ImVec2 bmax(ox + r, oy + r);
            ImU32 fill = unlearned ? IM_COL32(42, 205, 145, 245) : IM_COL32(105, 118, 115, 190);
            ImU32 edge = unlearned ? IM_COL32(210, 255, 238, 255) : IM_COL32(165, 178, 174, 185);
            dl->AddRectFilled(bmin, bmax, fill, 2.0f * scale);
            dl->AddRect(bmin, bmax, edge, 2.0f * scale, 0, 1.2f * scale);
            bx0 = std::min(bx0, ox - r);
        }
        if (show_missable && e.monster_id > 0 && !e.in_bestiary &&
            ff_is_missable_monster(g_game_profile->id, e.monster_id)) {
            const float r = 6.0f * scale;
            const float ox = cx + bar_w * 0.5f + pad + r + 4.5f * scale;
            const float oy = blue_anchor_y + (hp_h * 0.5f);
            ImVec2 tri[3] = {
                ImVec2(ox,          oy - r),
                ImVec2(ox + r * 0.95f, oy + r * 0.85f),
                ImVec2(ox - r * 0.95f, oy + r * 0.85f),
            };
            dl->AddTriangleFilled(tri[0], tri[1], tri[2], IM_COL32(238, 170, 42, 245));
            dl->AddTriangle(tri[0], tri[1], tri[2], IM_COL32(255, 240, 190, 255), 1.2f * scale);
            dl->AddLine(ImVec2(ox, oy - r * 0.35f), ImVec2(ox, oy + r * 0.25f),
                        IM_COL32(24, 18, 8, 255), 1.6f * scale);
            dl->AddCircleFilled(ImVec2(ox, oy + r * 0.56f), 1.0f * scale,
                                IM_COL32(24, 18, 8, 255), 8);
            bx1 = std::max(bx1, ox + r);
        }
        push_box(bx0, by0, bx1, by1);
    }

    auto resolve_overlap_up = [&](float x0, float y0, float x1, float h) -> float {
        float y = y0;
        for (int pass = 0; pass < 12; pass++) {
            bool moved = false;
            for (int bi = 0; bi < placed_box_count; bi++) {
                const Box& b = placed_boxes[bi];
                if (x1 > b.x0 && x0 < b.x1 && y + h > b.y0 && y < b.y1) {
                    y = b.y0 - h - 2.0f * scale;
                    moved = true;
                }
            }
            if (!moved) break;
        }
        return y;
    };

    // Pass 2: draw bottom groups (Status icons + Weaknesses + Steal/Drop),
    // nudging upward only if a line actually overlaps another enemy's top group.
    for (int i = 0; i < count; i++) {
        const auto& e = local[i];
        float cx = e.screen_x * (float)extent.width;
        float foot_y = e.screen_y * (float)extent.height;
        if (cx < -bar_w || cx > (float)extent.width + bar_w ||
            foot_y < -hp_h - 96.0f * scale || foot_y > (float)extent.height + hp_h + atb_h + 24.0f * scale) {
            continue;
        }

        // Bottom group (below monster): Status icons + Weaknesses + Steal/Drop
        float cur_y = foot_y + 2.0f * scale;
        if (show_status && e.status_count > 0) {
            const float sr = 9.0f * scale;
            const float sgap = 3.5f * scale;
            const float total_w = (float)e.status_count * (sr * 2.0f) + (float)(e.status_count - 1) * sgap;
            float sx = cx - total_w * 0.5f + sr;
            float sy = cur_y + sr + 2.0f * scale;
            for (int si = 0; si < e.status_count && si < PRISM_MAX_ENEMY_STATUS; si++) {
                draw_status_icon(dl, sx, sy, sr, e.status_icons[si]);
                sx += sr * 2.0f + sgap;
            }
            cur_y += sr * 2.0f + 4.0f * scale;
        }
        if (show_weak && e.scanned && has_skill_weak) {
            uint32_t hit_weak   = e.weak_mask   & sel_attr_mask;
            uint32_t hit_resist = e.resist_mask & sel_attr_mask;
            uint32_t hit_immune = e.immune_mask & sel_attr_mask;
            uint32_t hit_absorb = e.absorb_mask & sel_attr_mask;
            uint64_t hit_cond_r = e.cond_resist_mask & sel_cond_mask;
            if (hit_weak != 0) {
                uint32_t matched = hit_weak;
                int attr_id = 0;
                for (int b = 1; b < 25; b++) {
                    if (matched & (1u << b)) { attr_id = b; break; }
                }
                // Map per-game attribute_id to canonical element kind + color:
                // 0=Flame, 1=Ice/Cold, 2=Thunder, 3=Earth/Ground, 4=Water, 5=Poison, 6=Holy, 7=Wind, -1=Other
                // Verified against each game's ability.csv + message_switch_assets_all.bundle.
                const char* gid = (g_game_profile && g_game_profile->id) ? g_game_profile->id : "";
                int elem = -1;
                if (attr_id == 24) {
                    elem = 6; // Radiant Holy star for Cure/Heal vs Undead
                } else if (strcmp(gid, "ff1") == 0) {
                    switch (attr_id) {
                        case 1: elem = 0; break; // Flame
                        case 2: elem = 1; break; // Ice
                        case 3: elem = 2; break; // Thunder
                        case 4: elem = 3; break; // Earth (Quake)
                        case 9: elem = 6; break; // Holy (Dia)
                        default: break;          // 5=Status, 6=Poison/Petrify, 7=Time, 8=Death
                    }
                } else if (strcmp(gid, "ff2") == 0) {
                    switch (attr_id) {
                        case 1: elem = 0; break; // Flame
                        case 2: elem = 1; break; // Ice
                        case 3: elem = 2; break; // Thunder
                        case 4: elem = 5; break; // Poison (Toxis)
                        default: break;          // 5..8=Status/Death/Matter
                    }
                } else if (strcmp(gid, "ff3") == 0) {
                    switch (attr_id) {
                        case 1: elem = 0; break; // Flame
                        case 2: elem = 1; break; // Ice
                        case 3: elem = 2; break; // Thunder
                        case 4: elem = 3; break; // Earth (Quake)
                        case 5: elem = 7; break; // Wind (Aero)
                        case 6: elem = 6; break; // Holy (Sanctus / Wightslayer)
                        default: break;
                    }
                } else if (strcmp(gid, "ff4") == 0) {
                    switch (attr_id) {
                        case 1: elem = 0; break; // Flame
                        case 2: elem = 1; break; // Ice
                        case 3: elem = 2; break; // Thunder
                        case 5: elem = 6; break; // Holy
                        case 7: elem = 3; break; // Earth (Quake / Titan)
                        default: break;
                    }
                } else if (strcmp(gid, "ff5") == 0) {
                    static const int kMap[9] = {-1, 0, 1, 2, 3, 4, 5, 6, 7};
                    if (attr_id >= 1 && attr_id <= 8) elem = kMap[attr_id];
                } else if (strcmp(gid, "ff6") == 0) {
                    static const int kMap[9] = {-1, 0, 1, 2, 3, 4, 5, 6, 7};
                    if (attr_id >= 1 && attr_id <= 8) elem = kMap[attr_id];
                }
                ImU32 acol = IM_COL32(255, 195, 70, 255);
                switch (elem) {
                    case 0: acol = IM_COL32(255, 105,  60, 255); break; // Flame
                    case 1: acol = IM_COL32(105, 215, 255, 255); break; // Ice/Cold
                    case 2: acol = IM_COL32(255, 225,  65, 255); break; // Thunder
                    case 3: acol = IM_COL32(205, 150,  85, 255); break; // Earth/Ground
                    case 4: acol = IM_COL32( 75, 165, 255, 255); break; // Water
                    case 5: acol = IM_COL32(185, 110, 255, 255); break; // Poison
                    case 6: acol = IM_COL32(255, 248, 200, 255); break; // Holy
                    case 7: acol = IM_COL32(120, 240, 160, 255); break; // Wind
                    default: break;
                }
                const float wfs = 12.0f * scale;
                const char* wtxt = "Weak";
                ImVec2 ts = font ? font->CalcTextSizeA(wfs, FLT_MAX, 0.0f, wtxt) : ImGui::CalcTextSize(wtxt);
                const float icon_r = 6.5f * scale;
                const float icon_gap = 4.0f * scale;
                const float px = 5.5f * scale;
                const float py = 2.0f * scale;
                const float badge_w = px * 2.0f + icon_r * 2.0f + icon_gap + ts.x;
                const float badge_h = std::max(ts.y, icon_r * 2.0f) + py * 2.0f;
                float bx = cx - badge_w * 0.5f;
                float by = resolve_overlap_up(bx, cur_y + 1.0f * scale, bx + badge_w, badge_h);
                dl->AddRectFilled(ImVec2(bx, by), ImVec2(bx + badge_w, by + badge_h),
                                  IM_COL32(28, 12, 16, 228), badge_h * 0.42f);
                dl->AddRect(ImVec2(bx, by), ImVec2(bx + badge_w, by + badge_h),
                            IM_COL32(255, 110, 75, 225), badge_h * 0.42f, 0, 1.3f * scale);
                push_box(bx, by, bx + badge_w, by + badge_h);

                const float icx = bx + px + icon_r;
                const float icy = by + badge_h * 0.5f;
                draw_element_icon(dl, icx, icy, icon_r, elem, acol, scale);
                dl->AddText(font, wfs, ImVec2(icx + icon_r + icon_gap, by + (badge_h - ts.y) * 0.5f),
                            IM_COL32(255, 240, 232, 255), wtxt);
                cur_y = std::max(cur_y, by) + badge_h + 2.0f * scale;
            } else if (hit_absorb != 0 || hit_immune != 0 || hit_resist != 0 || hit_cond_r != 0) {
                // Resonance-style resistance badge: shield icon + label
                const bool is_absorb = (hit_absorb != 0);
                const bool is_immune = (!is_absorb && (hit_immune != 0 || hit_cond_r != 0));
                const char* rtxt = is_absorb ? "Absorb" : (is_immune ? "Null" : "Resisted");
                const ImU32 bg_col = is_absorb ? IM_COL32(12, 34, 22, 228)
                                   : is_immune ? IM_COL32(26, 22, 34, 228)
                                               : IM_COL32(14, 28, 48, 228);
                const ImU32 edge_col = is_absorb ? IM_COL32(95, 225, 135, 225)
                                     : is_immune ? IM_COL32(165, 155, 185, 220)
                                                 : IM_COL32(90, 170, 235, 225);
                const ImU32 icon_col = is_absorb ? IM_COL32(120, 245, 155, 255)
                                     : is_immune ? IM_COL32(205, 198, 220, 255)
                                                 : IM_COL32(215, 232, 250, 255);
                const float rfs = 12.0f * scale;
                ImVec2 ts = font ? font->CalcTextSizeA(rfs, FLT_MAX, 0.0f, rtxt) : ImGui::CalcTextSize(rtxt);
                const float icon_r = 6.5f * scale;
                const float icon_gap = 4.0f * scale;
                const float px = 5.5f * scale;
                const float py = 2.0f * scale;
                const float badge_w = px * 2.0f + icon_r * 2.0f + icon_gap + ts.x;
                const float badge_h = std::max(ts.y, icon_r * 2.0f) + py * 2.0f;
                float bx = cx - badge_w * 0.5f;
                float by = resolve_overlap_up(bx, cur_y + 1.0f * scale, bx + badge_w, badge_h);
                dl->AddRectFilled(ImVec2(bx, by), ImVec2(bx + badge_w, by + badge_h), bg_col, badge_h * 0.42f);
                dl->AddRect(ImVec2(bx, by), ImVec2(bx + badge_w, by + badge_h), edge_col, badge_h * 0.42f, 0, 1.3f * scale);
                push_box(bx, by, bx + badge_w, by + badge_h);

                // Vector shield silhouette
                const float icx = bx + px + icon_r;
                const float icy = by + badge_h * 0.5f;
                const float sw = icon_r * 0.78f;
                const float sh = icon_r * 0.86f;
                ImVec2 sh_pts[5] = {
                    ImVec2(icx - sw, icy - sh * 0.78f),
                    ImVec2(icx + sw, icy - sh * 0.78f),
                    ImVec2(icx + sw * 0.90f, icy + sh * 0.16f),
                    ImVec2(icx, icy + sh),
                    ImVec2(icx - sw * 0.90f, icy + sh * 0.16f),
                };
                dl->AddConvexPolyFilled(sh_pts, 5, (edge_col & 0x00FFFFFFu) | 0x40000000u);
                if (is_absorb) {
                    dl->AddPolyline(sh_pts, 5, icon_col, ImDrawFlags_Closed, 1.25f * scale);
                    dl->AddLine(ImVec2(icx, icy - sh * 0.42f), ImVec2(icx, icy + sh * 0.42f), icon_col, 1.4f * scale);
                    dl->AddLine(ImVec2(icx - sw * 0.42f, icy), ImVec2(icx + sw * 0.42f, icy), icon_col, 1.4f * scale);
                } else if (is_immune) {
                    dl->AddPolyline(sh_pts, 5, icon_col, ImDrawFlags_Closed, 1.25f * scale);
                    dl->AddLine(ImVec2(icx - sw * 0.42f, icy - sh * 0.36f),
                                ImVec2(icx + sw * 0.42f, icy + sh * 0.42f), icon_col, 1.35f * scale);
                    dl->AddLine(ImVec2(icx + sw * 0.42f, icy - sh * 0.36f),
                                ImVec2(icx - sw * 0.42f, icy + sh * 0.42f), icon_col, 1.35f * scale);
                } else {
                    // Half-filled shield matching FF Resonance "Resisted"
                    ImVec2 left_half[4] = {
                        ImVec2(icx - sw * 0.85f, icy - sh * 0.66f),
                        ImVec2(icx, icy - sh * 0.66f),
                        ImVec2(icx, icy + sh * 0.86f),
                        ImVec2(icx - sw * 0.78f, icy + sh * 0.14f),
                    };
                    dl->AddConvexPolyFilled(left_half, 4, icon_col);
                    dl->AddPolyline(sh_pts, 5, icon_col, ImDrawFlags_Closed, 1.25f * scale);
                }
                dl->AddText(font, rfs, ImVec2(icx + icon_r + icon_gap, by + (badge_h - ts.y) * 0.5f),
                            IM_COL32(238, 246, 255, 255), rtxt);
                cur_y = std::max(cur_y, by) + badge_h + 2.0f * scale;
            }
        } else if (show_weak && e.scanned && e.weak_mask != 0) {
            struct WeakDef { uint32_t bit; const char* lbl; ImU32 col; };
            static const WeakDef kWeaks[] = {
                {1u << 1,  "FIRE", IM_COL32(255, 110,  70, 245)},
                {1u << 2,  "ICE",  IM_COL32(100, 210, 255, 245)},
                {1u << 3,  "LIT",  IM_COL32(255, 225,  75, 245)},
                {1u << 4,  "ERTH", IM_COL32(195, 150,  90, 245)},
                {1u << 5,  "ICE",  IM_COL32(100, 210, 255, 245)},
                {1u << 6,  "PSN",  IM_COL32(180, 115, 255, 245)},
                {1u << 7,  "GRND", IM_COL32(195, 150,  90, 245)},
                {1u << 8,  "HOLY", IM_COL32(255, 250, 210, 245)},
                {1u << 9,  "WTR",  IM_COL32( 70, 155, 255, 245)},
                {1u << 10, "WIND", IM_COL32(125, 240, 165, 245)},
            };
            const WeakDef* active[10];
            int wcnt = 0;
            const float wfs = 10.5f * scale;
            const float sep_w = 5.0f * scale;
            float total_w = 0.0f;
            float max_h = 0.0f;
            for (const auto& wd : kWeaks) {
                if ((e.weak_mask & wd.bit) == 0 || wcnt >= 10) continue;
                ImVec2 ts = font ? font->CalcTextSizeA(wfs, FLT_MAX, 0.0f, wd.lbl) : ImGui::CalcTextSize(wd.lbl);
                if (wcnt > 0) total_w += sep_w;
                total_w += ts.x;
                if (ts.y > max_h) max_h = ts.y;
                active[wcnt++] = &wd;
            }
            if (wcnt > 0) {
                float x = cx - total_w * 0.5f;
                float y = resolve_overlap_up(x - 3.0f * scale, cur_y + 1.0f * scale,
                                             x + total_w + 3.0f * scale, max_h + 2.0f * scale);
                dl->AddRectFilled(ImVec2(x - 3.0f * scale, y - 1.0f * scale),
                                  ImVec2(x + total_w + 3.0f * scale, y + max_h + 1.0f * scale),
                                  IM_COL32(8, 10, 18, 215), rounding);
                push_box(x - 3.0f * scale, y - 1.0f * scale,
                         x + total_w + 3.0f * scale, y + max_h + 1.0f * scale);
                for (int wi = 0; wi < wcnt; wi++) {
                    ImVec2 ts = font ? font->CalcTextSizeA(wfs, FLT_MAX, 0.0f, active[wi]->lbl)
                                     : ImGui::CalcTextSize(active[wi]->lbl);
                    dl->AddText(font, wfs, ImVec2(x, y), active[wi]->col, active[wi]->lbl);
                    x += ts.x + sep_w;
                }
                cur_y = std::max(cur_y, y) + max_h + 3.0f * scale;
            }
        }
        if (show_loot && e.scanned && (e.steal_text[0] || e.drop_count > 0)) {
            const float lfs = 10.0f * scale;
            auto draw_loot_line = [&](const char* prefix, const char* name, ImU32 col, bool strike) {
                char buf[80];
                snprintf(buf, sizeof(buf), "%s %s", prefix, name);
                ImVec2 ts = font ? font->CalcTextSizeA(lfs, FLT_MAX, 0.0f, buf) : ImGui::CalcTextSize(buf);
                float lx = cx - ts.x * 0.5f;
                float ly = resolve_overlap_up(lx - 3.0f * scale, cur_y + 1.0f * scale,
                                              lx + ts.x + 3.0f * scale, ts.y + 2.0f * scale);
                dl->AddRectFilled(ImVec2(lx - 3.0f * scale, ly - 1.0f * scale),
                                  ImVec2(lx + ts.x + 3.0f * scale, ly + ts.y + 1.0f * scale),
                                  IM_COL32(8, 10, 18, 210), rounding);
                push_box(lx - 3.0f * scale, ly - 1.0f * scale,
                         lx + ts.x + 3.0f * scale, ly + ts.y + 1.0f * scale);
                dl->AddText(font, lfs, ImVec2(lx, ly), col, buf);
                if (strike) {
                    float sy = ly + ts.y * 0.52f;
                    dl->AddLine(ImVec2(lx, sy), ImVec2(lx + ts.x, sy), col, std::max(1.0f, scale));
                }
                cur_y = ly + ts.y + 2.5f * scale;
            };
            if (e.steal_text[0]) {
                ImU32 steal_col = e.stolen ? IM_COL32(150, 155, 165, 200)
                                           : IM_COL32(255, 215, 110, 245);
                draw_loot_line("S:", e.steal_text, steal_col, e.stolen != 0);
            }
            for (int di = 0; di < e.drop_count; di++) {
                draw_loot_line(di == 0 ? "D:" : "  ", e.drop_text[di], IM_COL32(145, 235, 175, 245), false);
            }
        }
    }
}

static const PrismPlugin kFfPrPlugin = {
    "ff_pr",
    load_setting,
    save_settings,
    has_battle_hooks,
    prism_enemy_atb_clear,
    draw_mods_tab_cards,
    draw_cheats_tab_cards,
    has_treasure_overlay,
    has_enemy_overlay,
    has_debug_overlay,
    draw_treasure_badge,
    draw_enemy_overlays,
    draw_debug_overlay,
};

struct FfPrPluginRegistrar {
    FfPrPluginRegistrar() { prism_plugin_register(&kFfPrPlugin); }
} g_ff_pr_plugin_registrar;

}  // namespace ff_pr::ui

extern "C" {

bool prism_menu_ff5_master_passives(void) {
    prism_menu_ensure_settings_loaded();
    return g_ff5_master_passives.load(std::memory_order_relaxed);
}

bool prism_menu_ff5_master_stats(void) {
    prism_menu_ensure_settings_loaded();
    return g_ff5_master_stats.load(std::memory_order_relaxed);
}

bool prism_menu_ff5_all_equip(void) {
    prism_menu_ensure_settings_loaded();
    return g_ff5_all_equip.load(std::memory_order_relaxed);
}

bool prism_menu_ff5_free_commands(void) {
    prism_menu_ensure_settings_loaded();
    return g_ff5_free_commands.load(std::memory_order_relaxed);
}

bool prism_menu_ff5_any_job_blue(void) {
    prism_menu_ensure_settings_loaded();
    return g_ff5_any_job_blue.load(std::memory_order_relaxed);
}

bool prism_menu_ff5_all_jobs(void) {
    prism_menu_ensure_settings_loaded();
    return g_ff5_all_jobs.load(std::memory_order_relaxed);
}

bool prism_menu_ff5_job_mastered_toast(void) {
    prism_menu_ensure_settings_loaded();
    return g_ff5_job_mastered_toast.load(std::memory_order_relaxed);
}

bool prism_menu_ff5_always_control_catch(void) {
    prism_menu_ensure_settings_loaded();
    return g_ff5_always_control_catch.load(std::memory_order_relaxed);
}

bool prism_menu_ff5_always_sword_dance(void) {
    prism_menu_ensure_settings_loaded();
    return g_ff5_always_sword_dance.load(std::memory_order_relaxed);
}

bool prism_menu_enemy_atb(void) {
    prism_menu_ensure_settings_loaded();
    return g_enemy_atb.load(std::memory_order_relaxed);
}

bool prism_menu_enemy_hp(void) {
    prism_menu_ensure_settings_loaded();
    return g_enemy_hp.load(std::memory_order_relaxed);
}

bool prism_menu_enemy_hp_text(void) {
    prism_menu_ensure_settings_loaded();
    return g_enemy_hp_text.load(std::memory_order_relaxed);
}

bool prism_menu_require_libra(void) {
    prism_menu_ensure_settings_loaded();
    return g_require_libra.load(std::memory_order_relaxed);
}

bool prism_menu_libra_bestiary(void) {
    prism_menu_ensure_settings_loaded();
    return g_libra_bestiary.load(std::memory_order_relaxed);
}

bool prism_menu_enemy_weak(void) {
    prism_menu_ensure_settings_loaded();
    return g_enemy_weak.load(std::memory_order_relaxed);
}

bool prism_menu_enemy_status(void) {
    prism_menu_ensure_settings_loaded();
    return g_enemy_status.load(std::memory_order_relaxed);
}

float prism_menu_enc_mult(void) {
    prism_menu_ensure_settings_loaded();
    return g_enc_mult.load(std::memory_order_relaxed);
}

int prism_menu_rare_enc_mode(void) {
    prism_menu_ensure_settings_loaded();
    return std::clamp(g_rare_enc_mode.load(std::memory_order_relaxed), 0, 2);
}

int prism_menu_battle_start_mode(void) {
    prism_menu_ensure_settings_loaded();
    return std::clamp(g_battle_start_mode.load(std::memory_order_relaxed), 0, 2);
}

bool prism_menu_always_run(void) {
    prism_menu_ensure_settings_loaded();
    return g_always_run.load(std::memory_order_relaxed);
}

bool prism_menu_ff6_keep_shadow(void) {
    prism_menu_ensure_settings_loaded();
    return g_ff6_keep_shadow.load(std::memory_order_relaxed);
}

bool prism_menu_enemy_loot(void) {
    prism_menu_ensure_settings_loaded();
    return g_enemy_loot.load(std::memory_order_relaxed);
}

bool prism_menu_enemy_blue(void) {
    prism_menu_ensure_settings_loaded();
    return g_enemy_blue.load(std::memory_order_relaxed);
}

bool prism_menu_enemy_rage(void) {
    prism_menu_ensure_settings_loaded();
    return g_enemy_rage.load(std::memory_order_relaxed);
}

bool prism_menu_ff6_veldt_skip_done(void) {
    prism_menu_ensure_settings_loaded();
    return g_ff6_veldt_skip_done.load(std::memory_order_relaxed);
}

bool prism_menu_ff6_veldt_learn_all(void) {
    prism_menu_ensure_settings_loaded();
    return g_ff6_veldt_learn_all.load(std::memory_order_relaxed);
}

bool prism_menu_ff6_veldt_instant_return(void) {
    prism_menu_ensure_settings_loaded();
    return g_ff6_veldt_instant_return.load(std::memory_order_relaxed);
}

bool prism_menu_ff6_rage_preview(void) {
    prism_menu_ensure_settings_loaded();
    return g_ff6_rage_preview.load(std::memory_order_relaxed);
}

bool prism_menu_ff6_instant_blitz(void) {
    prism_menu_ensure_settings_loaded();
    return g_ff6_instant_blitz.load(std::memory_order_relaxed);
}

bool prism_menu_ff6_runic_indicator(void) {
    prism_menu_ensure_settings_loaded();
    return g_ff6_runic_indicator.load(std::memory_order_relaxed);
}

bool prism_menu_ff6_instant_bushido(void) {
    prism_menu_ensure_settings_loaded();
    return g_ff6_instant_bushido.load(std::memory_order_relaxed);
}

bool prism_menu_ff6_unlimited_esper(void) {
    prism_menu_ensure_settings_loaded();
    return g_ff6_unlimited_esper.load(std::memory_order_relaxed);
}

bool prism_menu_ff6_no_joker_death(void) {
    prism_menu_ensure_settings_loaded();
    return g_ff6_no_joker_death.load(std::memory_order_relaxed);
}

bool prism_menu_ff6_esper_mastered_toast(void) {
    prism_menu_ensure_settings_loaded();
    return g_ff6_esper_mastered_toast.load(std::memory_order_relaxed);
}

int prism_menu_ff6_retro_esper_lv(void) {
    prism_menu_ensure_settings_loaded();
    return g_ff6_retro_esper_lv.load(std::memory_order_relaxed);
}

bool prism_menu_ff4_edward_no_auto_hide(void) {
    prism_menu_ensure_settings_loaded();
    return g_ff4_edward_no_auto_hide.load(std::memory_order_relaxed);
}

bool prism_menu_ff4_edward_sing_100(void) {
    prism_menu_ensure_settings_loaded();
    return g_ff4_edward_sing_100.load(std::memory_order_relaxed);
}

bool prism_menu_ff4_darkness_no_hp_cost(void) {
    prism_menu_ensure_settings_loaded();
    return g_ff4_darkness_no_hp_cost.load(std::memory_order_relaxed);
}

bool prism_menu_ff4_recall_no_fail(void) {
    prism_menu_ensure_settings_loaded();
    return g_ff4_recall_no_fail.load(std::memory_order_relaxed);
}

bool prism_menu_ff4_instant_cast(void) {
    prism_menu_ensure_settings_loaded();
    return g_ff4_instant_cast.load(std::memory_order_relaxed);
}

bool prism_menu_ff4_fast_jump(void) {
    prism_menu_ensure_settings_loaded();
    return g_ff4_fast_jump.load(std::memory_order_relaxed);
}

bool prism_menu_restore_spell_charges(void) {
    prism_menu_ensure_settings_loaded();
    return g_restore_spell_charges.load(std::memory_order_relaxed);
}

bool prism_menu_ff4_rosa_pray_100(void) {
    prism_menu_ensure_settings_loaded();
    return g_ff4_rosa_pray_100.load(std::memory_order_relaxed);
}

bool prism_menu_ff6_runic_ignore_allies(void) {
    prism_menu_ensure_settings_loaded();
    return g_ff6_runic_ignore_allies.load(std::memory_order_relaxed);
}

bool prism_menu_ff6_runic_keep_on_act(void) {
    prism_menu_ensure_settings_loaded();
    return g_ff6_runic_keep_on_act.load(std::memory_order_relaxed);
}

bool prism_menu_ff6_runic_any_weapon(void) {
    prism_menu_ensure_settings_loaded();
    return g_ff6_runic_any_weapon.load(std::memory_order_relaxed);
}

void prism_menu_set_ff6_runic_active(bool active) {
    g_ff6_runic_active.store(active, std::memory_order_relaxed);
    if (!active) {
        g_ff6_runic_norm_x.store(-1.0f, std::memory_order_relaxed);
        g_ff6_runic_norm_y.store(-1.0f, std::memory_order_relaxed);
    }
}

void prism_menu_set_ff6_runic_state(bool active, float norm_x, float norm_y) {
    g_ff6_runic_norm_x.store(norm_x, std::memory_order_relaxed);
    g_ff6_runic_norm_y.store(norm_y, std::memory_order_relaxed);
    g_ff6_runic_active.store(active, std::memory_order_relaxed);
}

int32_t prism_menu_get_selected_rage_mid(void) {
    return g_ff6_selected_rage_mid.load(std::memory_order_relaxed);
}

void prism_menu_set_selected_rage_mid(int32_t mid) {
    g_ff6_selected_rage_mid.store(mid, std::memory_order_relaxed);
}

bool prism_menu_treasure_overlay(void) {
    prism_menu_ensure_settings_loaded();
    return g_treasure_overlay.load(std::memory_order_relaxed);
}

bool prism_menu_bestiary_overlay(void) {
    prism_menu_ensure_settings_loaded();
    return g_bestiary_overlay.load(std::memory_order_relaxed);
}

bool prism_menu_extras_overlay(void) {
    prism_menu_ensure_settings_loaded();
    return g_extras_overlay.load(std::memory_order_relaxed);
}

bool prism_menu_debug_overlay(void) {
    prism_menu_ensure_settings_loaded();
    return g_debug_overlay.load(std::memory_order_relaxed);
}

bool prism_menu_drop_100(void) {
    prism_menu_ensure_settings_loaded();
    return g_drop_100.load(std::memory_order_relaxed);
}

int prism_menu_rare_drop_mode(void) {
    prism_menu_ensure_settings_loaded();
    return std::clamp(g_rare_drop_mode.load(std::memory_order_relaxed), 0, 2);
}

bool prism_menu_steal_100(void) {
    prism_menu_ensure_settings_loaded();
    return g_steal_100.load(std::memory_order_relaxed);
}

void prism_enemy_atb_set_snapshot(const PrismEnemyAtbEntry* entries, int count) {
    std::lock_guard lock(g_atb_mu);
    if (!entries || count <= 0) {
        g_atb_count = 0;
        return;
    }
    if (count > PRISM_MAX_ENEMY_ATB) count = PRISM_MAX_ENEMY_ATB;
    memcpy(g_atb_entries, entries, (size_t)count * sizeof(PrismEnemyAtbEntry));
    g_atb_count = count;
}

void prism_enemy_atb_clear(void) {
    std::lock_guard lock(g_atb_mu);
    g_atb_count = 0;
}

void prism_treasure_set_snapshot(const PrismTreasureSnapshot* snap) {
    std::lock_guard lock(g_treasure_mu);
    if (!snap) {
        g_treasure_snap = {};
        return;
    }
    g_treasure_snap = *snap;
}

void prism_treasure_clear(void) {
    std::lock_guard lock(g_treasure_mu);
    g_treasure_snap = {};
}

void prism_bestiary_set_snapshot(const PrismBestiarySnapshot* snap) {
    std::lock_guard lock(g_bestiary_mu);
    if (!snap) {
        g_bestiary_snap = {};
        return;
    }
    g_bestiary_snap = *snap;
}

void prism_bestiary_clear(void) {
    std::lock_guard lock(g_bestiary_mu);
    g_bestiary_snap = {};
}

void prism_rage_set_snapshot(const PrismRageSnapshot* snap) {
    std::lock_guard lock(g_rage_mu);
    if (!snap) {
        g_rage_snap = {};
        return;
    }
    g_rage_snap = *snap;
}

void prism_rage_clear(void) {
    std::lock_guard lock(g_rage_mu);
    g_rage_snap = {};
}

void prism_area_extras_set_snapshot(const PrismAreaExtrasSnapshot* snap) {
    std::lock_guard lock(g_area_extras_mu);
    if (!snap) {
        g_area_extras_snap = {};
        return;
    }
    g_area_extras_snap = *snap;
}

void prism_area_extras_clear(void) {
    std::lock_guard lock(g_area_extras_mu);
    g_area_extras_snap = {};
}

void prism_area_extras_set_preview(const PrismAreaExtrasSnapshot* snap) {
    std::lock_guard lock(g_area_extras_mu);
    if (!snap) {
        g_area_extras_preview_snap = {};
        return;
    }
    g_area_extras_preview_snap = *snap;
}

void prism_area_extras_clear_preview(void) {
    std::lock_guard lock(g_area_extras_mu);
    g_area_extras_preview_snap = {};
}

}  // extern "C"
