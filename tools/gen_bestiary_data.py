#!/usr/bin/env python3
"""Generate runtime/src/plugins/ff_pr/bestiary_data.h from FF1-FF6 master_assets_all.bundle.

Uses the exact encounter tables (map.csv, encount_area_grid.csv, monster_set.csv,
monster_party.csv) intersected with picture_book.csv:
  - k_<g>_bestiary_maps:  world maps keyed by map_id (separates FF4/FF5/FF6 worlds!)
  - k_<g>_bestiary_areas: dungeons keyed by area_id (union of all map_ids in that area)
"""
import os
import sys

sys.path.insert(0, os.path.dirname(__file__))
from gen_treasure_data import decompress_bundle

GAMES = ["ff1", "ff2", "ff3", "ff4", "ff5", "ff6"]
GAMES_ROOT = "/games/crystal-recomp/games"
OUT_PATH = os.path.join(os.path.dirname(__file__), "..", "runtime", "src", "plugins", "ff_pr", "bestiary_data.h")


def find_csv(out: bytes, key: str):
    i = out.find(key.encode())
    if i < 0:
        return []
    s = out.rfind(b"\x00", 0, i) + 1
    e = out.find(b"\x00", i)
    txt = out[s:e].decode("utf-8", "replace").lstrip("\ufeff")
    return [l.strip().split(",") for l in txt.splitlines() if l.strip()]


def main():
    lines = [
        "#pragma once",
        "#include <stdint.h>",
        "",
        "typedef struct { uint16_t key_id; uint16_t monster_id; } BestiaryEntry;",
        "",
    ]

    for g in GAMES:
        bp = os.path.join(
            GAMES_ROOT,
            g,
            "romfs/Data/StreamingAssets/aa/Switch/master_assets_all.bundle",
        )
        out = decompress_bundle(bp)

        pb_rows = find_csv(out, "id,monster_id,habitat_point_group_id")
        pb_mids = {
            int(r[1])
            for r in pb_rows[1:]
            if len(r) >= 2 and r[1].isdigit() and int(r[1]) > 0
        }

        mp_rows = find_csv(out, "id,battle_background_asset_id")
        mp_hdr = mp_rows[0]
        m_cols = [
            i for i, h in enumerate(mp_hdr)
            if h.startswith("monster") and h[7:].isdigit()
        ]
        mp_map = {}
        for r in mp_rows[1:]:
            if not r[0].isdigit():
                continue
            pid = int(r[0])
            mp_map[pid] = {
                int(r[c])
                for c in m_cols
                if c < len(r) and r[c].isdigit() and int(r[c]) > 0
            }

        ms_rows = find_csv(out, "monster_set1,monster_set1_rate")
        ms_hdr = ms_rows[0]
        ms_cols = [
            i for i, h in enumerate(ms_hdr)
            if h.startswith("monster_set") and not h.endswith("_rate")
        ]
        ms_map = {}
        for r in ms_rows[1:]:
            if not r[0].isdigit():
                continue
            sid = int(r[0])
            mids = set()
            for c in ms_cols:
                if c < len(r) and r[c].isdigit() and int(r[c]) > 0:
                    mids |= mp_map.get(int(r[c]), set())
            ms_map[sid] = mids & pb_mids

        eg_rows = find_csv(out, "encount_area_grid_number,foot01_monster_set")
        eg_map = {}
        for r in eg_rows[1:]:
            if len(r) < 3 or not r[1].isdigit():
                continue
            gid = int(r[1]) // 100
            for val in r[2:]:
                if val.isdigit() and int(val) > 0:
                    eg_map.setdefault(gid, set()).update(ms_map.get(int(val), set()))

        m_rows = find_csv(out, "monster_set_id,encount_area_grid_id")
        m_hdr = m_rows[0]
        ci_mset = m_hdr.index("monster_set_id")
        ci_eg = m_hdr.index("encount_area_grid_id")
        ci_area = m_hdr.index("area_id")

        world_pairs = set()
        area_pairs = set()
        world_map_ids = set()
        dungeon_area_ids = set()
        dungeon_by_area = {}

        for r in m_rows[1:]:
            if not r[0].isdigit():
                continue
            map_id = int(r[0])
            mset_id = int(r[ci_mset]) if ci_mset < len(r) and r[ci_mset].isdigit() else 0
            eg_id = int(r[ci_eg]) if ci_eg < len(r) and r[ci_eg].isdigit() else 0
            area_id = int(r[ci_area]) if ci_area < len(r) and r[ci_area].isdigit() else 0

            if eg_id > 0:
                mids = eg_map.get(eg_id, set())
                if mids:
                    world_map_ids.add(map_id)
                    for mid in mids:
                        world_pairs.add((map_id, mid))
            if mset_id > 0 and area_id > 0:
                mids = ms_map.get(mset_id, set())
                if mids:
                    dungeon_by_area.setdefault(area_id, []).append((map_id, mids))

        # Split dungeon areas that contain disjoint encounter-table components
        # (e.g. FF6 Cave to South Figaro / Narshe across story phases) into
        # per-map entries so Bestiary counters match the active phase.
        split_areas = 0
        for area_id, maps in dungeon_by_area.items():
            comps = []
            for map_id, mids in maps:
                hit = [i for i, (_, cm) in enumerate(comps) if cm & mids]
                if not hit:
                    comps.append(([map_id], set(mids)))
                else:
                    base = hit[0]
                    comps[base][0].append(map_id)
                    comps[base][1].update(mids)
                    for j in reversed(hit[1:]):
                        comps[base][0].extend(comps[j][0])
                        comps[base][1].update(comps[j][1])
                        comps.pop(j)
            if len(comps) > 1:
                split_areas += 1
                for comp_maps, comp_mids in comps:
                    for map_id in comp_maps:
                        if map_id in world_map_ids:
                            continue
                        world_map_ids.add(map_id)
                        for mid in comp_mids:
                            world_pairs.add((map_id, mid))
            else:
                dungeon_area_ids.add(area_id)
                for mid in comps[0][1]:
                    area_pairs.add((area_id, mid))

        w_list = sorted(world_pairs)
        a_list = sorted(area_pairs)
        print(
            f"{g}: map_keys={len(world_map_ids)} ({len(w_list)} pairs, {split_areas} split areas), "
            f"dungeon_areas={len(dungeon_area_ids)} ({len(a_list)} pairs)"
        )

        lines.append(
            f"// {g}: {len(w_list)} world-map pairs ({len(world_map_ids)} map_ids), "
            f"{len(a_list)} dungeon-area pairs ({len(dungeon_area_ids)} area_ids)"
        )
        lines.append(f"static const BestiaryEntry k_{g}_bestiary_maps[{len(w_list)}] = {{")
        for kid, mid in w_list:
            lines.append(f"    {{ {kid}u, {mid}u }},")
        lines.append("};")
        lines.append(f"static const BestiaryEntry k_{g}_bestiary_areas[{len(a_list)}] = {{")
        for kid, mid in a_list:
            lines.append(f"    {{ {kid}u, {mid}u }},")
        lines.append("};")
        lines.append("")

    with open(OUT_PATH, "w") as f:
        f.write("\n".join(lines))
    print(f"Wrote {OUT_PATH} ({len(lines)} lines)")


if __name__ == "__main__":
    main()
