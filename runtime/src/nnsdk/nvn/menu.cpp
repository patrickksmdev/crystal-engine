#include "nnsdk/nvn/menu.h"
#include "nnsdk/nvn/postprocess.h"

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
SDL_Window* hle_vi_get_window(void);
void hle_vi_toggle_fullscreen(void);
void hle_vi_set_window_size(int width, int height);
const char* crystal_fs_mods_dir(void);
int crystal_fs_mod_count(void);
const char* crystal_fs_mod_name(int index);
bool crystal_fs_mod_enabled(int index);
void crystal_fs_mod_set_enabled(int index, bool enabled);
uint64_t crystal_fs_mod_hit_count(int index);
void crystal_fs_reload_mods(void);
bool crystal_present_overlay_frame(void);
}

namespace {

std::atomic<bool> g_open{false};
std::atomic<bool> g_settings_loaded{false};
std::atomic<float> g_volume{1.0f};
std::atomic<bool> g_mute{false};
std::atomic<int> g_op_mode{1};  // 1 = Docked, 0 = Handheld
std::atomic<bool> g_fullscreen{true};
std::atomic<int> g_win_width{1280};
std::atomic<int> g_win_height{720};
std::atomic<int> g_render_scale{0};  // reserved
std::atomic<float> g_fsr_sharpness{0.25f};  // RCAS attenuation in stops (0.0 = sharpest, 1.0 = softest)
std::atomic<int> g_turbo_speed{2};          // configured turbo multiplier (2..4)
std::atomic<int> g_turbo_pad_bind{1};       // 0=Off, 1=Back+R, 2=Back+L, 3=L3, 4=R3
std::atomic<bool> g_turbo_toggle{false};    // toggled with F2 / menu checkbox
std::atomic<bool> g_turbo_held{false};      // held with F3
std::atomic<bool> g_ff5_master_passives{false};  // FF5: keep mastered job passives on all jobs
std::atomic<bool> g_ff5_master_stats{false};     // FF5: keep mastered job stat bonuses on all jobs
std::atomic<bool> g_ff5_all_equip{false};        // FF5: allow all equipment on all jobs
std::atomic<bool> g_ff5_free_commands{false};    // FF5: free command slots (experimental)
std::atomic<bool> g_enemy_atb{false};            // FF4/FF5/FF6: show world-space enemy ATB bars
std::atomic<bool> g_enemy_hp{false};             // FF4/FF5/FF6: show world-space enemy HP bars
std::atomic<bool> g_enemy_hp_text{false};        // FF4/FF5/FF6: show enemy HP numbers above bar
std::atomic<bool> g_require_libra{false};        // FF4/FF5/FF6: hide HP info until Libra/Scan is used
std::atomic<bool> g_libra_bestiary{false};       // FF4/FF5/FF6: also reveal monsters unlocked in Bestiary
std::atomic<bool> g_enemy_weak{false};           // FF1-FF6: show enemy elemental weaknesses
std::atomic<bool> g_enemy_status{false};         // FF1-FF6: show enemy active status icons
std::atomic<bool> g_enemy_loot{false};           // FF1-FF6: show enemy steal/drop items
std::atomic<bool> g_enemy_blue{false};           // FF5/FF6: indicate Blue Magic / Lore enemies
std::atomic<bool> g_drop_100{false};             // FF1-FF6: force 100% monster drop rate
std::atomic<bool> g_steal_100{false};            // FF3-FF6: force 100% steal success rate
std::atomic<float> g_exp_mult{1.0f};             // FF1-FF6: EXP multiplier (0.0x .. 8.0x)
std::atomic<float> g_gil_mult{1.0f};             // FF1-FF6: Gil multiplier (0.0x .. 8.0x)
std::atomic<float> g_abp_mult{1.0f};             // FF5/FF6: ABP/AP multiplier (0.0x .. 8.0x)
std::atomic<float> g_enc_mult{1.0f};             // FF1-FF6: random encounter rate (0.5x .. 4.0x)
std::atomic<bool> g_auto_turbo_battle{false};    // FF1-FF6: auto-enable turbo during battle
std::atomic<int> g_post_shader{0};              // 0=Off, 1=Sharp Bilinear, 2=CRT Scanlines, 3=Warm LCD
std::atomic<float> g_post_shader_intensity{0.65f};
std::atomic<bool> g_skip_logos{false};           // FF1-FF6: skip Square Enix / copyright splash logos
std::atomic<bool> g_treasure_overlay{false};     // FF1-FF6: show area chest counter mini-overlay
std::atomic<bool> g_bestiary_overlay{false};     // FF1-FF6: show area bestiary counter mini-overlay
std::atomic<bool> g_in_battle{false};            // set by game-thread BattleProgressATB hooks
std::mutex g_treasure_mu;
CrystalTreasureSnapshot g_treasure_snap{};
std::mutex g_bestiary_mu;
CrystalBestiarySnapshot g_bestiary_snap{};
std::mutex g_atb_mu;
CrystalEnemyAtbEntry g_atb_entries[CRYSTAL_MAX_ENEMY_ATB];
int g_atb_count = 0;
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
    const char* d = getenv("CRYSTAL_DATA");
    if (!d || !d[0]) d = getenv("NIER_DATA");
    return (d && d[0]) ? std::string(d) : std::string(".");
}

std::string ini_path() {
    return data_dir() + "/crystal_settings.ini";
}

std::string game_ini_path() {
    if (g_game_profile && g_game_profile->id && g_game_profile->id[0]) {
        return data_dir() + "/crystal_settings_" + std::string(g_game_profile->id) + ".ini";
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
                } else if (key == "post_shader") {
                    int m = std::clamp(atoi(val), 0, 3);
                    g_post_shader.store(m, std::memory_order_relaxed);
                    nvn::postprocess::set_mode(m);
                } else if (key == "post_shader_intensity") {
                    float it = std::clamp((float)strtof(val, nullptr), 0.0f, 1.0f);
                    g_post_shader_intensity.store(it, std::memory_order_relaxed);
                    nvn::postprocess::set_intensity(it);
                } else if (key == "turbo_speed") {
                    int ts = atoi(val);
                    g_turbo_speed.store(std::clamp(ts, 2, 4), std::memory_order_relaxed);
                } else if (key == "turbo_pad_bind") {
                    int tb = atoi(val);
                    g_turbo_pad_bind.store(std::clamp(tb, 0, 4), std::memory_order_relaxed);
                } else if (key == "skip_logos") {
                    g_skip_logos.store(atoi(val) != 0, std::memory_order_relaxed);
                }
            }
            if (load_mods) {
                if (key == "ff5_master_passives") {
                    g_ff5_master_passives.store(atoi(val) != 0, std::memory_order_relaxed);
                } else if (key == "ff5_master_stats") {
                    g_ff5_master_stats.store(atoi(val) != 0, std::memory_order_relaxed);
                } else if (key == "ff5_all_equip") {
                    g_ff5_all_equip.store(atoi(val) != 0, std::memory_order_relaxed);
                } else if (key == "ff5_free_commands") {
                    g_ff5_free_commands.store(atoi(val) != 0, std::memory_order_relaxed);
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
                } else if (key == "treasure_overlay") {
                    g_treasure_overlay.store(atoi(val) != 0, std::memory_order_relaxed);
                } else if (key == "bestiary_overlay") {
                    g_bestiary_overlay.store(atoi(val) != 0, std::memory_order_relaxed);
                } else if (key == "drop_100") {
                    g_drop_100.store(atoi(val) != 0, std::memory_order_relaxed);
                } else if (key == "steal_100") {
                    g_steal_100.store(atoi(val) != 0, std::memory_order_relaxed);
                } else if (key == "exp_mult") {
                    g_exp_mult.store(std::clamp((float)atof(val), 0.0f, 8.0f), std::memory_order_relaxed);
                } else if (key == "gil_mult") {
                    g_gil_mult.store(std::clamp((float)atof(val), 0.0f, 8.0f), std::memory_order_relaxed);
                } else if (key == "abp_mult") {
                    g_abp_mult.store(std::clamp((float)atof(val), 0.0f, 8.0f), std::memory_order_relaxed);
                } else if (key == "enc_mult") {
                    g_enc_mult.store(std::clamp((float)atof(val), 0.5f, 4.0f), std::memory_order_relaxed);
                } else if (key == "auto_turbo_battle") {
                    g_auto_turbo_battle.store(atoi(val) != 0, std::memory_order_relaxed);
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
        fprintf(f, "post_shader=%d\n", g_post_shader.load(std::memory_order_relaxed));
        fprintf(f, "post_shader_intensity=%.2f\n", g_post_shader_intensity.load(std::memory_order_relaxed));
        fprintf(f, "turbo_speed=%d\n", g_turbo_speed.load(std::memory_order_relaxed));
        fprintf(f, "turbo_pad_bind=%d\n", g_turbo_pad_bind.load(std::memory_order_relaxed));
        fprintf(f, "skip_logos=%d\n", g_skip_logos.load(std::memory_order_relaxed) ? 1 : 0);
        fclose(f);
    }
    if (FILE* f = fopen(game_p.c_str(), "wb")) {
        fprintf(f, "ff5_master_passives=%d\n", g_ff5_master_passives.load(std::memory_order_relaxed) ? 1 : 0);
        fprintf(f, "ff5_master_stats=%d\n", g_ff5_master_stats.load(std::memory_order_relaxed) ? 1 : 0);
        fprintf(f, "ff5_all_equip=%d\n", g_ff5_all_equip.load(std::memory_order_relaxed) ? 1 : 0);
        fprintf(f, "ff5_free_commands=%d\n", g_ff5_free_commands.load(std::memory_order_relaxed) ? 1 : 0);
        fprintf(f, "enemy_atb=%d\n", g_enemy_atb.load(std::memory_order_relaxed) ? 1 : 0);
        fprintf(f, "enemy_hp=%d\n", g_enemy_hp.load(std::memory_order_relaxed) ? 1 : 0);
        fprintf(f, "enemy_hp_text=%d\n", g_enemy_hp_text.load(std::memory_order_relaxed) ? 1 : 0);
        fprintf(f, "require_libra=%d\n", g_require_libra.load(std::memory_order_relaxed) ? 1 : 0);
        fprintf(f, "libra_bestiary=%d\n", g_libra_bestiary.load(std::memory_order_relaxed) ? 1 : 0);
        fprintf(f, "enemy_weak=%d\n", g_enemy_weak.load(std::memory_order_relaxed) ? 1 : 0);
        fprintf(f, "enemy_status=%d\n", g_enemy_status.load(std::memory_order_relaxed) ? 1 : 0);
        fprintf(f, "enemy_loot=%d\n", g_enemy_loot.load(std::memory_order_relaxed) ? 1 : 0);
        fprintf(f, "enemy_blue=%d\n", g_enemy_blue.load(std::memory_order_relaxed) ? 1 : 0);
        fprintf(f, "treasure_overlay=%d\n", g_treasure_overlay.load(std::memory_order_relaxed) ? 1 : 0);
        fprintf(f, "bestiary_overlay=%d\n", g_bestiary_overlay.load(std::memory_order_relaxed) ? 1 : 0);
        fprintf(f, "drop_100=%d\n", g_drop_100.load(std::memory_order_relaxed) ? 1 : 0);
        fprintf(f, "steal_100=%d\n", g_steal_100.load(std::memory_order_relaxed) ? 1 : 0);
        fprintf(f, "exp_mult=%.2f\n", g_exp_mult.load(std::memory_order_relaxed));
        fprintf(f, "gil_mult=%.2f\n", g_gil_mult.load(std::memory_order_relaxed));
        fprintf(f, "abp_mult=%.2f\n", g_abp_mult.load(std::memory_order_relaxed));
        fprintf(f, "enc_mult=%.2f\n", g_enc_mult.load(std::memory_order_relaxed));
        fprintf(f, "auto_turbo_battle=%d\n", g_auto_turbo_battle.load(std::memory_order_relaxed) ? 1 : 0);
        fclose(f);
    }
}

int g_active_tab = 0;  // 0=Video, 1=Audio, 2=Mods
crystal_ui::UiFonts g_fonts{};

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
    c[ImGuiCol_Text] = crystal_ui::kText;
    c[ImGuiCol_TextDisabled] = crystal_ui::kTextMuted;
    c[ImGuiCol_FrameBg] = ImVec4(0.13f, 0.16f, 0.22f, 1.00f);
    c[ImGuiCol_FrameBgHovered] = ImVec4(0.19f, 0.24f, 0.33f, 1.00f);
    c[ImGuiCol_FrameBgActive] = ImVec4(0.24f, 0.30f, 0.42f, 1.00f);
    c[ImGuiCol_Button] = ImVec4(0.14f, 0.18f, 0.25f, 0.95f);
    c[ImGuiCol_ButtonHovered] = ImVec4(0.22f, 0.28f, 0.40f, 1.00f);
    c[ImGuiCol_ButtonActive] = ImVec4(0.28f, 0.36f, 0.52f, 1.00f);
    c[ImGuiCol_Header] = ImVec4(0.18f, 0.23f, 0.33f, 1.00f);
    c[ImGuiCol_HeaderHovered] = ImVec4(0.24f, 0.30f, 0.42f, 1.00f);
    c[ImGuiCol_HeaderActive] = ImVec4(0.29f, 0.36f, 0.50f, 1.00f);
    c[ImGuiCol_CheckMark] = crystal_ui::kAccent;
    c[ImGuiCol_SliderGrab] = crystal_ui::kAccentDim;
    c[ImGuiCol_SliderGrabActive] = crystal_ui::kAccent;
    c[ImGuiCol_PlotHistogram] = crystal_ui::kAccent;
    c[ImGuiCol_Separator] = ImVec4(0.32f, 0.38f, 0.52f, 0.24f);
    c[ImGuiCol_TitleBg] = ImVec4(0.06f, 0.07f, 0.10f, 1.00f);
    c[ImGuiCol_TitleBgActive] = ImVec4(0.06f, 0.07f, 0.10f, 1.00f);
    c[ImGuiCol_ScrollbarBg] = ImVec4(0.05f, 0.06f, 0.09f, 0.40f);
    c[ImGuiCol_ScrollbarGrab] = ImVec4(0.34f, 0.39f, 0.49f, 0.72f);
    c[ImGuiCol_ScrollbarGrabHovered] = crystal_ui::kAccentDim;
    c[ImGuiCol_ScrollbarGrabActive] = crystal_ui::kAccent;

    s.ScaleAllSizes(scale);
    ImGui::GetIO().FontGlobalScale = g_fonts.font_scale(scale);
}

void draw_section_label(const char* title, float scale, bool restart_all = false) {
    crystal_ui::push_bold(g_fonts);
    ImGui::SetWindowFontScale(0.86f);
    ImGui::TextColored(crystal_ui::kAccent, "%s", title);
    ImGui::SetWindowFontScale(1.0f);
    crystal_ui::pop_bold(g_fonts);
    if (restart_all) {
        ImGui::SameLine(0.0f, 8.0f * scale);
        crystal_ui::draw_badge("Restart", IM_COL32(238, 175, 62, 42), IM_COL32(246, 198, 102, 240), scale, 0.76f);
    }
    ImGui::Spacing();
    crystal_ui::draw_row_divider(0.24f);
    ImGui::Dummy(ImVec2(0, 6.0f * scale));
}

void draw_desc(const char* text) {
    ImGui::SetWindowFontScale(0.90f);
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextColored(crystal_ui::kTextMuted, "%s", text);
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
    crystal_ui::draw_setting_label_col(title, desc, needs_restart, g_fonts, left_w, scale);
    float end_y = ImGui::GetCursorPosY();

    ImGui::SetCursorPos(ImVec2(start_x + avail - ctrl_w,
                               row_y + std::max(0.0f, ((end_y - row_y) - 32.0f * scale) * 0.5f)));
    ImGui::SetNextItemWidth(ctrl_w);
    if (ImGui::SliderFloat(id, val, min_v, max_v, fmt)) {
        *changed_out = true;
    }

    ImGui::SetCursorPos(ImVec2(start_x, std::max(end_y, row_y + 36.0f * scale) + 6.0f * scale));
    if (divider_after) {
        crystal_ui::draw_row_divider();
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
    crystal_ui::draw_setting_label_col(title, desc, needs_restart, g_fonts, left_w, scale);
    float end_y = ImGui::GetCursorPosY();

    ImGui::SetCursorPos(ImVec2(start_x + avail - ctrl_w,
                               row_y + std::max(0.0f, ((end_y - row_y) - 32.0f * scale) * 0.5f)));
    ImGui::SetNextItemWidth(ctrl_w);
    bool changed = ImGui::Combo(id, cur_idx, items, count);

    ImGui::SetCursorPos(ImVec2(start_x, std::max(end_y, row_y + 36.0f * scale) + 6.0f * scale));
    if (divider_after) {
        crystal_ui::draw_row_divider();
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
    g_fonts = crystal_ui::load_ui_fonts();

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
    // Stronger dark scrim over the game frame so menus stay crisp and readable.
    ImGui::GetBackgroundDrawList()->AddRectFilled(ImVec2(0, 0), ImVec2((float)extent.width, (float)extent.height),
                                                  IM_COL32(5, 7, 11, 212));

    const float scale = std::clamp(extent.height / 720.0f, 1.0f, 2.0f);
    const float margin = 28.0f * scale;
    const float max_w = std::max(320.0f, static_cast<float>(extent.width) - margin * 2.0f);
    const float max_h = std::max(240.0f, static_cast<float>(extent.height) - margin * 2.0f);
    const float w = std::min(max_w, std::clamp(extent.width * 0.72f, 680.0f * scale, 960.0f * scale));
    const float h = std::min(max_h, std::clamp(extent.height * 0.78f, 460.0f * scale, 650.0f * scale));
    const ImVec2 win_pos((extent.width - w) * 0.5f, (extent.height - h) * 0.5f);
    ImGui::SetNextWindowPos(win_pos, ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(w, h), ImGuiCond_Always);

    bool open = g_open.load(std::memory_order_relaxed);
    if (!ImGui::Begin("##crystal_engine_overlay", &open,
                      ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize |
                          ImGuiWindowFlags_NoMove)) {
        ImGui::End();
        if (!open) crystal_menu_close();
        return;
    }

    const float sidebar_w = 198.0f * scale;
    const float footer_h = 52.0f * scale;
    const float body_h = h - footer_h;

    const char* tabs[] = {"Video", "Audio", "Mods"};

    // Left navigation rail
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.048f, 0.058f, 0.088f, 0.99f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16.0f * scale, 20.0f * scale));
    ImGui::BeginChild("##sidebar", ImVec2(sidebar_w, body_h), ImGuiChildFlags_AlwaysUseWindowPadding);
    crystal_ui::push_bold(g_fonts);
    ImGui::SetWindowFontScale(1.04f);
    ImGui::TextColored(crystal_ui::kAccent, "CRYSTAL-ENGINE");
    ImGui::SetWindowFontScale(1.0f);
    crystal_ui::pop_bold(g_fonts);
    ImGui::SetWindowFontScale(0.86f);
    ImGui::TextColored(crystal_ui::kTextDim, "%s",
                       (g_game_profile && g_game_profile->name) ? g_game_profile->name : "Pixel Remaster");
    ImGui::TextColored(crystal_ui::kTextDim, "Settings • %s", CRYSTAL_ENGINE_VERSION);
    ImGui::SetWindowFontScale(1.0f);
    ImGui::Spacing();
    crystal_ui::draw_row_divider(0.24f);
    ImGui::Dummy(ImVec2(0, 6.0f * scale));

    int next_tab = g_active_tab;
    const float btn_w = sidebar_w - 32.0f * scale;
    const float btn_h = 40.0f * scale;
    for (int i = 0; i < 3; ++i) {
        if (g_active_tab == i) crystal_ui::push_bold(g_fonts);
        if (draw_nav_button(tabs[i], g_active_tab == i, btn_w, btn_h)) {
            next_tab = i;
        }
        if (g_active_tab == i) crystal_ui::pop_bold(g_fonts);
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
    if (next_tab != g_active_tab) {
        g_active_tab = next_tab;
        ImGui::SetScrollY(0.0f);
    }

    // Active tab header
    crystal_ui::push_bold(g_fonts);
    ImGui::SetWindowFontScale(1.36f);
    ImGui::TextColored(crystal_ui::kText, "%s", tabs[g_active_tab]);
    ImGui::SetWindowFontScale(1.0f);
    crystal_ui::pop_bold(g_fonts);
    ImGui::Dummy(ImVec2(0, 8.0f * scale));

    if (g_active_tab == 0) {
        // DISPLAY CARD
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18.0f * scale, 14.0f * scale));
        ImGui::BeginChild("##card_display", ImVec2(0, 0),
                          ImGuiChildFlags_Border | ImGuiChildFlags_AutoResizeY);
        draw_section_label("DISPLAY", scale);

        Uint32 flags = win ? SDL_GetWindowFlags(win) : 0;
        bool is_fs = (flags & (SDL_WINDOW_FULLSCREEN | SDL_WINDOW_FULLSCREEN_DESKTOP)) != 0;
        if (crystal_ui::setting_toggle_row("##m_fs", "Fullscreen Borderless",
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
            crystal_ui::draw_setting_label_col("Window Resolution", swap_info, false, g_fonts, left_w, scale);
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
                          ImGuiChildFlags_Border | ImGuiChildFlags_AutoResizeY);
        draw_section_label("PERFORMANCE & IMAGE QUALITY", scale);

        bool show_fps = !flag_exists("sin_fps");
        if (crystal_ui::setting_toggle_row("##m_fps", "Show FPS Counter",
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
            g_fsr_sharpness.store(stops, std::memory_order_release);
            save_settings();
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
                float it = std::clamp(post_pct / 100.0f, 0.0f, 1.0f);
                g_post_shader_intensity.store(it, std::memory_order_release);
                nvn::postprocess::set_intensity(it);
                save_settings();
            }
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
                          ImGuiChildFlags_Border | ImGuiChildFlags_AutoResizeY);
        draw_section_label("AUDIO OUTPUT", scale);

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
        if (crystal_ui::setting_toggle_row("##m_mute", "Mute Audio",
                                           "Silences all game audio immediately without losing your volume level.",
                                           &mute, false, g_fonts, scale, false)) {
            g_mute.store(mute, std::memory_order_release);
            save_settings();
        }
        ImGui::EndChild();
        ImGui::PopStyleVar();
    } else if (g_active_tab == 2) {
        // TURBO MODE CARD (moved from Video tab, grouped with Auto-Turbo in Battle)
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18.0f * scale, 14.0f * scale));
        ImGui::BeginChild("##card_turbo", ImVec2(0, 0),
                          ImGuiChildFlags_Border | ImGuiChildFlags_AutoResizeY);
        draw_section_label("TURBO MODE", scale, false);

        bool turbo_on = g_turbo_toggle.load(std::memory_order_relaxed);
        if (crystal_ui::setting_toggle_row("##m_turbo", "Enable Turbo",
                                           "Fast-forward gameplay using F2 (toggle) or hold F3.",
                                           &turbo_on, false, g_fonts, scale)) {
            g_turbo_toggle.store(turbo_on, std::memory_order_release);
            NVN_LOG("[turbo] %s (x%d)\n", turbo_on ? "ON" : "OFF",
                    std::clamp(g_turbo_speed.load(std::memory_order_relaxed), 2, 4));
        }

        if (g_game_profile && (g_game_profile->atb_update_gauge != 0 || g_game_profile->turn_update != 0)) {
            bool auto_turbo = g_auto_turbo_battle.load(std::memory_order_relaxed);
            if (crystal_ui::setting_toggle_row(
                    "##auto_turbo_battle",
                    "Auto-Turbo in Battle",
                    "Automatically enable configured Turbo speed during battles and return to 1x afterwards.",
                    &auto_turbo, false, g_fonts, scale, true)) {
                g_auto_turbo_battle.store(auto_turbo, std::memory_order_release);
                save_settings();
            }
        }
        {
            bool skip_logos = g_skip_logos.load(std::memory_order_relaxed);
            if (crystal_ui::setting_toggle_row(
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
        if (draw_combo_row("##m_turbo_spd", "Turbo Speed",
                           "Target speed multiplier when Turbo is active.",
                           &turbo_idx, turbo_labels, 3, false, scale)) {
            g_turbo_speed.store(turbo_idx + 2, std::memory_order_release);
            save_settings();
        }

        int pad_bind = std::clamp(g_turbo_pad_bind.load(std::memory_order_relaxed), 0, 4);
        const char* pad_labels[] = {"Disabled", "Back + R (Minus + RB)", "Back + L (Minus + LB)",
                                    "L3 (Left Stick)", "R3 (Right Stick)"};
        if (draw_combo_row("##m_turbo_pad", "Controller Turbo Hotkey",
                           "Selected button/combo is masked from the game while active.",
                           &pad_bind, pad_labels, 5, false, scale, false)) {
            g_turbo_pad_bind.store(pad_bind, std::memory_order_release);
            save_settings();
        }
        ImGui::EndChild();
        ImGui::PopStyleVar();
        ImGui::Spacing();

        if (g_game_profile && g_game_profile->cheat_get_exp != 0) {
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18.0f * scale, 14.0f * scale));
            ImGui::BeginChild("##card_reward_mults", ImVec2(0, 0),
                              ImGuiChildFlags_Border | ImGuiChildFlags_AutoResizeY);
            draw_section_label("CHEATS", scale, false);
            static const float kMultSteps[] = {0.0f, 0.5f, 1.0f, 2.0f, 4.0f, 8.0f};
            static const char* kMultLabels[] = {"0x", "0.5x", "1x", "2x", "4x", "8x"};
            auto mult_row = [&](const char* id, const char* title, const char* desc,
                                std::atomic<float>& target, bool divider) {
                float cur = target.load(std::memory_order_relaxed);
                int idx = 2;  // default 1x
                for (int i = 0; i < 6; i++) {
                    if (std::fabs(cur - kMultSteps[i]) < 0.05f) {
                        idx = i;
                        break;
                    }
                }
                const float avail_w = ImGui::GetContentRegionAvail().x;
                const float ctrl_w = 110.0f * scale;
                crystal_ui::draw_setting_label_col(title, desc, false, g_fonts, avail_w - ctrl_w - 12.0f * scale, scale);
                ImGui::SameLine(avail_w - ctrl_w);
                ImGui::SetNextItemWidth(ctrl_w);
                if (ImGui::Combo(id, &idx, kMultLabels, 6)) {
                    target.store(kMultSteps[std::clamp(idx, 0, 5)], std::memory_order_release);
                    save_settings();
                }
                if (divider) ImGui::Separator();
            };
            mult_row("##exp_mult", "EXP Multiplier",
                     "Multiply post-battle EXP (use 0x for low-level challenge).", g_exp_mult, true);
            mult_row("##gil_mult", "Gil Multiplier",
                     "Multiply post-battle Gil rewards.", g_gil_mult, true);
            if (strcmp(g_game_profile->id, "ff5") == 0) {
                mult_row("##abp_mult", "ABP Multiplier",
                         "Multiply post-battle ABP rewards.", g_abp_mult, true);
            } else if (strcmp(g_game_profile->id, "ff6") == 0) {
                mult_row("##abp_mult", "Magic AP Multiplier",
                         "Multiply post-battle Magic AP rewards.", g_abp_mult, true);
            }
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
                crystal_ui::draw_setting_label_col(
                    "Encounter Rate",
                    "Scale random encounter rate when in-game encounters are ON (FF I - VI).",
                    false, g_fonts, avail_w - ctrl_w - 12.0f * scale, scale);
                ImGui::SameLine(avail_w - ctrl_w);
                ImGui::SetNextItemWidth(ctrl_w);
                if (ImGui::Combo("##enc_mult", &eidx, kEncLabels, 4)) {
                    g_enc_mult.store(kEncSteps[std::clamp(eidx, 0, 3)], std::memory_order_release);
                    save_settings();
                }
                ImGui::Separator();
            }
            bool drop_100 = g_drop_100.load(std::memory_order_relaxed);
            if (crystal_ui::setting_toggle_row(
                    "##drop_100",
                    "Always Drop Items (100%)",
                    "Guarantee item drops from defeated monsters that have a drop table (FF I - VI).",
                    &drop_100, false, g_fonts, scale, g_game_profile->steal_item_fn != 0)) {
                g_drop_100.store(drop_100, std::memory_order_release);
                save_settings();
            }
            if (g_game_profile->steal_item_fn != 0) {
                bool steal_100 = g_steal_100.load(std::memory_order_relaxed);
                bool steal_exp = strcmp(g_game_profile->id, "ff3") == 0 ||
                                 strcmp(g_game_profile->id, "ff4") == 0;
                const char *steal_label = steal_exp
                    ? "Always Steal (100%) [Experimental]"
                    : "Always Steal (100%)";
                const char *steal_desc = steal_exp
                    ? "Guarantee Steal success and prioritize rare steals (experimental / untested in FF III & IV)."
                    : "Guarantee Steal success and prioritize rare steals when available (FF III - VI).";
                if (crystal_ui::setting_toggle_row(
                        "##steal_100",
                        steal_label,
                        steal_desc,
                        &steal_100, false, g_fonts, scale, false)) {
                    g_steal_100.store(steal_100, std::memory_order_release);
                    save_settings();
                }
            }
            ImGui::EndChild();
            ImGui::PopStyleVar();
            ImGui::Spacing();
        }
        if (g_game_profile && (g_game_profile->atb_update_gauge != 0 || g_game_profile->turn_update != 0)) {
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18.0f * scale, 14.0f * scale));
            ImGui::BeginChild("##card_battle_ui", ImVec2(0, 0),
                              ImGuiChildFlags_Border | ImGuiChildFlags_AutoResizeY);
            draw_section_label("UI OVERLAYS", scale, false);
            if (g_game_profile->atb_update_gauge != 0) {
                bool enemy_atb = g_enemy_atb.load(std::memory_order_relaxed);
                if (crystal_ui::setting_toggle_row(
                        "##enemy_atb",
                        "Show Enemy ATB Bars",
                        "Display an ATB gauge beneath each enemy in battle (FF IV / V / VI).",
                        &enemy_atb, false, g_fonts, scale, true)) {
                    g_enemy_atb.store(enemy_atb, std::memory_order_release);
                    if (!enemy_atb && !g_enemy_hp.load(std::memory_order_relaxed)) crystal_enemy_atb_clear();
                    save_settings();
                }
            }
            bool enemy_hp = g_enemy_hp.load(std::memory_order_relaxed);
            if (crystal_ui::setting_toggle_row(
                    "##enemy_hp",
                    "Show Enemy HP Bars",
                    "Display an HP gauge beneath each enemy in battle (FF I - VI).",
                    &enemy_hp, false, g_fonts, scale, enemy_hp || (g_game_profile->weak_vtable_off != 0))) {
                g_enemy_hp.store(enemy_hp, std::memory_order_release);
                if (!enemy_hp && !g_enemy_atb.load(std::memory_order_relaxed) &&
                    !g_enemy_weak.load(std::memory_order_relaxed)) {
                    crystal_enemy_atb_clear();
                }
                save_settings();
            }
            if (enemy_hp) {
                ImGui::Indent(20.0f * scale);
                bool enemy_hp_text = g_enemy_hp_text.load(std::memory_order_relaxed);
                if (crystal_ui::setting_toggle_row(
                        "##enemy_hp_text",
                        "Show Enemy HP Numbers",
                        "Display numeric HP / MaxHP above enemy HP bars.",
                        &enemy_hp_text, false, g_fonts, scale, true)) {
                    g_enemy_hp_text.store(enemy_hp_text, std::memory_order_release);
                    save_settings();
                }
                ImGui::Unindent(20.0f * scale);
            }
            const bool has_libra = g_game_profile->scan_add_hp_msg != 0;
            const bool has_blue = g_game_profile->id &&
                                  (strcmp(g_game_profile->id, "ff5") == 0 ||
                                   strcmp(g_game_profile->id, "ff6") == 0);
            if (g_game_profile->weak_vtable_off != 0) {
                bool enemy_weak = g_enemy_weak.load(std::memory_order_relaxed);
                if (crystal_ui::setting_toggle_row(
                        "##enemy_weak",
                        "Show Enemy Weaknesses",
                        "Display elemental weakness tags beneath enemies in battle (FF I - VI; respects Require Libra on II-VI).",
                        &enemy_weak, false, g_fonts, scale, true)) {
                    g_enemy_weak.store(enemy_weak, std::memory_order_release);
                    save_settings();
                }
            }
            if (g_game_profile->weak_vtable_off >= 0x20u) {
                bool enemy_status = g_enemy_status.load(std::memory_order_relaxed);
                if (crystal_ui::setting_toggle_row(
                        "##enemy_status",
                        "Show Enemy Status Icons",
                        "Display active buff and debuff vector icons beneath enemies in battle (FF I - VI).",
                        &enemy_status, false, g_fonts, scale,
                        (g_game_profile->master_get_data_fn != 0) || has_libra || has_blue)) {
                    g_enemy_status.store(enemy_status, std::memory_order_release);
                    save_settings();
                }
            }
            if (g_game_profile->master_get_data_fn != 0) {
                bool enemy_loot = g_enemy_loot.load(std::memory_order_relaxed);
                bool has_steal = g_game_profile->steal_item_fn != 0;
                if (crystal_ui::setting_toggle_row(
                        "##enemy_loot",
                        has_steal ? "Show Enemy Steal / Drop" : "Show Enemy Drop",
                        has_steal
                            ? "Display localized Steal and Drop items with exact drop % beneath enemies in battle."
                            : "Display localized Drop items with exact drop % beneath enemies in battle.",
                        &enemy_loot, false, g_fonts, scale, has_libra || has_blue)) {
                    g_enemy_loot.store(enemy_loot, std::memory_order_release);
                    save_settings();
                }
            }
            if (has_libra) {
                bool req_libra = g_require_libra.load(std::memory_order_relaxed);
                if (crystal_ui::setting_toggle_row(
                        "##require_libra",
                        "Require Libra (Scan)",
                        "Hide enemy HP, Weaknesses, and Steal/Drop until Libra/Scan is cast on that monster.",
                        &req_libra, false, g_fonts, scale, req_libra || has_blue)) {
                    g_require_libra.store(req_libra, std::memory_order_release);
                    save_settings();
                }
                if (req_libra) {
                    ImGui::Indent(20.0f * scale);
                    bool libra_best = g_libra_bestiary.load(std::memory_order_relaxed);
                    if (crystal_ui::setting_toggle_row(
                            "##libra_bestiary",
                            "Also Reveal Bestiary Monsters",
                            "Automatically reveal enemies already unlocked in your Bestiary.",
                            &libra_best, false, g_fonts, scale, has_blue)) {
                        g_libra_bestiary.store(libra_best, std::memory_order_release);
                        save_settings();
                    }
                    ImGui::Unindent(20.0f * scale);
                }
            }
            if (has_blue) {
                bool enemy_blue = g_enemy_blue.load(std::memory_order_relaxed);
                bool is_ff6 = strcmp(g_game_profile->id, "ff6") == 0;
                if (crystal_ui::setting_toggle_row(
                        "##enemy_blue",
                        is_ff6 ? "Show Lore (Strago) Indicator" : "Show Blue Magic Indicator",
                        is_ff6
                            ? "Display a blue/gray diamond icon on enemies that can teach a Strago Lore."
                            : "Display a blue/gray diamond icon on enemies that can teach a Blue Magic spell.",
                        &enemy_blue, false, g_fonts, scale, g_game_profile->map_ui_get_treasure_flag != 0)) {
                    g_enemy_blue.store(enemy_blue, std::memory_order_release);
                    save_settings();
                }
            }
            if (g_game_profile->map_ui_get_treasure_flag != 0) {
                bool tr_ov = g_treasure_overlay.load(std::memory_order_relaxed);
                bool has_picbook = g_game_profile->picbook_instance != 0 &&
                                   g_game_profile->picbook_get_books != 0 &&
                                   g_game_profile->monster_get_id != 0;
                if (crystal_ui::setting_toggle_row(
                        "##treasure_overlay",
                        "Show Area Chest Counter",
                        "Display a compact mini-overlay on the map with opened/total chests for the current area.",
                        &tr_ov, false, g_fonts, scale, has_picbook)) {
                    g_treasure_overlay.store(tr_ov, std::memory_order_release);
                    save_settings();
                }
            }
            if (g_game_profile->picbook_instance != 0 &&
                g_game_profile->picbook_get_books != 0 &&
                g_game_profile->monster_get_id != 0) {
                bool bs_ov = g_bestiary_overlay.load(std::memory_order_relaxed);
                if (crystal_ui::setting_toggle_row(
                        "##bestiary_overlay",
                        "Show Area Bestiary Counter",
                        "Display discovered/total Bestiary monsters for the current area on the map mini-overlay.",
                        &bs_ov, false, g_fonts, scale, false)) {
                    g_bestiary_overlay.store(bs_ov, std::memory_order_release);
                    save_settings();
                }
            }
            ImGui::EndChild();
            ImGui::PopStyleVar();
            ImGui::Spacing();
        }
        if (g_game_profile && g_game_profile->id && strcmp(g_game_profile->id, "ff5") == 0) {
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18.0f * scale, 14.0f * scale));
            ImGui::BeginChild("##card_ff5_mods", ImVec2(0, 0),
                              ImGuiChildFlags_Border | ImGuiChildFlags_AutoResizeY);
            draw_section_label("FF V GAMEPLAY MODS", scale, true);
            bool mp = g_ff5_master_passives.load(std::memory_order_relaxed);
            if (crystal_ui::setting_toggle_row(
                    "##ff5_master_passives",
                    "Mastered Job Passives on All Jobs",
                    "Keep passive abilities from mastered jobs active regardless of current job. Switch job to refresh.",
                    &mp, false, g_fonts, scale, true)) {
                g_ff5_master_passives.store(mp, std::memory_order_release);
                save_settings();
            }
            bool ms = g_ff5_master_stats.load(std::memory_order_relaxed);
            if (crystal_ui::setting_toggle_row(
                    "##ff5_master_stats",
                    "Mastered Job Stat Bonuses on All Jobs",
                    "Keep highest Strength/Agility/Vitality/Magic bonuses from mastered jobs on any job. Switch job to refresh.",
                    &ms, false, g_fonts, scale, true)) {
                g_ff5_master_stats.store(ms, std::memory_order_release);
                save_settings();
            }
            bool all_eq = g_ff5_all_equip.load(std::memory_order_relaxed);
            if (crystal_ui::setting_toggle_row(
                    "##ff5_all_equip",
                    "Allow All Equipment on All Jobs",
                    "Allow every job to equip any weapon, shield, or armor.",
                    &all_eq, false, g_fonts, scale, true)) {
                g_ff5_all_equip.store(all_eq, std::memory_order_release);
                save_settings();
            }
            bool free_cmd = g_ff5_free_commands.load(std::memory_order_relaxed);
            if (crystal_ui::setting_toggle_row(
                    "##ff5_free_commands",
                    "Free Command Slots (Experimental)",
                    "Unlock job command slots 2-4 and enable multi-ability slot mode. Switch job to refresh.",
                    &free_cmd, false, g_fonts, scale, false)) {
                g_ff5_free_commands.store(free_cmd, std::memory_order_release);
                save_settings();
            }
            ImGui::EndChild();
            ImGui::PopStyleVar();
            ImGui::Spacing();
        }
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18.0f * scale, 14.0f * scale));
        ImGui::BeginChild("##card_mods", ImVec2(0, 0),
                          ImGuiChildFlags_Border | ImGuiChildFlags_AutoResizeY);
        draw_section_label("LAYEREDFS MODS", scale, true);

        ImGui::SetWindowFontScale(0.86f);
        ImGui::TextColored(crystal_ui::kTextDim, "%s", crystal_fs_mods_dir());
        ImGui::SetWindowFontScale(1.0f);
        ImGui::SameLine();
        if (crystal_ui::secondary_button("Open Folder##mods", ImVec2(0, 0))) {
            const char* dir = crystal_fs_mods_dir();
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
        if (crystal_ui::secondary_button("Refresh##mods", ImVec2(0, 0))) {
            crystal_fs_reload_mods();
        }
        ImGui::Spacing();
        const int count = crystal_fs_mod_count();
        if (count == 0) {
            draw_desc("No mods found. Place each mod in its own folder as <mod_name>/romfs/<path> or <mod_name>/<path>.");
        } else {
            for (int i = 0; i < count; i++) {
                bool en = crystal_fs_mod_enabled(i);
                const uint64_t hits = crystal_fs_mod_hit_count(i);
                char id_buf[32];
                char desc_buf[64];
                snprintf(id_buf, sizeof id_buf, "##mod_%d", i);
                const char* mod_desc = nullptr;
                if (hits > 0) {
                    snprintf(desc_buf, sizeof desc_buf, "%llu file%s loaded this session",
                             (unsigned long long)hits, hits == 1 ? "" : "s");
                    mod_desc = desc_buf;
                }
                if (crystal_ui::setting_toggle_row(id_buf, crystal_fs_mod_name(i), mod_desc,
                                                   &en, false, g_fonts, scale, i + 1 < count)) {
                    crystal_fs_mod_set_enabled(i, en);
                }
            }
            ImGui::Spacing();
            draw_desc("Mods load in alphabetical order (later mods override earlier ones on file conflicts). Restart the game to apply changes.");
        }
        ImGui::EndChild();
        ImGui::PopStyleVar();
    }

    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();

    // Footer bar with keycap hints
    crystal_ui::draw_row_divider(0.24f);
    ImGui::SetCursorPos(ImVec2(20.0f * scale, body_h + 15.0f * scale));
    crystal_ui::draw_keycap_hint("F1", "Toggle", scale);
    ImGui::SameLine(0.0f, 16.0f * scale);
    crystal_ui::draw_keycap_hint("Esc", "Close", scale);
    ImGui::SameLine(0.0f, 16.0f * scale);
    crystal_ui::draw_keycap_hint("F11", "Fullscreen", scale);

    ImGui::SameLine(w - 236.0f * scale);
    ImGui::SetCursorPosY(body_h + 10.0f * scale);
    if (crystal_ui::secondary_button("Restart", ImVec2(110.0f * scale, 32.0f * scale))) {
        if (g_launch_argv && g_launch_argv[0]) {
            fflush(NULL);
            execv("/proc/self/exe", g_launch_argv);
        }
    }
    ImGui::SameLine(w - 116.0f * scale);
    ImGui::SetCursorPosY(body_h + 10.0f * scale);
    if (crystal_ui::primary_button("Close", ImVec2(96.0f * scale, 32.0f * scale))) {
        open = false;
    }

    ImGui::End();
    if (!open) crystal_menu_close();
}

}  // namespace

extern "C" {

bool crystal_menu_is_open(void) {
    return g_open.load(std::memory_order_acquire);
}

void crystal_menu_toggle(void) {
    load_settings_once();
    bool prev = g_open.load(std::memory_order_relaxed);
    bool next = !prev;
    g_open.store(next, std::memory_order_release);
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

void crystal_menu_close(void) {
    if (!g_open.exchange(false, std::memory_order_acq_rel)) return;
    if (SDL_Window* win = hle_vi_get_window()) {
        Uint32 flags = SDL_GetWindowFlags(win);
        bool is_fs = (flags & (SDL_WINDOW_FULLSCREEN | SDL_WINDOW_FULLSCREEN_DESKTOP)) != 0;
        if (is_fs) SDL_ShowCursor(SDL_DISABLE);
    }
    NVN_LOG("[menu] closed\n");
}

int crystal_menu_turbo_factor(void) {
    if (g_open.load(std::memory_order_relaxed)) return 1;
    if (g_turbo_held.load(std::memory_order_relaxed) ||
        g_turbo_toggle.load(std::memory_order_relaxed) ||
        (g_auto_turbo_battle.load(std::memory_order_relaxed) &&
         g_in_battle.load(std::memory_order_relaxed))) {
        return std::clamp(g_turbo_speed.load(std::memory_order_relaxed), 2, 4);
    }
    return 1;
}

int crystal_menu_turbo_pad_bind(void) {
    load_settings_once();
    return std::clamp(g_turbo_pad_bind.load(std::memory_order_relaxed), 0, 4);
}

bool crystal_menu_ff5_master_passives(void) {
    load_settings_once();
    return g_ff5_master_passives.load(std::memory_order_relaxed);
}

bool crystal_menu_ff5_master_stats(void) {
    load_settings_once();
    return g_ff5_master_stats.load(std::memory_order_relaxed);
}

bool crystal_menu_ff5_all_equip(void) {
    load_settings_once();
    return g_ff5_all_equip.load(std::memory_order_relaxed);
}

bool crystal_menu_ff5_free_commands(void) {
    load_settings_once();
    return g_ff5_free_commands.load(std::memory_order_relaxed);
}

bool crystal_menu_enemy_atb(void) {
    load_settings_once();
    return g_enemy_atb.load(std::memory_order_relaxed);
}

bool crystal_menu_enemy_hp(void) {
    load_settings_once();
    return g_enemy_hp.load(std::memory_order_relaxed);
}

bool crystal_menu_enemy_hp_text(void) {
    load_settings_once();
    return g_enemy_hp_text.load(std::memory_order_relaxed);
}

bool crystal_menu_require_libra(void) {
    load_settings_once();
    return g_require_libra.load(std::memory_order_relaxed);
}

bool crystal_menu_libra_bestiary(void) {
    load_settings_once();
    return g_libra_bestiary.load(std::memory_order_relaxed);
}

bool crystal_menu_enemy_weak(void) {
    load_settings_once();
    return g_enemy_weak.load(std::memory_order_relaxed);
}

bool crystal_menu_enemy_status(void) {
    load_settings_once();
    return g_enemy_status.load(std::memory_order_relaxed);
}

float crystal_menu_enc_mult(void) {
    load_settings_once();
    return g_enc_mult.load(std::memory_order_relaxed);
}

bool crystal_menu_enemy_loot(void) {
    load_settings_once();
    return g_enemy_loot.load(std::memory_order_relaxed);
}

bool crystal_menu_enemy_blue(void) {
    load_settings_once();
    return g_enemy_blue.load(std::memory_order_relaxed);
}

bool crystal_menu_skip_logos(void) {
    load_settings_once();
    return g_skip_logos.load(std::memory_order_relaxed);
}

bool crystal_menu_treasure_overlay(void) {
    load_settings_once();
    return g_treasure_overlay.load(std::memory_order_relaxed);
}

bool crystal_menu_bestiary_overlay(void) {
    load_settings_once();
    return g_bestiary_overlay.load(std::memory_order_relaxed);
}

float crystal_menu_exp_mult(void) {
    load_settings_once();
    return g_exp_mult.load(std::memory_order_relaxed);
}

float crystal_menu_gil_mult(void) {
    load_settings_once();
    return g_gil_mult.load(std::memory_order_relaxed);
}

float crystal_menu_abp_mult(void) {
    load_settings_once();
    return g_abp_mult.load(std::memory_order_relaxed);
}

bool crystal_menu_drop_100(void) {
    load_settings_once();
    return g_drop_100.load(std::memory_order_relaxed);
}

bool crystal_menu_steal_100(void) {
    load_settings_once();
    return g_steal_100.load(std::memory_order_relaxed);
}

void crystal_enemy_atb_set_snapshot(const CrystalEnemyAtbEntry* entries, int count) {
    std::lock_guard lock(g_atb_mu);
    if (!entries || count <= 0) {
        g_atb_count = 0;
        return;
    }
    if (count > CRYSTAL_MAX_ENEMY_ATB) count = CRYSTAL_MAX_ENEMY_ATB;
    memcpy(g_atb_entries, entries, (size_t)count * sizeof(CrystalEnemyAtbEntry));
    g_atb_count = count;
}

void crystal_enemy_atb_clear(void) {
    std::lock_guard lock(g_atb_mu);
    g_atb_count = 0;
}

void crystal_treasure_set_snapshot(const CrystalTreasureSnapshot* snap) {
    std::lock_guard lock(g_treasure_mu);
    if (!snap) {
        g_treasure_snap = {};
        return;
    }
    g_treasure_snap = *snap;
}

void crystal_treasure_clear(void) {
    std::lock_guard lock(g_treasure_mu);
    g_treasure_snap = {};
}

void crystal_bestiary_set_snapshot(const CrystalBestiarySnapshot* snap) {
    std::lock_guard lock(g_bestiary_mu);
    if (!snap) {
        g_bestiary_snap = {};
        return;
    }
    g_bestiary_snap = *snap;
}

void crystal_bestiary_clear(void) {
    std::lock_guard lock(g_bestiary_mu);
    g_bestiary_snap = {};
}

void crystal_set_in_battle(bool in_battle) {
    g_in_battle.store(in_battle, std::memory_order_relaxed);
}

void crystal_menu_set_turbo_held(bool held) {
    g_turbo_held.store(held, std::memory_order_release);
}

void crystal_menu_toggle_turbo(void) {
    bool next = !g_turbo_toggle.load(std::memory_order_relaxed);
    g_turbo_toggle.store(next, std::memory_order_release);
    NVN_LOG("[turbo] %s (x%d)\n", next ? "ON" : "OFF", crystal_menu_turbo_factor());
}

uint64_t crystal_game_ticks(uint64_t real_ticks) {
    const uint64_t factor = (uint64_t)std::clamp(crystal_menu_turbo_factor(), 1, 4);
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

int crystal_swkbd_prompt(const char* initial, char* out, size_t out_cap) {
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
                crystal_menu_push_event(&ev);
                saw_mouse_down = true;
            } else if (ev.type == SDL_MOUSEBUTTONUP && saw_mouse_down) {
                // Requeue so ImGui renders one frame with MouseDown=true before release.
                SDL_PushEvent(&ev);
                break;
            } else if (ev.type == SDL_MOUSEMOTION || ev.type == SDL_MOUSEBUTTONUP ||
                       ev.type == SDL_MOUSEWHEEL || ev.type == SDL_WINDOWEVENT) {
                crystal_menu_push_event(&ev);
            }
        }

        {
            std::lock_guard lock(g_swkbd_mu);
            if (g_swkbd_done) break;
        }
        if (crystal_present_overlay_frame()) {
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

void crystal_menu_push_event(const void* sdl_event) {
    if (!sdl_event) return;
    std::lock_guard lock(g_event_mu);
    if (g_pending_events.size() < 256) {
        g_pending_events.push_back(*static_cast<const SDL_Event*>(sdl_event));
    }
}

float crystal_menu_master_volume(void) {
    load_settings_once();
    if (g_mute.load(std::memory_order_relaxed)) return 0.0f;
    return g_volume.load(std::memory_order_relaxed);
}

int crystal_menu_operation_mode(void) {
    load_settings_once();
    return g_op_mode.load(std::memory_order_relaxed);
}

bool crystal_menu_fullscreen(void) {
    load_settings_once();
    return g_fullscreen.load(std::memory_order_relaxed);
}

void crystal_menu_set_fullscreen(bool fullscreen) {
    load_settings_once();
    g_fullscreen.store(fullscreen, std::memory_order_release);
    save_settings();
}

int crystal_menu_window_width(void) {
    load_settings_once();
    return g_win_width.load(std::memory_order_relaxed);
}

int crystal_menu_window_height(void) {
    load_settings_once();
    return g_win_height.load(std::memory_order_relaxed);
}

void crystal_menu_set_window_size(int width, int height) {
    if (width < 320 || width > 7680 || height < 240 || height > 4320) return;
    load_settings_once();
    g_win_width.store(width, std::memory_order_release);
    g_win_height.store(height, std::memory_order_release);
    save_settings();
}

int crystal_menu_render_scale(void) {
    load_settings_once();
    return g_render_scale.load(std::memory_order_relaxed);
}

float crystal_menu_fsr_sharpness(void) {
    load_settings_once();
    return g_fsr_sharpness.load(std::memory_order_relaxed);
}

}  // extern "C"

namespace nvn::menu {

void draw_swkbd_ui(VkExtent2D extent) {
    ImGui::GetBackgroundDrawList()->AddRectFilled(ImVec2(0, 0), ImVec2((float)extent.width, (float)extent.height),
                                                  IM_COL32(6, 8, 12, 165));
    const float scale = std::clamp(extent.height / 720.0f, 1.0f, 2.0f);
    const float w = std::clamp(extent.width * 0.62f, 560.0f * scale, 760.0f * scale);
    ImGui::SetNextWindowPos(ImVec2(extent.width * 0.5f, extent.height * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(w, 0.0f), ImGuiCond_Always);

    if (!ImGui::Begin("##crystal_swkbd", nullptr,
                      ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                          ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                          ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::End();
        return;
    }

    ImGui::TextColored(ImVec4(0.95f, 0.76f, 0.34f, 1.00f), "ENTER NAME / TEXT");
    ImGui::Spacing();

    std::lock_guard lock(g_swkbd_mu);
    const bool blink = ((SDL_GetTicks64() / 450) % 2) == 0;
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.11f, 0.14f, 0.20f, 1.00f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.95f, 0.76f, 0.34f, 0.65f));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 6.0f * scale);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f * scale, 10.0f * scale));
    if (ImGui::BeginChild("##swkbd_display", ImVec2(-1.0f, 44.0f * scale), true)) {
        ImGui::SetWindowFontScale(1.15f);
        ImGui::Text("%s%s", g_swkbd_buf, blink ? "|" : "");
        ImGui::SetWindowFontScale(1.0f);
    }
    ImGui::EndChild();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(2);
    ImGui::Spacing();

    auto append_char = [&](char ch) {
        size_t len = strlen(g_swkbd_buf);
        if (len + 1 < sizeof(g_swkbd_buf)) {
            g_swkbd_buf[len] = ch;
            g_swkbd_buf[len + 1] = '\0';
        }
    };
    auto draw_row = [&](const char* lower, const char* upper) {
        const char* keys = g_swkbd_shift ? upper : lower;
        size_t n = strlen(keys);
        float avail = ImGui::GetContentRegionAvail().x;
        float gap = ImGui::GetStyle().ItemSpacing.x;
        float kw = std::max(32.0f * scale, (avail - gap * (float)(n - 1)) / (float)n);
        for (size_t i = 0; i < n; i++) {
            char lbl[4] = {keys[i], '\0', '\0', '\0'};
            if (ImGui::Button(lbl, ImVec2(kw, 36.0f * scale))) append_char(keys[i]);
            if (i + 1 < n) ImGui::SameLine();
        }
    };

    draw_row("1234567890", "1234567890");
    draw_row("qwertyuiop", "QWERTYUIOP");
    draw_row("asdfghjkl", "ASDFGHJKL");
    draw_row("zxcvbnm", "ZXCVBNM");
    ImGui::Spacing();

    float btn_w = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x * 3.0f) / 4.0f;
    if (ImGui::Button(g_swkbd_shift ? "SHIFT [ON]" : "SHIFT", ImVec2(btn_w, 36.0f * scale))) {
        g_swkbd_shift = !g_swkbd_shift;
    }
    ImGui::SameLine();
    if (ImGui::Button("SPACE", ImVec2(btn_w, 36.0f * scale))) append_char(' ');
    ImGui::SameLine();
    if (ImGui::Button("BACK", ImVec2(btn_w, 36.0f * scale))) {
        size_t len = strlen(g_swkbd_buf);
        if (len > 0) g_swkbd_buf[len - 1] = '\0';
    }
    ImGui::SameLine();
    if (ImGui::Button("CLEAR", ImVec2(btn_w, 36.0f * scale))) g_swkbd_buf[0] = '\0';

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    float act_w = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
    if (ImGui::Button("Cancel (Esc)", ImVec2(act_w, 40.0f * scale))) {
        g_swkbd_done = true;
        g_swkbd_accepted = false;
        g_swkbd_cv.notify_all();
    }
    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.68f, 0.52f, 0.22f, 1.00f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.84f, 0.65f, 0.28f, 1.00f));
    if (ImGui::Button("OK (Enter)", ImVec2(act_w, 40.0f * scale))) {
        g_swkbd_done = true;
        g_swkbd_accepted = true;
        g_swkbd_cv.notify_all();
    }
    ImGui::PopStyleColor(2);
    ImGui::End();
}

void draw_treasure_badge(VkExtent2D extent) {
    CrystalTreasureSnapshot snap;
    CrystalBestiarySnapshot bsnap;
    const bool show_tr = g_treasure_overlay.load(std::memory_order_relaxed);
    const bool show_bs = g_bestiary_overlay.load(std::memory_order_relaxed);
    {
        std::lock_guard lock(g_treasure_mu);
        snap = g_treasure_snap;
    }
    {
        std::lock_guard lock(g_bestiary_mu);
        bsnap = g_bestiary_snap;
    }
    const bool tr_ok = show_tr && snap.valid;
    const bool bs_ok = show_bs && bsnap.valid && bsnap.total > 0;
    if (!tr_ok && !bs_ok) return;
    const float scale = std::clamp(extent.height / 720.0f, 1.0f, 2.5f);
    const float pad = 16.0f * scale;
    ImGui::SetNextWindowPos(ImVec2(pad, pad), ImGuiCond_Always, ImVec2(0.0f, 0.0f));
    ImGui::SetNextWindowBgAlpha(0.72f);
    const bool tr_done = !tr_ok || ((snap.chests_opened >= snap.chests_total) &&
                                    (snap.hidden_opened >= snap.hidden_total));
    const bool bs_done = !bs_ok || (bsnap.found >= bsnap.total);
    const bool all_done = tr_done && bs_done;
    ImVec4 border_col = all_done ? ImVec4(0.35f, 0.85f, 0.45f, 0.80f)
                                 : ImVec4(0.95f, 0.76f, 0.34f, 0.75f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.06f, 0.07f, 0.10f, 0.82f));
    ImGui::PushStyleColor(ImGuiCol_Border, border_col);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 8.0f * scale);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(11.0f * scale, 6.0f * scale));
    if (ImGui::Begin("##crystal_treasure_badge", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                         ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                         ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoMove)) {
        const char* area_name = (tr_ok && snap.area_name[0]) ? snap.area_name
                              : (bs_ok && bsnap.area_name[0]) ? bsnap.area_name
                              : "";
        if (area_name[0]) {
            ImGui::TextColored(ImVec4(0.86f, 0.89f, 0.94f, 0.95f), "%s", area_name);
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
            bool done = bsnap.found >= bsnap.total;
            ImGui::TextColored(done ? ImVec4(0.42f, 0.92f, 0.52f, 1.0f)
                                    : ImVec4(0.76f, 0.68f, 0.98f, 1.0f),
                               "Bestiary: %d/%d", bsnap.found, bsnap.total);
        }
    }
    ImGui::End();
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor(2);
}

void draw_turbo_badge(VkExtent2D extent, int turbo) {
    const float scale = std::clamp(extent.height / 720.0f, 1.0f, 2.5f);
    const float pad = 16.0f * scale;
    ImGui::SetNextWindowPos(ImVec2((float)extent.width - pad, pad), ImGuiCond_Always, ImVec2(1.0f, 0.0f));
    ImGui::SetNextWindowBgAlpha(0.72f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.06f, 0.07f, 0.10f, 0.85f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.95f, 0.76f, 0.34f, 0.80f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 8.0f * scale);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f * scale, 6.0f * scale));
    if (ImGui::Begin("##crystal_turbo_badge", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                         ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                         ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoMove)) {
        ImGui::TextColored(ImVec4(0.95f, 0.76f, 0.34f, 1.00f), "TURBO %dx", turbo);
    }
    ImGui::End();
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor(2);
}

void draw_status_icon(ImDrawList* dl, float cx, float cy, float r, uint8_t kind) {
    const float t = std::max(1.1f, r * 0.22f);
    ImU32 bg = IM_COL32(14, 16, 26, 225);
    ImU32 fg = IM_COL32(235, 235, 240, 255);
    ImU32 rim = IM_COL32(110, 120, 145, 210);
    bool is_buff = (kind >= CRYSTAL_ST_HASTE && kind <= CRYSTAL_ST_FLOAT) || kind == CRYSTAL_ST_BUFF_OTHER;
    switch (kind) {
    case CRYSTAL_ST_POISON:    fg = IM_COL32(120, 236, 70, 255);  rim = IM_COL32(95, 195, 55, 230); break;
    case CRYSTAL_ST_BLIND:     fg = IM_COL32(190, 178, 225, 255); rim = IM_COL32(130, 118, 170, 230); break;
    case CRYSTAL_ST_SILENCE:   fg = IM_COL32(124, 200, 255, 255); rim = IM_COL32(82, 145, 205, 230); break;
    case CRYSTAL_ST_SLEEP:     fg = IM_COL32(196, 158, 255, 255); rim = IM_COL32(145, 108, 210, 230); break;
    case CRYSTAL_ST_PARALYSIS: fg = IM_COL32(255, 224, 85, 255);  rim = IM_COL32(215, 175, 45, 230); break;
    case CRYSTAL_ST_STOP:      fg = IM_COL32(255, 112, 72, 255);  rim = IM_COL32(215, 75, 45, 230); break;
    case CRYSTAL_ST_SLOW:      fg = IM_COL32(255, 166, 62, 255);  rim = IM_COL32(210, 122, 35, 230); break;
    case CRYSTAL_ST_PETRIFY:   fg = IM_COL32(182, 190, 202, 255); rim = IM_COL32(125, 132, 144, 230); break;
    case CRYSTAL_ST_CONFUSE:   fg = IM_COL32(255, 110, 199, 255); rim = IM_COL32(205, 70, 150, 230); break;
    case CRYSTAL_ST_BERSERK:   fg = IM_COL32(255, 78, 78, 255);   rim = IM_COL32(210, 48, 48, 230); break;
    case CRYSTAL_ST_TOAD:      fg = IM_COL32(95, 225, 185, 255);  rim = IM_COL32(60, 170, 140, 230); break;
    case CRYSTAL_ST_MINI:      fg = IM_COL32(255, 155, 195, 255); rim = IM_COL32(205, 108, 150, 230); break;
    case CRYSTAL_ST_OLD:       fg = IM_COL32(210, 170, 125, 255); rim = IM_COL32(160, 120, 80, 230); break;
    case CRYSTAL_ST_ZOMBIE:    fg = IM_COL32(160, 205, 95, 255);  rim = IM_COL32(115, 155, 62, 230); break;
    case CRYSTAL_ST_HASTE:     fg = IM_COL32(74, 235, 255, 255);  rim = IM_COL32(55, 190, 220, 240); break;
    case CRYSTAL_ST_PROTECT:   fg = IM_COL32(92, 184, 255, 255);  rim = IM_COL32(65, 142, 225, 240); break;
    case CRYSTAL_ST_SHELL:     fg = IM_COL32(198, 125, 255, 255); rim = IM_COL32(150, 88, 220, 240); break;
    case CRYSTAL_ST_REFLECT:   fg = IM_COL32(212, 248, 255, 255); rim = IM_COL32(125, 212, 240, 240); break;
    case CRYSTAL_ST_REGEN:     fg = IM_COL32(79, 240, 139, 255);  rim = IM_COL32(52, 195, 105, 240); break;
    case CRYSTAL_ST_BLINK:     fg = IM_COL32(152, 228, 255, 255); rim = IM_COL32(95, 182, 225, 240); break;
    case CRYSTAL_ST_FLOAT:     fg = IM_COL32(125, 225, 255, 255); rim = IM_COL32(82, 185, 230, 240); break;
    default:
        fg = is_buff ? IM_COL32(90, 235, 155, 255) : IM_COL32(255, 108, 92, 255);
        rim = fg;
        break;
    }

    dl->AddCircleFilled(ImVec2(cx, cy), r, bg, 16);
    dl->AddCircle(ImVec2(cx, cy), r, rim, 16, std::max(1.0f, r * 0.16f));

    const float s = r * 0.64f;
    switch (kind) {
    case CRYSTAL_ST_POISON:
        dl->AddCircleFilled(ImVec2(cx - s * 0.35f, cy + s * 0.25f), s * 0.38f, fg, 10);
        dl->AddCircleFilled(ImVec2(cx + s * 0.35f, cy + s * 0.15f), s * 0.26f, fg, 10);
        dl->AddCircleFilled(ImVec2(cx + s * 0.02f, cy - s * 0.42f), s * 0.22f, fg, 10);
        break;
    case CRYSTAL_ST_BLIND:
        dl->AddEllipse(ImVec2(cx, cy), ImVec2(s * 0.95f, s * 0.52f), fg, 0.0f, 12, t);
        dl->AddCircleFilled(ImVec2(cx, cy), s * 0.24f, fg, 8);
        dl->AddLine(ImVec2(cx - s * 0.8f, cy + s * 0.7f), ImVec2(cx + s * 0.8f, cy - s * 0.7f), fg, t * 1.1f);
        break;
    case CRYSTAL_ST_SILENCE:
        dl->AddCircle(ImVec2(cx, cy - s * 0.08f), s * 0.62f, fg, 12, t);
        dl->AddLine(ImVec2(cx - s * 0.65f, cy + s * 0.65f), ImVec2(cx + s * 0.65f, cy - s * 0.65f), fg, t * 1.1f);
        break;
    case CRYSTAL_ST_SLEEP:
        dl->AddLine(ImVec2(cx - s * 0.55f, cy - s * 0.55f), ImVec2(cx + s * 0.55f, cy - s * 0.55f), fg, t);
        dl->AddLine(ImVec2(cx + s * 0.55f, cy - s * 0.55f), ImVec2(cx - s * 0.55f, cy + s * 0.55f), fg, t);
        dl->AddLine(ImVec2(cx - s * 0.55f, cy + s * 0.55f), ImVec2(cx + s * 0.55f, cy + s * 0.55f), fg, t);
        break;
    case CRYSTAL_ST_PARALYSIS:
        dl->AddLine(ImVec2(cx + s * 0.25f, cy - s * 0.78f), ImVec2(cx - s * 0.35f, cy + s * 0.05f), fg, t);
        dl->AddLine(ImVec2(cx - s * 0.35f, cy + s * 0.05f), ImVec2(cx + s * 0.35f, cy + s * 0.05f), fg, t);
        dl->AddLine(ImVec2(cx + s * 0.35f, cy + s * 0.05f), ImVec2(cx - s * 0.25f, cy + s * 0.78f), fg, t);
        break;
    case CRYSTAL_ST_STOP:
        dl->AddRectFilled(ImVec2(cx - s * 0.52f, cy - s * 0.62f), ImVec2(cx - s * 0.14f, cy + s * 0.62f), fg);
        dl->AddRectFilled(ImVec2(cx + s * 0.14f, cy - s * 0.62f), ImVec2(cx + s * 0.52f, cy + s * 0.62f), fg);
        break;
    case CRYSTAL_ST_SLOW:
        dl->AddTriangleFilled(ImVec2(cx - s * 0.55f, cy - s * 0.45f), ImVec2(cx + s * 0.55f, cy - s * 0.45f), ImVec2(cx, cy + s * 0.10f), fg);
        dl->AddTriangleFilled(ImVec2(cx - s * 0.55f, cy + s * 0.05f), ImVec2(cx + s * 0.55f, cy + s * 0.05f), ImVec2(cx, cy + s * 0.60f), fg);
        break;
    case CRYSTAL_ST_HASTE:
        dl->AddTriangleFilled(ImVec2(cx - s * 0.55f, cy + s * 0.45f), ImVec2(cx + s * 0.55f, cy + s * 0.45f), ImVec2(cx, cy - s * 0.10f), fg);
        dl->AddTriangleFilled(ImVec2(cx - s * 0.55f, cy - s * 0.05f), ImVec2(cx + s * 0.55f, cy - s * 0.05f), ImVec2(cx, cy - s * 0.60f), fg);
        break;
    case CRYSTAL_ST_PETRIFY: {
        ImVec2 pts[4] = {ImVec2(cx, cy - s * 0.78f), ImVec2(cx + s * 0.72f, cy), ImVec2(cx, cy + s * 0.78f), ImVec2(cx - s * 0.72f, cy)};
        dl->AddConvexPolyFilled(pts, 4, fg);
        dl->AddLine(ImVec2(cx - s * 0.25f, cy - s * 0.35f), ImVec2(cx + s * 0.22f, cy + s * 0.35f), bg, t * 0.9f);
        break;
    }
    case CRYSTAL_ST_CONFUSE:
        dl->AddCircle(ImVec2(cx, cy), s * 0.58f, fg, 12, t);
        dl->AddCircleFilled(ImVec2(cx + s * 0.18f, cy - s * 0.18f), s * 0.22f, fg, 8);
        break;
    case CRYSTAL_ST_BERSERK:
        dl->AddTriangleFilled(ImVec2(cx, cy - s * 0.78f), ImVec2(cx + s * 0.68f, cy + s * 0.62f), ImVec2(cx - s * 0.68f, cy + s * 0.62f), fg);
        break;
    case CRYSTAL_ST_PROTECT: {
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
    case CRYSTAL_ST_SHELL:
        dl->AddCircle(ImVec2(cx, cy + s * 0.15f), s * 0.62f, fg, 14, t);
        dl->AddCircle(ImVec2(cx, cy + s * 0.15f), s * 0.32f, fg, 10, t);
        break;
    case CRYSTAL_ST_REFLECT: {
        ImVec2 pts[4] = {ImVec2(cx, cy - s * 0.75f), ImVec2(cx + s * 0.68f, cy), ImVec2(cx, cy + s * 0.75f), ImVec2(cx - s * 0.68f, cy)};
        dl->AddPolyline(pts, 4, fg, ImDrawFlags_Closed, t);
        dl->AddLine(ImVec2(cx - s * 0.32f, cy + s * 0.32f), ImVec2(cx + s * 0.32f, cy - s * 0.32f), fg, t * 0.9f);
        break;
    }
    case CRYSTAL_ST_REGEN:
        dl->AddRectFilled(ImVec2(cx - s * 0.20f, cy - s * 0.68f), ImVec2(cx + s * 0.20f, cy + s * 0.68f), fg);
        dl->AddRectFilled(ImVec2(cx - s * 0.68f, cy - s * 0.20f), ImVec2(cx + s * 0.68f, cy + s * 0.20f), fg);
        break;
    case CRYSTAL_ST_BLINK:
        dl->AddCircle(ImVec2(cx - s * 0.25f, cy), s * 0.45f, rim, 10, t * 0.9f);
        dl->AddCircleFilled(ImVec2(cx + s * 0.25f, cy), s * 0.42f, fg, 10);
        break;
    case CRYSTAL_ST_FLOAT: {
        // Stylized wing icon for Float/Levitate.
        ImVec2 wing[6] = {
            ImVec2(cx - s * 0.70f, cy + s * 0.45f),
            ImVec2(cx - s * 0.42f, cy - s * 0.08f),
            ImVec2(cx + s * 0.05f, cy - s * 0.56f),
            ImVec2(cx + s * 0.72f, cy - s * 0.72f),
            ImVec2(cx + s * 0.46f, cy + s * 0.02f),
            ImVec2(cx - s * 0.08f, cy + s * 0.46f),
        };
        dl->AddConvexPolyFilled(wing, 6, fg);
        // Subtle feather notch lines carved in dark background color.
        dl->AddLine(ImVec2(cx + s * 0.06f, cy - s * 0.05f), ImVec2(cx + s * 0.48f, cy - s * 0.24f), bg, t * 0.75f);
        dl->AddLine(ImVec2(cx - s * 0.16f, cy + s * 0.18f), ImVec2(cx + s * 0.28f, cy + s * 0.02f), bg, t * 0.75f);
        break;
    }
    case CRYSTAL_ST_MINI:
        dl->AddCircle(ImVec2(cx, cy), s * 0.68f, rim, 10, t * 0.8f);
        dl->AddCircleFilled(ImVec2(cx, cy), s * 0.24f, fg, 8);
        break;
    case CRYSTAL_ST_TOAD:
        dl->AddCircleFilled(ImVec2(cx, cy + s * 0.14f), s * 0.56f, fg, 12);
        dl->AddCircleFilled(ImVec2(cx - s * 0.26f, cy - s * 0.30f), s * 0.22f, bg, 8);
        dl->AddCircleFilled(ImVec2(cx + s * 0.26f, cy - s * 0.30f), s * 0.22f, bg, 8);
        break;
    default:
        dl->AddCircleFilled(ImVec2(cx, cy), s * 0.42f, fg, 10);
        break;
    }
}

void draw_enemy_atb_bars(VkExtent2D extent) {
    const bool show_atb = g_enemy_atb.load(std::memory_order_relaxed) &&
                          g_game_profile && g_game_profile->atb_update_gauge != 0;
    const bool show_hp = g_enemy_hp.load(std::memory_order_relaxed);
    const bool show_hp_text = show_hp && g_enemy_hp_text.load(std::memory_order_relaxed);
    const bool show_weak = g_enemy_weak.load(std::memory_order_relaxed) &&
                           g_game_profile && g_game_profile->weak_vtable_off != 0;
    const bool show_status = g_enemy_status.load(std::memory_order_relaxed) &&
                             g_game_profile && g_game_profile->weak_vtable_off >= 0x20u;
    const bool show_loot = g_enemy_loot.load(std::memory_order_relaxed) &&
                           g_game_profile && g_game_profile->master_get_data_fn != 0;
    const bool show_blue = g_enemy_blue.load(std::memory_order_relaxed) &&
                           g_game_profile && g_game_profile->id &&
                           (strcmp(g_game_profile->id, "ff5") == 0 ||
                            strcmp(g_game_profile->id, "ff6") == 0);
    if (!show_atb && !show_hp && !show_weak && !show_status && !show_loot && !show_blue) return;
    CrystalEnemyAtbEntry local[CRYSTAL_MAX_ENEMY_ATB];
    int count = 0;
    {
        std::lock_guard lock(g_atb_mu);
        count = g_atb_count;
        if (count > 0) {
            memcpy(local, g_atb_entries, (size_t)count * sizeof(CrystalEnemyAtbEntry));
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
    for (int i = 0; i < count; i++) {
        const auto& e = local[i];
        float cx = e.screen_x * (float)extent.width;
        float cy = e.screen_y * (float)extent.height + 10.0f * scale;
        if (cx < -bar_w || cx > (float)extent.width + bar_w ||
            cy < -hp_h - 24.0f * scale || cy > (float)extent.height + hp_h + atb_h + 16.0f * scale) {
            continue;
        }
        float cur_y = cy;
        if (show_hp && e.max_hp > 0 && e.scanned) {
            float hp_ratio = std::clamp((float)e.hp / (float)e.max_hp, 0.0f, 1.0f);
            if (show_hp_text) {
                char buf[32];
                snprintf(buf, sizeof(buf), "%d/%d", e.hp, e.max_hp);
                ImVec2 ts = font ? font->CalcTextSizeA(font_sz, FLT_MAX, 0.0f, buf) : ImGui::CalcTextSize(buf);
                ImVec2 tp(cx - ts.x * 0.5f, cur_y - ts.y - 2.0f * scale);
                dl->AddText(font, font_sz, ImVec2(tp.x + 1.0f, tp.y + 1.0f), IM_COL32(0, 0, 0, 220), buf);
                dl->AddText(font, font_sz, tp, IM_COL32(245, 248, 255, 240), buf);
            }
            ImVec2 bg_min(cx - bar_w * 0.5f - pad, cur_y - pad);
            ImVec2 bg_max(cx + bar_w * 0.5f + pad, cur_y + hp_h + pad);
            dl->AddRectFilled(bg_min, bg_max, IM_COL32(8, 10, 18, 210), rounding);
            dl->AddRect(bg_min, bg_max, IM_COL32(210, 220, 240, 180), rounding, 0, 1.0f);
            if (hp_ratio > 0.0f) {
                ImU32 hp_col = hp_ratio > 0.5f  ? IM_COL32(65, 220, 115, 240)
                             : hp_ratio > 0.25f ? IM_COL32(245, 195, 65, 240)
                                                : IM_COL32(235, 75, 75, 245);
                ImVec2 f_min(cx - bar_w * 0.5f, cur_y);
                ImVec2 f_max(cx - bar_w * 0.5f + bar_w * hp_ratio, cur_y + hp_h);
                dl->AddRectFilled(f_min, f_max, hp_col, rounding * 0.6f);
            }
            cur_y += hp_h + pad + gap;
        }
        if (show_atb) {
            float ratio = std::clamp(e.ratio, 0.0f, 1.0f);
            ImVec2 bg_min(cx - bar_w * 0.5f - pad, cur_y - pad);
            ImVec2 bg_max(cx + bar_w * 0.5f + pad, cur_y + atb_h + pad);
            dl->AddRectFilled(bg_min, bg_max, IM_COL32(8, 10, 18, 200), rounding);
            dl->AddRect(bg_min, bg_max, IM_COL32(210, 220, 240, 180), rounding, 0, 1.0f);
            if (ratio > 0.0f) {
                ImU32 fill_col = e.chanting ? IM_COL32(225, 110, 255, 240)
                                 : e.ready  ? IM_COL32(250, 205, 80, 245)
                                            : IM_COL32(75, 195, 255, 235);
                ImVec2 f_min(cx - bar_w * 0.5f, cur_y);
                ImVec2 f_max(cx - bar_w * 0.5f + bar_w * ratio, cur_y + atb_h);
                dl->AddRectFilled(f_min, f_max, fill_col, rounding * 0.6f);
            }
            cur_y += atb_h + pad + gap;
        }
        if (show_status && e.status_count > 0) {
            const float sr = 9.0f * scale;
            const float gap = 3.5f * scale;
            const float total_w = (float)e.status_count * (sr * 2.0f) + (float)(e.status_count - 1) * gap;
            float sx = cx - total_w * 0.5f + sr;
            float sy = cur_y + sr + 2.0f * scale;
            for (int si = 0; si < e.status_count && si < CRYSTAL_MAX_ENEMY_STATUS; si++) {
                draw_status_icon(dl, sx, sy, sr, e.status_icons[si]);
                sx += sr * 2.0f + gap;
            }
            cur_y += sr * 2.0f + 4.0f * scale;
        }
        if (show_weak && e.scanned && e.weak_mask != 0) {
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
                float y = cur_y + 1.0f * scale;
                dl->AddRectFilled(ImVec2(x - 3.0f * scale, y - 1.0f * scale),
                                  ImVec2(x + total_w + 3.0f * scale, y + max_h + 1.0f * scale),
                                  IM_COL32(8, 10, 18, 215), rounding);
                for (int wi = 0; wi < wcnt; wi++) {
                    ImVec2 ts = font ? font->CalcTextSizeA(wfs, FLT_MAX, 0.0f, active[wi]->lbl)
                                     : ImGui::CalcTextSize(active[wi]->lbl);
                    dl->AddText(font, wfs, ImVec2(x, y), active[wi]->col, active[wi]->lbl);
                    x += ts.x + sep_w;
                }
                cur_y += max_h + 3.0f * scale;
            }
        }
        if (show_blue && e.has_blue_magic != 0) {
            // Compact diamond orb icon to the left of the enemy's HP/ATB bar:
            // bright blue = unlearned spell available; muted gray = already learned.
            const bool unlearned = (e.has_blue_magic == 1);
            const float r = 5.5f * scale;
            const float ox = cx - bar_w * 0.5f - pad - r - 4.0f * scale;
            const float oy = cy + (hp_h * 0.5f);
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
        if (show_loot && e.scanned && (e.steal_text[0] || e.drop_count > 0)) {
            const float lfs = 10.0f * scale;
            auto draw_loot_line = [&](const char* prefix, const char* name, ImU32 col) {
                char buf[80];
                snprintf(buf, sizeof(buf), "%s %s", prefix, name);
                ImVec2 ts = font ? font->CalcTextSizeA(lfs, FLT_MAX, 0.0f, buf) : ImGui::CalcTextSize(buf);
                float lx = cx - ts.x * 0.5f;
                float ly = cur_y + 1.0f * scale;
                dl->AddRectFilled(ImVec2(lx - 3.0f * scale, ly - 1.0f * scale),
                                  ImVec2(lx + ts.x + 3.0f * scale, ly + ts.y + 1.0f * scale),
                                  IM_COL32(8, 10, 18, 210), rounding);
                dl->AddText(font, lfs, ImVec2(lx, ly), col, buf);
                cur_y += ts.y + 2.5f * scale;
            };
            if (e.steal_text[0]) draw_loot_line("S:", e.steal_text, IM_COL32(255, 215, 110, 245));
            for (int di = 0; di < e.drop_count; di++) {
                draw_loot_line(di == 0 ? "D:" : "  ", e.drop_text[di], IM_COL32(145, 235, 175, 245));
            }
        }
    }
}

void record(VkCommandBuffer cmd, VkImage image, VkExtent2D extent, VkFormat format) {
    const bool swkbd_open = g_swkbd_open.load(std::memory_order_acquire);
    const bool menu_open = g_open.load(std::memory_order_acquire);
    const int turbo = (menu_open || swkbd_open) ? 1 : crystal_menu_turbo_factor();
    bool has_atb = false;
    if (!menu_open && !swkbd_open &&
        (g_enemy_atb.load(std::memory_order_relaxed) ||
         g_enemy_hp.load(std::memory_order_relaxed) ||
         g_enemy_weak.load(std::memory_order_relaxed) ||
         g_enemy_status.load(std::memory_order_relaxed) ||
         g_enemy_loot.load(std::memory_order_relaxed) ||
         g_enemy_blue.load(std::memory_order_relaxed))) {
        std::lock_guard lock(g_atb_mu);
        has_atb = g_atb_count > 0;
    }
    bool has_treasure = false;
    if (!menu_open && !swkbd_open && !g_in_battle.load(std::memory_order_relaxed)) {
        if (g_treasure_overlay.load(std::memory_order_relaxed)) {
            std::lock_guard lock(g_treasure_mu);
            if (g_treasure_snap.valid) has_treasure = true;
        }
        if (!has_treasure && g_bestiary_overlay.load(std::memory_order_relaxed)) {
            std::lock_guard lock(g_bestiary_mu);
            if (g_bestiary_snap.valid && g_bestiary_snap.total > 0) has_treasure = true;
        }
    }
    if (!menu_open && !swkbd_open && turbo <= 1 && !has_atb && !has_treasure) {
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
        if (turbo > 1) draw_turbo_badge(extent, turbo);
        if (has_treasure) draw_treasure_badge(extent);
        draw_enemy_atb_bars(extent);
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
