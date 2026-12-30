import py_compile
import re
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SRC = ROOT / "runtime" / "src"
FF_PR = SRC / "plugins" / "ff_pr"


class TestArchitectureInvariants(unittest.TestCase):
    def test_menu_h_free_of_game_specific_symbols(self):
        text = (SRC / "nnsdk" / "nvn" / "menu.h").read_text()
        forbidden = (
            "prism_menu_ff",
            "prism_menu_enemy_",
            "prism_enemy_atb_",
            "prism_treasure_",
            "prism_bestiary_",
            "prism_rage_",
            "PrismEnemyAtbEntry",
            "PrismTreasureSnapshot",
            "PrismBestiarySnapshot",
            "PrismRageSnapshot",
            "PRISM_ST_",
            "has_rage",
            "has_blue_magic",
        )
        for token in forbidden:
            self.assertNotIn(token, text, f"Game-specific token leaked into menu.h: {token}")

    def test_host_does_not_include_ff_pr_plugin(self):
        for path in SRC.rglob("*"):
            if not path.is_file() or FF_PR in path.parents:
                continue
            if path.suffix not in (".c", ".cpp", ".h", ".hpp"):
                continue
            text = path.read_text(errors="ignore")
            self.assertIsNone(
                re.search(r'^\s*#\s*include\s+["<][^">]*plugins/ff_pr/', text, re.MULTILINE),
                f"Host file {path.relative_to(ROOT)} directly includes plugins/ff_pr/",
            )

    def test_ff_pr_ui_ini_keys_round_trip(self):
        text = (FF_PR / "ff_pr_ui.cpp").read_text()
        load_m = re.search(
            r"void load_setting\(.*?\n(.*?)\n\}\n\nvoid save_settings",
            text,
            re.DOTALL,
        )
        save_m = re.search(
            r"void save_settings\(.*?\n(.*?)\n\}",
            text,
            re.DOTALL,
        )
        self.assertIsNotNone(load_m, "load_setting() not found in ff_pr_ui.cpp")
        self.assertIsNotNone(save_m, "save_settings() not found in ff_pr_ui.cpp")

        load_keys = set(re.findall(r'key\s*==\s*"([^"]+)"', load_m.group(1)))
        save_keys = set(re.findall(r'fprintf\(f,\s*"([a-zA-Z0-9_]+)=', save_m.group(1)))

        self.assertGreater(len(save_keys), 20)
        self.assertEqual(
            load_keys,
            save_keys,
            f"INI key mismatch: only_in_load={sorted(load_keys - save_keys)}, "
            f"only_in_save={sorted(save_keys - load_keys)}",
        )

    def test_python_generators_compile(self):
        gen_scripts = sorted((ROOT / "tools").glob("gen_*.py"))
        self.assertGreater(len(gen_scripts), 0)
        for script in gen_scripts:
            py_compile.compile(str(script), doraise=True)

    def test_ff_pr_internal_helpers_behavior(self):
        import shutil
        import subprocess
        import tempfile

        cc = shutil.which("clang") or shutil.which("cc")
        if not cc:
            self.skipTest("No C compiler available")

        code = r"""
#include <assert.h>
#include <stdint.h>
#include "game_profile.h"
#include "plugins/ff_pr/ff_pr_internal.h"

const GameProfile *g_game_profile = NULL;
void *gamelib_handle(void) { return NULL; }

int main(void) {
    assert(ff_pr_active_game() == FF_PR_GAME_UNKNOWN);
    assert(!ff_pr_is_game(FF_PR_GAME_FF6));

    static const GameProfile p_ff6 = { .id = "ff6" };
    g_game_profile = &p_ff6;
    assert(ff_pr_active_game() == FF_PR_GAME_FF6);
    assert(ff_pr_is_game(FF_PR_GAME_FF6));
    assert(!ff_pr_is_game(FF_PR_GAME_FF5));

    static const GameProfile p_bad = { .id = "ff9" };
    g_game_profile = &p_bad;
    assert(ff_pr_active_game() == FF_PR_GAME_UNKNOWN);

    static const GameProfile p_long = { .id = "ff6x" };
    g_game_profile = &p_long;
    assert(ff_pr_active_game() == FF_PR_GAME_UNKNOWN);

    assert(!ff_pr_ptr_valid(0));
    assert(!ff_pr_ptr_valid(0xfff8ull));
    assert(!ff_pr_ptr_valid(0x10004ull));
    assert(ff_pr_ptr_valid(0x10000ull));
    assert(ff_pr_ptr_valid_unaligned(0x10004ull));
    assert(!ff_pr_ptr_valid(0x8000000000ull));
    return 0;
}
"""
        with tempfile.TemporaryDirectory() as td:
            c_path = Path(td) / "t.c"
            bin_path = Path(td) / "t"
            c_path.write_text(code)
            subprocess.run(
                [cc, "-std=c11", f"-I{SRC}", str(c_path), "-o", str(bin_path), "-ldl"],
                check=True,
            )
            subprocess.run([str(bin_path)], check=True)


if __name__ == "__main__":
    unittest.main()
