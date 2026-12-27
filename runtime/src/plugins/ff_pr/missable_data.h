#pragma once
#include <stdint.h>
#include <string.h>

// Curated list of permanently missable area_ids verified from each game's
// master_assets_all.bundle and message_switch_assets_all.bundle.
static inline int ff_is_missable_area(const char *game_id, int32_t area_id) {
    if (!game_id || area_id <= 0) return 0;
    if (strcmp(game_id, "ff2") == 0) {
        switch (area_id) {
        case 24: // Dreadnought
        case 26: // Leviathan
        case 28: // Cyclone
        case 29: // Castle Palamecia
            return 1;
        default: return 0;
        }
    }
    if (strcmp(game_id, "ff3") == 0) {
        switch (area_id) {
        case 25: // Castle Hein
        case 29: // Cave of Tides
            return 1;
        default: return 0;
        }
    }
    if (strcmp(game_id, "ff4") == 0) {
        switch (area_id) {
        case 36: // Tower of Zot
        case 38: // Tower of Babil
        case 45: // Tower of Babil
        case 60: // Giant of Babil
            return 1;
        default: return 0;
        }
    }
    if (strcmp(game_id, "ff5") == 0) {
        switch (area_id) {
        case 13: // Ship Graveyard
        case 24: // Karnak Castle
        case 34: // Ronka Ruins
        case 40: // Castle Exdeath
        case 71: // Tower of Walse
        case 83: // Tower of Walse
            return 1;
        default: return 0;
        }
    }
    if (strcmp(game_id, "ff6") == 0) {
        switch (area_id) {
        case 17: // Imperial Camp
        case 40: // Vector
        case 43: // Magitek Factory
        case 44: // Magitek Research Facility
        case 58: // Floating Continent
        case 63: // Cave to the Sealed Gate
            return 1;
        default: return 0;
        }
    }
    return 0;
}
