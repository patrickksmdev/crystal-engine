#pragma once

#include <cstdio>
#include <string>

#include "nnsdk/nvn/vk.h"
#include "ui_theme.h"

// Generic UI/settings/overlay callback table implemented by game plugins
// (e.g. runtime/src/plugins/ff_pr/) so generic host code (menu.cpp) stays
// decoupled from game-specific headers and symbols.
struct PrismPlugin {
    const char* name;

    // INI persistence callbacks invoked under menu.cpp's settings mutex.
    void (*load_setting)(const std::string& key, const char* val);
    void (*save_settings)(FILE* f);

    // Returns true when the active profile has battle hooks (ATB or turn-based).
    bool (*has_battle_hooks)();

    // Optional callback invoked when the host's in-battle watchdog expires.
    void (*on_battle_timeout)();

    // Renders plugin-specific cards inside the F1 Mods and Cheats tabs.
    void (*draw_mods_tab_cards)(const prism_ui::UiFonts& fonts, float scale, void (*save_fn)());
    void (*draw_cheats_tab_cards)(const prism_ui::UiFonts& fonts, float scale, void (*save_fn)());

    // Returns true when in-game overlays have active data to draw this frame.
    bool (*has_treasure_overlay)(bool in_battle, bool field_menu_active);
    bool (*has_enemy_overlay)();
    bool (*has_debug_overlay)();

    // Renders in-game overlays inside an active ImGui frame (menu & swkbd closed).
    void (*draw_treasure_badge)(VkExtent2D extent, bool field_menu_active);
    void (*draw_enemy_overlays)(VkExtent2D extent);
    void (*draw_debug_overlay)(VkExtent2D extent, bool in_battle);
};

inline const PrismPlugin*& prism_plugin_slot() {
    static const PrismPlugin* s_plugin = nullptr;
    return s_plugin;
}

inline void prism_plugin_register(const PrismPlugin* plugin) {
    prism_plugin_slot() = plugin;
}

inline const PrismPlugin* prism_plugin_active() {
    return prism_plugin_slot();
}
