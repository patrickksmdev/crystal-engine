#pragma once

#include <cstdio>
#include <string>

#include "nnsdk/nvn/vk.h"
#include "ui_theme.h"

namespace ff_pr::ui {

// INI persistence callbacks invoked by menu.cpp under its settings mutex.
void load_setting(const std::string& key, const char* val);
void save_settings(FILE* f);

// Renders FF I-VI specific cards inside the F1 Mods and Cheats tabs.
void draw_mods_tab_cards(const prism_ui::UiFonts& fonts, float scale, void (*save_fn)());
void draw_cheats_tab_cards(const prism_ui::UiFonts& fonts, float scale, void (*save_fn)());

// Returns true when the active profile has battle hooks (ATB or turn-based).
bool has_battle_hooks();

// Returns true when in-game overlays have active data to draw this frame.
bool has_treasure_overlay(bool in_battle);
bool has_enemy_overlay();
bool has_debug_overlay();

// Renders in-game overlays (called inside an active ImGui frame when menu & swkbd are closed).
void draw_treasure_badge(VkExtent2D extent);
void draw_enemy_overlays(VkExtent2D extent);
void draw_debug_overlay(VkExtent2D extent, bool in_battle);

}  // namespace ff_pr::ui
