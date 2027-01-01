"""Test US achievement rules through the bundled SDK without a disc or launcher."""
import concurrent.futures
import json
import os
from pathlib import Path
import re
import subprocess
import tempfile

import compile_pc as pc


EVENTS = """prologue_committed ship_bottle port_landing story_capture dunbar_key
bracelet_trade bios26_captured hq_entered drizzit_freed copper_drained
parallel_1_clear parallel_2_clear parallel_3_clear parallel_4_clear parallel_5_clear
clean_battle""".split()


def main():
    manifest = Path("recomplauncher.json").resolve()
    rows = sorted(json.loads(manifest.read_text(encoding="utf-8"))["achievements"],
                  key=lambda row: row["id"])
    assert [r["event"] for r in rows] == EVENTS, "Check stable achievement IDs"
    assert [r["id"] for r in rows if r.get("bonus")] == [16]
    assert sum(r["points"] for r in rows) == 235
    pc.OBJ.mkdir(parents=True, exist_ok=True)
    pc.build_achievement_list()
    sources = [Path("test_achievements.cpp"), Path("achievements.cpp"),
               *[p for p in pc.SDK_FILES if p.suffix == ".c"]]
    with concurrent.futures.ThreadPoolExecutor(6) as pool:
        objects = list(pool.map(pc.compile_one, sources))
    exe = Path("build/test_achievements.exe")
    pc.link(exe, objects)
    with tempfile.TemporaryDirectory(dir="build") as folder:
        log = Path(folder) / "test.log"
        env = dict(os.environ, RL_ACH_TEST=str(manifest), RL_ACH_TEST_LOG=str(log))
        env.pop("RL_SESSION", None)
        subprocess.run([exe], env=env, check=True, timeout=20)
        contents = log.read_text(encoding="utf-8")
        assert "Test Mode: no launcher" in contents and "PROBLEM" not in contents, contents
        actual = re.findall(r'Unlocked #(\d+) "([^"]+)" from event "([^"]+)"', contents)
        expected = [(str(r["id"]), r["title"], r["event"]) for r in rows]
        assert sorted(actual) == sorted(expected), contents
        assert "Casual (save_state)" in contents, contents
    print("All 16 synthetic unlocks matched the manifest once. Boundary tests passed.")


if __name__ == "__main__":
    main()
