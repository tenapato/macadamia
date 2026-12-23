#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Numbers and verdicts from made-up runs, the summary without private things, and the version code of an APK."""
import concurrent.futures, getpass, importlib.util, os, struct, sys, tempfile, unittest
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
sys.path.insert(0, str(Path(__file__).resolve().parent))
from test_picture import HUGE, png, scene
from thor import apk, report, route

spec = importlib.util.spec_from_file_location("thor_test", Path(__file__).resolve().parents[2] / "tools/thor-test.py")
thor_test = importlib.util.module_from_spec(spec)
sys.modules["thor_test"] = thor_test        # the processes that compare the pictures look for it by this name
spec.loader.exec_module(thor_test)


def section(intervals, seconds=10.0, busy=80):
    return {"name": "shrine", "seconds": seconds, "intervals_ms": intervals, "threads": {"draw": [5000, 100]},
            "probes": [{"gpu_busy": busy, "gpu_mhz": 680, "cpu_c": 70.0, "gpu_c": 60.0, "battery_c": 33.0, "free_mb": 3000, "game_mb": 5000, "swap_mb": 0, "gpu_mb": 3000}]}


class ReportTest(unittest.TestCase):
    def test_numbers(self):
        v = report.numbers(section([50.0] * 190 + [100.0] * 10))
        self.assertAlmostEqual(v["fps"], 1000 * 200 / 10500)
        self.assertEqual((v["p50"], v["p99"], v["worst"], v["slow"]), (50.0, 100.0, 100.0, 5.0))
        self.assertAlmostEqual(v["gpu_ms"], 0.8 * 52.5)
        self.assertAlmostEqual(v["threads"]["draw"][0], 5000 / (10000 / 52.5))      # ms per frame
        self.assertIsNone(report.numbers(section([50.0] * 5)))

    def test_speed(self):
        said = lambda *v: report.speed({"cold": v[0], "warm": v[1]}, {"cold": v[2], "warm": v[3]})[0]
        self.assertEqual(said(6.0, 16.0, 6.6, 17.7), "faster")          # cold and warm are far apart, and both got faster
        self.assertEqual(said(6.0, 16.0, 5.4, 14.3), "SLOWER")
        self.assertTrue(said(16.5, 15.0, 15.8, 16.4).startswith("no difference"))      # it got hotter: the first pair says slower, the second faster
        self.assertTrue(said(16.0, 16.0, 16.3, 16.3).startswith("no difference"))
        self.assertEqual(report.speed({"menu": 16.0}, {"menu": 20.0})[0], "one run each: no verdict")
        self.assertEqual(report.speed({}, {"warm": 20.0}), ("not measured", None))

    def test_summary(self):
        run = {"side": "old", "kind": "warm", "end": "closed by the test", "sections": [section([60.0] * 200)]}
        side = {"title": "0.1", "version": "0.1", "driver's build": "a | b", "all settings": "A=1"}
        text = report.summary({"runs": [run, {**run, "side": "new", "sections": []}], "sides": {"old": side, "new": side}, "verdict": "Good", "findings": ["something"], "unavailable": [("Tower", "far away")],
                               "sections": [{"title": "Field", "picture": "same", "fps_old": "1", "fps_new": "2", "change": "+1 %", "speed": "faster"}], "when": "now", "minutes": 9.4,
                               "device": {"model": "Thor", "android": "13", "build": "x", "game": "g", "save_files": 3}})
        for part in ("**Good**", "- something", "- Tower: far away", "| Field | same |", "16.7", "a / b", "`A=1`", "in 9 minutes"):
            self.assertIn(part, text)

    def test_clean(self):
        text = report.clean(f"a /Users/somebody/x.apk b {getpass.getuser()} c SERIAL9 d", "SERIAL9")
        self.assertEqual(text, "a (path removed) b (removed) c (removed) d")

    def test_version_code(self):
        def chunk(kind, head, body):
            return struct.pack("<HHI", kind, 8 + len(head), 8 + len(head) + len(body)) + head + body
        ids = chunk(0x0180, b"", struct.pack("<3I", 0x01010003, apk.VERSION_CODE, 0x0101021C))
        attribute = lambda name, value, kind=0x10: struct.pack("<iIiHBBI", -1, name, -1, 8, 0, kind, value)
        attributes = attribute(0, 7, 3) + attribute(1, 1000) + attribute(2, 5, 3)
        element = chunk(0x0102, struct.pack("<ii", 1, -1), struct.pack("<iiHHHHHH", -1, 0, 20, 20, 3, 0, 0, 0) + attributes)
        manifest = struct.pack("<HHI", 3, 8, 8 + len(ids) + len(element)) + ids + element
        self.assertEqual(struct.unpack_from("<I", manifest, apk.code_place(manifest))[0], 1000)

    def judge(self, new_things, places=("shrine",)):
        """Four runs with one picture of each place, judged as the command does it."""
        with tempfile.TemporaryDirectory() as folder, concurrent.futures.ThreadPoolExecutor() as pool:
            runs = []
            for i, side in enumerate(("old", "new", "new", "old")):
                name = f"{i + 1}-{side}"
                os.makedirs(f"{folder}/{name}")
                for place in places:
                    Path(f"{folder}/{name}/{place}-1.png").write_bytes(png(scene(50 + i, new_things if side == "new" else HUGE)))
                runs.append({"side": side, "kind": "cold" if i < 2 else "warm", "folder": name, "end": "closed by the test", "ok": True, "sections": [section([60.0 if side == "old" else 50.0] * 200)]})
            sections, bad, _ = thor_test.judge(folder, runs, pool)
            for s in sections:
                for old, new, _ in s["pairs"]:
                    self.assertTrue(os.path.exists(f"{folder}/{old}") and os.path.exists(f"{folder}/{new}"))
            return next(s for s in sections if s["key"] == "shrine"), [b for b in bad if b.startswith(route.SECTIONS["shrine"][0])]

    def test_good_runs_do_not_alarm(self):
        s, bad = self.judge(HUGE)
        self.assertTrue(s["picture"].startswith("same"), s["picture"])
        self.assertEqual((bad, s["speed"]), ([], "faster"))

    def test_faster_because_objects_are_missing(self):
        s, bad = self.judge({"figure"})
        self.assertTrue(s["picture"].startswith("DIFFERENT"), s["picture"])
        self.assertEqual((len(bad), s["speed"]), (1, "faster, but the picture is not the same"))


if __name__ == "__main__":
    unittest.main()
