import re
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
FF_PR = ROOT / "runtime" / "src" / "plugins" / "ff_pr"


def extract_array_body(text: str, pattern: str) -> tuple[int, str]:
    m = re.search(pattern, text, re.DOTALL)
    if not m:
        raise AssertionError(f"Array not found for pattern: {pattern}")
    declared = int(m.group(1))
    return declared, m.group(2)


class TestGeneratedHeaders(unittest.TestCase):
    def test_ff6_rage_info_integrity(self):
        text = (FF_PR / "ff6_rage_info.h").read_text()
        declared, body = extract_array_body(
            text, r"k_ff6_rage_info\[(\d+)\]\s*=\s*\{(.*?)\n\};"
        )
        rows = re.findall(r"^\s*\{(\d+),\s*0x[0-9a-fA-F]+u,\s*\"", body, re.MULTILINE)
        self.assertEqual(len(rows), declared)
        mids = [int(r) for r in rows]
        self.assertEqual(len(mids), len(set(mids)), "duplicate Rage mid")
        self.assertTrue(all(1 <= m <= 255 for m in mids))
        # Non-Rage FF6 monsters excluded by gen_ff6_rage_parties.py
        for excluded in (56, 65, 188):
            self.assertNotIn(excluded, mids)

    def test_ff6_rage_parties_integrity(self):
        info_text = (FF_PR / "ff6_rage_info.h").read_text()
        _, info_body = extract_array_body(
            info_text, r"k_ff6_rage_info\[(\d+)\]\s*=\s*\{(.*?)\n\};"
        )
        valid_mids = {
            int(r) for r in re.findall(r"^\s*\{(\d+),\s*0x[0-9a-fA-F]+u,", info_body, re.MULTILINE)
        }

        parties_text = (FF_PR / "ff6_rage_parties.h").read_text()
        declared, body = extract_array_body(
            parties_text, r"k_ff6_rage_parties\[(\d+)\]\s*=\s*\{(.*?)\n\};"
        )
        entries = re.findall(
            r"^\s*\{(\d+),\s*(\d+),\s*\{(\d+),\s*(\d+),\s*(\d+)\}\}",
            body,
            re.MULTILINE,
        )
        self.assertEqual(len(entries), declared)

        party_ids = []
        for pid_s, cnt_s, m0_s, m1_s, m2_s in entries:
            pid, cnt = int(pid_s), int(cnt_s)
            mids = [int(m0_s), int(m1_s), int(m2_s)]
            party_ids.append(pid)
            self.assertGreaterEqual(cnt, 1)
            self.assertLessEqual(cnt, 3)
            for mid in mids[:cnt]:
                self.assertIn(mid, valid_mids, f"party {pid} references unknown Rage mid {mid}")
            for mid in mids[cnt:]:
                self.assertEqual(mid, 0, f"party {pid} has non-zero trailing slot")

        self.assertEqual(party_ids, sorted(set(party_ids)), "party_ids must be sorted and unique")

    def test_blue_magic_data_integrity(self):
        text = (FF_PR / "blue_magic_data.h").read_text()
        for game in ("ff5", "ff6"):
            ab_decl, ab_body = extract_array_body(
                text, rf"k_{game}_blue_ab_ids\[(\d+)\]\s*=\s*\{{(.*?)\}};"
            )
            ab_ids = [int(x) for x in re.findall(r"\d+", ab_body)]
            self.assertEqual(len(ab_ids), ab_decl)
            self.assertEqual(len(ab_ids), len(set(ab_ids)))

            ent_decl, ent_body = extract_array_body(
                text, rf"k_{game}_blue_entries\[(\d+)\]\s*=\s*\{{(.*?)\n\}};"
            )
            rows = re.findall(r"\{\s*(\d+),\s*(0x[0-9a-fA-F]+)u\s*\}", ent_body)
            self.assertEqual(len(rows), ent_decl)
            mids = [int(m) for m, _ in rows]
            self.assertEqual(len(mids), len(set(mids)), f"duplicate {game} blue magic mid")
            for mid, mask_hex in rows:
                self.assertGreater(int(mid), 0)
                self.assertGreater(int(mask_hex, 16), 0)

    def test_missable_monsters_integrity(self):
        text = (FF_PR / "missable_monsters.h").read_text()
        for game in ("ff2", "ff3", "ff4", "ff5", "ff6"):
            m = re.search(
                rf'strcmp\(game_id,\s*"{game}"\)\s*==\s*0\)\s*\{{(.*?)default:\s*return\s*0;',
                text,
                re.DOTALL,
            )
            self.assertIsNotNone(m, f"Missing {game} branch in missable_monsters.h")
            ids = [int(x) for x in re.findall(r"case\s+(\d+):", m.group(1))]
            self.assertGreater(len(ids), 0, f"Empty missable monster list for {game}")
            self.assertEqual(len(ids), len(set(ids)), f"Duplicate missable monster ID in {game}")
            self.assertTrue(all(x > 0 for x in ids))

    def test_bestiary_and_treasure_headers_non_empty(self):
        for fname in ("bestiary_data.h", "treasure_data.h", "missable_data.h"):
            path = FF_PR / fname
            self.assertTrue(path.exists(), f"Missing {fname}")
            self.assertGreater(path.stat().st_size, 500, f"{fname} unexpectedly small")


if __name__ == "__main__":
    unittest.main()
