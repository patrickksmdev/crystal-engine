#pragma once
#include <stdint.h>

// Per-item scenario flag entry for game-specific area extras (e.g. FF5 Pianos,
// FF5 Bard Songs). Global flag index is (category * 256 + bit), where category:
//   0 = ScenarioFlag1, 1 = ScenarioFlag2, 2 = ScenarioFlag3, 3 = ScenarioFlag4.
// world_mask is a game-specific bitmask (for FF5: bit0=W1, bit1=W2, bit2=W3).
typedef struct {
    uint16_t area_id;
    uint16_t scenario_flag; // 0..1023 passed to MapUIManager::GetFlag(flag, kScenarioFlag1=0)
    uint8_t world_mask;     // bit0=W1, bit1=W2, bit2=W3
} AreaExtraFlagEntry;

// FF5: 8 Pianos (ScenarioFlag1 bits 220..227)
//   W1 (Bartz): 5 | W2 (Galuf): 2 | W3 (Merged): 8
static const AreaExtraFlagEntry k_ff5_pianos[8] = {
    {  9u, 220u, 0x5u }, // Tule (map_20011)           - W1, W3
    { 14u, 221u, 0x5u }, // Carwen (map_20021)         - W1, W3
    { 25u, 222u, 0x5u }, // Karnak (map_20061)         - W1, W3
    { 30u, 223u, 0x5u }, // Jachol (map_20081)         - W1, W3
    { 31u, 224u, 0x5u }, // Crescent (map_20101)       - W1, W3
    { 41u, 225u, 0x6u }, // Regole (map_20151)         - W2, W3
    { 59u, 226u, 0x6u }, // Moore (map_20161)          - W2, W3
    { 73u, 227u, 0x4u }, // Phantom Village (map_20201)- W3
};

// FF5: 8 Bard Songs (ScenarioFlag1..3)
//   W1 (Bartz): 3 | W2 (Galuf): 2 | W3 (Merged): 8
static const AreaExtraFlagEntry k_ff5_songs[8] = {
    { 28u, 256u + 92u, 0x4u }, // Ancient Library: Mana's Paean (W3)
    { 29u, 512u +  4u, 0x5u }, // Istory: Romeo's Ballad (W1, W3)
    { 31u, 256u + 25u, 0x5u }, // Crescent: Mighty March (W1, W3)
    { 31u, 256u +  1u, 0x4u }, // Crescent: Sinewy Etude (W3 - requires all 8 pianos)
    { 31u, 256u +  2u, 0x4u }, // Crescent: Hero's Rime (W3 - requires all 8 pianos)
    { 36u, 207u,       0x5u }, // Lix: Alluring Air (W1, W3)
    { 49u, 255u,       0x6u }, // Kelb: Requiem (W2, W3)
    { 52u, 210u,       0x6u }, // Surgate Castle: Swift Song (W2, W3)
};
