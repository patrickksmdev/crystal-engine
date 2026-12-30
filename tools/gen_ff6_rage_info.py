#!/usr/bin/env python3
"""Generate runtime/src/plugins/ff_pr/ff6_rage_info.h from FF6 master_assets_all.bundle
and message_switch_assets_all.bundle.

Provides each Rage's action breakdown (from rage_ability_random_group_id) and elemental
weak/resist/immune/absorb summary for the in-battle Rage preview tooltip.
"""
import os
import re
import sys

sys.path.insert(0, os.path.dirname(__file__))
from gen_treasure_data import decompress_bundle
from gen_bestiary_data import find_csv

HERE = os.path.dirname(__file__)
MASTER_PATH = "/games/crystal-recomp/games/ff6/romfs/Data/StreamingAssets/aa/Switch/master_assets_all.bundle"
MSG_PATH = "/games/crystal-recomp/games/ff6/romfs/Data/StreamingAssets/aa/Switch/message_switch_assets_all.bundle"
OUT_PATH = os.path.join(HERE, "..", "runtime", "src", "plugins", "ff_pr", "ff6_rage_info.h")

# Verified from FF6 Switch master_assets_all.bundle condition table + Il2CppDumper ConditionType
INIT_COND_NAMES = {
    33: "Invisible",
    88: "Poison",
    89: "Darkness",
    90: "Sap",
    91: "Berserk",
    92: "Reflect",
    93: "Protect",
    94: "Shell",
    95: "Haste",
    96: "Float",
}

EXCLUDED_RAGE_MIDS = {56, 65, 188}

# FF6 AttributeType enum names (verified from Il2CppDumper Last.Defaine.AttributeType)
ELEM_NAMES = {
    1: "Fire",
    2: "Ice",
    3: "Bolt",
    4: "Earth",
    5: "Ice",
    6: "Poison",
    7: "Earth",
    8: "Holy",
    9: "Water",
    10: "Wind",
}


def strip_tags(s):
    s = re.sub(r"<[^>]+>", "", s)
    return s.strip()


def c_escape(s):
    return s.replace("\\", "\\\\").replace('"', '\\"')


def main():
    mb = decompress_bundle(MASTER_PATH)
    msgb = decompress_bundle(MSG_PATH)
    txt = msgb.decode("utf-8", errors="ignore")

    # Gather English messages (index 6 in FF6 Switch message bundle)
    msgs = {}
    for m in re.finditer(r"(MSG_[A-Z_0-9]+)\t([^\r\n]+)", txt):
        msgs.setdefault(m.group(1), []).append(m.group(2))

    def get_en(key):
        vals = msgs.get(key)
        if not vals:
            return ""
        if len(vals) > 6:
            return strip_tags(vals[6])
        return strip_tags(vals[0])

    # Content table: ability_id (type_id == 4) -> English name
    c_rows = find_csv(mb, "id,mes_id_name,mes_id_battle")
    ab_names = {}
    for r in c_rows[1:]:
        if len(r) >= 7 and r[5] == "4" and r[6].isdigit():
            aid = int(r[6])
            name = get_en(r[1])
            if name and name != "None":
                ab_names[aid] = name

    # Ability table: ability_id -> attribute_id bitmask (plus attribute_group_id)
    ab_rows = find_csv(mb, "id,sort_id,ability_lv")
    ah = ab_rows[0]
    ci_ab_id = ah.index("id")
    ci_ab_attr = ah.index("attribute_id")
    ab_attr_mask = {}
    for r in ab_rows[1:]:
        if len(r) > max(ci_ab_id, ci_ab_attr) and r[ci_ab_id].isdigit() and r[ci_ab_attr].isdigit():
            attr = int(r[ci_ab_attr])
            if 1 <= attr <= 23:
                ab_attr_mask[int(r[ci_ab_id])] = 1 << attr

    # ability_random_group: group_id -> list[(ability_id, rate)]
    rg_rows = find_csv(mb, "id,group_id,ability_id")
    rg_map = {}
    for r in rg_rows[1:]:
        if len(r) >= 4 and r[1].isdigit() and r[2].isdigit() and r[3].isdigit():
            gid, aid, rate = int(r[1]), int(r[2]), int(r[3])
            if aid > 0 and rate > 0:
                rg_map.setdefault(gid, []).append((aid, rate))

    # attribute_group: group_id -> {elem_id: value} (1=weak, 2=resist, 3=immune, 4=absorb in PR)
    # Verify header first
    ag_rows = find_csv(mb, "id,group_id,attribute_id")
    ag_map = {}
    if ag_rows:
        agh = ag_rows[0]
        ci_g = agh.index("group_id") if "group_id" in agh else 1
        ci_a = agh.index("attribute_id") if "attribute_id" in agh else 2
        ci_v = agh.index("attribute_value") if "attribute_value" in agh else -1
        if ci_v < 0:
            for i, h in enumerate(agh):
                if i not in (0, ci_g, ci_a):
                    ci_v = i
                    break
        for r in ag_rows[1:]:
            if len(r) > max(ci_g, ci_a, ci_v) and r[ci_g].isdigit() and r[ci_a].isdigit() and r[ci_v].isdigit():
                ag_map.setdefault(int(r[ci_g]), {})[int(r[ci_a])] = int(r[ci_v])

    # condition_group (big table containing 3935,903,93,1,0): group_id -> list[condition_id]
    raw_mb = mb.decode("latin-1")
    cg_map = {}
    cg_idx = raw_mb.find("id,group_id,condition_id,type_id,invocation_rate")
    if cg_idx >= 0:
        cg_end = raw_mb.find("\n", cg_idx)
        for line in raw_mb[cg_end + 1:].splitlines():
            parts = line.split(",")
            if len(parts) < 5 or not parts[0].isdigit() or not parts[1].isdigit() or not parts[2].isdigit():
                if parts and parts[0].strip() and not parts[0].strip().isdigit():
                    break
                continue
            cg_map.setdefault(int(parts[1]), []).append(int(parts[2]))

    # Monster table
    mon_rows = find_csv(mb, "id,mes_id_name,cursor_x_position")
    mh = mon_rows[0]
    ci_id = mh.index("id")
    ci_name = mh.index("mes_id_name")
    ci_init_cond = mh.index("initial_condition")
    ci_rage_grp = mh.index("rage_ability_random_group_id")
    ci_res_attr = mh.index("resistance_attribute")

    entries = []
    for r in mon_rows[1:]:
        if len(r) <= max(ci_id, ci_name, ci_rage_grp, ci_res_attr) or not r[ci_id].isdigit():
            continue
        mid = int(r[ci_id])
        if mid < 1 or mid > 255 or mid in EXCLUDED_RAGE_MIDS:
            continue
        mname = get_en(r[ci_name]) or f"#{mid}"
        rg_id = int(r[ci_rage_grp]) if r[ci_rage_grp].isdigit() else 0
        acts = rg_map.get(rg_id, [])
        merged = []
        idx_by_name = {}
        act_attr_mask = 0
        for aid, rate in acts:
            act_attr_mask |= ab_attr_mask.get(aid, 0)
            aname = ab_names.get(aid, f"#{aid}")
            if aname in idx_by_name:
                i = idx_by_name[aname]
                merged[i] = (aname, merged[i][1] + rate)
            else:
                idx_by_name[aname] = len(merged)
                merged.append((aname, rate))
        act_parts = [f"{aname} ({rate}%)" for aname, rate in merged]
        actions_str = " / ".join(act_parts) if act_parts else "-"

        ra_id = int(r[ci_res_attr]) if r[ci_res_attr].isdigit() else 0
        weak, resist, immune, absorb = [], [], [], []
        for eid, val in sorted(ag_map.get(ra_id, {}).items()):
            ename = ELEM_NAMES.get(eid)
            if not ename:
                continue
            if val == 1:
                weak.append(ename)
            elif val == 2:
                resist.append(ename)
            elif val == 3:
                immune.append(ename)
            elif val == 4:
                absorb.append(ename)

        ic_id = int(r[ci_init_cond]) if r[ci_init_cond].isdigit() else 0
        statuses = []
        seen_st = set()
        for cid in cg_map.get(ic_id, []):
            sname = INIT_COND_NAMES.get(cid)
            if sname and sname not in seen_st:
                seen_st.add(sname)
                statuses.append(sname)

        entries.append((
            mid,
            act_attr_mask,
            mname,
            actions_str,
            ", ".join(statuses),
            ", ".join(weak),
            ", ".join(resist),
            ", ".join(immune),
            ", ".join(absorb),
        ))

    entries.sort(key=lambda x: x[0])

    lines = [
        "#pragma once",
        "#include <stdint.h>",
        "",
        "// Auto-generated by tools/gen_ff6_rage_info.py.",
        "// Action breakdown and elemental profile for each FF6 Rage.",
        "typedef struct {",
        "    uint8_t mid;",
        "    uint32_t action_attr_mask;",
        "    const char *name;",
        "    const char *actions;",
        "    const char *statuses;",
        "    const char *weak;",
        "    const char *resist;",
        "    const char *immune;",
        "    const char *absorb;",
        "} Ff6RageInfoEntry;",
        "",
        f"static const Ff6RageInfoEntry k_ff6_rage_info[{len(entries)}] = {{",
    ]
    for mid, act_attr_mask, mname, actions_str, statuses_str, weak, resist, immune, absorb in entries:
        lines.append(
            f'    {{{mid}, 0x{act_attr_mask:x}u, "{c_escape(mname)}", "{c_escape(actions_str)}", '
            f'"{c_escape(statuses_str)}", "{c_escape(weak)}", "{c_escape(resist)}", '
            f'"{c_escape(immune)}", "{c_escape(absorb)}"}},'
        )
    lines.append("};")
    lines.append(f"static const int k_ff6_rage_info_count = {len(entries)};")
    lines.append("")

    with open(OUT_PATH, "w", encoding="utf-8") as f:
        f.write("\n".join(lines))
    print(f"Wrote {OUT_PATH} ({len(entries)} rages)")
    for e in entries[:5]:
        print(" ", e)


if __name__ == "__main__":
    main()
