#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct GameProfile {
    const char *id;          // Short identifier: "ff1" .. "ff6"
    const char *name;        // Display name
    const char *title_id;    // Switch Title ID (hex)
    const char *required_version; // Required Switch update, e.g. "1.2.0 (v196608)"
    const char *build_id;    // Main NSO build ID (lowercase hex, trailing zeros stripped)

    // Boehm GC stack/register marking hook (0 = disabled until discovered for this build)
    uint64_t gc_push_current_stack;
    uint64_t gc_heap_lo_ptr;
    uint64_t gc_heap_hi_ptr;
    uint64_t gc_mark_fn;

    // Optional gameplay mod hooks (0 = not applicable / disabled)
    uint64_t ff5_add_passive;       // Serial.FF5.Management.JobInfomationData::AddPassive
    uint64_t ff5_remove_passive;    // Serial.FF5.Management.JobInfomationData::RemovePassive
    uint64_t ff5_change_parameter;  // Serial.FF5.Management.JobInfomationData::ChangeParameter
    uint64_t ff5_get_param_helper;  // OwnedCharacterData.Parameter helper (used by ResetCorrectionParameter)
    uint64_t ff5_can_equipped;      // Serial.FF5.Management.JobInfomationData::CanEquipped
    uint64_t ff5_free_cmd_enabled;  // non-zero when FF5 free-command-slots hooks are mapped for this build

    // Optional Enemy ATB overlay hooks (FF4/FF5/FF6; 0 = not applicable)
    uint64_t atb_update_gauge;      // Last.Battle.BattleProgressATB::UpdateGauge
    uint64_t atb_clear;             // Last.Battle.BattleProgressATB::Clear
    uint64_t atb_is_chanting;       // Last.Battle.BattleProgressATB::IsChantTimeActDataByUnit
    uint64_t cam_get_main;          // UnityEngine.Camera::get_allCameras
    uint64_t cam_world_to_screen;   // UnityEngine.Camera::WorldToScreenPoint(Vector3)
    uint64_t obj_get_name;          // UnityEngine.Object::get_name
    uint64_t cam_get_pixel_w;       // UnityEngine.Camera::get_pixelWidth
    uint64_t cam_get_pixel_h;       // UnityEngine.Camera::get_pixelHeight
    uint64_t comp_get_transform;    // UnityEngine.Component::get_transform
    uint64_t trans_get_position;    // UnityEngine.Transform::get_position
    uint32_t atb_dict_off;          // BattleProgressATB::gaugeStatusDictionary offset
    uint32_t unit_info_off;         // BattleUnitData::BattleUnitDataInfo offset
    uint32_t info_entity_off;       // BattleUnitDataInfo::BattleSpriteEntity offset

    // Global reward multipliers (FF1-FF6; Last.Management.CheatSettingsClient)
    uint64_t cheat_get_exp;         // CheatSettingsClient::GetResultExp
    uint64_t cheat_get_gil;         // CheatSettingsClient::GetResultGil
    uint64_t cheat_get_abp;         // CheatSettingsClient::GetResultAbp

    // Turn-based battle hooks (FF1-FF3; Last.Battle.BattleProgressTurn)
    uint64_t turn_update;           // BattleProgressTurn::Update
    uint64_t turn_clear;            // BattleProgressTurn::Clear
    uint64_t turn_status_ctor;      // BattleStatusControlInfo::.ctor (capture active instance)
    uint64_t turn_status_clear;     // BattleStatusControlInfo::Clear (release active instance)

    // Libra / Scan hooks (FF4-FF6; Last.Battle.Function.ScanBattleFunction)
    uint64_t scan_add_hp_msg;       // ScanBattleFunction::AddHpMessageId
    uint64_t monster_get_id;        // Last.Data.Master.Monster::get_Id
    uint64_t picbook_instance;      // Last.Management.PictureBookClient::Instance
    uint64_t picbook_get_books;     // Last.Management.PictureBookClient::GetPictureBooks
    uint32_t scan_target_off;       // ScanBattleFunction::targetUnitData offset
    uint32_t enemy_master_off;      // BattleEnemyData::MonsterMaster offset
    uint32_t weak_vtable_off;       // CharacterParameterBase::ConfirmedResistanceAttributeList vtable offset
    uint64_t monster_get_steal1;    // Monster::get_StealContentId1
    uint64_t monster_get_steal2;    // Monster::get_StealContentId2
    uint64_t monster_get_drop_rate; // Monster::get_DropRate (FF1-FF6)
    uint64_t drop_lot_item;         // BattleItemDropPlug::LotIndividualDropItem (FF1-FF6)
    uint64_t steal_item_fn;         // BattleFunction52*::StealItem (FF3-FF6)
    uint64_t random_range_int;      // UnityEngine.Random::Range(int, int) (FF3-FF6)
    uint64_t content_get_mes_id_item_name; // ContentUtitlity::GetMesIdItemName(int) (FF4-FF6)
    uint64_t msg_mgr_get_message;          // MessageManager::GetMessage(string, bool) (FF4-FF6)
    uint64_t master_get_inst_fn;           // Singleton<MasterManager>::get_Instance
    uint64_t master_get_inst_mi_slot;      // GOT slot -> MethodInfo* for get_Instance
    uint64_t master_get_data_fn;           // MasterManager::GetData<T>(int)
    uint64_t content_get_data_mi_slot;     // GOT slot -> MethodInfo* for GetData<Content>
    uint64_t drop_weight_fn;               // Global drop-slot weight lookup(string key) -> int
    uint64_t drop_weight_base;             // First of 8 consecutive GOT slots for slot weight keys
    uint64_t il2cpp_init_meta_fn;          // il2cpp_codegen_initialize_runtime_metadata

    // Area treasure chest tracker (FF1-FF6)
    uint64_t map_ui_get_treasure_flag;     // Last.Map.MapUIManager::GetTreasureFlag(int)
    uint64_t user_data_get_area_id;        // Last.Management.UserDataManager::get_CurrentAreaId
    uint64_t user_data_update_chest_cnt;   // Last.Management.UserDataManager::UpdateOpenChestCount
    uint64_t area_get_data_mi_slot;        // GOT slot -> MethodInfo* for GetData<Area>

    // Dynamic enemy sprite top-bound anchor (FF1-FF6)
    uint64_t il2cpp_resolve_icall;         // il2cpp_resolve_icall(const char* name)
    uint64_t renderer_bounds_icall_str;    // "UnityEngine.Renderer::get_bounds_Injected"
} GameProfile;

// Currently active profile (NULL if unknown build_id).
extern const GameProfile *g_game_profile;

// Active Boehm GC hook addresses (resolved via runtime signature scan or profile fallback).
extern uint64_t g_gc_push_current_stack;
extern uint64_t g_gc_heap_lo_ptr;
extern uint64_t g_gc_heap_hi_ptr;
extern uint64_t g_gc_mark_fn;

// Look up a profile by main NSO build_id and activate it.
const GameProfile *game_profile_select_by_build_id(const char *build_id);

// Find a profile by short id (e.g., "ff6"), or NULL.
const GameProfile *game_profile_find_by_id(const char *id);

// Iterate over all registered profiles.
const GameProfile *game_profile_all(int *out_count);

#ifdef __cplusplus
}
#endif
