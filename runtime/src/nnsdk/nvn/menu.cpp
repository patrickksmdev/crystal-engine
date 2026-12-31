#include "nnsdk/nvn/menu.h"
#include "nnsdk/nvn/postprocess.h"
#include "prism_plugin.h"

#include <SDL2/SDL.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "imgui.h"
#include "imgui_internal.h"
#include "imgui_impl_sdl2.h"
#include "imgui_impl_vulkan.h"
#include "game_profile.h"
#include "nnsdk/nvn/commands.h"
#include "nnsdk/nvn/flags.h"
#include "nnsdk/nvn/nvn.h"
#include "nnsdk/runtime.h"
#include "../../ui_theme.h"

extern "C" {
extern char** g_launch_argv;
extern const char* g_game_dir;
extern void prism_meta_session_flush(void);
SDL_Window* hle_vi_get_window(void);
void hle_vi_toggle_fullscreen(void);
void hle_vi_set_window_size(int width, int height);
const char* prism_fs_mods_dir(void);
int prism_fs_mod_count(void);
const char* prism_fs_mod_name(int index);
bool prism_fs_mod_enabled(int index);
void prism_fs_mod_set_enabled(int index, bool enabled);
uint64_t prism_fs_mod_hit_count(int index);
int prism_fs_mod_conflicts(int index);
bool prism_fs_mod_move(int index, int delta);
void prism_fs_reload_mods(void);
bool prism_present_overlay_frame(void);
const char* prism_input_action_name(int idx);
int prism_input_get_key(int idx);
void prism_input_set_key(int idx, int scancode);
int prism_input_get_pad(int idx);
void prism_input_set_pad(int idx, int pad_code);
void prism_input_reset_defaults(void);
const char* prism_input_key_name(int scancode);
const char* prism_input_pad_name(int pad_code);
int prism_input_poll_capture(bool want_pad, int* out_code);
}

namespace {

std::atomic<bool> g_open{false};
std::atomic<bool> g_focus_content_pending{false};
bool g_focus_footer_pending = false;
bool g_restore_content_nav_pending = false;
ImGuiID g_prev_content_nav_id = 0;
ImGuiID g_last_content_nav_id = 0;
ImGuiWindow* g_last_content_nav_win = nullptr;
int g_down_wait = 0;
int g_remap_idx = -1;       // -1 = idle, 0..15 = waiting for input
bool g_remap_pad = false;   // false = keyboard, true = controller
bool g_remap_armed = false; // wait until held button is released before capturing
std::atomic<bool> g_settings_loaded{false};
std::atomic<float> g_volume{1.0f};
std::atomic<bool> g_mute{false};
std::atomic<int> g_op_mode{1};  // 1 = Docked, 0 = Handheld
std::atomic<bool> g_fullscreen{true};
std::atomic<int> g_win_width{1280};
std::atomic<int> g_win_height{720};
std::atomic<int> g_render_scale{0};  // reserved
std::atomic<float> g_fsr_sharpness{0.25f};  // RCAS attenuation in stops (0.0 = sharpest, 1.0 = softest)
std::atomic<int> g_turbo_speed{2};          // configured map/general turbo multiplier (2..4)
std::atomic<int> g_turbo_battle_speed{2};   // configured battle turbo multiplier (2..4)
std::atomic<int> g_turbo_pad_bind{1};       // 0=Off, 1=Back+R, 2=Back+L, 3=L3, 4=R3
std::atomic<int> g_auto_turbo_pad_bind{0};  // 0=Off, 1=Back+R, 2=Back+L, 3=L3, 4=R3
std::atomic<int> g_menu_pad_bind{1};        // 0=Off, 1=Back+Start, 2=Guide, 3=L3+R3
std::atomic<int> g_screenshot_pad_bind{0};  // 0=Off, 1=Back+Y, 2=Back+X, 3=Back+B, 4=R3
std::atomic<int> g_button_glyphs{0};        // 0=Auto, 1=Nintendo, 2=Xbox, 3=PlayStation
std::atomic<bool> g_map_turbo_on{false};    // active outside battle
std::atomic<bool> g_battle_turbo_on{false}; // active inside battle
std::atomic<bool> g_turbo_held{false};      // held with F3
std::atomic<bool> g_auto_turbo_battle{false};    // FF1-FF6: auto-enable turbo during battle
std::atomic<bool> g_pause_turbo_in_menus{false}; // FF1-FF6: drop turbo to 1x while map/battle selection menus are open
std::atomic<int64_t> g_last_map_menu_ms{0};      // heartbeat from MenuManager::UpdateController when IsOpne=true
std::atomic<int64_t> g_last_shop_menu_ms{0};     // heartbeat from Shop/Title/SaveWindow::UpdateController
std::atomic<bool> g_load_game_open{false};       // LoadGameWindowController::SetActive(bool)
std::atomic<int64_t> g_last_battle_menu_ms{0};   // heartbeat from BattleCommand/TargetSelectController::UpdateController
std::atomic<int64_t> g_last_battle_pause_ms{0};  // heartbeat from BattlePauseController::UpdateSelect (isActivePauseMenu)
std::atomic<bool> g_battle_ability_open{false};  // BattleQuantityAbilityInfomationController SetDescriptionText..Close
std::atomic<bool> g_turbo_force_paused{false};   // plugin-driven hard pause (e.g. FF5 intro cutscene sync workaround)
std::mutex g_toast_mu;
std::string g_toast_text;
ImVec4 g_toast_color(0.95f, 0.76f, 0.34f, 1.0f);
uint64_t g_toast_until_ms = 0;

void show_toast(const char* text, ImVec4 col, uint64_t duration_ms = 1800) {
    std::lock_guard lock(g_toast_mu);
    g_toast_text = text ? text : "";
    g_toast_color = col;
    g_toast_until_ms = SDL_GetTicks64() + duration_ms;
}

bool has_active_toast() {
    std::lock_guard lock(g_toast_mu);
    return !g_toast_text.empty() && SDL_GetTicks64() < g_toast_until_ms;
}
std::atomic<int> g_post_shader{0};              // 0=Off, 1=Sharp Bilinear, 2=CRT Scanlines, 3=Warm LCD
std::atomic<float> g_post_shader_intensity{0.65f};
std::atomic<float> g_post_saturation{1.0f};
std::atomic<float> g_post_contrast{1.0f};
std::atomic<float> g_post_gamma{1.0f};
std::atomic<bool> g_skip_logos{false};           // FF1-FF6: skip Square Enix / copyright splash logos
std::atomic<bool> g_in_battle{false};            // set by game-thread BattleProgressATB hooks
std::atomic<int64_t> g_last_battle_tick_ms{0};   // steady_clock ms of last battle update tick
std::mutex g_vclock_mu;
uint64_t g_vclock_last_real = 0;
uint64_t g_vclock_virt = 0;

std::mutex g_swkbd_mu;
std::condition_variable g_swkbd_cv;
std::atomic<bool> g_swkbd_open{false};
std::atomic<int> g_swkbd_frames{0};
bool g_swkbd_done = false;
bool g_swkbd_accepted = false;
bool g_swkbd_shift = false;
bool g_swkbd_focus_input = false;
char g_swkbd_buf[256] = {0};

struct ResolutionPreset {
    const char* label;
    int width;
    int height;
};
constexpr ResolutionPreset kResolutionPresets[] = {
    {"1280 x 720 (HD)", 1280, 720},
    {"1920 x 1080 (Full HD)", 1920, 1080},
    {"2560 x 1440 (2K QHD)", 2560, 1440},
    {"3840 x 2160 (4K UHD)", 3840, 2160},
};
constexpr int kNumResolutionPresets = static_cast<int>(sizeof(kResolutionPresets) / sizeof(kResolutionPresets[0]));

std::mutex g_settings_mu;
std::mutex g_event_mu;
std::vector<SDL_Event> g_pending_events;

std::mutex g_vk_mu;
bool g_imgui_init = false;
VkFormat g_rp_format = VK_FORMAT_UNDEFINED;
VkRenderPass g_render_pass = VK_NULL_HANDLE;
VkExtent2D g_fb_extent{};
uint32_t g_swapchain_image_count = 0;
float g_last_scale = 0.0f;

struct ImageTarget {
    VkImageView view = VK_NULL_HANDLE;
    VkFramebuffer fb = VK_NULL_HANDLE;
};
std::unordered_map<uint64_t, ImageTarget> g_targets;

std::string data_dir() {
    const char* d = getenv("PRISM_DATA");
    if (!d || !d[0]) d = getenv("NIER_DATA");
    return (d && d[0]) ? std::string(d) : std::string(".");
}

std::string ini_path() {
    return data_dir() + "/prism_settings.ini";
}

std::string game_ini_path() {
    if (g_game_profile && g_game_profile->id && g_game_profile->id[0]) {
        return data_dir() + "/prism_settings_" + std::string(g_game_profile->id) + ".ini";
    }
    return ini_path();
}

bool flag_exists(const char* name) {
    std::string p = data_dir() + "/" + name;
    return access(p.c_str(), F_OK) == 0;
}

void set_flag_file(const char* name, bool present) {
    std::string p = data_dir() + "/" + name;
    if (present) {
        FILE* f = fopen(p.c_str(), "wb");
        if (f) fclose(f);
    } else {
        unlink(p.c_str());
    }
}

void load_settings_once() {
    if (g_settings_loaded.load(std::memory_order_acquire)) return;
    std::lock_guard lock(g_settings_mu);
    if (g_settings_loaded.load(std::memory_order_relaxed)) return;

    auto parse_ini = [](const std::string& path, bool load_global, bool load_mods) {
        FILE* f = fopen(path.c_str(), "rb");
        if (!f) return false;
        char line[256];
        bool saw_turbo_battle = false;
        while (fgets(line, sizeof(line), f)) {
            char* eq = strchr(line, '=');
            if (!eq) continue;
            *eq = '\0';
            std::string key(line);
            const char* val = eq + 1;
            if (load_global) {
                if (key == "volume") {
                    float v = strtof(val, nullptr);
                    g_volume.store(std::clamp(v, 0.0f, 1.0f), std::memory_order_relaxed);
                } else if (key == "mute") {
                    g_mute.store(atoi(val) != 0, std::memory_order_relaxed);
                } else if (key == "operation_mode") {
                    g_op_mode.store(atoi(val) ? 1 : 0, std::memory_order_relaxed);
                } else if (key == "fullscreen") {
                    g_fullscreen.store(atoi(val) != 0, std::memory_order_relaxed);
                } else if (key == "window_width") {
                    int w = atoi(val);
                    if (w >= 320 && w <= 7680) g_win_width.store(w, std::memory_order_relaxed);
                } else if (key == "window_height") {
                    int h = atoi(val);
                    if (h >= 240 && h <= 4320) g_win_height.store(h, std::memory_order_relaxed);
                } else if (key == "render_scale") {
                    int s = atoi(val);
                    if (s == 0 || (s >= 50 && s <= 250)) g_render_scale.store(s, std::memory_order_relaxed);
                } else if (key == "fsr_sharpness") {
                    float sh = strtof(val, nullptr);
                    g_fsr_sharpness.store(std::clamp(sh, 0.0f, 1.0f), std::memory_order_relaxed);
                } else if (key == "turbo_speed") {
                    int ts = std::clamp(atoi(val), 2, 4);
                    g_turbo_speed.store(ts, std::memory_order_relaxed);
                    if (!saw_turbo_battle) {
                        g_turbo_battle_speed.store(ts, std::memory_order_relaxed);
                    }
                } else if (key == "turbo_battle_speed") {
                    int tbs = std::clamp(atoi(val), 2, 4);
                    g_turbo_battle_speed.store(tbs, std::memory_order_relaxed);
                    saw_turbo_battle = true;
                } else if (key == "turbo_pad_bind") {
                    int tb = atoi(val);
                    g_turbo_pad_bind.store(std::clamp(tb, 0, 4), std::memory_order_relaxed);
                } else if (key == "auto_turbo_pad_bind") {
                    int ab = atoi(val);
                    g_auto_turbo_pad_bind.store(std::clamp(ab, 0, 4), std::memory_order_relaxed);
                } else if (key == "menu_pad_bind") {
                    int mb = atoi(val);
                    g_menu_pad_bind.store(std::clamp(mb, 0, 3), std::memory_order_relaxed);
                } else if (key == "screenshot_pad_bind") {
                    int sb = atoi(val);
                    g_screenshot_pad_bind.store(std::clamp(sb, 0, 4), std::memory_order_relaxed);
                } else if (key == "button_glyphs") {
                    int bg = atoi(val);
                    g_button_glyphs.store(std::clamp(bg, 0, 3), std::memory_order_relaxed);
                } else if (key == "skip_logos") {
                    g_skip_logos.store(atoi(val) != 0, std::memory_order_relaxed);
                } else if (key.rfind("key_bind_", 0) == 0) {
                    int idx = atoi(key.c_str() + 9);
                    if (idx >= 0 && idx < 16) prism_input_set_key(idx, atoi(val));
                } else if (key.rfind("pad_bind_", 0) == 0) {
                    int idx = atoi(key.c_str() + 9);
                    if (idx >= 0 && idx < 16) prism_input_set_pad(idx, atoi(val));
                }
            }
            // Post-process shader & color tuning are per-game (loaded from global as fallback
            // on first read, then saved only to prism_settings_<game_id>.ini).
            if (key == "post_shader") {
                int m = std::clamp(atoi(val), 0, 3);
                g_post_shader.store(m, std::memory_order_relaxed);
                nvn::postprocess::set_mode(m);
            } else if (key == "post_shader_intensity") {
                float it = std::clamp((float)strtof(val, nullptr), 0.0f, 1.0f);
                g_post_shader_intensity.store(it, std::memory_order_relaxed);
                nvn::postprocess::set_intensity(it);
            } else if (key == "post_saturation") {
                float v = std::clamp((float)strtof(val, nullptr), 0.0f, 2.0f);
                g_post_saturation.store(v, std::memory_order_relaxed);
                nvn::postprocess::set_saturation(v);
            } else if (key == "post_contrast") {
                float v = std::clamp((float)strtof(val, nullptr), 0.5f, 1.5f);
                g_post_contrast.store(v, std::memory_order_relaxed);
                nvn::postprocess::set_contrast(v);
            } else if (key == "post_gamma") {
                float v = std::clamp((float)strtof(val, nullptr), 0.5f, 2.0f);
                g_post_gamma.store(v, std::memory_order_relaxed);
                nvn::postprocess::set_gamma(v);
            }
            if (load_mods) {
                if (key == "auto_turbo_battle") {
                    g_auto_turbo_battle.store(atoi(val) != 0, std::memory_order_relaxed);
                } else if (key == "pause_turbo_in_menus") {
                    g_pause_turbo_in_menus.store(atoi(val) != 0, std::memory_order_relaxed);
                } else if (key == "turbo_map_on") {
                    g_map_turbo_on.store(atoi(val) != 0, std::memory_order_relaxed);
                } else if (const PrismPlugin* plugin = prism_plugin_active(); plugin && plugin->load_setting) {
                    plugin->load_setting(key, val);
                }
            }
        }
        fclose(f);
        return true;
    };

    const std::string global_p = ini_path();
    const std::string game_p = game_ini_path();
    const bool has_per_game = (game_p != global_p) && (access(game_p.c_str(), F_OK) == 0);
    // Load global video/audio/turbo. If this game doesn't have its own ini yet, migrate mods from global ini once.
    parse_ini(global_p, true, !has_per_game);
    if (has_per_game) {
        parse_ini(game_p, false, true);
    }
    g_settings_loaded.store(true, std::memory_order_release);
}

void save_settings() {
    std::lock_guard lock(g_settings_mu);
    std::string dir = data_dir();
    mkdir(dir.c_str(), 0755);
    const std::string global_p = ini_path();
    const std::string game_p = game_ini_path();
    if (FILE* f = fopen(global_p.c_str(), "wb")) {
        fprintf(f, "volume=%.3f\n", g_volume.load(std::memory_order_relaxed));
        fprintf(f, "mute=%d\n", g_mute.load(std::memory_order_relaxed) ? 1 : 0);
        fprintf(f, "operation_mode=%d\n", g_op_mode.load(std::memory_order_relaxed) ? 1 : 0);
        fprintf(f, "fullscreen=%d\n", g_fullscreen.load(std::memory_order_relaxed) ? 1 : 0);
        fprintf(f, "window_width=%d\n", g_win_width.load(std::memory_order_relaxed));
        fprintf(f, "window_height=%d\n", g_win_height.load(std::memory_order_relaxed));
        fprintf(f, "fsr_sharpness=%.2f\n", g_fsr_sharpness.load(std::memory_order_relaxed));
        fprintf(f, "turbo_speed=%d\n", g_turbo_speed.load(std::memory_order_relaxed));
        fprintf(f, "turbo_battle_speed=%d\n", g_turbo_battle_speed.load(std::memory_order_relaxed));
        fprintf(f, "turbo_pad_bind=%d\n", g_turbo_pad_bind.load(std::memory_order_relaxed));
        fprintf(f, "auto_turbo_pad_bind=%d\n", g_auto_turbo_pad_bind.load(std::memory_order_relaxed));
        fprintf(f, "menu_pad_bind=%d\n", g_menu_pad_bind.load(std::memory_order_relaxed));
        fprintf(f, "screenshot_pad_bind=%d\n", g_screenshot_pad_bind.load(std::memory_order_relaxed));
        fprintf(f, "button_glyphs=%d\n", g_button_glyphs.load(std::memory_order_relaxed));
        fprintf(f, "skip_logos=%d\n", g_skip_logos.load(std::memory_order_relaxed) ? 1 : 0);
        for (int i = 0; i < 16; ++i) {
            fprintf(f, "key_bind_%d=%d\n", i, prism_input_get_key(i));
            fprintf(f, "pad_bind_%d=%d\n", i, prism_input_get_pad(i));
        }
        fclose(f);
    }
    if (FILE* f = fopen(game_p.c_str(), "wb")) {
        if (const PrismPlugin* plugin = prism_plugin_active(); plugin && plugin->save_settings) {
            plugin->save_settings(f);
        }
        fprintf(f, "auto_turbo_battle=%d\n", g_auto_turbo_battle.load(std::memory_order_relaxed) ? 1 : 0);
        fprintf(f, "pause_turbo_in_menus=%d\n", g_pause_turbo_in_menus.load(std::memory_order_relaxed) ? 1 : 0);
        fprintf(f, "turbo_map_on=%d\n", g_map_turbo_on.load(std::memory_order_relaxed) ? 1 : 0);
        fprintf(f, "post_shader=%d\n", g_post_shader.load(std::memory_order_relaxed));
        fprintf(f, "post_shader_intensity=%.2f\n", g_post_shader_intensity.load(std::memory_order_relaxed));
        fprintf(f, "post_saturation=%.3f\n", g_post_saturation.load(std::memory_order_relaxed));
        fprintf(f, "post_contrast=%.3f\n", g_post_contrast.load(std::memory_order_relaxed));
        fprintf(f, "post_gamma=%.3f\n", g_post_gamma.load(std::memory_order_relaxed));
        fclose(f);
    }
}

int g_active_tab = 0;  // 0=Video, 1=Audio, 2=Input, 3=Mods, 4=Cheats
int g_preview_hold_frames = 0;  // temporarily fade F1 menu while adjusting visual sliders
prism_ui::UiFonts g_fonts{};

void apply_style(float scale) {
    ImGuiStyle& s = ImGui::GetStyle();
    s = ImGuiStyle();
    ImGui::StyleColorsDark(&s);
    s.WindowRounding = 14.0f;
    s.ChildRounding = 10.0f;
    s.FrameRounding = 8.0f;
    s.GrabRounding = 6.0f;
    s.PopupRounding = 8.0f;
    s.TabRounding = 7.0f;
    s.ScrollbarRounding = 8.0f;
    s.WindowBorderSize = 1.0f;
    s.ChildBorderSize = 1.0f;
    s.FrameBorderSize = 0.0f;
    s.WindowPadding = ImVec2(0.0f, 0.0f);
    s.FramePadding = ImVec2(12.0f, 7.0f);
    s.ItemSpacing = ImVec2(10.0f, 8.0f);
    s.ScrollbarSize = 10.0f;

    ImVec4* c = s.Colors;
    c[ImGuiCol_WindowBg] = ImVec4(0.065f, 0.078f, 0.112f, 0.985f);
    c[ImGuiCol_ChildBg] = ImVec4(0.088f, 0.105f, 0.148f, 0.96f);
    c[ImGuiCol_PopupBg] = ImVec4(0.08f, 0.09f, 0.13f, 0.99f);
    c[ImGuiCol_Border] = ImVec4(0.32f, 0.38f, 0.52f, 0.28f);
    c[ImGuiCol_Text] = prism_ui::kText;
    c[ImGuiCol_TextDisabled] = prism_ui::kTextMuted;
    c[ImGuiCol_FrameBg] = ImVec4(0.13f, 0.16f, 0.22f, 1.00f);
    c[ImGuiCol_FrameBgHovered] = ImVec4(0.19f, 0.24f, 0.33f, 1.00f);
    c[ImGuiCol_FrameBgActive] = ImVec4(0.24f, 0.30f, 0.42f, 1.00f);
    c[ImGuiCol_Button] = ImVec4(0.14f, 0.18f, 0.25f, 0.95f);
    c[ImGuiCol_ButtonHovered] = ImVec4(0.22f, 0.28f, 0.40f, 1.00f);
    c[ImGuiCol_ButtonActive] = ImVec4(0.28f, 0.36f, 0.52f, 1.00f);
    c[ImGuiCol_Header] = ImVec4(0.18f, 0.23f, 0.33f, 1.00f);
    c[ImGuiCol_HeaderHovered] = ImVec4(0.24f, 0.30f, 0.42f, 1.00f);
    c[ImGuiCol_HeaderActive] = ImVec4(0.29f, 0.36f, 0.50f, 1.00f);
    c[ImGuiCol_CheckMark] = prism_ui::kAccent;
    c[ImGuiCol_SliderGrab] = prism_ui::kAccentDim;
    c[ImGuiCol_SliderGrabActive] = prism_ui::kAccent;
    c[ImGuiCol_PlotHistogram] = prism_ui::kAccent;
    c[ImGuiCol_Separator] = ImVec4(0.32f, 0.38f, 0.52f, 0.24f);
    c[ImGuiCol_TitleBg] = ImVec4(0.06f, 0.07f, 0.10f, 1.00f);
    c[ImGuiCol_TitleBgActive] = ImVec4(0.06f, 0.07f, 0.10f, 1.00f);
    c[ImGuiCol_ScrollbarBg] = ImVec4(0.05f, 0.06f, 0.09f, 0.40f);
    c[ImGuiCol_ScrollbarGrab] = ImVec4(0.34f, 0.39f, 0.49f, 0.72f);
    c[ImGuiCol_ScrollbarGrabHovered] = prism_ui::kAccentDim;
    c[ImGuiCol_ScrollbarGrabActive] = prism_ui::kAccent;
    c[ImGuiCol_NavCursor] = ImVec4(0.41f, 0.75f, 1.00f, 0.95f);

    s.ScaleAllSizes(scale);
    ImGui::GetIO().FontGlobalScale = g_fonts.font_scale(scale);
}

void draw_section_label(const char* title, float scale, bool restart_all = false) {
    prism_ui::push_bold(g_fonts);
    ImGui::SetWindowFontScale(0.86f);
    ImGui::TextColored(prism_ui::kAccent, "%s", title);
    ImGui::SetWindowFontScale(1.0f);
    prism_ui::pop_bold(g_fonts);
    if (restart_all) {
        ImGui::SameLine(0.0f, 8.0f * scale);
        prism_ui::draw_badge("Restart", IM_COL32(238, 175, 62, 42), IM_COL32(246, 198, 102, 240), scale, 0.76f);
    }
    ImGui::Spacing();
    prism_ui::draw_row_divider(0.24f);
    ImGui::Dummy(ImVec2(0, 6.0f * scale));
}

void draw_desc(const char* text) {
    ImGui::SetWindowFontScale(0.90f);
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextColored(prism_ui::kTextMuted, "%s", text);
    ImGui::PopTextWrapPos();
    ImGui::SetWindowFontScale(1.0f);
    ImGui::Spacing();
}

void draw_slider_float_row(const char* id, const char* title, const char* desc, float* val, float min_v, float max_v,
                           const char* fmt, bool needs_restart, float scale, bool* changed_out,
                           bool divider_after = true) {
    const float start_x = ImGui::GetCursorPosX();
    const float avail = std::max(240.0f * scale, ImGui::GetContentRegionAvail().x);
    const float ctrl_w = std::min(210.0f * scale, avail * 0.44f);
    const float left_w = std::max(120.0f * scale, avail - ctrl_w - 16.0f * scale);
    float row_y = ImGui::GetCursorPosY();
    prism_ui::draw_setting_label_col(title, desc, needs_restart, g_fonts, left_w, scale);
    float end_y = ImGui::GetCursorPosY();

    ImGui::SetCursorPos(ImVec2(start_x + avail - ctrl_w,
                               row_y + std::max(0.0f, ((end_y - row_y) - 32.0f * scale) * 0.5f)));
    ImGui::SetNextItemWidth(ctrl_w);
    if (ImGui::SliderFloat(id, val, min_v, max_v, fmt)) {
        *changed_out = true;
    }
    // Allow direct D-Pad Left/Right adjustment when focused so gamepad users don't get stuck in slider edit mode.
    if (ImGui::IsItemFocused() && !ImGui::IsItemActive()) {
        const float step = (max_v - min_v) * 0.05f;
        if (ImGui::IsKeyPressed(ImGuiKey_GamepadDpadLeft, true) ||
            ImGui::IsKeyPressed(ImGuiKey_GamepadLStickLeft, true)) {
            *val = std::clamp(*val - step, min_v, max_v);
            *changed_out = true;
        } else if (ImGui::IsKeyPressed(ImGuiKey_GamepadDpadRight, true) ||
                   ImGui::IsKeyPressed(ImGuiKey_GamepadLStickRight, true)) {
            *val = std::clamp(*val + step, min_v, max_v);
            *changed_out = true;
        }
    }

    ImGui::SetCursorPos(ImVec2(start_x, std::max(end_y, row_y + 36.0f * scale) + 6.0f * scale));
    if (divider_after) {
        prism_ui::draw_row_divider();
        ImGui::Dummy(ImVec2(0, 6.0f * scale));
    }
}

bool draw_combo_row(const char* id, const char* title, const char* desc, int* cur_idx,
                    const char* const* items, int count, bool needs_restart, float scale,
                    bool divider_after = true) {
    const float start_x = ImGui::GetCursorPosX();
    const float avail = std::max(240.0f * scale, ImGui::GetContentRegionAvail().x);
    const float ctrl_w = std::min(230.0f * scale, avail * 0.46f);
    const float left_w = std::max(120.0f * scale, avail - ctrl_w - 16.0f * scale);
    float row_y = ImGui::GetCursorPosY();
    prism_ui::draw_setting_label_col(title, desc, needs_restart, g_fonts, left_w, scale);
    float end_y = ImGui::GetCursorPosY();

    ImGui::SetCursorPos(ImVec2(start_x + avail - ctrl_w,
                               row_y + std::max(0.0f, ((end_y - row_y) - 32.0f * scale) * 0.5f)));
    ImGui::SetNextItemWidth(ctrl_w);
    bool changed = ImGui::Combo(id, cur_idx, items, count);

    ImGui::SetCursorPos(ImVec2(start_x, std::max(end_y, row_y + 36.0f * scale) + 6.0f * scale));
    if (divider_after) {
        prism_ui::draw_row_divider();
        ImGui::Dummy(ImVec2(0, 6.0f * scale));
    }
    return changed;
}

bool draw_nav_button(const char* label, bool selected, float width, float height) {
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (selected) {
        dl->AddRectFilled(p, ImVec2(p.x + width, p.y + height), IM_COL32(42, 49, 68, 220), 8.0f);
        dl->AddRectFilled(ImVec2(p.x, p.y + 8.0f), ImVec2(p.x + 4.0f, p.y + height - 8.0f),
                          IM_COL32(242, 194, 87, 255), 2.0f);
    }
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.20f, 0.25f, 0.35f, 0.55f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.26f, 0.32f, 0.45f, 0.75f));
    ImGui::PushStyleColor(ImGuiCol_Text,
                          selected ? ImVec4(0.95f, 0.76f, 0.34f, 1.00f) : ImVec4(0.86f, 0.87f, 0.90f, 1.00f));
    ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.14f, 0.5f));
    bool clicked = ImGui::Button(label, ImVec2(width, height));
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(4);
    return clicked;
}

void destroy_targets_locked(VkDevice device) {
    for (auto& [k, t] : g_targets) {
        if (t.fb) vkDestroyFramebuffer(device, t.fb, nullptr);
        if (t.view) vkDestroyImageView(device, t.view, nullptr);
    }
    g_targets.clear();
}

bool create_render_pass_locked(VkDevice device, VkFormat format) {
    if (g_render_pass && g_rp_format == format) return true;
    destroy_targets_locked(device);
    if (g_render_pass) {
        vkDestroyRenderPass(device, g_render_pass, nullptr);
        g_render_pass = VK_NULL_HANDLE;
    }

    VkAttachmentDescription att{};
    att.format = format;
    att.samples = VK_SAMPLE_COUNT_1_BIT;
    att.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    att.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    att.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    att.initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    att.finalLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;

    VkAttachmentReference color_ref{};
    color_ref.attachment = 0;
    color_ref.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &color_ref;

    VkSubpassDependency dep{};
    dep.srcSubpass = VK_SUBPASS_EXTERNAL;
    dep.dstSubpass = 0;
    dep.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dep.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dep.srcAccessMask = 0;
    dep.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;

    VkRenderPassCreateInfo rpci{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    rpci.attachmentCount = 1;
    rpci.pAttachments = &att;
    rpci.subpassCount = 1;
    rpci.pSubpasses = &subpass;
    rpci.dependencyCount = 1;
    rpci.pDependencies = &dep;

    if (vkCreateRenderPass(device, &rpci, nullptr, &g_render_pass) != VK_SUCCESS) {
        NVN_LOG("[menu] vkCreateRenderPass failed\n");
        return false;
    }
    g_rp_format = format;
    return true;
}

bool ensure_imgui_locked(nvn::VkContext* c, SDL_Window* win, VkFormat format, uint32_t img_count) {
    if (!create_render_pass_locked(c->device, format)) return false;

    if (g_imgui_init) {
        if (img_count > g_swapchain_image_count && img_count >= 2) {
            ImGui_ImplVulkan_SetMinImageCount(img_count);
            g_swapchain_image_count = img_count;
        }
        return true;
    }

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;  // keep ImGui layout stateless
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;
    g_fonts = prism_ui::load_ui_fonts();

    if (!ImGui_ImplSDL2_InitForVulkan(win)) {
        NVN_LOG("[menu] ImGui_ImplSDL2_InitForVulkan failed\n");
        ImGui::DestroyContext();
        return false;
    }

    ImGui_ImplVulkan_InitInfo init{};
    init.ApiVersion = VK_API_VERSION_1_1;
    init.Instance = c->instance;
    init.PhysicalDevice = c->gpu;
    init.Device = c->device;
    init.QueueFamily = c->queue_family;
    init.Queue = c->queue;
    init.RenderPass = g_render_pass;
    init.MinImageCount = std::max(img_count, 2u);
    init.ImageCount = std::max(img_count, 2u);
    init.MSAASamples = VK_SAMPLE_COUNT_1_BIT;
    init.DescriptorPoolSize = 8;

    {
        std::lock_guard queue_lock(nvn::vk_queue_mutex());
        if (!ImGui_ImplVulkan_Init(&init)) {
            NVN_LOG("[menu] ImGui_ImplVulkan_Init failed\n");
            ImGui_ImplSDL2_Shutdown();
            ImGui::DestroyContext();
            return false;
        }
    }

    g_swapchain_image_count = init.ImageCount;
    g_imgui_init = true;
    g_last_scale = 0.0f;
    NVN_LOG("[menu] ImGui overlay initialized\n");
    return true;
}

ImageTarget* get_target_locked(VkDevice device, VkImage image, VkExtent2D extent, VkFormat format) {
    if (g_fb_extent.width != extent.width || g_fb_extent.height != extent.height) {
        destroy_targets_locked(device);
        g_fb_extent = extent;
    }
    uint64_t key = reinterpret_cast<uint64_t>(image);
    auto it = g_targets.find(key);
    if (it != g_targets.end()) return &it->second;

    ImageTarget t{};
    VkImageViewCreateInfo vci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vci.image = image;
    vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vci.format = format;
    vci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    if (vkCreateImageView(device, &vci, nullptr, &t.view) != VK_SUCCESS) return nullptr;

    VkFramebufferCreateInfo fci{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    fci.renderPass = g_render_pass;
    fci.attachmentCount = 1;
    fci.pAttachments = &t.view;
    fci.width = extent.width;
    fci.height = extent.height;
    fci.layers = 1;
    if (vkCreateFramebuffer(device, &fci, nullptr, &t.fb) != VK_SUCCESS) {
        vkDestroyImageView(device, t.view, nullptr);
        return nullptr;
    }

    auto [ins, _] = g_targets.emplace(key, t);
    return &ins->second;
}

void image_barrier(VkCommandBuffer cmd, VkImage image, VkImageLayout old_layout, VkImageLayout new_layout,
                   VkAccessFlags src_access, VkAccessFlags dst_access, VkPipelineStageFlags src_stage,
                   VkPipelineStageFlags dst_stage) {
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.srcAccessMask = src_access;
    b.dstAccessMask = dst_access;
    b.oldLayout = old_layout;
    b.newLayout = new_layout;
    b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image;
    b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdPipelineBarrier(cmd, src_stage, dst_stage, 0, 0, nullptr, 0, nullptr, 1, &b);
}

void draw_menu_ui(SDL_Window* win, VkExtent2D extent) {
    const bool previewing = (g_preview_hold_frames > 0);
    if (g_preview_hold_frames > 0) g_preview_hold_frames--;

    // Fade scrim and menu while dragging visual sliders so shader/color changes are easy to judge.
    ImGui::GetBackgroundDrawList()->AddRectFilled(
        ImVec2(0, 0), ImVec2((float)extent.width, (float)extent.height),
        IM_COL32(5, 7, 11, previewing ? 20 : 212));

    const float scale = std::clamp(extent.height / 720.0f, 1.0f, 2.0f);
    const float margin = 28.0f * scale;
    const float max_w = std::max(320.0f, static_cast<float>(extent.width) - margin * 2.0f);
    const float max_h = std::max(240.0f, static_cast<float>(extent.height) - margin * 2.0f);
    const float w = std::min(max_w, std::clamp(extent.width * 0.72f, 680.0f * scale, 960.0f * scale));
    const float h = std::min(max_h, std::clamp(extent.height * 0.78f, 460.0f * scale, 650.0f * scale));
    const ImVec2 win_pos((extent.width - w) * 0.5f, (extent.height - h) * 0.5f);
    ImGui::SetNextWindowPos(win_pos, ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(w, h), ImGuiCond_Always);

    if (previewing) ImGui::PushStyleVar(ImGuiStyleVar_Alpha, 0.28f);
    bool open = g_open.load(std::memory_order_relaxed);
    if (!ImGui::Begin("##prism_recomp_overlay", &open,
                      ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize |
                          ImGuiWindowFlags_NoMove)) {
        ImGui::End();
        if (previewing) ImGui::PopStyleVar();
        if (!open) prism_menu_close();
        return;
    }

    const float sidebar_w = 198.0f * scale;
    const float footer_h = 52.0f * scale;
    const float body_h = h - footer_h;

    const char* tabs[] = {"Video", "Audio", "Input", "Mods", "Cheats"};
    constexpr int kNumTabs = 5;

    // Left navigation rail
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.048f, 0.058f, 0.088f, 0.99f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16.0f * scale, 20.0f * scale));
    ImGui::BeginChild("##sidebar", ImVec2(sidebar_w, body_h), ImGuiChildFlags_AlwaysUseWindowPadding,
                      ImGuiWindowFlags_NoNav);
    prism_ui::push_bold(g_fonts);
    ImGui::SetWindowFontScale(1.04f);
    ImGui::TextColored(prism_ui::kAccent, "PRISM RECOMP");
    ImGui::SetWindowFontScale(1.0f);
    prism_ui::pop_bold(g_fonts);
    ImGui::SetWindowFontScale(0.86f);
    ImGui::TextColored(prism_ui::kTextDim, "%s",
                       (g_game_profile && g_game_profile->name) ? g_game_profile->name : "Pixel Remaster");
    ImGui::TextColored(prism_ui::kTextDim, "Settings • %s", PRISM_RECOMP_VERSION);
    ImGui::SetWindowFontScale(1.0f);
    ImGui::Spacing();
    prism_ui::draw_row_divider(0.24f);
    ImGui::Dummy(ImVec2(0, 6.0f * scale));

    if (g_remap_idx >= 0) {
        int code = 0;
        int rc = prism_input_poll_capture(g_remap_pad, &code);
        if (!g_remap_armed) {
            if (rc == 0) g_remap_armed = true;
            else if (rc < 0) g_remap_idx = -1;
        } else if (rc > 0) {
            if (g_remap_pad) prism_input_set_pad(g_remap_idx, code);
            else prism_input_set_key(g_remap_idx, code);
            g_remap_idx = -1;
            g_remap_armed = false;
            save_settings();
        } else if (rc < 0) {
            g_remap_idx = -1;
            g_remap_armed = false;
        }
    }

    int next_tab = g_active_tab;
    if (g_remap_idx < 0 && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId)) {
        if (ImGui::IsKeyPressed(ImGuiKey_GamepadL1, false)) {
            next_tab = (g_active_tab + kNumTabs - 1) % kNumTabs;
        } else if (ImGui::IsKeyPressed(ImGuiKey_GamepadR1, false)) {
            next_tab = (g_active_tab + 1) % kNumTabs;
        } else if (ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false) && !ImGui::IsAnyItemActive()) {
            open = false;
        }
    }
    const float btn_w = sidebar_w - 32.0f * scale;
    const float btn_h = 40.0f * scale;
    for (int i = 0; i < kNumTabs; ++i) {
        if (g_active_tab == i) prism_ui::push_bold(g_fonts);
        if (draw_nav_button(tabs[i], g_active_tab == i, btn_w, btn_h)) {
            next_tab = i;
        }
        if (g_active_tab == i) prism_ui::pop_bold(g_fonts);
        ImGui::Dummy(ImVec2(0, 2.0f * scale));
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();

    ImGui::SameLine(0.0f, 0.0f);

    // Subtle vertical divider between sidebar and content
    {
        ImVec2 sp = ImGui::GetCursorScreenPos();
        ImGui::GetWindowDrawList()->AddLine(sp, ImVec2(sp.x, sp.y + body_h),
                                            IM_COL32(95, 110, 140, 58), 1.0f);
    }

    // Right content panel
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.065f, 0.078f, 0.112f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(24.0f * scale, 20.0f * scale));
    ImGui::BeginChild("##content", ImVec2(w - sidebar_w, body_h), ImGuiChildFlags_AlwaysUseWindowPadding);
    const bool force_focus = g_focus_content_pending.exchange(false, std::memory_order_acq_rel);
    bool focus_first_item = false;
    if (next_tab != g_active_tab) {
        g_active_tab = next_tab;
        ImGui::SetScrollY(0.0f);
        ImGui::SetWindowFocus();
        g_prev_content_nav_id = 0;
        g_last_content_nav_id = 0;
        g_last_content_nav_win = nullptr;
        g_down_wait = 0;
        focus_first_item = true;
    } else if (force_focus) {
        ImGui::SetScrollY(0.0f);
        ImGui::SetWindowFocus();
        g_prev_content_nav_id = 0;
        g_last_content_nav_id = 0;
        g_last_content_nav_win = nullptr;
        g_down_wait = 0;
        focus_first_item = true;
    }

    // Active tab header
    prism_ui::push_bold(g_fonts);
    ImGui::SetWindowFontScale(1.36f);
    ImGui::TextColored(prism_ui::kText, "%s", tabs[g_active_tab]);
    ImGui::SetWindowFontScale(1.0f);
    prism_ui::pop_bold(g_fonts);
    ImGui::Dummy(ImVec2(0, 8.0f * scale));

    if (g_active_tab == 0) {
        // DISPLAY CARD
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18.0f * scale, 14.0f * scale));
        ImGui::BeginChild("##card_display", ImVec2(0, 0),
                          ImGuiChildFlags_Border | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_NavFlattened);
        draw_section_label("DISPLAY", scale);
        if (focus_first_item) {
            ImGui::SetKeyboardFocusHere();
            if (GImGui) GImGui->NavCursorVisible = true;
            focus_first_item = false;
        }

        Uint32 flags = win ? SDL_GetWindowFlags(win) : 0;
        bool is_fs = (flags & (SDL_WINDOW_FULLSCREEN | SDL_WINDOW_FULLSCREEN_DESKTOP)) != 0;
        if (prism_ui::setting_toggle_row("##m_fs", "Fullscreen Borderless",
                                           "Switches between borderless desktop fullscreen and a resizable window (F11 / Alt+Enter).",
                                           &is_fs, false, g_fonts, scale)) {
            hle_vi_toggle_fullscreen();
            if (g_open.load(std::memory_order_relaxed)) SDL_ShowCursor(SDL_ENABLE);
        }

        int cur_w = g_win_width.load(std::memory_order_relaxed);
        int cur_h = g_win_height.load(std::memory_order_relaxed);
        int cur_idx = -1;
        for (int i = 0; i < kNumResolutionPresets; ++i) {
            if (kResolutionPresets[i].width == cur_w && kResolutionPresets[i].height == cur_h) {
                cur_idx = i;
                break;
            }
        }
        char custom_label[64];
        const char* preview = (cur_idx >= 0) ? kResolutionPresets[cur_idx].label : custom_label;
        if (cur_idx < 0) snprintf(custom_label, sizeof(custom_label), "%d x %d (Custom)", cur_w, cur_h);
        char swap_info[144];
        if (is_fs) {
            snprintf(swap_info, sizeof(swap_info),
                     "Active swapchain: %ux%u (fullscreen uses desktop resolution).",
                     extent.width, extent.height);
        } else {
            snprintf(swap_info, sizeof(swap_info), "Active swapchain: %ux%u.", extent.width, extent.height);
        }
        {
            const float start_x = ImGui::GetCursorPosX();
            const float avail = std::max(240.0f * scale, ImGui::GetContentRegionAvail().x);
            const float ctrl_w = std::min(230.0f * scale, avail * 0.46f);
            const float left_w = std::max(120.0f * scale, avail - ctrl_w - 16.0f * scale);
            float row_y = ImGui::GetCursorPosY();
            prism_ui::draw_setting_label_col("Window Resolution", swap_info, false, g_fonts, left_w, scale);
            float end_y = ImGui::GetCursorPosY();
            ImGui::SetCursorPos(ImVec2(start_x + avail - ctrl_w,
                                       row_y + std::max(0.0f, ((end_y - row_y) - 32.0f * scale) * 0.5f)));
            ImGui::SetNextItemWidth(ctrl_w);
            if (ImGui::BeginCombo("##m_res", preview)) {
                for (int i = 0; i < kNumResolutionPresets; ++i) {
                    bool selected = (i == cur_idx);
                    if (ImGui::Selectable(kResolutionPresets[i].label, selected)) {
                        hle_vi_set_window_size(kResolutionPresets[i].width, kResolutionPresets[i].height);
                    }
                    if (selected) ImGui::SetItemDefaultFocus();
                }
                ImGui::EndCombo();
            }
            ImGui::SetCursorPos(ImVec2(start_x, std::max(end_y, row_y + 36.0f * scale) + 4.0f * scale));
        }
        ImGui::EndChild();
        ImGui::PopStyleVar();

        ImGui::Spacing();

        // PERFORMANCE & QUALITY CARD
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18.0f * scale, 14.0f * scale));
        ImGui::BeginChild("##card_quality", ImVec2(0, 0),
                          ImGuiChildFlags_Border | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_NavFlattened);
        draw_section_label("PERFORMANCE & IMAGE QUALITY", scale);

        bool show_fps = !flag_exists("sin_fps");
        if (prism_ui::setting_toggle_row("##m_fps", "Show FPS Counter",
                                           "Displays the live frame rate overlay on screen.",
                                           &show_fps, false, g_fonts, scale)) {
            set_flag_file("sin_fps", !show_fps);
        }

        float sharp_pct = (1.0f - std::clamp(g_fsr_sharpness.load(std::memory_order_relaxed), 0.0f, 1.0f)) * 100.0f;
        bool sharp_changed = false;
        draw_slider_float_row("##m_sharp", "FSR Sharpness",
                              "Adjusts AMD RCAS sharpening intensity (default 75%).",
                              &sharp_pct, 0.0f, 100.0f, "%.0f%%", false, scale, &sharp_changed);
        if (sharp_changed) {
            float stops = std::clamp(1.0f - (sharp_pct / 100.0f), 0.0f, 1.0f);
            g_preview_hold_frames = std::max(g_preview_hold_frames, 35);
            g_fsr_sharpness.store(stops, std::memory_order_release);
            save_settings();
        }

        struct VisualPreset {
            const char* name;
            int shader;
            float intensity;
            float saturation;
            float contrast;
            float gamma;
        };
        static constexpr VisualPreset k_visual_presets[] = {
            {"Custom",   0, 0.65f, 1.00f, 1.00f, 1.00f},
            {"Original", 0, 0.65f, 1.00f, 1.00f, 1.00f},
            {"Crisp",    0, 0.65f, 1.04f, 1.03f, 1.00f},
            {"Vibrant",  0, 0.65f, 1.12f, 1.04f, 1.02f},
            {"Warm CRT", 2, 0.35f, 1.04f, 1.02f, 1.06f},
            {"Handheld", 3, 0.35f, 0.96f, 1.00f, 1.03f},
        };
        static constexpr const char* k_visual_preset_names[] = {
            "Custom", "Original", "Crisp", "Vibrant", "Warm CRT", "Handheld"
        };
        static constexpr int k_visual_preset_count =
            static_cast<int>(sizeof(k_visual_presets) / sizeof(k_visual_presets[0]));
        int cur_shader = g_post_shader.load(std::memory_order_relaxed);
        float cur_int = g_post_shader_intensity.load(std::memory_order_relaxed);
        float cur_sat = g_post_saturation.load(std::memory_order_relaxed);
        float cur_con = g_post_contrast.load(std::memory_order_relaxed);
        float cur_gam = g_post_gamma.load(std::memory_order_relaxed);
        int preset_idx = 0; // Custom
        for (int i = 1; i < k_visual_preset_count; ++i) {
            const auto& p = k_visual_presets[i];
            const bool int_match = (p.shader == 0) || (std::fabs(cur_int - p.intensity) < 0.006f);
            if (cur_shader == p.shader && int_match &&
                std::fabs(cur_sat - p.saturation) < 0.006f &&
                std::fabs(cur_con - p.contrast) < 0.006f &&
                std::fabs(cur_gam - p.gamma) < 0.006f) {
                preset_idx = i;
                break;
            }
        }
        if (draw_combo_row("##m_visualpreset", "Visual Preset",
                           "Quick shader and color tuning profile (adjusting any slider switches to Custom).",
                           &preset_idx, k_visual_preset_names, k_visual_preset_count, false, scale, true)) {
            if (preset_idx >= 1 && preset_idx < k_visual_preset_count) {
                const auto& p = k_visual_presets[preset_idx];
                g_post_shader.store(p.shader, std::memory_order_release);
                nvn::postprocess::set_mode(p.shader);
                if (p.shader != 0) {
                    g_post_shader_intensity.store(p.intensity, std::memory_order_release);
                    nvn::postprocess::set_intensity(p.intensity);
                }
                g_post_saturation.store(p.saturation, std::memory_order_release);
                g_post_contrast.store(p.contrast, std::memory_order_release);
                g_post_gamma.store(p.gamma, std::memory_order_release);
                nvn::postprocess::set_saturation(p.saturation);
                nvn::postprocess::set_contrast(p.contrast);
                nvn::postprocess::set_gamma(p.gamma);
                g_preview_hold_frames = std::max(g_preview_hold_frames, 35);
                save_settings();
            }
        }

        int post_mode = g_post_shader.load(std::memory_order_relaxed);
        const char* post_modes[] = {"Off", "Sharp Bilinear", "CRT Scanlines", "Warm LCD"};
        if (draw_combo_row("##m_postshader", "Post-Process Shader",
                           "Applies to the game frame only (keeps F1 menu and overlays sharp). Disable in-game CRT for CRT/LCD presets.",
                           &post_mode, post_modes, 4, false, scale, true)) {
            g_post_shader.store(post_mode, std::memory_order_release);
            nvn::postprocess::set_mode(post_mode);
            save_settings();
        }
        if (post_mode != 0) {
            float post_pct = g_post_shader_intensity.load(std::memory_order_relaxed) * 100.0f;
            bool post_changed = false;
            draw_slider_float_row("##m_postint", "Shader Intensity",
                                  "Controls strength of the active post-process filter.",
                                  &post_pct, 0.0f, 100.0f, "%.0f%%", false, scale, &post_changed);
            if (post_changed) {
                g_preview_hold_frames = std::max(g_preview_hold_frames, 35);
                float it = std::clamp(post_pct / 100.0f, 0.0f, 1.0f);
                g_post_shader_intensity.store(it, std::memory_order_release);
                nvn::postprocess::set_intensity(it);
                save_settings();
            }
        }
        {
            float sat_pct = g_post_saturation.load(std::memory_order_relaxed) * 100.0f;
            bool sat_changed = false;
            draw_slider_float_row("##m_postsat", "Saturation",
                                  "Adjust color vibrance (100% = original).",
                                  &sat_pct, 0.0f, 200.0f, "%.0f%%", false, scale, &sat_changed);
            if (sat_changed) {
                g_preview_hold_frames = std::max(g_preview_hold_frames, 35);
                float v = std::clamp(sat_pct / 100.0f, 0.0f, 2.0f);
                g_post_saturation.store(v, std::memory_order_release);
                nvn::postprocess::set_saturation(v);
                save_settings();
            }
            float con_pct = g_post_contrast.load(std::memory_order_relaxed) * 100.0f;
            bool con_changed = false;
            draw_slider_float_row("##m_postcon", "Contrast",
                                  "Adjust image contrast (100% = original).",
                                  &con_pct, 50.0f, 150.0f, "%.0f%%", false, scale, &con_changed);
            if (con_changed) {
                g_preview_hold_frames = std::max(g_preview_hold_frames, 35);
                float v = std::clamp(con_pct / 100.0f, 0.5f, 1.5f);
                g_post_contrast.store(v, std::memory_order_release);
                nvn::postprocess::set_contrast(v);
                save_settings();
            }
            float gam_val = g_post_gamma.load(std::memory_order_relaxed);
            bool gam_changed = false;
            draw_slider_float_row("##m_postgam", "Gamma",
                                  "Adjust brightness curve (1.00 = original).",
                                  &gam_val, 0.5f, 2.0f, "%.2f", false, scale, &gam_changed);
            if (gam_changed) {
                g_preview_hold_frames = std::max(g_preview_hold_frames, 35);
                float v = std::clamp(gam_val, 0.5f, 2.0f);
                g_post_gamma.store(v, std::memory_order_release);
                nvn::postprocess::set_gamma(v);
                save_settings();
            }
            if (prism_ui::secondary_button("Reset Color##post", ImVec2(120.0f * scale, 26.0f * scale))) {
                g_post_saturation.store(1.0f, std::memory_order_release);
                g_post_contrast.store(1.0f, std::memory_order_release);
                g_post_gamma.store(1.0f, std::memory_order_release);
                nvn::postprocess::set_saturation(1.0f);
                nvn::postprocess::set_contrast(1.0f);
                nvn::postprocess::set_gamma(1.0f);
                save_settings();
            }
            ImGui::Spacing();
        }

        int op_mode = g_op_mode.load(std::memory_order_relaxed);
        const char* modes[] = {"Handheld (720p)", "Docked (1080p)"};
        if (draw_combo_row("##m_opmode", "Console Mode",
                           "Selects the Switch operation profile reported to the game.",
                           &op_mode, modes, 2, true, scale, false)) {
            g_op_mode.store(op_mode, std::memory_order_release);
            save_settings();
        }
        ImGui::EndChild();
        ImGui::PopStyleVar();
    } else if (g_active_tab == 1) {
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18.0f * scale, 14.0f * scale));
        ImGui::BeginChild("##card_audio", ImVec2(0, 0),
                          ImGuiChildFlags_Border | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_NavFlattened);
        draw_section_label("AUDIO OUTPUT", scale);
        if (focus_first_item) {
            ImGui::SetKeyboardFocusHere();
            if (GImGui) GImGui->NavCursorVisible = true;
            focus_first_item = false;
        }

        float vol_pct = g_volume.load(std::memory_order_relaxed) * 100.0f;
        bool vol_changed = false;
        draw_slider_float_row("##m_vol", "Master Volume",
                              "Controls the SDL2 stereo downmix output volume in real time.",
                              &vol_pct, 0.0f, 100.0f, "%.0f%%", false, scale, &vol_changed);
        if (vol_changed) {
            g_volume.store(std::clamp(vol_pct / 100.0f, 0.0f, 1.0f), std::memory_order_release);
            save_settings();
        }

        bool mute = g_mute.load(std::memory_order_relaxed);
        if (prism_ui::setting_toggle_row("##m_mute", "Mute Audio",
                                           "Silences all game audio immediately without losing your volume level.",
                                           &mute, false, g_fonts, scale, false)) {
            g_mute.store(mute, std::memory_order_release);
            save_settings();
        }
        ImGui::EndChild();
        ImGui::PopStyleVar();
    } else if (g_active_tab == 2) {
        // CONTROLLER HOTKEYS CARD
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18.0f * scale, 14.0f * scale));
        ImGui::BeginChild("##card_controller", ImVec2(0, 0),
                          ImGuiChildFlags_Border | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_NavFlattened);
        draw_section_label("CONTROLLER HOTKEYS", scale, false);
        if (focus_first_item) {
            ImGui::SetKeyboardFocusHere();
            if (GImGui) GImGui->NavCursorVisible = true;
            focus_first_item = false;
        }

        int menu_bind = std::clamp(g_menu_pad_bind.load(std::memory_order_relaxed), 0, 3);
        const char* menu_labels[] = {"Disabled", "Back + Start (Minus + Plus)",
                                     "Guide / Home", "L3 + R3"};
        if (draw_combo_row("##m_menu_pad", "Menu Hotkey",
                           "Button/combo to toggle this menu (global setting).",
                           &menu_bind, menu_labels, 4, false, scale, true)) {
            g_menu_pad_bind.store(menu_bind, std::memory_order_release);
            save_settings();
        }

        int pad_bind = std::clamp(g_turbo_pad_bind.load(std::memory_order_relaxed), 0, 4);
        const char* pad_labels[] = {"Disabled", "Back + R (Minus + RB)", "Back + L (Minus + LB)",
                                    "L3 (Left Stick)", "R3 (Right Stick)"};
        if (draw_combo_row("##m_turbo_pad", "Turbo Hotkey",
                           "Selected button/combo is masked from the game while active.",
                           &pad_bind, pad_labels, 5, false, scale, true)) {
            g_turbo_pad_bind.store(pad_bind, std::memory_order_release);
            save_settings();
        }

        int auto_turbo_bind = std::clamp(g_auto_turbo_pad_bind.load(std::memory_order_relaxed), 0, 4);
        if (draw_combo_row("##m_auto_turbo_pad", "Auto-Turbo Hotkey",
                           "Toggle Auto-Turbo in Battle from your controller (masked while active).",
                           &auto_turbo_bind, pad_labels, 5, false, scale, true)) {
            g_auto_turbo_pad_bind.store(auto_turbo_bind, std::memory_order_release);
            save_settings();
        }

        int shot_bind = std::clamp(g_screenshot_pad_bind.load(std::memory_order_relaxed), 0, 4);
        const char* shot_labels[] = {"Disabled", "Back + Y (Minus + Triangle)", "Back + X (Minus + Square)",
                                     "Back + B (Minus + Circle)", "R3 (Right Stick)"};
        if (draw_combo_row("##m_shot_pad", "Screenshot Hotkey",
                           "Capture a clean screenshot (or press F12) to screenshots/<game_id>/.",
                           &shot_bind, shot_labels, 5, false, scale, true)) {
            g_screenshot_pad_bind.store(shot_bind, std::memory_order_release);
            save_settings();
        }

        int glyph_style = std::clamp(g_button_glyphs.load(std::memory_order_relaxed), 0, 3);
        const char* glyph_labels[] = {"Auto (Nintendo)", "Nintendo (A/B, L/R)",
                                      "Xbox (A/B, LB/RB)", "PlayStation (X/O, L1/R1)"};
        if (draw_combo_row("##m_btn_glyphs", "Button Prompt Style",
                           "Controller button labels shown in the overlay menu and hints.",
                           &glyph_style, glyph_labels, 4, false, scale, false)) {
            g_button_glyphs.store(glyph_style, std::memory_order_release);
            save_settings();
        }
        ImGui::EndChild();
        ImGui::PopStyleVar();
        ImGui::Spacing();

        // BUTTON REMAPPING CARD
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18.0f * scale, 14.0f * scale));
        ImGui::BeginChild("##card_remap", ImVec2(0, 0),
                          ImGuiChildFlags_Border | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_NavFlattened);
        draw_section_label("BUTTON REMAPPING", scale, false);

        const char* accept_lbl = (glyph_style == 2) ? "A" : (glyph_style == 3) ? "Cross" : "A";
        ImGui::SetWindowFontScale(0.86f);
        ImGui::TextColored(prism_ui::kTextDim,
                           "Click or press %s on a slot, then press the new key/button (Esc cancels).", accept_lbl);
        ImGui::SetWindowFontScale(1.0f);
        ImGui::SameLine(ImGui::GetContentRegionAvail().x - 124.0f * scale);
        if (prism_ui::secondary_button("Reset Defaults", ImVec2(124.0f * scale, 28.0f * scale))) {
            prism_input_reset_defaults();
            g_remap_idx = -1;
            save_settings();
        }
        ImGui::Spacing();

        const float avail = ImGui::GetContentRegionAvail().x;
        const float col_w = std::min(190.0f * scale, avail * 0.30f);
        const float pad_x = avail - col_w;
        const float key_x = pad_x - col_w - 10.0f * scale;

        ImGui::SetWindowFontScale(0.82f);
        ImGui::TextColored(prism_ui::kTextMuted, "Action");
        ImGui::SameLine(key_x);
        ImGui::TextColored(prism_ui::kTextMuted, "Keyboard");
        ImGui::SameLine(pad_x);
        ImGui::TextColored(prism_ui::kTextMuted, "Controller");
        ImGui::SetWindowFontScale(1.0f);
        ImGui::Spacing();

        for (int i = 0; i < 16; ++i) {
            const bool cap_key = (g_remap_idx == i && !g_remap_pad);
            const bool cap_pad = (g_remap_idx == i && g_remap_pad);
            ImGui::AlignTextToFramePadding();
            ImGui::TextColored(prism_ui::kText, "%s", prism_input_action_name(i));
            ImGui::SameLine(key_x);
            char kb_lbl[64];
            snprintf(kb_lbl, sizeof(kb_lbl), "%s##kb_%d",
                     cap_key ? "Press key..." : prism_input_key_name(prism_input_get_key(i)), i);
            if (cap_key ? prism_ui::primary_button(kb_lbl, ImVec2(col_w, 28.0f * scale))
                        : prism_ui::secondary_button(kb_lbl, ImVec2(col_w, 28.0f * scale))) {
                g_remap_idx = i;
                g_remap_pad = false;
                g_remap_armed = false;
            }
            ImGui::SameLine(pad_x);
            char pd_lbl[64];
            snprintf(pd_lbl, sizeof(pd_lbl), "%s##pd_%d",
                     cap_pad ? "Press button..." : prism_input_pad_name(prism_input_get_pad(i)), i);
            if (cap_pad ? prism_ui::primary_button(pd_lbl, ImVec2(col_w, 28.0f * scale))
                        : prism_ui::secondary_button(pd_lbl, ImVec2(col_w, 28.0f * scale))) {
                g_remap_idx = i;
                g_remap_pad = true;
                g_remap_armed = false;
            }
        }
        ImGui::EndChild();
        ImGui::PopStyleVar();
    } else if (g_active_tab == 3) {
        // TURBO MODE CARD (moved from Video tab, grouped with Auto-Turbo in Battle)
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18.0f * scale, 14.0f * scale));
        ImGui::BeginChild("##card_turbo", ImVec2(0, 0),
                          ImGuiChildFlags_Border | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_NavFlattened);
        draw_section_label("TURBO MODE", scale, false);
        if (focus_first_item) {
            ImGui::SetKeyboardFocusHere();
            if (GImGui) GImGui->NavCursorVisible = true;
            focus_first_item = false;
        }

        bool turbo_on = g_map_turbo_on.load(std::memory_order_relaxed);
        if (prism_ui::setting_toggle_row("##m_turbo", "Enable Turbo",
                                           "Fast-forward map/field gameplay using F2 / Turbo Hotkey (or hold F3).",
                                           &turbo_on, false, g_fonts, scale)) {
            g_map_turbo_on.store(turbo_on, std::memory_order_release);
            save_settings();
            NVN_LOG("[turbo] %s (x%d, map)\n", turbo_on ? "ON" : "OFF",
                    std::clamp(g_turbo_speed.load(std::memory_order_relaxed), 2, 4));
        }

        const PrismPlugin* plugin = prism_plugin_active();
        if (plugin && plugin->has_battle_hooks && plugin->has_battle_hooks()) {
            bool auto_turbo = g_auto_turbo_battle.load(std::memory_order_relaxed);
            if (prism_ui::setting_toggle_row(
                    "##auto_turbo_battle",
                    "Auto-Turbo in Battle",
                    "Automatically enable configured Turbo speed during battles and return to 1x afterwards.",
                    &auto_turbo, false, g_fonts, scale, true)) {
                g_auto_turbo_battle.store(auto_turbo, std::memory_order_release);
                save_settings();
            }
            bool pause_in_menus = g_pause_turbo_in_menus.load(std::memory_order_relaxed);
            if (prism_ui::setting_toggle_row(
                    "##pause_turbo_in_menus",
                    "Pause Turbo in Menus",
                    "Temporarily drop Turbo to 1x in map/shop menus and battle command/ability/target selection (hold F3 to override).",
                    &pause_in_menus, false, g_fonts, scale, true)) {
                g_pause_turbo_in_menus.store(pause_in_menus, std::memory_order_release);
                save_settings();
            }
        }
        {
            bool skip_logos = g_skip_logos.load(std::memory_order_relaxed);
            if (prism_ui::setting_toggle_row(
                    "##skip_logos",
                    "Skip Intro Logos",
                    "Skip Square Enix and copyright splash screens on startup (FF I - VI; global setting).",
                    &skip_logos, false, g_fonts, scale, true)) {
                g_skip_logos.store(skip_logos, std::memory_order_release);
                save_settings();
            }
        }

        int turbo_idx = std::clamp(g_turbo_speed.load(std::memory_order_relaxed), 2, 4) - 2;
        const char* turbo_labels[] = {"2x", "3x", "4x"};
        if (draw_combo_row("##m_turbo_spd", "Turbo Speed (Map)",
                           "Target speed multiplier outside battle when Turbo is active.",
                           &turbo_idx, turbo_labels, 3, false, scale, true)) {
            g_turbo_speed.store(turbo_idx + 2, std::memory_order_release);
            save_settings();
        }
        int turbo_battle_idx = std::clamp(g_turbo_battle_speed.load(std::memory_order_relaxed), 2, 4) - 2;
        if (draw_combo_row("##m_turbo_battle_spd", "Turbo Speed (Battle)",
                           "Target speed multiplier during battle (for Auto-Turbo or manual Turbo).",
                           &turbo_battle_idx, turbo_labels, 3, false, scale, false)) {
            g_turbo_battle_speed.store(turbo_battle_idx + 2, std::memory_order_release);
            save_settings();
        }
        ImGui::EndChild();
        ImGui::PopStyleVar();
        ImGui::Spacing();

        if (plugin && plugin->draw_mods_tab_cards) {
            plugin->draw_mods_tab_cards(g_fonts, scale, save_settings);
        }
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18.0f * scale, 14.0f * scale));
        ImGui::BeginChild("##card_mods", ImVec2(0, 0),
                          ImGuiChildFlags_Border | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_NavFlattened);
        draw_section_label("LAYEREDFS MODS", scale, true);

        ImGui::SetWindowFontScale(0.86f);
        ImGui::TextColored(prism_ui::kTextDim, "%s", prism_fs_mods_dir());
        ImGui::SetWindowFontScale(1.0f);
        ImGui::SameLine();
        if (prism_ui::secondary_button("Open Folder##mods", ImVec2(0, 0))) {
            const char* dir = prism_fs_mods_dir();
            if (dir && dir[0]) {
                pid_t pid = fork();
                if (pid == 0) {
                    char* const argv[] = {(char*)"xdg-open", (char*)dir, nullptr};
                    execvp("xdg-open", argv);
                    _exit(127);
                }
            }
        }
        ImGui::SameLine();
        if (prism_ui::secondary_button("Refresh##mods", ImVec2(0, 0))) {
            prism_fs_reload_mods();
        }
        ImGui::Spacing();
        const int count = prism_fs_mod_count();
        if (count == 0) {
            draw_desc("No mods found. Place each mod in its own folder as <mod_name>/romfs/<path> or <mod_name>/<path>.");
        } else {
            for (int i = 0; i < count; i++) {
                bool en = prism_fs_mod_enabled(i);
                const uint64_t hits = prism_fs_mod_hit_count(i);
                const int conflicts = prism_fs_mod_conflicts(i);
                char id_buf[32];
                char desc_buf[128];
                snprintf(id_buf, sizeof id_buf, "##mod_%d", i);
                const char* mod_desc = nullptr;
                if (hits > 0 && conflicts > 0) {
                    snprintf(desc_buf, sizeof desc_buf,
                             "%llu file%s loaded  |  %d conflict%s with another active mod",
                             (unsigned long long)hits, hits == 1 ? "" : "s",
                             conflicts, conflicts == 1 ? "" : "s");
                    mod_desc = desc_buf;
                } else if (hits > 0) {
                    snprintf(desc_buf, sizeof desc_buf, "%llu file%s loaded this session",
                             (unsigned long long)hits, hits == 1 ? "" : "s");
                    mod_desc = desc_buf;
                } else if (conflicts > 0) {
                    snprintf(desc_buf, sizeof desc_buf, "%d file conflict%s with another active mod",
                             conflicts, conflicts == 1 ? "" : "s");
                    mod_desc = desc_buf;
                }
                if (prism_ui::setting_toggle_row(id_buf, prism_fs_mod_name(i), mod_desc,
                                                   &en, false, g_fonts, scale, false)) {
                    prism_fs_mod_set_enabled(i, en);
                }
                if (count > 1) {
                    char up_id[32], dn_id[32];
                    snprintf(up_id, sizeof up_id, "Up##mod_up_%d", i);
                    snprintf(dn_id, sizeof dn_id, "Down##mod_dn_%d", i);
                    ImGui::BeginDisabled(i == 0);
                    if (prism_ui::secondary_button(up_id, ImVec2(56.0f * scale, 22.0f * scale))) {
                        prism_fs_mod_move(i, -1);
                    }
                    ImGui::EndDisabled();
                    ImGui::SameLine(0.0f, 6.0f * scale);
                    ImGui::BeginDisabled(i + 1 >= count);
                    if (prism_ui::secondary_button(dn_id, ImVec2(64.0f * scale, 22.0f * scale))) {
                        prism_fs_mod_move(i, +1);
                    }
                    ImGui::EndDisabled();
                    if (conflicts > 0) {
                        ImGui::SameLine(0.0f, 8.0f * scale);
                        prism_ui::draw_badge("CONFLICT", IM_COL32(255, 158, 42, 48),
                                               IM_COL32(255, 198, 92, 255), scale, 0.74f);
                    }
                    if (i + 1 < count) ImGui::Separator();
                } else if (i + 1 < count) {
                    ImGui::Separator();
                }
            }
            ImGui::Spacing();
            draw_desc("Later mods override earlier ones on file conflicts. Use Up / Down to change load order. Restart the game to apply changes.");
        }
        ImGui::EndChild();
        ImGui::PopStyleVar();
    } else if (g_active_tab == 4) {
        if (focus_first_item) {
            ImGui::SetKeyboardFocusHere();
            if (GImGui) GImGui->NavCursorVisible = true;
            focus_first_item = false;
        }
        if (const PrismPlugin* plugin = prism_plugin_active(); plugin && plugin->draw_cheats_tab_cards) {
            plugin->draw_cheats_tab_cards(g_fonts, scale, save_settings);
        }
    }

    const bool content_focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows);
    const bool no_modal = !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId) && !ImGui::IsAnyItemActive();
    if (g_restore_content_nav_pending) {
        g_restore_content_nav_pending = false;
        if (g_last_content_nav_id != 0 && g_last_content_nav_win != nullptr) {
            ImGui::FocusWindow(g_last_content_nav_win);
            ImGui::SetFocusID(g_last_content_nav_id, g_last_content_nav_win);
            if (GImGui) {
                GImGui->NavCursorVisible = true;
                GImGui->NavHighlightItemUnderNav = true;
            }
        } else {
            ImGui::SetWindowFocus();
        }
        g_down_wait = 0;
    } else if (content_focused && no_modal) {
        const ImGuiID cur_nav = GImGui ? GImGui->NavId : 0;
        if (cur_nav != 0 && GImGui && GImGui->NavWindow) {
            g_last_content_nav_id = cur_nav;
            g_last_content_nav_win = GImGui->NavWindow;
        }
        if (g_down_wait > 0) {
            g_down_wait--;
            if (g_down_wait == 0 && cur_nav != 0 && cur_nav == g_prev_content_nav_id) {
                g_focus_footer_pending = true;
            }
        }
        if (ImGui::IsKeyPressed(ImGuiKey_GamepadDpadDown, false) ||
            ImGui::IsKeyPressed(ImGuiKey_GamepadLStickDown, false)) {
            g_prev_content_nav_id = cur_nav;
            g_down_wait = 2;
        }
    } else {
        g_down_wait = 0;
    }

    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();

    // Footer bar with keycap hints
    prism_ui::draw_row_divider(0.24f);
    ImGui::SetCursorPos(ImVec2(20.0f * scale, body_h + 15.0f * scale));
    prism_ui::draw_keycap_hint("F1", "Toggle", scale);
    ImGui::SameLine(0.0f, 16.0f * scale);
    prism_ui::draw_keycap_hint("Esc", "Close", scale);
    ImGui::SameLine(0.0f, 16.0f * scale);
    prism_ui::draw_keycap_hint("F11", "Fullscreen", scale);
    const int gstyle = std::clamp(g_button_glyphs.load(std::memory_order_relaxed), 0, 3);
    const char* lr_hint = (gstyle == 2) ? "LB/RB" : (gstyle == 3) ? "L1/R1" : "L/R";
    const char* back_hint = (gstyle == 2) ? "B" : (gstyle == 3) ? "Circle" : "B";
    ImGui::SameLine(0.0f, 16.0f * scale);
    prism_ui::draw_keycap_hint(lr_hint, "Tabs", scale);
    ImGui::SameLine(0.0f, 16.0f * scale);
    prism_ui::draw_keycap_hint(back_hint, "Close", scale);

    ImGui::SameLine(w - 236.0f * scale);
    ImGui::SetCursorPosY(body_h + 10.0f * scale);
    if (g_focus_footer_pending) {
        ImGui::SetWindowFocus();
        ImGui::SetKeyboardFocusHere();
        g_focus_footer_pending = false;
    }
    if (prism_ui::secondary_button("Restart", ImVec2(110.0f * scale, 32.0f * scale))) {
        if (g_launch_argv && g_launch_argv[0]) {
            prism_meta_session_flush();
            fflush(NULL);
            if (g_game_dir && g_game_dir[0]) {
                char* const restart_argv[] = {
                    g_launch_argv[0], (char*)"--game", (char*)g_game_dir, nullptr
                };
                execv("/proc/self/exe", restart_argv);
            }
            execv("/proc/self/exe", g_launch_argv);
        }
    }
    const bool restart_focused = ImGui::IsItemFocused();
    ImGui::SameLine(w - 116.0f * scale);
    ImGui::SetCursorPosY(body_h + 10.0f * scale);
    if (prism_ui::primary_button("Close", ImVec2(96.0f * scale, 32.0f * scale))) {
        open = false;
    }
    const bool close_focused = ImGui::IsItemFocused();
    if ((restart_focused || close_focused) &&
        (ImGui::IsKeyPressed(ImGuiKey_GamepadDpadUp, false) ||
         ImGui::IsKeyPressed(ImGuiKey_GamepadLStickUp, false))) {
        g_restore_content_nav_pending = true;
    }

    ImGui::End();
    if (previewing) ImGui::PopStyleVar();
    if (!open) prism_menu_close();
}

}  // namespace

extern "C" {

bool prism_menu_is_open(void) {
    return g_open.load(std::memory_order_acquire);
}

void prism_menu_toggle(void) {
    load_settings_once();
    bool prev = g_open.load(std::memory_order_relaxed);
    bool next = !prev;
    g_open.store(next, std::memory_order_release);
    if (next) {
        g_active_tab = 0;
        g_focus_content_pending.store(true, std::memory_order_release);
    }
    if (SDL_Window* win = hle_vi_get_window()) {
        Uint32 flags = SDL_GetWindowFlags(win);
        bool is_fs = (flags & (SDL_WINDOW_FULLSCREEN | SDL_WINDOW_FULLSCREEN_DESKTOP)) != 0;
        if (next) {
            SDL_ShowCursor(SDL_ENABLE);
        } else if (is_fs) {
            SDL_ShowCursor(SDL_DISABLE);
        }
    }
    NVN_LOG("[menu] %s\n", next ? "opened" : "closed");
}

void prism_menu_close(void) {
    if (!g_open.exchange(false, std::memory_order_acq_rel)) return;
    if (SDL_Window* win = hle_vi_get_window()) {
        Uint32 flags = SDL_GetWindowFlags(win);
        bool is_fs = (flags & (SDL_WINDOW_FULLSCREEN | SDL_WINDOW_FULLSCREEN_DESKTOP)) != 0;
        if (is_fs) SDL_ShowCursor(SDL_DISABLE);
    }
    NVN_LOG("[menu] closed\n");
}

static int64_t steady_now_ms() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

static bool is_battle_pause_active(int64_t now_ms) {
    const int64_t last_bp = g_last_battle_pause_ms.load(std::memory_order_relaxed);
    return last_bp > 0 && (now_ms - last_bp) < 150;
}

static bool is_battle_menu_active(int64_t now_ms) {
    const int64_t last_bm = g_last_battle_menu_ms.load(std::memory_order_relaxed);
    return last_bm > 0 && (now_ms - last_bm) < 120;
}

static bool is_turbo_paused_by_menu(bool in_battle, bool held) {
    if (held || !g_pause_turbo_in_menus.load(std::memory_order_relaxed)) return false;
    const int64_t now_ms = steady_now_ms();
    if (is_battle_pause_active(now_ms)) return true;
    // Check battle menu heartbeat even if the 800ms in_battle watchdog flipped false
    // during the victory/result screen before Clear() runs.
    if (is_battle_menu_active(now_ms)) return true;
    if (in_battle) {
        return g_battle_ability_open.load(std::memory_order_relaxed);
    }
    const int64_t last_mm = g_last_map_menu_ms.load(std::memory_order_relaxed);
    if (last_mm > 0 && (now_ms - last_mm) < 120) return true;
    if (g_load_game_open.load(std::memory_order_relaxed)) return true;
    const int64_t last_shop = g_last_shop_menu_ms.load(std::memory_order_relaxed);
    return last_shop > 0 && (now_ms - last_shop) < 120;
}

static bool is_turbo_enabled(bool in_battle, bool held) {
    return held || (in_battle ? g_battle_turbo_on.load(std::memory_order_relaxed)
                              : g_map_turbo_on.load(std::memory_order_relaxed));
}

static int configured_turbo_speed(bool in_battle) {
    int spd = in_battle ? g_turbo_battle_speed.load(std::memory_order_relaxed)
                        : g_turbo_speed.load(std::memory_order_relaxed);
    return std::clamp(spd, 2, 4);
}

int prism_menu_turbo_factor(void) {
    if (g_open.load(std::memory_order_relaxed) ||
        g_turbo_force_paused.load(std::memory_order_relaxed)) return 1;
    const bool in_battle = g_in_battle.load(std::memory_order_relaxed);
    const bool held = g_turbo_held.load(std::memory_order_relaxed);
    if (is_turbo_enabled(in_battle, held) && !is_turbo_paused_by_menu(in_battle, held)) {
        return configured_turbo_speed(in_battle);
    }
    return 1;
}

void prism_menu_ensure_settings_loaded(void) {
    load_settings_once();
}

int prism_menu_turbo_pad_bind(void) {
    load_settings_once();
    return std::clamp(g_turbo_pad_bind.load(std::memory_order_relaxed), 0, 4);
}

int prism_menu_auto_turbo_pad_bind(void) {
    load_settings_once();
    return std::clamp(g_auto_turbo_pad_bind.load(std::memory_order_relaxed), 0, 4);
}

int prism_menu_pad_bind(void) {
    load_settings_once();
    return std::clamp(g_menu_pad_bind.load(std::memory_order_relaxed), 0, 3);
}

int prism_menu_screenshot_pad_bind(void) {
    load_settings_once();
    return std::clamp(g_screenshot_pad_bind.load(std::memory_order_relaxed), 0, 4);
}

bool prism_menu_skip_logos(void) {
    load_settings_once();
    return g_skip_logos.load(std::memory_order_relaxed);
}

void prism_set_in_battle(bool in_battle) {
    if (in_battle) {
        g_last_battle_tick_ms.store(steady_now_ms(), std::memory_order_release);
        g_last_map_menu_ms.store(0, std::memory_order_release);
        g_load_game_open.store(false, std::memory_order_release);
    } else {
        g_last_battle_menu_ms.store(0, std::memory_order_release);
        g_last_battle_pause_ms.store(0, std::memory_order_release);
        g_battle_ability_open.store(false, std::memory_order_release);
    }
    bool prev = g_in_battle.exchange(in_battle, std::memory_order_acq_rel);
    if (!prev && in_battle) {
        // Entering battle: start ON only if Auto-Turbo is enabled.
        g_battle_turbo_on.store(g_auto_turbo_battle.load(std::memory_order_relaxed),
                                std::memory_order_release);
    }
}

void prism_menu_set_map_menu_open(bool open) {
    g_last_map_menu_ms.store(open ? steady_now_ms() : 0, std::memory_order_release);
    g_load_game_open.store(false, std::memory_order_release);
}

void prism_menu_notify_shop_menu_open(void) {
    g_last_shop_menu_ms.store(steady_now_ms(), std::memory_order_release);
}

void prism_menu_set_load_game_open(bool open) {
    g_load_game_open.store(open, std::memory_order_release);
}

void prism_menu_notify_battle_menu_active(void) {
    g_last_battle_menu_ms.store(steady_now_ms(), std::memory_order_release);
}

void prism_menu_notify_battle_pause_active(bool active) {
    g_last_battle_pause_ms.store(active ? steady_now_ms() : 0, std::memory_order_release);
}

void prism_menu_set_battle_ability_open(bool open) {
    g_battle_ability_open.store(open, std::memory_order_release);
}

void prism_menu_set_turbo_force_paused(bool paused) {
    g_turbo_force_paused.store(paused, std::memory_order_release);
}

void prism_menu_set_turbo_held(bool held) {
    g_turbo_held.store(held, std::memory_order_release);
}

void prism_menu_toggle_turbo(void) {
    const bool in_battle = g_in_battle.load(std::memory_order_relaxed);
    auto& active = in_battle ? g_battle_turbo_on : g_map_turbo_on;
    auto& target = in_battle ? g_turbo_battle_speed : g_turbo_speed;
    if (!active.load(std::memory_order_relaxed)) {
        target.store(2, std::memory_order_release);
        active.store(true, std::memory_order_release);
        NVN_LOG("[turbo] ON (x2, %s)\n", in_battle ? "battle" : "map");
    } else {
        int cur = std::clamp(target.load(std::memory_order_relaxed), 2, 4);
        if (cur < 4) {
            target.store(cur + 1, std::memory_order_release);
            NVN_LOG("[turbo] ON (x%d, %s)\n", cur + 1, in_battle ? "battle" : "map");
        } else {
            active.store(false, std::memory_order_release);
            NVN_LOG("[turbo] OFF (%s)\n", in_battle ? "battle" : "map");
        }
    }
    save_settings();
}

void prism_menu_toggle_auto_turbo(void) {
    bool next = !g_auto_turbo_battle.load(std::memory_order_relaxed);
    g_auto_turbo_battle.store(next, std::memory_order_release);
    if (g_in_battle.load(std::memory_order_relaxed)) {
        g_battle_turbo_on.store(next, std::memory_order_release);
    }
    save_settings();
    show_toast(next ? "AUTO-TURBO: ON" : "AUTO-TURBO: OFF",
               next ? ImVec4(0.32f, 0.88f, 0.56f, 1.0f)
                    : ImVec4(0.75f, 0.78f, 0.84f, 1.0f));
    NVN_LOG("[auto-turbo] %s\n", next ? "ON" : "OFF");
}

void prism_menu_show_toast(const char* text, uint32_t duration_ms) {
    if (!text || !text[0]) return;
    show_toast(text, ImVec4(0.95f, 0.78f, 0.34f, 1.0f),
               duration_ms > 0 ? (uint64_t)duration_ms : 2500ull);
}

uint64_t prism_game_ticks(uint64_t real_ticks) {
    const uint64_t factor = (uint64_t)std::clamp(prism_menu_turbo_factor(), 1, 4);
    std::lock_guard lock(g_vclock_mu);
    if (g_vclock_last_real == 0) {
        g_vclock_last_real = real_ticks;
        g_vclock_virt = real_ticks;
        return g_vclock_virt;
    }
    if (real_ticks > g_vclock_last_real) {
        uint64_t delta = real_ticks - g_vclock_last_real;
        g_vclock_last_real = real_ticks;
        g_vclock_virt += delta * factor;
    }
    return g_vclock_virt;
}

int prism_swkbd_prompt(const char* initial, char* out, size_t out_cap) {
    const char* vd = getenv("SDL_VIDEODRIVER");
    if (vd && strcmp(vd, "dummy") == 0) return -1;
    if (!hle_vi_get_window()) return -1;
    if (!out || out_cap < 2) return -1;

    {
        std::lock_guard lock(g_swkbd_mu);
        snprintf(g_swkbd_buf, sizeof(g_swkbd_buf), "%s", initial ? initial : "");
        g_swkbd_done = false;
        g_swkbd_accepted = false;
        g_swkbd_shift = false;
        g_swkbd_focus_input = true;
        g_swkbd_frames.store(0, std::memory_order_release);
        g_swkbd_open.store(true, std::memory_order_release);
    }

    SDL_Window* win = hle_vi_get_window();
    if (win) SDL_RaiseWindow(win);
    SDL_StartTextInput();
    SDL_ShowCursor(SDL_ENABLE);
    const uint64_t start_ms = SDL_GetTicks64();
    bool timed_out = false;

    auto pop_utf8_char = []() {
        size_t len = strlen(g_swkbd_buf);
        while (len > 0 && ((unsigned char)g_swkbd_buf[len - 1] & 0xC0) == 0x80) len--;
        if (len > 0) len--;
        g_swkbd_buf[len] = '\0';
    };

    while (true) {
        SDL_PumpEvents();
        SDL_Event ev;
        bool saw_mouse_down = false;
        while (SDL_PeepEvents(&ev, 1, SDL_GETEVENT, SDL_FIRSTEVENT, SDL_LASTEVENT) > 0) {
            if (ev.type == SDL_QUIT ||
                (ev.type == SDL_WINDOWEVENT && ev.window.event == SDL_WINDOWEVENT_CLOSE)) {
                std::lock_guard lock(g_swkbd_mu);
                g_swkbd_done = true;
                g_swkbd_accepted = false;
            } else if (ev.type == SDL_TEXTINPUT) {
                std::lock_guard lock(g_swkbd_mu);
                size_t cur = strlen(g_swkbd_buf);
                size_t add = strlen(ev.text.text);
                if (cur + add < sizeof(g_swkbd_buf)) {
                    memcpy(g_swkbd_buf + cur, ev.text.text, add + 1);
                }
            } else if (ev.type == SDL_KEYDOWN && ev.key.keysym.scancode == SDL_SCANCODE_BACKSPACE) {
                std::lock_guard lock(g_swkbd_mu);
                pop_utf8_char();
            } else if (ev.type == SDL_KEYDOWN && !ev.key.repeat &&
                       ev.key.keysym.scancode == SDL_SCANCODE_ESCAPE) {
                std::lock_guard lock(g_swkbd_mu);
                g_swkbd_done = true;
                g_swkbd_accepted = false;
            } else if (ev.type == SDL_KEYDOWN && !ev.key.repeat &&
                       (ev.key.keysym.scancode == SDL_SCANCODE_RETURN ||
                        ev.key.keysym.scancode == SDL_SCANCODE_KP_ENTER)) {
                std::lock_guard lock(g_swkbd_mu);
                g_swkbd_done = true;
                g_swkbd_accepted = true;
            } else if (ev.type == SDL_MOUSEBUTTONDOWN) {
                prism_menu_push_event(&ev);
                saw_mouse_down = true;
            } else if (ev.type == SDL_MOUSEBUTTONUP && saw_mouse_down) {
                // Requeue so ImGui renders one frame with MouseDown=true before release.
                SDL_PushEvent(&ev);
                break;
            } else if (ev.type == SDL_CONTROLLERBUTTONDOWN) {
                prism_menu_push_event(&ev);
                saw_mouse_down = true;
            } else if (ev.type == SDL_CONTROLLERBUTTONUP && saw_mouse_down) {
                // Keep press visible to ImGui for at least one frame before release.
                SDL_PushEvent(&ev);
                break;
            } else if (ev.type == SDL_MOUSEMOTION || ev.type == SDL_MOUSEBUTTONUP ||
                       ev.type == SDL_MOUSEWHEEL || ev.type == SDL_WINDOWEVENT ||
                       ev.type == SDL_CONTROLLERBUTTONUP ||
                       ev.type == SDL_CONTROLLERAXISMOTION ||
                       ev.type == SDL_CONTROLLERDEVICEADDED ||
                       ev.type == SDL_CONTROLLERDEVICEREMOVED ||
                       ev.type == SDL_CONTROLLERDEVICEREMAPPED) {
                prism_menu_push_event(&ev);
            }
        }

        {
            std::lock_guard lock(g_swkbd_mu);
            if (g_swkbd_done) break;
        }
        if (prism_present_overlay_frame()) {
            SDL_Delay(2);
        } else {
            std::unique_lock lock(g_swkbd_mu);
            if (g_swkbd_done) break;
            if (g_swkbd_frames.load(std::memory_order_acquire) == 0 &&
                (SDL_GetTicks64() - start_ms) > 350) {
                timed_out = true;
                break;
            }
            g_swkbd_cv.wait_for(lock, std::chrono::milliseconds(16));
        }
    }

    g_swkbd_open.store(false, std::memory_order_release);
    SDL_StopTextInput();

    int result = 0;  // 1=ok, 0=cancel, -1=unavailable (fallback)
    {
        std::lock_guard lock(g_swkbd_mu);
        if (timed_out) {
            result = -1;
        } else if (g_swkbd_accepted) {
            snprintf(out, out_cap, "%s", g_swkbd_buf);
            result = 1;
        }
    }
    return result;
}

void prism_menu_push_event(const void* sdl_event) {
    if (!sdl_event) return;
    std::lock_guard lock(g_event_mu);
    if (g_pending_events.size() < 256) {
        g_pending_events.push_back(*static_cast<const SDL_Event*>(sdl_event));
    }
}

float prism_menu_master_volume(void) {
    load_settings_once();
    if (g_mute.load(std::memory_order_relaxed)) return 0.0f;
    return g_volume.load(std::memory_order_relaxed);
}

int prism_menu_operation_mode(void) {
    load_settings_once();
    return g_op_mode.load(std::memory_order_relaxed);
}

bool prism_menu_fullscreen(void) {
    load_settings_once();
    return g_fullscreen.load(std::memory_order_relaxed);
}

void prism_menu_set_fullscreen(bool fullscreen) {
    load_settings_once();
    g_fullscreen.store(fullscreen, std::memory_order_release);
    save_settings();
}

int prism_menu_window_width(void) {
    load_settings_once();
    return g_win_width.load(std::memory_order_relaxed);
}

int prism_menu_window_height(void) {
    load_settings_once();
    return g_win_height.load(std::memory_order_relaxed);
}

void prism_menu_set_window_size(int width, int height) {
    if (width < 320 || width > 7680 || height < 240 || height > 4320) return;
    load_settings_once();
    g_win_width.store(width, std::memory_order_release);
    g_win_height.store(height, std::memory_order_release);
    save_settings();
}

int prism_menu_render_scale(void) {
    load_settings_once();
    return g_render_scale.load(std::memory_order_relaxed);
}

float prism_menu_fsr_sharpness(void) {
    load_settings_once();
    return g_fsr_sharpness.load(std::memory_order_relaxed);
}

}  // extern "C"

namespace nvn::menu {

void draw_swkbd_ui(VkExtent2D extent) {
    ImGui::GetBackgroundDrawList()->AddRectFilled(
        ImVec2(0, 0), ImVec2((float)extent.width, (float)extent.height),
        IM_COL32(5, 7, 12, 198));
    const float scale = std::clamp(extent.height / 720.0f, 1.0f, 2.0f);
    const float w = std::clamp(extent.width * 0.52f, 520.0f * scale, 680.0f * scale);
    ImGui::SetNextWindowPos(ImVec2(extent.width * 0.5f, extent.height * 0.5f),
                            ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(w, 0.0f), ImGuiCond_Always);

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(24.0f * scale, 20.0f * scale));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 14.0f * scale);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.25f);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 7.0f * scale);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(6.0f * scale, 7.0f * scale));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.06f, 0.08f, 0.12f, 0.97f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.95f, 0.76f, 0.34f, 0.32f));
    ImGui::PushStyleColor(ImGuiCol_NavHighlight, ImVec4(0.96f, 0.78f, 0.36f, 0.95f));
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.14f, 0.17f, 0.24f, 1.00f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.22f, 0.27f, 0.36f, 1.00f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.30f, 0.35f, 0.46f, 1.00f));

    if (!ImGui::Begin("##prism_swkbd", nullptr,
                      ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                          ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                          ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoScrollbar)) {
        ImGui::End();
        ImGui::PopStyleColor(6);
        ImGui::PopStyleVar(6);
        return;
    }

    std::lock_guard lock(g_swkbd_mu);
    const size_t cur_len = strlen(g_swkbd_buf);

    // Header row: title + subtle length counter
    prism_ui::push_bold(g_fonts);
    ImGui::SetWindowFontScale(0.95f);
    ImGui::TextColored(prism_ui::kAccent, "ENTER NAME / TEXT");
    ImGui::SetWindowFontScale(1.0f);
    prism_ui::pop_bold(g_fonts);
    char cnt_buf[32];
    snprintf(cnt_buf, sizeof(cnt_buf), "%zu / %zu", cur_len, sizeof(g_swkbd_buf) - 1);
    float cnt_w = ImGui::CalcTextSize(cnt_buf).x;
    ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - cnt_w);
    ImGui::TextColored(prism_ui::kTextDim, "%s", cnt_buf);
    ImGui::Dummy(ImVec2(0.0f, 4.0f * scale));

    // Recessed text display with vertically centered bold text & blinking cursor
    const bool blink = ((SDL_GetTicks64() / 480) % 2) == 0;
    const float box_h = 52.0f * scale;
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.09f, 0.12f, 0.18f, 1.00f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.95f, 0.76f, 0.34f, 0.62f));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 9.0f * scale);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16.0f * scale, 0.0f));
    if (ImGui::BeginChild("##swkbd_display", ImVec2(-1.0f, box_h),
                          ImGuiChildFlags_Border, ImGuiWindowFlags_NoScrollbar)) {
        prism_ui::push_bold(g_fonts);
        ImGui::SetWindowFontScale(1.28f);
        const float text_h = ImGui::GetTextLineHeight();
        ImGui::SetCursorPosY(std::max(0.0f, (box_h - text_h) * 0.5f));
        ImGui::TextColored(ImVec4(0.97f, 0.98f, 1.00f, 1.00f), "%s", g_swkbd_buf);
        if (blink) {
            ImGui::SameLine(0.0f, 2.0f * scale);
            ImGui::TextColored(prism_ui::kAccent, "|");
        }
        ImGui::SetWindowFontScale(1.0f);
        prism_ui::pop_bold(g_fonts);
    }
    ImGui::EndChild();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(2);
    ImGui::Dummy(ImVec2(0.0f, 8.0f * scale));

    auto append_char = [&](char ch) {
        size_t len = strlen(g_swkbd_buf);
        if (len + 1 < sizeof(g_swkbd_buf)) {
            g_swkbd_buf[len] = ch;
            g_swkbd_buf[len + 1] = '\0';
        }
    };

    // Uniform-width keycaps based on 10-column row, shorter rows centered
    const float avail = ImGui::GetContentRegionAvail().x;
    const float gap = ImGui::GetStyle().ItemSpacing.x;
    const float kw = std::max(30.0f * scale, (avail - gap * 9.0f) / 10.0f);
    const float kh = 40.0f * scale;
    auto draw_row = [&](const char* lower, const char* upper) {
        const char* keys = g_swkbd_shift ? upper : lower;
        size_t n = strlen(keys);
        float row_w = kw * (float)n + gap * (float)(n - 1);
        float pad_x = std::max(0.0f, (avail - row_w) * 0.5f);
        if (pad_x > 0.5f) ImGui::SetCursorPosX(ImGui::GetCursorPosX() + pad_x);
        for (size_t i = 0; i < n; i++) {
            char lbl[4] = {keys[i], '\0', '\0', '\0'};
            if (ImGui::Button(lbl, ImVec2(kw, kh))) append_char(keys[i]);
            if (i + 1 < n) ImGui::SameLine();
        }
    };

    draw_row("1234567890", "1234567890");
    draw_row("qwertyuiop", "QWERTYUIOP");
    draw_row("asdfghjkl", "ASDFGHJKL");
    draw_row("zxcvbnm", "ZXCVBNM");
    ImGui::Dummy(ImVec2(0.0f, 3.0f * scale));

    // Utility row: SHIFT | SPACE (wider) | BACK | CLEAR
    const float util_unit = (avail - gap * 3.0f) / 5.0f;
    if (g_swkbd_shift) {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.76f, 0.56f, 0.18f, 1.00f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.88f, 0.67f, 0.25f, 1.00f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.68f, 0.49f, 0.14f, 1.00f));
    }
    if (ImGui::Button(g_swkbd_shift ? "SHIFT ON" : "SHIFT", ImVec2(util_unit, kh))) {
        g_swkbd_shift = !g_swkbd_shift;
    }
    if (g_swkbd_shift) ImGui::PopStyleColor(3);
    ImGui::SameLine();
    if (ImGui::Button("SPACE", ImVec2(util_unit * 2.0f, kh))) append_char(' ');
    ImGui::SameLine();
    if (ImGui::Button("BACK", ImVec2(util_unit, kh))) {
        size_t len = strlen(g_swkbd_buf);
        if (len > 0) g_swkbd_buf[len - 1] = '\0';
    }
    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.28f, 0.14f, 0.15f, 1.00f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.42f, 0.19f, 0.20f, 1.00f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.52f, 0.22f, 0.23f, 1.00f));
    if (ImGui::Button("CLEAR", ImVec2(util_unit, kh))) g_swkbd_buf[0] = '\0';
    ImGui::PopStyleColor(3);

    ImGui::Dummy(ImVec2(0.0f, 6.0f * scale));
    prism_ui::draw_row_divider(0.22f);
    ImGui::Dummy(ImVec2(0.0f, 6.0f * scale));

    const int swkbd_frame = g_swkbd_frames.load(std::memory_order_acquire);
    if (swkbd_frame >= 4) {
        if (ImGui::IsKeyPressed(ImGuiKey_GamepadStart, false)) {
            g_swkbd_done = true;
            g_swkbd_accepted = true;
            g_swkbd_cv.notify_all();
        } else if (ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false)) {
            g_swkbd_done = true;
            g_swkbd_accepted = false;
            g_swkbd_cv.notify_all();
        } else if (ImGui::IsKeyPressed(ImGuiKey_GamepadFaceLeft, false)) {
            size_t len = strlen(g_swkbd_buf);
            while (len > 0 && ((unsigned char)g_swkbd_buf[len - 1] & 0xC0) == 0x80) len--;
            if (len > 0) len--;
            g_swkbd_buf[len] = '\0';
        }
    }

    const float act_gap = 10.0f * scale;
    const float act_w = (avail - act_gap) * 0.5f;
    const float act_h = 42.0f * scale;
    if (ImGui::Button("Cancel (Esc)", ImVec2(act_w, act_h))) {
        g_swkbd_done = true;
        g_swkbd_accepted = false;
        g_swkbd_cv.notify_all();
    }
    ImGui::SameLine(0.0f, act_gap);
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.72f, 0.54f, 0.20f, 1.00f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.86f, 0.66f, 0.27f, 1.00f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.62f, 0.46f, 0.16f, 1.00f));
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.08f, 0.06f, 0.03f, 1.00f));
    if (g_swkbd_focus_input) {
        ImGui::SetKeyboardFocusHere();
        if (GImGui) GImGui->NavCursorVisible = true;
        g_swkbd_focus_input = false;
    }
    prism_ui::push_bold(g_fonts);
    if (ImGui::Button("OK (Enter)", ImVec2(act_w, act_h))) {
        g_swkbd_done = true;
        g_swkbd_accepted = true;
        g_swkbd_cv.notify_all();
    }
    prism_ui::pop_bold(g_fonts);
    ImGui::PopStyleColor(4);

    // Subtle footer hint
    ImGui::Dummy(ImVec2(0.0f, 2.0f * scale));
    const char* hint = "Enter: Confirm   •   Esc: Cancel   •   Start / B / X on Gamepad";
    ImGui::SetWindowFontScale(0.80f);
    float hint_w = ImGui::CalcTextSize(hint).x;
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, (avail - hint_w) * 0.5f));
    ImGui::TextColored(prism_ui::kTextDim, "%s", hint);
    ImGui::SetWindowFontScale(1.0f);

    ImGui::End();
    ImGui::PopStyleColor(6);
    ImGui::PopStyleVar(6);
}

void draw_turbo_badge(VkExtent2D extent, int turbo, bool paused) {
    const float scale = std::clamp(extent.height / 720.0f, 1.0f, 2.5f);
    const float pad = 16.0f * scale;
    const ImVec4 text_col = paused ? ImVec4(0.75f, 0.78f, 0.84f, 0.90f)
                                   : ImVec4(0.95f, 0.76f, 0.34f, 1.00f);
    const ImVec4 border_col = paused ? ImVec4(0.75f, 0.78f, 0.84f, 0.55f)
                                     : ImVec4(0.95f, 0.76f, 0.34f, 0.80f);
    ImGui::SetNextWindowPos(ImVec2((float)extent.width * 0.5f, pad), ImGuiCond_Always, ImVec2(0.5f, 0.0f));
    ImGui::SetNextWindowBgAlpha(paused ? 0.58f : 0.72f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.06f, 0.07f, 0.10f, paused ? 0.72f : 0.85f));
    ImGui::PushStyleColor(ImGuiCol_Border, border_col);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 8.0f * scale);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f * scale, 6.0f * scale));
    if (ImGui::Begin("##prism_turbo_badge", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                         ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                         ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoMove)) {
        ImGui::TextColored(text_col, "TURBO %dx", turbo);
    }
    ImGui::End();
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor(2);
}

void draw_toast(VkExtent2D extent, bool below_turbo) {
    std::string text;
    ImVec4 col;
    uint64_t until_ms = 0;
    {
        std::lock_guard lock(g_toast_mu);
        text = g_toast_text;
        col = g_toast_color;
        until_ms = g_toast_until_ms;
    }
    uint64_t now_ms = SDL_GetTicks64();
    if (text.empty() || now_ms >= until_ms) return;
    uint64_t rem = until_ms - now_ms;
    float alpha = (rem < 400) ? (float)rem / 400.0f : 1.0f;
    const float scale = std::clamp(extent.height / 720.0f, 1.0f, 2.5f);
    const float y = below_turbo ? (54.0f * scale) : (16.0f * scale);
    ImGui::SetNextWindowPos(ImVec2((float)extent.width * 0.5f, y), ImGuiCond_Always, ImVec2(0.5f, 0.0f));
    ImGui::SetNextWindowBgAlpha(0.76f * alpha);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.06f, 0.07f, 0.10f, 0.88f * alpha));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(col.x, col.y, col.z, 0.78f * alpha));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 8.0f * scale);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f * scale, 6.0f * scale));
    if (ImGui::Begin("##prism_toast", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                         ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                         ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoMove)) {
        ImGui::TextColored(ImVec4(col.x, col.y, col.z, alpha), "%s", text.c_str());
    }
    ImGui::End();
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor(2);
}

void record(VkCommandBuffer cmd, VkImage image, VkExtent2D extent, VkFormat format) {
    const bool swkbd_open = g_swkbd_open.load(std::memory_order_acquire);
    const bool menu_open = g_open.load(std::memory_order_acquire);
    const bool has_toast = !menu_open && !swkbd_open && has_active_toast();
    const PrismPlugin* plugin = prism_plugin_active();
    bool in_battle = g_in_battle.load(std::memory_order_relaxed);
    if (in_battle && !menu_open && !swkbd_open) {
        const int64_t last_ms = g_last_battle_tick_ms.load(std::memory_order_acquire);
        if (last_ms > 0 && (steady_now_ms() - last_ms) > 800) {
            g_in_battle.store(false, std::memory_order_release);
            if (plugin && plugin->on_battle_timeout) {
                plugin->on_battle_timeout();
            }
            in_battle = false;
        }
    }
    const bool held = g_turbo_held.load(std::memory_order_relaxed);
    const int64_t now_ms = steady_now_ms();
    const bool battle_paused = is_battle_pause_active(now_ms);
    const bool battle_menu_active = is_battle_menu_active(now_ms);
    const int64_t last_mm = g_last_map_menu_ms.load(std::memory_order_relaxed);
    const int64_t last_shop = g_last_shop_menu_ms.load(std::memory_order_relaxed);
    const bool field_menu_active =
        g_load_game_open.load(std::memory_order_relaxed) ||
        (last_mm > 0 && (now_ms - last_mm) < 120) ||
        (last_shop > 0 && (now_ms - last_shop) < 120);
    const bool show_turbo = !menu_open && !swkbd_open && is_turbo_enabled(in_battle, held);
    const bool turbo_paused = show_turbo &&
        (g_turbo_force_paused.load(std::memory_order_relaxed) ||
         is_turbo_paused_by_menu(in_battle, held));
    const int turbo_badge_speed = show_turbo ? configured_turbo_speed(in_battle) : 1;
    const bool has_atb = !menu_open && !swkbd_open && !battle_paused && in_battle && plugin && plugin->has_enemy_overlay && plugin->has_enemy_overlay();
    const bool has_treasure = !menu_open && !swkbd_open && !battle_paused && !battle_menu_active && plugin && plugin->has_treasure_overlay && plugin->has_treasure_overlay(in_battle, field_menu_active);
    const bool has_debug = !menu_open && !swkbd_open && plugin && plugin->has_debug_overlay && plugin->has_debug_overlay();
    if (!menu_open && !swkbd_open && !show_turbo && !has_toast && !has_atb && !has_treasure && !has_debug) {
        // Keep queue empty while closed
        std::lock_guard lock(g_event_mu);
        g_pending_events.clear();
        return;
    }

    load_settings_once();
    VkContext* c = vk();
    SDL_Window* win = hle_vi_get_window();
    if (!c || !win || !image || extent.width == 0 || extent.height == 0) return;

    std::lock_guard vk_lock(g_vk_mu);
    if (!ensure_imgui_locked(c, win, format, 3)) return;

    ImageTarget* target = get_target_locked(c->device, image, extent, format);
    if (!target) return;

    // Drain queued SDL events on the render thread
    std::vector<SDL_Event> events;
    {
        std::lock_guard lock(g_event_mu);
        events.swap(g_pending_events);
    }
    if (menu_open || swkbd_open) {
        for (const SDL_Event& ev : events) {
            ImGui_ImplSDL2_ProcessEvent(&ev);
        }
    }

    const float scale = std::clamp(extent.height / 720.0f, 1.0f, 2.5f);
    if (std::fabs(scale - g_last_scale) > 0.05f) {
        apply_style(scale);
        g_last_scale = scale;
    }

    ImGui_ImplVulkan_NewFrame();
    ImGui_ImplSDL2_NewFrame();
    ImGui::NewFrame();

    if (swkbd_open) {
        g_swkbd_frames.fetch_add(1, std::memory_order_release);
        draw_swkbd_ui(extent);
    } else if (menu_open) {
        draw_menu_ui(win, extent);
    } else {
        if (show_turbo) draw_turbo_badge(extent, turbo_badge_speed, turbo_paused);
        if (has_toast) draw_toast(extent, show_turbo);
        if (has_treasure && plugin->draw_treasure_badge) plugin->draw_treasure_badge(extent, field_menu_active);
        if (has_atb && plugin->draw_enemy_overlays) plugin->draw_enemy_overlays(extent);
        if (has_debug && plugin->draw_debug_overlay) plugin->draw_debug_overlay(extent, in_battle);
    }

    ImGui::Render();
    ImDrawData* draw_data = ImGui::GetDrawData();
    if (!draw_data || draw_data->CmdListsCount == 0) return;

    image_barrier(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                  VK_ACCESS_TRANSFER_WRITE_BIT,
                  VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                  VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);

    VkRenderPassBeginInfo rpbi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    rpbi.renderPass = g_render_pass;
    rpbi.framebuffer = target->fb;
    rpbi.renderArea = {{0, 0}, extent};
    vkCmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);

    ImGui_ImplVulkan_RenderDrawData(draw_data, cmd);

    vkCmdEndRenderPass(cmd);
}

void reset() {
    std::lock_guard vk_lock(g_vk_mu);
    VkContext* c = vk();
    if (!c) return;
    destroy_targets_locked(c->device);
    g_fb_extent = {};
}

void shutdown() {
    std::lock_guard vk_lock(g_vk_mu);
    VkContext* c = vk();
    if (c) {
        destroy_targets_locked(c->device);
    }
    if (g_imgui_init) {
        if (c) {
            std::lock_guard queue_lock(vk_queue_mutex());
            vkQueueWaitIdle(c->queue);
        }
        ImGui_ImplVulkan_Shutdown();
        ImGui_ImplSDL2_Shutdown();
        ImGui::DestroyContext();
        g_imgui_init = false;
    }
    if (c && g_render_pass) {
        vkDestroyRenderPass(c->device, g_render_pass, nullptr);
        g_render_pass = VK_NULL_HANDLE;
    }
    g_rp_format = VK_FORMAT_UNDEFINED;
    g_fb_extent = {};
}

}  // namespace nvn::menu
