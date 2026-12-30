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
        case 26: // Fire-Powered Ship
        case 34: // Ronka Ruins
        case 40: // Castle Exdeath
        case 54: // Big Bridge
        case 56: // Xezat's Fleet
        case 57: // Barrier Tower
        case 66: // Fork Tower
        case 67: // Fork Tower - Black Tower
        case 68: // Fork Tower - White Tower
        case 71: // Tower of Walse
        case 79: // Forest of Moore
        case 83: // Tower of Walse
        case 86: // Forest of Moore
            return 1;
        default: return 0;
        }
    }
    if (strcmp(game_id, "ff6") == 0) {
        switch (area_id) {
        case 17: // Imperial Camp
        case 19: // Dreamscape - Doma Castle
        case 22: // Phantom Train
        case 23: // Dreamscape - Phantom Train
        case 40: // Vector
        case 41: // Imperial Palace
        case 43: // Magitek Factory
        case 44: // Magitek Research Facility
        case 49: // Crumbling House
        case 51: // Dreamscape
        case 52: // Dreamscape - Cave
        case 56: // Burning Home
        case 58: // Floating Continent
        case 62: // Imperial Observation Post
        case 63: // Cave to the Sealed Gate
            return 1;
        default: return 0;
        }
    }
    return 0;
}
