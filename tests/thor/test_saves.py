#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The owner's saves survive a test that breaks off anywhere. The "device" is a folder on this computer, its shell is /bin/sh. No phone needed:
  python3 -m unittest discover -s tests/thor
"""
import os, shutil, sys, tempfile, unittest
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
from thor.device import MARK, OWNER, Device, NoDevice, Refused, Saves, tree

BIN = """#!/bin/sh
# what the device's shell has and this computer may not have
case $(basename "$0") in
dumpsys) echo "    versionCode=1000 minSdk=31"; echo "    versionName=0.10.0";;
pm) echo "package:$FAKE/base.apk";;
am) ;;
pidof) cat "$FAKE/playing" 2>/dev/null;;
sha256sum) exec shasum -a 256 "$@";;
esac
"""


class Fake(Device):
    """fail_at: the cable is pulled at that command, before it runs or (late) right after it ran."""

    def __init__(self, root):
        super().__init__(f"{root}/files")
        self.root, self.count, self.fail_at, self.late, self.installed = root, 0, None, False, []

    def adb(self, *args, timeout=60, binary=False, check=True):
        import subprocess
        self.count += 1
        gone = self.fail_at is not None and self.count >= self.fail_at
        if gone and not (self.late and self.count == self.fail_at):
            raise NoDevice("unplugged")
        out = ""
        if args[0] == "shell":
            r = subprocess.run(["/bin/sh", "-c", args[1]], capture_output=True, text=True, cwd="/",
                               env={"PATH": f"{self.root}/bin:/usr/bin:/bin", "FAKE": self.root})
            if r.returncode and check:
                raise NoDevice(f"{args[1]}: {r.stderr}")
            out = r.stdout.strip()
        elif args[0] == "pull":
            source, to = args[1], args[2]
            if os.path.isdir(source):
                shutil.copytree(source, os.path.join(to, os.path.basename(source)))
            else:
                shutil.copy(source, to)
        elif args[0] == "install":
            shutil.copy(args[-1], f"{self.root}/base.apk")
        if gone:
            raise NoDevice("unplugged")
        return out


class World:
    """A device with a game that was played, and a computer."""

    def __init__(self):
        self.root = tempfile.mkdtemp()
        os.makedirs(f"{self.root}/bin")
        for name in "dumpsys pm am pidof".split() + ([] if shutil.which("sha256sum", path="/usr/bin:/bin") else ["sha256sum"]):
            Path(f"{self.root}/bin/{name}").write_text(BIN)
            os.chmod(f"{self.root}/bin/{name}", 0o755)
        Path(f"{self.root}/base.apk").write_text("the owner's app")
        user = Path(f"{self.root}/files/user")
        (user / "savedata/1/GAME A").mkdir(parents=True)
        (user / "savedata/1/GAME A/progress").write_text("hours of play")
        (user / "savedata/1/profile").write_text("options")
        (user / "gpu").mkdir()
        (user / "gpu/shaders").write_text("cache")
        (user / "last_run.log").write_text("log")
        self.files = Path(f"{self.root}/files")
        self.owner = tree(user)
        self.device = Fake(self.root)
        self.saves = None

    def close(self):
        if self.saves:
            self.saves.close()
        shutil.rmtree(self.root)

    def open(self):
        if self.saves:
            self.saves.close()     # the process of before ended
        self.saves = Saves(self.device, f"{self.root}/state", say=lambda *_: None)
        return self.saves

    def whole_test(self):
        """What thor-test.py does with the saves, with a game that writes into its copy, and another app."""
        s = self.open()
        s.put_back()
        s.set_aside()
        Path(f"{self.root}/other.apk").write_text("the tested app")
        for side in ("old", "new", "old"):
            s.use(side)
            s.install(f"{self.root}/other.apk")
            assert (self.files / "user" / MARK).exists()
            assert (self.files / "user/savedata/1/GAME A/progress").read_text() == "hours of play"
            (self.files / "user/savedata/1/GAME A/progress").write_text("written by the test")
        s.put_back(finished=True)

    def check_owners_back(self):
        assert tree(self.files / "user") == self.owner, "the owner's folder changed"
        assert [p.name for p in self.files.iterdir()] == ["user"], "something was left on the device"
        assert Path(f"{self.root}/base.apk").read_text() == "the owner's app"
        assert not os.path.exists(self.saves.pending)


def broken_off(n, late):
    """A whole test whose cable is pulled at the n-th command, and the next start. None, or what went wrong."""
    w = World()
    try:
        w.device.fail_at, w.device.late = n, late
        try:
            w.whole_test()
            return f"command {n}: did not break off"
        except NoDevice:
            pass
        # At every moment the owner's folder is complete, under one of its two names.
        place = w.files / OWNER if (w.files / OWNER).exists() else w.files / "user"
        assert tree(place) == w.owner, "the owner's folder is not complete"
        w.device.fail_at = None
        w.open().put_back()
        w.check_owners_back()
    except Exception as e:
        return f"command {n}, late {late}: {type(e).__name__} {e}"
    finally:
        w.close()


class SavesTest(unittest.TestCase):
    def setUp(self):
        w = self.w = World()
        self.addCleanup(w.close)
        self.root, self.files, self.device, self.open = w.root, w.files, w.device, w.open
    def test_whole(self):
        self.w.whole_test()
        self.w.check_owners_back()

    def test_unplugged_at_every_command(self):
        self.w.whole_test()
        commands = self.device.count
        self.assertGreater(commands, 40)
        with ThreadPoolExecutor(8) as pool:
            bad = [b for b in pool.map(lambda a: broken_off(*a), [(n, late) for n in range(1, commands + 1) for late in (False, True)]) if b]
        self.assertEqual(bad, [])

    def test_played_on_the_copy_after_a_break(self):
        s = self.open()
        s.set_aside()
        s.use("new")
        (self.files / "user/savedata/1/GAME A/progress").write_text("played on")
        told = self.open().put_back()
        self.w.check_owners_back()
        kept = [p.read_text() for p in Path(f"{self.root}/state/backups").glob("*/user.thor-test-copy-last/savedata/1/GAME A/progress")]
        self.assertEqual(kept, ["played on"])
        self.assertIn("progress", told[0])

    def test_two_different_folders_are_left_alone(self):
        self.open().set_aside()
        shutil.rmtree(self.files / "user")
        (self.files / "user/savedata").mkdir(parents=True)
        (self.files / "user/savedata/other").write_text("somebody else's")
        with self.assertRaises(Refused):
            self.open().put_back()
        self.assertEqual(tree(self.files / OWNER), self.w.owner)
        self.assertEqual((self.files / "user/savedata/other").read_text(), "somebody else's")

    def test_two_folders_with_the_same_saves(self):
        """The lease script of another session put its own copy of the owner's folder in place: that one stays, and nothing is deleted."""
        self.open().set_aside()
        shutil.rmtree(self.files / "user")
        shutil.copytree(self.files / OWNER, self.files / "user")
        (self.files / "user/gpu/shaders").write_text("newer")
        self.open().put_back()
        self.assertEqual((self.files / "user/gpu/shaders").read_text(), "newer")
        self.assertEqual([tree(p) for p in self.files.glob(f"{OWNER}-2-*")], [self.w.owner])

    def test_an_app_that_the_owner_installed_stays(self):
        self.open().set_aside()
        Path(f"{self.root}/base.apk").write_text("the owner updated")
        self.open().put_back()
        self.assertEqual(Path(f"{self.root}/base.apk").read_text(), "the owner updated")

    def test_the_owner_plays_after_a_break(self):
        s = self.open()
        s.set_aside()
        s.note_pid("77")
        playing = Path(f"{self.root}/playing")
        playing.write_text("123")
        with self.assertRaises(Refused):
            self.open().put_back()
        playing.write_text("77")        # the game that the test had started
        self.open().put_back()
        self.w.check_owners_back()

    def test_empty_folder_of_the_app_makes_way(self):
        self.open().set_aside()
        shutil.rmtree(self.files / "user")
        (self.files / "user/gpu").mkdir(parents=True)
        self.open().put_back()
        self.w.check_owners_back()

    def test_other_folders_of_others_are_not_touched(self):
        (self.files / "user.owner").mkdir()
        (self.files / "user.owner/x").write_text("of a lease")
        self.w.whole_test()
        self.assertEqual((self.files / "user.owner/x").read_text(), "of a lease")

    def test_playing(self):
        Path(f"{self.root}/playing").write_text("123")
        with self.assertRaises(Refused):
            self.open().set_aside()
        self.assertFalse((self.files / OWNER).exists())

    def test_two_at_once(self):
        self.open()
        with self.assertRaises(Refused):
            Saves(self.device, f"{self.root}/state")

    def test_without_saves(self):
        shutil.rmtree(self.files / "user/savedata")
        self.w.owner = tree(self.files / "user")
        s = self.open()
        self.assertEqual(s.set_aside(), {})
        s.use("new")
        s.put_back()
        self.w.check_owners_back()


if __name__ == "__main__":
    unittest.main()
