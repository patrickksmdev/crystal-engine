#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Per-build hook addresses and IL2CPP field offsets specific to the
// Final Fantasy I-VI Pixel Remaster plugin. Kept separate from the generic
// host GameProfile so future game plugins don't pollute core runtime headers.
typedef struct FfPrProfile {
    const char *id;          // Short identifier: "ff1" .. "ff6"
    const char *build_id;    // Main NSO build ID (lowercase hex)

    // Optional gameplay mod hooks (0 = not applicable / disabled)
    uint64_t ff5_add_passive;       // Serial.FF5.Management.JobInfomationData::AddPassive
    uint64_t ff5_remove_passive;    // Serial.FF5.Management.JobInfomationData::RemovePassive
    uint64_t ff5_change_parameter;  // Serial.FF5.Management.JobInfomationData::ChangeParameter
    uint64_t ff5_get_param_helper;  // OwnedCharacterData.Parameter helper (used by ResetCorrectionParameter)
    uint64_t ff5_can_equipped;      // Serial.FF5.Management.JobInfomationData::CanEquipped
    uint64_t ff5_free_cmd_enabled;  // non-zero when FF5 free-command-slots hooks are mapped for this build
    uint64_t ff5_add_release_job;   // Last.Management.UserDataClient::AddReleaseJob
    uint64_t ff5_is_usable_command; // Serial.FF5.Management.FieldData::IsUsableCommand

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
    uint64_t beast_field_instance;  // FF6: Last.Map.Encount.BeastFieldEncount::Instance()
    uint64_t beast_field_create_party; // FF6: BeastFieldEncount::CreateLotteryMonsterParty()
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
    uint64_t map_ui_get_flag;              // Last.Map.MapUIManager::GetFlag(int, DataStorage.Category)
    uint64_t user_data_get_area_id;        // Last.Management.UserDataManager::get_CurrentAreaId
    uint64_t user_data_update_chest_cnt;   // Last.Management.UserDataManager::UpdateOpenChestCount
    uint64_t area_get_data_mi_slot;        // GOT slot -> MethodInfo* for GetData<Area>

    // Dynamic enemy sprite top-bound anchor (FF1-FF6)
    uint64_t il2cpp_resolve_icall;         // il2cpp_resolve_icall(const char* name)
    uint64_t renderer_bounds_icall_str;    // "UnityEngine.Renderer::get_bounds_Injected"

    // Contextual skill weakness indicator (prototype: FF6)
    uint64_t ability_set_desc;             // BattleQuantityAbilityInfomationController::SetDescriptionText
    uint64_t ability_close;                // BattleQuantityAbilityInfomationController::Close
    uint64_t item_set_desc_idx;            // BattleItemInfomationController::SetDescription(int index)
    uint64_t item_equip_set_desc_idx;      // BattleItemInfomationController::SetEquipDescription(int index)
    uint64_t item_set_desc;                // BattleItemInfomationController::SetDescriptionMessage(OwnedItemData)
    uint64_t item_reset;                   // BattleItemInfomationController::Reset
    uint32_t item_data_list_off;           // KeyInput.BattleItemInfomationController::dataList offset (equipList = +8)
    uint64_t battle_cmd_normal_init;       // BattleCommandSelectController::NormalInit
    uint64_t battle_cmd_set_selected;      // BattleCommandSelectController::set_SelectedCommand
    uint32_t char_equip_dict_off;          // OwnedCharacterData::<EquipmentData> offset (0x30 FF1-4, 0x38 FF5-6)
    uint64_t target_set_ability;           // BattleTargetSelectController::set_TargetAbility
    uint64_t target_reset;                 // BattleTargetSelectController::Reset
    uint32_t ability_data_list_off;        // List<T>* field offset on ability controller
    uint32_t ability_item_owned_off;       // 0 if List<OwnedAbility>, else offset to OwnedAbility* inside element
    uint32_t param_undead_off;             // CharacterParameterBase::undead bool offset (0 if N/A)
    uint64_t fg_get_data_fn;               // MasterManager::GetData<FunctionGroup>(int)
    uint64_t fg_get_data_mi_slot;          // GOT slot -> MethodInfo* for GetData<FunctionGroup>

    // Pause turbo in menus hooks (FF1-FF6)
    uint64_t menu_mgr_update;              // Last.UI.MenuManager::UpdateController
    uint64_t shop_ctrl_update;             // Last.UI.KeyInput.ShopController::UpdateController
    uint64_t battle_cmd_update;            // Last.UI.KeyInput.BattleCommandSelectController::UpdateController
    uint64_t battle_target_update;         // Last.UI.KeyInput.BattleTargetSelectController::UpdateController
    uint64_t battle_item_update;           // Last.UI.KeyInput.BattleItemInfomationController::UpdateController
    uint64_t result_ui_update;             // Last.UI.ResultUIManager::UpdateController
    uint64_t battle_pause_update;          // Last.UI.KeyInput.BattlePauseController::UpdateSelect
    uint64_t title_menu_update;            // Last.UI.KeyInput.TitleMenuCommandController::UpdateController
    uint64_t title_window_update;          // Last.UI.KeyInput.TitleWindowController::Update (Press Any Button screen)
    uint64_t save_window_update;           // Last.UI.SaveWindowManager::UpdateController (guarded by IsOpen @ 0x20)
    uint64_t party_setting_update;         // Last.Management.PartySettingManager::UpdateController (guarded by isOpen @ 0x29)
    uint64_t gps_menu_update;              // Last.Management.GpsMenuUIManager::UpdateController (guarded by controller->IsOpne @ +0x28/+0x18)
    uint64_t expand_minimap_update;        // Last.Management.ExpandMinimapUIManager::UpdateController (guarded by controller->IsOpen @ +0x20/+0x38)
    uint64_t field_help_update;            // Last.UI.KeyInput.FieldHelpController::UpdateController (field pause menu, guarded by IsOpen @ 0x18)
    uint64_t msg_select_update;            // Last.Management.MessageSelectWindowManager::UpdateController (Yes/No choice, guarded by isOpen @ 0x40)
    uint64_t msg_choice_update;            // Last.Management.MessageChoiceWindowManager::UpdateController (multi-choice, guarded by isOpen @ msg_choice_open_off)
    uint32_t msg_choice_open_off;          // MessageChoiceWindowManager::isOpen offset (0x40 FF1-FF5, 0x58 FF6)
    uint64_t select_field_content_update;  // Last.UI.Common.SelectFieldContentControllerBase::UpdateStateMachine (NPC item select, guarded by stateMachine.current.Tag != 0)
    uint64_t load_game_set_active;         // Last.UI.KeyInput.LoadGameWindowController::SetActive(bool)
    uint64_t map_ui_update;                // Last.Map.MapUIManager::UpdateController (clears load_game_open in-game)
    uint32_t menu_main_ctrl_off;           // MenuManager::mainMenuController offset (0x50 FF1-FF4, 0x58 FF5-FF6)

    // Battle SE cleanup hooks (FF1-FF6; Last.Management.AudioManager)
    uint64_t audio_play_se;                // AudioManager::PlaySe(int, float, float, float) -> int
    uint64_t audio_stop_se;                // AudioManager::Stop(int, float)
    uint64_t battle_start_win_result;      // Last.Battle.BattleController::StartWinResult()

    // Defensive teardown guard (FF1-FF6; EntityMeshRenderer::get_material + EffectReaction::End)
    uint64_t entity_get_material;          // EntityMeshRenderer::get_material()
    uint32_t entity_renderer_off;          // EntityMeshRenderer::meshRenderer offset (0x30 FF1-FF4, 0x40 FF5, 0x38 FF6)
    uint64_t effect_reaction_end;          // Last.Battle.Effect.EffectReaction::End()
    uint32_t effect_attack_renderer_off;   // EffectReaction::attackRenderer offset (emr[] = +8, playerEmr[] = +16)
} FfPrProfile;

const FfPrProfile *ff_pr_profile_find_by_build_id(const char *build_id);
const FfPrProfile *ff_pr_active_profile(void);

#ifdef __cplusplus
}
#endif
