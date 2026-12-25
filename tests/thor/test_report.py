#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Numbers and verdicts from made-up runs, the summary without private things, and the version code of an APK."""
import argparse, concurrent.futures, contextlib, getpass, importlib.util, io, multiprocessing, os, shutil, struct, sys, tempfile, unittest, zipfile
from pathlib import Path
from unittest import mock
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
sys.path.insert(0, str(Path(__file__).resolve().parent))
from test_picture import HUGE, png, scene
from thor import apk, report, route
from thor.device import APP, NoDevice, Refused, file_hash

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
        self.assertIsNone(report.numbers(section([50.0] * 60)))         # 3 s of frames in 10 s: the picture stood still for the rest

    def test_speed(self):
        said = lambda *v: report.speed({"cold": v[0], "warm": v[1]}, {"cold": v[2], "warm": v[3]})[0]
        self.assertEqual(said(6.0, 16.0, 6.6, 17.7), "faster")          # cold and warm are far apart, and both got faster
        self.assertEqual(said(6.0, 16.0, 5.4, 14.3), "SLOWER")
        self.assertTrue(said(16.5, 15.0, 15.8, 16.4).startswith("no difference"))      # it got hotter: the first pair says slower, the second faster
        self.assertTrue(said(16.0, 16.0, 16.3, 16.3).startswith("no difference"))
        self.assertEqual(report.speed({"menu": 16.0}, {"menu": 20.0})[0], "one run each: no verdict")
        self.assertEqual(report.speed({}, {"warm": 20.0}), ("not measured", None))
        self.assertEqual(said(10.0, 20.0, 9.0, 13.0), "SLOWER")         # -10 % and -35 %: both slower, however far apart
        self.assertEqual(said(10.0, 20.0, 6.5, 20.4), "SLOWER in the cold start")
        self.assertEqual(report.speed({"menu": 20.0}, {"menu": 10.0})[0], "SLOWER in the menu start")

    def test_summary(self):
        run = {"side": "old", "kind": "warm", "end": "closed by the test", "sections": [section([60.0] * 200)]}
        side = {"title": "0.1", "version": "0.1", "driver's build": "a | b", "all settings": "A=1"}
        text = report.summary({"runs": [run, {**run, "side": "new", "sections": []}], "sides": {"old": side, "new": side}, "verdict": "Good", "findings": ["something"], "unavailable": [("Tower", "far away")],
                               "sections": [{"title": "Field", "picture": "same", "fps_old": "1", "fps_new": "2", "change": "+1 %", "speed": "faster"}], "when": "now", "minutes": 9.4,
                               "device": {"model": "Thor", "android": "13", "build": "x", "game": "g", "save_files": 3}})
        for part in ("**Good**", "- something", "- Tower: far away", "| Field | same |", "16.7", "a / b", "`A=1`", "in 9 minutes"):
            self.assertIn(part, text)

    def test_clean(self):
        me = getpass.getuser()
        text = report.clean(f"a {me} b {me.upper()} c user_{me} d serial9 e Anna Maria f mariana g", "SERIAL9", "anna maria", "", "x")
        self.assertEqual(text, "a (removed) b (removed) c user_(removed) d (removed) e (removed) f mariana g")
        for path in ("/Users/somebody/My Games/x y.apk", "/Volumes/Big Disk/x.apk", "/private/var/x y", "file:///Users/a b/c", "~/a b"):
            for text in (f"made from {path}", f"| {path} | end |", f"`X={path}`"):
                got = report.clean(text)
                self.assertFalse(any(part in got for part in ("somebody", "Games", "x y", "Disk", "a b")), got) if not path.startswith("~") else None
        self.assertEqual(report.without_path("A=/Users/a b/c d"), "A=(path removed)")
        self.assertEqual(report.without_path("A=~/x"), "A=(path removed)")
        self.assertEqual(report.without_path("SOTC_CVARS+=r_forceLod=2"), "SOTC_CVARS+=r_forceLod=2")

    def test_player_name(self):
        """It is in the game's settings, can have a comma, and must not come through anywhere."""
        with tempfile.TemporaryDirectory() as folder:
            os.makedirs(f"{folder}/1-old-cold")
            Path(f"{folder}/1-old-cold/logcat.txt").write_text("game environment: {SOTC_FPS=1, BB_USER_NAME=Wander, the 3rd, SOTC_RENDER=960x540, SOTC_X=for Wander, the 3rd}\n")
            sides = {"old": {}}
            private = thor_test.side_identity(folder, [{"side": "old", "folder": "1-old-cold"}], sides)
            self.assertEqual(private, {"Wander, the 3rd"})
            self.assertEqual(report.clean(sides["old"]["all settings"], *private), "SOTC_FPS=1 SOTC_RENDER=960x540 SOTC_X=for (removed)")

    def test_version_code(self):
        def chunk(kind, head, body):
            return struct.pack("<HHI", kind, 8 + len(head), 8 + len(head) + len(body)) + head + body
        ids = chunk(0x0180, b"", struct.pack("<3I", 0x01010003, apk.VERSION_CODE, 0x0101021C))
        attribute = lambda name, value, kind=0x10: struct.pack("<iIiHBBI", -1, name, -1, 8, 0, kind, value)
        attributes = attribute(0, 7, 3) + attribute(1, 1000) + attribute(2, 5, 3)
        element = chunk(0x0102, struct.pack("<ii", 1, -1), struct.pack("<iiHHHHHH", -1, 0, 20, 20, 3, 0, 0, 0) + attributes)
        manifest = struct.pack("<HHI", 3, 8, 8 + len(ids) + len(element)) + ids + element
        self.assertEqual(struct.unpack_from("<I", manifest, apk.code_place(manifest))[0], 1000)
        self.assertIsNone(apk.code_place(manifest, apk.VERSION_CODE_MAJOR))
        with tempfile.TemporaryDirectory() as folder:
            for major, name in ((0x0101021C, "good"), (apk.VERSION_CODE_MAJOR, "major")):
                with zipfile.ZipFile(f"{folder}/{name}.apk", "w") as z:
                    z.writestr("AndroidManifest.xml", manifest.replace(struct.pack("<I", 0x0101021C), struct.pack("<I", major)).replace(attribute(2, 5, 3), attribute(2, 1)))
            self.assertEqual(apk.version_code(f"{folder}/good.apk"), 1000)
            with self.assertRaisesRegex(Refused, "versionCodeMajor"):
                apk.version_code(f"{folder}/major.apk")
            Path(f"{folder}/text.apk").write_text("no zip")
            with self.assertRaisesRegex(Refused, "not an APK"):
                apk.version_code(f"{folder}/text.apk")

    def test_other_apks_are_refused(self):
        """Before anything on the device is touched: the device here can only be read."""
        class Reader:
            files = "/x"
            def version(self): return 1000, "0.10.0"
            def app(self): return "/data/app/base.apk", file_hash(own)
            def adb(self, *a, **_): shutil.copy(own, a[2]) if a[0] == "pull" else self.fail(a)
        name, signers = {"own": APP, "other": "com.other", "stranger": APP}, {"own": ["a"], "other": ["a"], "stranger": ["b"]}
        with tempfile.TemporaryDirectory() as folder:
            for key in name:
                Path(f"{folder}/{key}.apk").write_text(key)
            own = f"{folder}/own.apk"
            fake = lambda *a, **_: f"package: name='{name[Path(a[-1]).read_text()]}' versionName='1'" if "aapt2" in a[0] else "".join(f"certificate SHA-256 digest: {x * 64}\n" for x in signers[Path(a[-1]).read_text()])
            with mock.patch.multiple(apk, run=fake, build_tools=lambda: ("t", {}), version_code=lambda _: 1000), mock.patch.object(thor_test, "ROOT", folder):
                args = lambda what: argparse.Namespace(version=what, old="installed", new_set=[], old_set=[], both_set=[], keep=False)
                self.assertEqual(sorted(thor_test.prepare(Reader(), args(own))), ["new", "old"])
                for what, why in (("other", "another app"), ("stranger", "another key")):
                    with self.assertRaisesRegex(Refused, why):
                        thor_test.prepare(Reader(), args(f"{folder}/{what}.apk"))

    def judge(self, new_things, broken=None, intervals=lambda side, kind: 60.0 if side == "old" else 50.0):
        """Four runs with pictures in front of the Shrine, judged as the command does it. broken: {(run, picture): what is in that picture instead}"""
        with tempfile.TemporaryDirectory() as folder, concurrent.futures.ProcessPoolExecutor(mp_context=multiprocessing.get_context("fork")) as pool:
            runs = []
            for i, side in enumerate(("old", "new", "new", "old")):
                name, kind = f"{i + 1}-{side}", "cold" if i < 2 else "warm"
                os.makedirs(f"{folder}/{name}")
                for n in range(1, 4 if broken else 2):
                    things = (broken or {}).get((i + 1, n), new_things if side == "new" else HUGE)
                    Path(f"{folder}/{name}/shrine-{n}.png").write_bytes(png(scene(50 + 10 * i + n, things)))
                ms = intervals(side, kind)
                runs.append({"side": side, "kind": kind, "folder": name, "end": "closed by the test", "ok": True, "sections": [section([ms] * int(10000 / ms))] if ms else []})
            sections, bad = thor_test.judge(folder, runs, pool, [k for k in route.SECTIONS if k != "shrine"])
            for old, new, _ in sections[0]["pairs"]:
                self.assertTrue(os.path.exists(f"{folder}/{old}") and os.path.exists(f"{folder}/{new}"))
            return sections[0], bad

    def test_good_runs_do_not_alarm(self):
        s, bad = self.judge(HUGE)
        self.assertTrue(s["picture"].startswith("same"), s["picture"])
        self.assertEqual((bad, s["speed"]), ([], "faster"))

    def test_faster_because_objects_are_missing(self):
        s, bad = self.judge({"figure"})
        self.assertTrue(s["picture"].startswith("DIFFERENT"), s["picture"])
        self.assertEqual((len(bad), s["speed"]), (1, "faster, but the picture is not the same"))

    def test_one_picture_that_flickers(self):
        s, bad = self.judge(HUGE, {(3, 2): {"figure"}})
        self.assertTrue(s["picture"].startswith("look"), s["picture"])
        self.assertEqual(len(bad), 1)

    def test_a_black_picture_where_nothing_is_compared(self):
        with tempfile.TemporaryDirectory() as folder, concurrent.futures.ThreadPoolExecutor() as pool:
            runs = [{"side": side, "kind": "warm", "folder": side, "sections": []} for side in ("old", "new")]
            for r in runs:
                os.makedirs(f"{folder}/{r['folder']}")
                Path(f"{folder}/{r['folder']}/walk-1.png").write_bytes(png(scene(1)))
                Path(f"{folder}/{r['folder']}/walk-2.png").write_bytes(png([[0] * 320] * 180 if r["side"] == "new" else scene(2)))
            _, bad = thor_test.judge(folder, runs, pool, [k for k in route.SECTIONS if k != "walk"])
            self.assertEqual([b for b in bad if "empty picture" in b], [f"{route.SECTIONS['walk'][0]}: the game drew an empty picture (black, or one colour), new/walk-2.png"])

    def test_a_broken_old_run_excuses_nothing(self):
        broken = {(1, n): {"figure"} for n in (1, 2, 3)}
        _, bad = self.judge({"horse"}, broken)
        self.assertIn("differs from itself", bad[0])

    def test_a_section_that_was_not_measured(self):
        for gone in ("cold", "warm"):
            _, bad = self.judge(HUGE, intervals=lambda side, kind: 0 if (side, kind) == ("new", gone) else 50.0)
            self.assertEqual([b for b in bad if f"no frame rate from new, {gone}" in b], bad)
            self.assertEqual(len(bad), 1)


class CommandTest(unittest.TestCase):
    """The command as a whole, with the simulated device of test_saves.py and made-up runs of the game."""

    def setUp(self):
        from test_saves import World
        self.w = World()
        self.addCleanup(self.w.close)

    def command(self, *args, run=None):
        """(exit code, what it said)"""
        w, said = self.w, io.StringIO()

        def one_run(device, saves, side, kind, settings, folder):
            os.makedirs(folder)
            w.play(f"by the test, {side} {kind}")
            if run:
                run(kind, side)
            saves.note_run()
            return {"side": side, "kind": kind, "folder": os.path.basename(folder), "end": "closed by the test", "ok": True, "sections": []}
        saves = lambda device, **more: w.open(in_lease=more["in_lease"])
        side = {"title": "x", "env": [], "apk": f"{w.root}/other.apk", "original": f"{w.root}/other.apk", "version": "2"}
        about = {"model": "Thor", "android": "13", "build": "b", "game": "g"}
        with mock.patch.multiple(thor_test, ROOT=w.root, Device=lambda: w.device, Saves=saves, one_run=one_run, prepare=lambda *_: {"old": dict(side), "new": dict(side)},
                                 device_identity=lambda _: dict(about)), mock.patch.object(w.device, "really", self.really(w.device.really)), \
                mock.patch.object(sys, "argv", ["thor-test.py", *args]), contextlib.redirect_stdout(said):
            return thor_test.main(), said.getvalue()

    @staticmethod
    def really(before):
        return lambda *a: (0, b"SERIAL", b"") if a[0] == "get-serialno" else before(*a)

    def reports(self):
        return sorted(p.name for p in Path(self.w.root).glob("build/thor-test/*/*.*"))

    def test_whole(self):
        code, said = self.command("installed", "--quick")
        self.assertEqual(code, 1)       # nothing was measured in these runs, so it is not "good"
        self.assertIn("the owner's saves are unchanged", said)
        self.assertEqual(self.reports(), ["report.html", "results.json", "summary.md"])
        self.w.check_owners_back()

    def test_refused(self):
        (self.w.files / "user.owner").mkdir()
        code, said = self.command("installed", "--quick")
        self.assertEqual((code, self.reports()), (2, []))
        self.assertIn("user.owner", said)
        self.assertNotIn("back", said)

    def test_pulled_after_the_last_run(self):
        """The runs are finished: their report must not get lost, and it must be clear that the device is not done."""
        def run(kind, side):
            if (kind, side) == ("warm", "old"):
                self.w.device.fail_at, self.w.device.how = self.w.device.count + 4, "before"
        with mock.patch.object(thor_test.Device, "wait", lambda *_: False):
            code, said = self.command("installed", "--quick", run=run)
        self.assertEqual(code, 2)
        self.assertIn("NOT PUT BACK YET", said)
        self.assertNotIn("unchanged", said)
        self.assertEqual(self.reports(), ["report.html", "results.json", "summary.md"])
        self.w.device.fail_at = None
        self.assertEqual(self.command("--restore")[0], 0)
        self.w.check_owners_back(broken=True)

    def test_no_space_on_the_computer(self):
        """In the middle of a run, and while the saves are put back: the owner must be told what to do in the second case."""
        full = OSError(28, "No space left on device")

        def run(kind, side):
            raise full
        code, said = self.command("installed", "--quick", run=run)
        self.assertEqual(code, 2)
        self.assertIn("No space left", said)
        self.assertNotIn("NOT PUT BACK YET", said)
        with mock.patch.object(thor_test.Saves, "put_app_back", side_effect=full):
            code, said = self.command("installed", "--quick")
        self.assertEqual(code, 2)
        self.assertRegex(said, "NOT PUT BACK YET.*No space left(.|\\n)*--restore")
        self.assertEqual(len(self.reports()), 3)        # the runs were finished
        self.assertEqual(self.command("--restore")[0], 0)
        self.w.check_owners_back(broken=True)

    def test_two_in_the_same_second(self):
        with mock.patch.object(thor_test.time, "strftime", lambda *_: "20260101-120000"):
            for number in (1, 2, 3):
                self.assertEqual(self.command("installed", "--quick")[0], 1)
                self.assertEqual(len(self.reports()), 3 * number)       # each has a report of its own

    def test_no_test_right_after_a_rescue(self):
        self.w.open().set_aside()
        self.w.play("hours on the train")
        code, said = self.command("installed", "--quick")
        self.assertEqual(code, 2)
        self.assertIn(self.w.anywhere("hours on the train")[0].split("/")[2], said)
        self.assertEqual(self.reports(), [])
        self.w.check_owners_back()
        self.assertEqual(self.command("installed", "--quick")[0], 1)       # it was read: now it runs


if __name__ == "__main__":
    unittest.main()
