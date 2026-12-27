#!/usr/bin/env python3
"""Generate runtime/src/bestiary_data.h from FF1-FF6 master_assets_all.bundle."""
import os
import sys

sys.path.insert(0, os.path.dirname(__file__))
from gen_treasure_data import decompress_bundle

GAMES = ["ff1", "ff2", "ff3", "ff4", "ff5", "ff6"]
GAMES_ROOT = "/games/crystal-recomp/games"
OUT_PATH = os.path.join(os.path.dirname(__file__), "..", "runtime", "src", "bestiary_data.h")


def main():
    lines = [
        "#pragma once",
        "#include <stdint.h>",
        "",
        "typedef struct { uint16_t area_id; uint16_t monster_id; } BestiaryEntry;",
        "typedef struct { uint16_t area_id; const char *mes_id; } BestiaryAreaEntry;",
        "",
    ]
    for g in GAMES:
        bp = os.path.join(
            GAMES_ROOT,
            g,
            "romfs/Data/StreamingAssets/aa/Switch/master_assets_all.bundle",
        )
        out = decompress_bundle(bp)

        a_idx = out.find(b"id,map_type,area_name")
        a_end = out.find(b"\x00", a_idx)
        areas = {}
        world_map_ids = []
        for l in out[a_idx:a_end].decode("utf-8", "replace").splitlines()[1:]:
            parts = l.strip().split(",")
            if len(parts) >= 3 and parts[0].isdigit():
                aid = int(parts[0])
                areas[aid] = parts[2].strip()
                if parts[1].strip() == "0":
                    world_map_ids.append(aid)
        # In FF1/FF2/FF3 there is a single world map (area_id=1) whose
        # habitat_point entries use area_id=0. Skip FF4 (3 separate world maps),
        # FF5 (3 sequential worlds under area_id=1), and FF6 (WoB/WoR under
        # area_id=1) so we never show a misleading combined total.
        single_wm_id = (
            world_map_ids[0]
            if (len(world_map_ids) == 1 and g not in ("ff5", "ff6"))
            else None
        )

        hp_idx = out.find(b"id,area_id,group_id,pos_x,pos_y")
        hp_end = out.find(b"\x00", hp_idx)
        grp_to_areas = {}
        for l in out[hp_idx:hp_end].decode("utf-8", "replace").splitlines()[1:]:
            parts = l.strip().split(",")
            if len(parts) >= 3 and parts[1].isdigit() and parts[2].isdigit():
                aid = int(parts[1])
                grp = int(parts[2])
                if aid == 0 and single_wm_id is not None:
                    aid = single_wm_id
                if aid > 0:
                    grp_to_areas.setdefault(grp, set()).add(aid)

        pb_idx = out.find(b"id,monster_id,habitat_point_group_id")
        pb_end = out.find(b"\x00", pb_idx)
        pairs = set()
        used_areas = set()
        for l in out[pb_idx:pb_end].decode("utf-8", "replace").splitlines()[1:]:
            parts = l.strip().split(",")
            if len(parts) >= 3 and parts[1].isdigit() and parts[2].isdigit():
                mid = int(parts[1])
                grp = int(parts[2])
                if mid <= 0:
                    continue
                for aid in grp_to_areas.get(grp, ()):
                    if aid > 0:
                        pairs.add((aid, mid))
                        used_areas.add(aid)

        entry_list = sorted(pairs)
        area_list = sorted(used_areas)

        lines.append(f"// {g}: {len(entry_list)} monster-area pairs across {len(area_list)} areas")
        lines.append(f"static const BestiaryEntry k_{g}_bestiary[{len(entry_list)}] = {{")
        for aid, mid in entry_list:
            lines.append(f"    {{ {aid}u, {mid}u }},")
        lines.append("};")
        lines.append(f"static const BestiaryAreaEntry k_{g}_bestiary_areas[{len(area_list)}] = {{")
        for aid in area_list:
            mid = areas.get(aid, "")
            lines.append(f'    {{ {aid}u, "{mid}" }},')
        lines.append("};")
        lines.append("")

    with open(OUT_PATH, "w") as f:
        f.write("\n".join(lines))
    print(f"Wrote {OUT_PATH} ({len(lines)} lines)")


if __name__ == "__main__":
    main()
