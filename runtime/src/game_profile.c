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
        .ff5_get_result_abp = 0x7102bde750ull,
        .ff5_can_equipped = 0x7102b26950ull,
        .ff5_free_cmd_enabled = 1ull,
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
