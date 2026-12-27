#!/usr/bin/env python3
"""Generate runtime/src/plugins/ff_pr/treasure_data.h from FF1-FF6 master_assets_all.bundle."""
import struct, sys, os
sys.path.insert(0, os.path.dirname(__file__))
from nso import _lz4_block_decompress

GAMES = ["ff1", "ff2", "ff3", "ff4", "ff5", "ff6"]
GAMES_ROOT = "/games/crystal-recomp/games"
OUT_PATH = os.path.join(os.path.dirname(__file__), "..", "runtime", "src", "plugins", "ff_pr", "treasure_data.h")

def decompress_bundle(bundle_path):
    with open(bundle_path, "rb") as f:
        data = f.read()
    pos = data.find(b"\x00") + 1 + 4
    pos = data.find(b"\x00", pos) + 1
    pos = data.find(b"\x00", pos) + 1
    size, c_blk, u_blk, flags = struct.unpack_from(">QIII", data, pos); pos += 20
    if flags & 0x200:
        pos = (pos + 15) & ~15
    comp = data[pos:pos + c_blk]
    info = _lz4_block_decompress(comp, u_blk) if (flags & 0x3f) in (2, 3) else comp
    p = 16
    num_blocks = struct.unpack_from(">I", info, p)[0]; p += 4
    blocks = [struct.unpack_from(">IIH", info, p + i * 10) for i in range(num_blocks)]
    cur = pos + c_blk
    if flags & 0x200:
        cur = (cur + 15) & ~15
    out = bytearray()
    for bu, bc, bf in blocks:
        chunk = data[cur:cur + bc]; cur += bc
        out.extend(_lz4_block_decompress(chunk, bu) if (bf & 0x3f) in (2, 3) else chunk)
    return bytes(out)

def main():
    lines = [
        "#pragma once",
        "#include <stdint.h>",
        "",
        "typedef struct { uint16_t flag; uint16_t area_id; uint8_t type; uint8_t count; } TreasureEntry;",
        "typedef struct { uint16_t area_id; const char *mes_id; } TreasureAreaEntry;",
        "",
    ]
    for g in GAMES:
        bp = os.path.join(GAMES_ROOT, g, "romfs/Data/StreamingAssets/aa/Switch/master_assets_all.bundle")
        out = decompress_bundle(bp)
        a_idx = out.find(b"id,map_type,area_name")
        a_end = out.find(b"\x00", a_idx)
        areas = {}
        for l in out[a_idx:a_end].decode("utf-8", "replace").splitlines()[1:]:
            parts = l.strip().split(",")
            if len(parts) >= 3 and parts[0].isdigit():
                areas[int(parts[0])] = parts[2].strip()

        t_idx = out.find(b"id,flag,gps_area_id,treasure_type,count")
        t_end = out.find(b"\x00", t_idx)
        entries = []
        used_areas = set()
        for l in out[t_idx:t_end].decode("utf-8", "replace").splitlines()[1:]:
            parts = l.strip().split(",")
            if len(parts) >= 5 and parts[1].isdigit() and parts[2].isdigit():
                flag = int(parts[1])
                area_id = int(parts[2])
                ttype = int(parts[3]) if parts[3].isdigit() else 1
                cnt = int(parts[4]) if parts[4].isdigit() else 1
                entries.append((flag, area_id, ttype, cnt))
                used_areas.add(area_id)

        entries.sort(key=lambda e: (e[1], e[2], e[0]))
        area_list = sorted(used_areas)

        lines.append(f"// {g}: {len(entries)} treasures across {len(area_list)} areas")
        lines.append(f"static const TreasureEntry k_{g}_treasures[{len(entries)}] = {{")
        for flag, area_id, ttype, cnt in entries:
            lines.append(f"    {{ {flag}u, {area_id}u, {ttype}u, {cnt}u }},")
        lines.append("};")
        lines.append(f"static const TreasureAreaEntry k_{g}_treasure_areas[{len(area_list)}] = {{")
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
