#include "game_profile.h"

#include <stdio.h>
#include <string.h>

static const GameProfile kProfiles[] = {
    {
        .id = "ff1",
        .name = "Final Fantasy",
        .title_id = "01000EA014150000",
        .build_id = "6b0bd4f481c4114952b2702defc18bcd",
        .gc_push_current_stack = 0x71010f0a90ull,
        .gc_heap_lo_ptr = 0x710503e250ull,
        .gc_heap_hi_ptr = 0x710503e258ull,
        .gc_mark_fn = 0x71010efa40ull,
        .cheat_get_exp = 0x7102ebf390ull,
        .cheat_get_gil = 0x7102ebf410ull,
        .cheat_get_abp = 0x7102ebf510ull,
        .turn_update = 0x7102a2bee0ull,
        .turn_clear = 0x7102a2dfe0ull,
        .turn_status_ctor = 0x7102a385d0ull,
        .turn_status_clear = 0x7102a39160ull,
        .cam_get_main = 0x71034808a0ull,  // Camera.get_allCameras
        .cam_world_to_screen = 0x710347efb0ull,
        .obj_get_name = 0x7103345db0ull,
        .cam_get_pixel_w = 0x710347ddf0ull,
        .cam_get_pixel_h = 0x710347de40ull,
        .comp_get_transform = 0x7103484b70ull,
        .trans_get_position = 0x7103398e00ull,
        .unit_info_off = 0x28u,
        .info_entity_off = 0x18u,
        .monster_get_drop_rate = 0x7102eb4110ull,
        .drop_lot_item = 0x7102ee8ee0ull,
    },
    {
        .id = "ff2",
        .name = "Final Fantasy II",
        .title_id = "01006B7014156000",
        .build_id = "c3e3f12d5c46367da151be3710fe2b84",
        .gc_push_current_stack = 0x71010f0930ull,
        .gc_heap_lo_ptr = 0x7105070b38ull,
        .gc_heap_hi_ptr = 0x7105070b40ull,
        .gc_mark_fn = 0x71010ef8e0ull,
        .cheat_get_exp = 0x7102eec6e0ull,
        .cheat_get_gil = 0x7102eec760ull,
        .cheat_get_abp = 0x7102eec860ull,
        .turn_update = 0x7102b84c50ull,
        .turn_clear = 0x7102b86b40ull,
        .turn_status_ctor = 0x7102f99e70ull,
        .turn_status_clear = 0x7102f9a870ull,
        .cam_get_main = 0x71034cdeb0ull,  // Camera.get_allCameras
        .cam_world_to_screen = 0x71034cc5c0ull,
        .obj_get_name = 0x7103321a30ull,
        .cam_get_pixel_w = 0x71034cb400ull,
        .cam_get_pixel_h = 0x71034cb450ull,
        .comp_get_transform = 0x71034d21a0ull,
        .trans_get_position = 0x7103360e40ull,
        .unit_info_off = 0x28u,
        .info_entity_off = 0x18u,
        .monster_get_drop_rate = 0x7103078e40ull,
        .drop_lot_item = 0x710308b7d0ull,
    },
    {
        .id = "ff3",
        .name = "Final Fantasy III",
        .title_id = "01002E2014158000",
        .build_id = "a2fd98846a80b5918dab52822ad807ae",
        .gc_push_current_stack = 0x71010f0a20ull,
        .gc_heap_lo_ptr = 0x7105126ee0ull,
        .gc_heap_hi_ptr = 0x7105126ee8ull,
        .gc_mark_fn = 0x71010ef9d0ull,
        .cheat_get_exp = 0x7102d6f980ull,
        .cheat_get_gil = 0x7102d6fa00ull,
        .cheat_get_abp = 0x7102d6fb00ull,
        .turn_update = 0x7102c6ca70ull,
        .turn_clear = 0x7102c6ed90ull,
        .turn_status_ctor = 0x7102b84980ull,
        .turn_status_clear = 0x7102b85440ull,
        .cam_get_main = 0x71035025e0ull,  // Camera.get_allCameras
        .cam_world_to_screen = 0x7103500cf0ull,
        .obj_get_name = 0x71033f33f0ull,
        .cam_get_pixel_w = 0x71034ffb30ull,
        .cam_get_pixel_h = 0x71034ffb80ull,
        .comp_get_transform = 0x71035068b0ull,
        .trans_get_position = 0x7103420f70ull,
        .unit_info_off = 0x28u,
        .info_entity_off = 0x18u,
        .monster_get_drop_rate = 0x7103027800ull,
        .drop_lot_item = 0x7102f4f380ull,
        .steal_item_fn = 0x7102e395b0ull,
        .random_range_int = 0x7103401010ull,
    },
    {
        .id = "ff4",
        .name = "Final Fantasy IV",
        .title_id = "01004B301415A000",
        .build_id = "820f132913929855e52b88c24d6aef22",
        .gc_push_current_stack = 0x71010f2d00ull,
        .gc_heap_lo_ptr = 0x71050ab9a0ull,
        .gc_heap_hi_ptr = 0x71050ab9a8ull,
        .gc_mark_fn = 0x71010f1cb0ull,
        .atb_update_gauge = 0x7102be28a0ull,
        .atb_clear = 0x7102be60e0ull,
        .atb_is_chanting = 0x7102be4570ull,
        .cam_get_main = 0x710349a6a0ull,  // Camera.get_allCameras
        .cam_world_to_screen = 0x7103498db0ull,
        .obj_get_name = 0x7102693a00ull,
        .cam_get_pixel_w = 0x7103497bf0ull,
        .cam_get_pixel_h = 0x7103497c40ull,
        .comp_get_transform = 0x710349e9b0ull,
        .trans_get_position = 0x7103360f10ull,
        .atb_dict_off = 0x28u,
        .unit_info_off = 0x28u,
        .info_entity_off = 0x18u,
        .cheat_get_exp = 0x7103193a90ull,
        .cheat_get_gil = 0x7103193b10ull,
        .cheat_get_abp = 0x7103193c10ull,
        .scan_add_hp_msg = 0x7102d72e70ull,
        .monster_get_id = 0x7102e14600ull,
        .picbook_instance = 0x71030b58e0ull,
        .picbook_get_books = 0x71030b59d0ull,
        .scan_target_off = 0x78u,
        .enemy_master_off = 0x48u,
        .weak_vtable_off = 0x348u,
        .monster_get_steal1 = 0x7102e15ba0ull,
        .monster_get_steal2 = 0x7102e15c00ull,
        .monster_get_drop_rate = 0x7102e15540ull,
        .drop_lot_item = 0x7102fef460ull,
        .steal_item_fn = 0x7102ae1a10ull,
        .random_range_int = 0x71026a1620ull,
        .content_get_mes_id_item_name = 0x71029e9f00ull,
        .msg_mgr_get_message = 0x7103063450ull,
        .master_get_inst_fn = 0x71032137b0ull,
        .master_get_inst_mi_slot = 0x71050ad8c0ull,
        .master_get_data_fn = 0x7102c7a730ull,
        .content_get_data_mi_slot = 0x71050b82a8ull,
    },
    {
        .id = "ff5",
        .name = "Final Fantasy V",
        .title_id = "0100AA201415C000",
        .build_id = "398e519cea82a9bd850888b1b04fccbc",
        .gc_push_current_stack = 0x71010f20c0ull,
        .gc_heap_lo_ptr = 0x710539fc48ull,
        .gc_heap_hi_ptr = 0x710539fc50ull,
        .gc_mark_fn = 0x71010f1070ull,
        .ff5_add_passive = 0x7102b229b0ull,
        .ff5_remove_passive = 0x7102b21d90ull,
        .ff5_change_parameter = 0x7102b23600ull,
        .ff5_get_param_helper = 0x7102c94cc0ull,
        .ff5_can_equipped = 0x7102b26950ull,
        .ff5_free_cmd_enabled = 1ull,
        .atb_update_gauge = 0x71030f86d0ull,
        .atb_clear = 0x71030fd2f0ull,
        .atb_is_chanting = 0x71030fa6e0ull,
        .cam_get_main = 0x71036a1c70ull,  // Camera.get_allCameras
        .cam_world_to_screen = 0x71036a0380ull,
        .obj_get_name = 0x71026a2be0ull,
        .cam_get_pixel_w = 0x710369f1c0ull,
        .cam_get_pixel_h = 0x710369f210ull,
        .comp_get_transform = 0x71036a6230ull,
        .trans_get_position = 0x7103497c60ull,
        .atb_dict_off = 0x28u,
        .unit_info_off = 0x28u,
        .info_entity_off = 0x18u,
        .cheat_get_exp = 0x7102bde5a0ull,
        .cheat_get_gil = 0x7102bde630ull,
        .cheat_get_abp = 0x7102bde750ull,
        .scan_add_hp_msg = 0x7102ed14f0ull,
        .monster_get_id = 0x71032382a0ull,
        .picbook_instance = 0x710318b5b0ull,
        .picbook_get_books = 0x710318b6a0ull,
        .scan_target_off = 0x88u,
        .enemy_master_off = 0x68u,
        .weak_vtable_off = 0x358u,
        .monster_get_steal1 = 0x7103239f50ull,
        .monster_get_steal2 = 0x7103239fd0ull,
        .monster_get_drop_rate = 0x71032396d0ull,
        .drop_lot_item = 0x71031a6f10ull,
        .steal_item_fn = 0x71031f3630ull,
        .random_range_int = 0x71026b09e0ull,
        .content_get_mes_id_item_name = 0x7102827530ull,
        .msg_mgr_get_message = 0x7102d46260ull,
        .master_get_inst_fn = 0x710338d920ull,
        .master_get_inst_mi_slot = 0x71053a1dd0ull,
        .master_get_data_fn = 0x71031d2130ull,
        .content_get_data_mi_slot = 0x71053a2d28ull,
    },
    {
        .id = "ff6",
        .name = "Final Fantasy VI",
        .title_id = "0100AA001415E000",
        .build_id = "e77331aa7883b5886f853491d38d61ef",
        .gc_push_current_stack = 0x71010fab80ull,
        .gc_heap_lo_ptr = 0x710569ad00ull,
        .gc_heap_hi_ptr = 0x710569ad08ull,
        .gc_mark_fn = 0x71010f9b30ull,
        .atb_update_gauge = 0x710332d410ull,  // BattleProgressATBFF6::Update
        .atb_clear = 0x710332af30ull,
        .atb_is_chanting = 0x7103328a70ull,
        .cam_get_main = 0x7103769520ull,  // Camera.get_allCameras
        .cam_world_to_screen = 0x7103767c30ull,
        .obj_get_name = 0x71026e3910ull,
        .cam_get_pixel_w = 0x7103766a70ull,
        .cam_get_pixel_h = 0x7103766ac0ull,
        .comp_get_transform = 0x710376d810ull,
        .trans_get_position = 0x71036d51b0ull,
        .atb_dict_off = 0x28u,
        .unit_info_off = 0x30u,
        .info_entity_off = 0x18u,
        .cheat_get_exp = 0x7102f36020ull,
        .cheat_get_gil = 0x7102f360b0ull,
        .cheat_get_abp = 0x7102f361d0ull,
        .scan_add_hp_msg = 0x71031174f0ull,
        .monster_get_id = 0x7102e947a0ull,
        .picbook_instance = 0x7102c3e390ull,
        .picbook_get_books = 0x7102c3e480ull,
        .scan_target_off = 0x78u,
        .enemy_master_off = 0x60u,
        .weak_vtable_off = 0x348u,
        .monster_get_steal1 = 0x7102e96450ull,
        .monster_get_steal2 = 0x7102e964d0ull,
        .monster_get_drop_rate = 0x7102e95bd0ull,
        .drop_lot_item = 0x7103277170ull,
        .steal_item_fn = 0x7102a8e2d0ull,
        .random_range_int = 0x71026f43f0ull,
        .content_get_mes_id_item_name = 0x710287d2c0ull,
        .msg_mgr_get_message = 0x710328fdb0ull,
        .master_get_inst_fn = 0x71036e38f0ull,
        .master_get_inst_mi_slot = 0x710569c8e0ull,
        .master_get_data_fn = 0x7102f7c120ull,
        .content_get_data_mi_slot = 0x710569c9c8ull,
    },
};

static const int kProfileCount = (int)(sizeof(kProfiles) / sizeof(kProfiles[0]));

const GameProfile *g_game_profile = NULL;

uint64_t g_gc_push_current_stack = 0;
uint64_t g_gc_heap_lo_ptr = 0;
uint64_t g_gc_heap_hi_ptr = 0;
uint64_t g_gc_mark_fn = 0;

const GameProfile *game_profile_select_by_build_id(const char *build_id) {
    g_game_profile = NULL;
    if (!build_id || !build_id[0]) return NULL;
    for (int i = 0; i < kProfileCount; i++) {
        if (strcmp(kProfiles[i].build_id, build_id) == 0) {
            g_game_profile = &kProfiles[i];
            return g_game_profile;
        }
    }
    return NULL;
}

const GameProfile *game_profile_find_by_id(const char *id) {
    if (!id || !id[0]) return NULL;
    for (int i = 0; i < kProfileCount; i++) {
        if (strcmp(kProfiles[i].id, id) == 0) return &kProfiles[i];
    }
    return NULL;
}

const GameProfile *game_profile_all(int *out_count) {
    if (out_count) *out_count = kProfileCount;
    return kProfiles;
}
