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
void prism_menu_show_toast(const char* text, uint32_t duration_ms);
void prism_menu_set_map_menu_open(bool open);
void prism_menu_notify_shop_menu_open(void);
void prism_menu_set_load_game_open(bool open);
void prism_menu_notify_battle_menu_active(void);
void prism_menu_notify_battle_pause_active(bool active);
void prism_menu_set_battle_ability_open(bool open);
void prism_menu_set_turbo_force_paused(bool paused);
bool prism_menu_skip_logos(void);
void prism_menu_ensure_settings_loaded(void);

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
