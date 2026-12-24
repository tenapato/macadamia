#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The owner's saves survive a test that breaks off anywhere, and so does what somebody plays after that. The "device" is a folder on this computer, its
shell is /bin/sh. No phone needed:
  python3 -m unittest discover -s tests/thor
"""
import os, shutil, subprocess, sys, tempfile, unittest
from concurrent.futures import ProcessPoolExecutor
from multiprocessing import get_context
from pathlib import Path
from unittest import mock
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
from thor.device import APP, COPY, MARK, OWNER, Device, Failed, NoDevice, Refused, Saves, file_hash, tree

BIN = """#!/bin/sh
# what the device's shell has and this computer may not have
case $(basename "$0") in
dumpsys) echo "    versionCode=1000 minSdk=31"; echo "    versionName=0.10.0";;
pm) [ "$2" = android ] || [ -e "$FAKE/base.apk" ] || exit 1; echo "package:$FAKE/base.apk";;
am) [ ! -e "$FAKE/playing" ] || echo 2 > "$FAKE/ending";;       # it is gone a moment later, as a game of several GB
pidof)
    cat "$FAKE/playing" 2>/dev/null || exit 1
    if [ -e "$FAKE/ending" ]; then
        read n < "$FAKE/ending"
        if [ $n = 0 ]; then rm "$FAKE/playing" "$FAKE/ending"; else echo $((n - 1)) > "$FAKE/ending"; fi
    fi;;
sha256sum) exec shasum -a 256 "$@";;
esac
"""


class Fake(Device):
    """What goes wrong at command number fail_at: "before" (the cable is pulled, it does not run), "after" (it runs, the answer is lost), "error" (this one
    command fails, everything else works), "half" (it runs, but the end of its answer is missing)."""

    def __init__(self, root):
        super().__init__(f"{root}/files")
        self.root, self.count, self.fail_at, self.how, self.change = root, 0, None, None, lambda command: command

    def raw(self, *args, timeout=60):
        gone = self.fail_at is not None and self.how in ("before", "after") and self.count >= self.fail_at
        if args[0] == "get-state":
            return (1, b"", b"error: no devices/emulators found") if gone else (0, b"device\n", b"")
        self.count += 1
        here = self.count == self.fail_at
        if gone or here and self.how == "before":
            return 1, b"", b"error: no devices/emulators found"
        if here and self.how == "error":
            return 1, b"", b"No space left on device"
        code, out, errors = self.really(*args)
        if here and self.how == "after":
            return 255, b"", b""
        return (code, out[:len(out) // 2], errors) if here and self.how == "half" else (code, out, errors)

    def really(self, *args):
        if args[0] == "shell":
            r = subprocess.run(["/bin/sh", "-c", self.change(args[1])], capture_output=True, cwd="/", env={"PATH": f"{self.root}/bin:/usr/bin:/bin:/sbin", "FAKE": self.root})
            return r.returncode, r.stdout, r.stderr
        try:
            if args[0] == "pull":
                source, to = args[1], args[2]
                if os.path.isdir(source):
                    shutil.copytree(source, os.path.join(to, os.path.basename(source)))
                else:
                    shutil.copy(source, to)
            elif args[0] == "install":
                shutil.copy(args[-1], f"{self.root}/base.apk")
        except OSError as e:
            return 1, b"", str(e).encode()
        return 0, b"", b""


class World:
    """A device with a game that was played, and a computer."""

    def __init__(self):
        self.root = tempfile.mkdtemp()
        os.makedirs(f"{self.root}/bin")
        for name in "dumpsys pm am pidof".split() + ([] if shutil.which("sha256sum", path="/usr/bin:/bin:/sbin") else ["sha256sum"]):
            Path(f"{self.root}/bin/{name}").write_text(BIN)
            os.chmod(f"{self.root}/bin/{name}", 0o755)
        Path(f"{self.root}/base.apk").write_text("the owner's app")
        Path(f"{self.root}/other.apk").write_text("the tested app")
        self.files = Path(f"{self.root}/files")
        user = self.files / "user"
        (user / "savedata/1/GAME A").mkdir(parents=True)
        (user / "savedata/1/GAME A/progress").write_text("hours of play")
        (user / "savedata/1/profile").write_text("options")
        (user / "gpu").mkdir()
        (user / "gpu/shaders").write_text("cache")
        (user / "last_run.log").write_text("log")
        self.owner, self.device, self.saves = tree(user), Fake(self.root), None

    def close(self):
        if self.saves:
            self.saves.close()
        for d, _, _ in os.walk(self.root):
            os.chmod(d, 0o755)
        shutil.rmtree(self.root)

    def open(self, **more):
        if self.saves:
            self.saves.close()      # the process of before ended
        self.saves = Saves(self.device, f"{self.root}/state", say=lambda *_: None, **more)
        return self.saves

    def play(self, text, where="user"):
        """Somebody plays: the game writes into the folder that is called "user"."""
        progress = self.files / where / "savedata/1/GAME A/progress"
        progress.parent.mkdir(parents=True, exist_ok=True)
        progress.write_text(text)

    def whole_test(self, runs=(("old", True), ("new", True), ("old", False))):
        """What thor-test.py does with the saves, with a game that writes into its copy, and another app."""
        s = self.open()
        s.put_back()
        s.set_aside()
        for side, cold in runs:
            s.use(side, cold)
            s.install(f"{self.root}/other.apk")
            assert (self.files / "user" / MARK).read_text() == side
            assert (self.files / "user/savedata/1/GAME A/progress").read_text() == "hours of play"
            assert not cold or not (self.files / "user/gpu/shaders").exists()
            s.pid = "77"
            Path(f"{self.root}/playing").write_text(s.pid)      # as Game.start() and finish() do it
            (self.files / "user/gpu/shaders").write_text("of the test")
            self.play(f"written by the test on {side}")
            self.device.stop_game()
            s.note_run()
        return s.put_back()

    def anywhere(self, text):
        """Every file with this progress: on the device as "user" or in a folder that nobody deletes, or kept on the computer."""
        places = [p for p in Path(self.root).rglob("progress") if p.read_text() == text]
        return [str(p.relative_to(self.root)) for p in places if f"/{COPY}" not in str(p) and ".unfinished" not in str(p)]

    def check_owners_back(self, broken=False):
        assert tree(self.files / "user") == self.owner, "the owner's folder changed"
        # After a break in the last command of all, the deleting, a folder may stay whose saves are on the computer already.
        assert {p.name for p in self.files.iterdir()} <= {"user", f"{COPY}-left" if broken else "user"}, "something was left on the device"
        assert Path(f"{self.root}/base.apk").read_text() == "the owner's app"
        assert not os.path.exists(self.saves.pending)

    def restore(self):
        """The next starts, until one has nothing more to tell. Returns what they told."""
        told = []
        for name in ("playing", "ending"):      # somebody closed the game before
            Path(f"{self.root}/{name}").unlink(missing_ok=True)
        while more := self.open().put_back():
            told += more
        return told


SHORT = (("old", True), ("new", False))


def every(function, cases):
    """function(*case) for all the cases, on all cores."""
    with ProcessPoolExecutor(mp_context=get_context("fork")) as pool:
        return list(pool.map(function, *zip(*cases)))


def broken_off(n, how, plays):
    """A whole test in which something goes wrong at the n-th command, perhaps somebody who plays after that, and the next start. None, or what went wrong."""
    w = World()
    try:
        w.device.fail_at, w.device.how = n, how
        broke = False
        try:
            w.whole_test(SHORT)
        except (NoDevice, Failed, Refused):
            broke = True
        if not broke and how in ("before", "after"):
            return f"{n} {how}: did not break off"
        # At every moment the owner's folder is complete, under one of its two names.
        place = w.files / OWNER if (w.files / OWNER).exists() else w.files / "user"
        assert tree(place) == w.owner, "the owner's folder is not complete"
        w.device.fail_at = None
        new_user, own = not (w.files / "user").exists(), not (w.files / OWNER).exists()
        if plays:
            w.play("played after the break")
        try:
            told = w.restore()
        except Refused:
            # Somebody started a new game in the instant between two renames: both folders must still be there.
            assert plays and new_user, "refused without a reason"
            assert tree(w.files / OWNER) == w.owner and w.anywhere("played after the break")
            return None
        if not plays:
            w.check_owners_back(broken=True)
            return None
        kept = w.anywhere("played after the break")
        assert kept, "what was played is lost"
        assert own or w.anywhere("hours of play"), "the saves from before are lost"       # own: the player went on in the real folder, as ever
        assert kept == ["files/user/savedata/1/GAME A/progress"] or any(str(w.root) + "/" + k.rsplit("/1/", 1)[0] in line for k in kept for line in told), "nobody was told where it is"
    except Exception as e:
        return f"command {n}, {how}, plays {plays}: {type(e).__name__} {e}"
    finally:
        w.close()


def restore_broken_off(n, how):
    """A test broke off, somebody played on the copy, and then the restoring breaks off too. None when it was over before command n."""
    w = World()
    try:
        s = w.open()
        s.set_aside()
        s.use("new")
        s.install(f"{w.root}/other.apk")
        w.play("played on")
        w.device.count, w.device.fail_at, w.device.how = 0, n, how
        told = []
        try:
            told = w.open().put_back()
        except (NoDevice, Failed, Refused):
            pass
        over, w.device.fail_at = w.device.count < n, None
        assert w.anywhere("hours of play"), "the owner's saves are lost"
        told += w.restore()
        w.check_owners_back(broken=True)
        kept = w.anywhere("played on")
        assert len(kept) == 1 and any(kept[0].split("/")[2] in line for line in told), f"played: {kept}, told: {told}"
        return None if over else ""
    except Exception as e:
        return f"command {n}, {how}: {type(e).__name__} {e}"
    finally:
        w.close()


def lease_over_broken_off(n, how):
    """The lease of the other script is over in the middle of a test, and the cleaning up breaks off at command n. None when it was over before that."""
    w = World()
    try:
        shutil.copytree(w.files / "user", w.files / "user.owner")
        s = w.open(in_lease=True)
        s.set_aside()
        s.use("new")
        s.install(f"{w.root}/other.apk")
        w.play("on the copy")
        shutil.rmtree(w.files / "user")
        os.rename(w.files / "user.owner", w.files / "user")
        w.play("by the owner")
        shutil.copy(f"{w.root}/other.apk", f"{w.root}/base.apk")
        owners = tree(w.files / "user")
        w.device.count, w.device.fail_at, w.device.how = 0, n, how
        for _ in (1, 2):
            try:
                w.open().put_back()
            except (NoDevice, Failed, Refused):
                pass
            assert tree(w.files / "user") == owners and Path(f"{w.root}/base.apk").read_text() == "the tested app", "touched what is the owner's"
            over, w.device.fail_at = w.device.count < n, None
        assert w.open().put_back() == [] and not os.path.exists(w.saves.pending), "not finished"
        assert {p.name for p in w.files.iterdir()} <= {"user", f"{COPY}-left"}, "something was left"
        return None if over else ""
    except Exception as e:
        return f"command {n}, {how}: {type(e).__name__} {e}"
    finally:
        w.close()


class SavesTest(unittest.TestCase):
    def setUp(self):
        w = self.w = World()
        self.addCleanup(w.close)
        self.root, self.files, self.device, self.open = w.root, w.files, w.device, w.open

    def everywhere(self, how, plays):
        self.w.whole_test(SHORT)
        commands = self.device.count
        self.assertGreater(commands, 50)
        self.assertEqual([b for b in every(broken_off, [(n, how, plays) for n in range(1, commands + 1)]) if b], [])

    def test_whole(self):
        self.assertEqual(self.w.whole_test(), [])
        self.w.check_owners_back()
        self.assertEqual(self.w.anywhere("written by the test on old")[0].split("/")[:2], ["state", "by-tests"])

    def test_unplugged_at_every_command(self):
        self.everywhere("before", False)

    def test_answer_lost_at_every_command_and_somebody_plays(self):
        self.everywhere("after", True)

    def test_every_command_fails_once_and_somebody_plays(self):
        self.everywhere("error", True)

    def test_every_answer_is_cut_once(self):
        self.everywhere("half", False)

    def test_the_restoring_breaks_off_too(self):
        done = every(restore_broken_off, [(n, how) for n in range(1, 48) for how in ("before", "after", "error")])
        self.assertEqual([d for d in done if d], [])
        self.assertIn(None, done)       # as many commands as there are

    # ---- what cannot be read is not "nothing" ---------------------------------------------------------

    def test_unreadable_saves(self):
        s = self.open()
        os.chmod(self.files / "user/savedata/1/GAME A", 0)
        with self.assertRaises(Failed):
            s.set_aside()
        os.chmod(self.files / "user/savedata/1/GAME A", 0o755)
        self.device.change = lambda c: c.replace("-exec sha256sum", "-name nothing -exec sha256sum")      # reads no file, and says that all is well
        with self.assertRaises(Failed):
            s.set_aside()
        self.assertFalse((self.files / OWNER).exists())

    def test_a_search_that_breaks_is_not_a_no(self):
        s = self.open()
        grep = Path(f"{self.root}/bin/grep")
        for code in (2, 137):
            grep.write_text(f"#!/bin/sh\nexit {code}\n")
            grep.chmod(0o755)
            with self.assertRaises(Failed):
                s.hashes("user")
        grep.unlink()
        shutil.rmtree(self.files / "user/savedata")
        self.assertIsNone(s.hashes("user"))

    def test_a_real_folder_that_cannot_be_read_stays(self):
        self.open().set_aside()
        shutil.rmtree(self.files / "user")
        self.w.play("real")
        self.device.change = lambda c: c.replace("sha256sum", "false") if "files/user &&" in c else c
        with self.assertRaises(Failed):
            self.open().put_back()
        self.device.change = lambda c: c
        self.assertEqual(self.w.anywhere("real"), ["files/user/savedata/1/GAME A/progress"])

    def test_a_backup_that_differs(self):
        really = self.device.really

        def pull(*args):
            answer = really(*args)
            if args[0] == "pull" and "savedata" in args[1]:
                next(Path(args[2]).rglob("progress")).write_text("damaged on the way")
            return answer
        self.device.really = pull
        with self.assertRaises(Refused):
            self.open().set_aside()
        self.assertFalse((self.files / OWNER).exists())

    # ---- somebody plays after a break -----------------------------------------------------------------

    def test_played_on_the_copy(self):
        s = self.open()
        s.set_aside()
        s.use("new")
        self.w.play("played on")
        told = self.open().put_back()
        self.w.check_owners_back()
        kept = self.w.anywhere("played on")
        self.assertEqual(kept[0].split("/")[:2], ["state", "rescued"])
        self.assertIn(kept[0].split("/")[2], told[0])
        for _ in range(11):         # and there it stays
            s = self.open()
            s.set_aside()
            self.assertEqual(s.put_back(), [])
        self.assertEqual(self.w.anywhere("played on"), kept)

    def test_played_on_the_copy_and_restored_on_another_computer(self):
        s = self.open()
        s.set_aside()
        s.use("new")
        s.install(f"{self.root}/other.apk")
        self.w.play("played on")
        shutil.rmtree(s.state)
        told = self.open().put_back()
        self.assertEqual(tree(self.files / "user"), self.w.owner)
        self.assertEqual(len(self.w.anywhere("played on")), 1)
        self.assertIn("another computer", told[-1])

    def test_played_while_the_cable_was_out(self):
        """The test goes on when the device is back: what was played meanwhile is safe, and told at once and at the end."""
        s = self.open()
        s.set_aside()
        s.use("old")
        self.w.play("in two minutes")
        self.assertEqual(len(s.use("old")), 1)
        self.assertEqual((self.files / "user/savedata/1/GAME A/progress").read_text(), "hours of play")
        s.note_run()
        self.assertIn("rescued", s.put_back()[0])
        self.w.check_owners_back()
        self.assertEqual(len(self.w.anywhere("in two minutes")), 1)

    def test_a_running_game_is_not_closed(self):
        s = self.open()
        s.set_aside()
        playing = Path(f"{self.root}/playing")
        playing.write_text("123")
        for forget in (False, True):        # also when nothing is known about the test
            if forget:
                os.rename(s.pending, s.pending + ".away")
            with self.assertRaises(Refused):
                self.open().put_back()
            self.assertTrue(playing.exists())
        os.rename(s.pending + ".away", s.pending)
        s = self.open()
        s.pid = "123"                       # the game that this process started
        s.put_back()
        self.w.check_owners_back()

    def test_a_game_that_takes_a_moment_to_end(self):
        s = self.open()
        s.set_aside()
        playing, ending = Path(f"{self.root}/playing"), Path(f"{self.root}/ending")
        playing.write_text("55")            # somebody just closed it: it is not refused
        ending.write_text("3")
        s.use("new")
        playing.write_text("56")
        s.pid = "56"
        self.device.stop_game()
        self.assertFalse(playing.exists())  # really gone, not only told to go
        with mock.patch.object(Device, "ENDS_IN", 0.5):
            playing.write_text("57")
            s.pid = "57"
            self.device.change = lambda c: c.replace("am force-stop", "true")
            with self.assertRaisesRegex(Failed, "does not close"):
                s.put_back()
            self.device.change = lambda c: c
        s.put_back()
        self.w.check_owners_back()

    # ---- folders of others ----------------------------------------------------------------------------

    def test_two_different_folders_are_left_alone(self):
        self.open().set_aside()
        shutil.rmtree(self.files / "user")
        self.w.play("somebody else's")
        with self.assertRaises(Refused):
            self.open().put_back()
        self.assertEqual(tree(self.files / OWNER), self.w.owner)
        self.assertEqual(self.w.anywhere("somebody else's"), ["files/user/savedata/1/GAME A/progress"])

    def test_two_folders_with_the_same_saves(self):
        """The lease script of another session put its own copy of the owner's folder in place: that one stays, and nothing is deleted."""
        self.open().set_aside()
        shutil.rmtree(self.files / "user")
        shutil.copytree(self.files / OWNER, self.files / "user")
        (self.files / "user/gpu/shaders").write_text("newer")
        self.assertTrue(self.open().put_back())
        self.assertEqual((self.files / "user/gpu/shaders").read_text(), "newer")
        self.assertEqual([tree(p) for p in self.files.glob("user.thor-test-other-*")], [self.w.owner])

    def test_folder_without_saves_makes_way(self):
        self.open().set_aside()
        shutil.rmtree(self.files / "user")
        (self.files / "user/gpu").mkdir(parents=True)
        self.assertTrue(self.open().put_back())
        self.assertEqual(tree(self.files / "user"), self.w.owner)

    def test_the_owners_folder_is_gone(self):
        s = self.open()
        s.set_aside()
        shutil.rmtree(self.files / OWNER)
        with self.assertRaisesRegex(Refused, "backups"):
            self.open().put_back()
        self.assertTrue((self.files / "user").exists())
        self.assertTrue(self.w.anywhere("hours of play"))

    def test_the_other_script_has_the_device(self):
        (self.files / "user.owner").mkdir()
        (self.files / "user.owner/x").write_text("of a lease")
        with self.assertRaisesRegex(Refused, "user.owner"):
            self.open().set_aside()
        self.assertEqual(sorted(p.name for p in self.files.iterdir()), ["user", "user.owner"])
        s = self.open(in_lease=True)
        s.set_aside()
        s.use("new")
        self.assertEqual(s.put_back(), [])
        self.assertEqual((self.files / "user.owner/x").read_text(), "of a lease")
        s = self.open()                     # it takes the device in the middle of a test
        shutil.rmtree(self.files / "user.owner")
        s.set_aside()
        (self.files / "user.owner").mkdir()
        with self.assertRaises(Refused):
            s.use("new")

    def test_a_folder_in_the_way_is_never_a_target(self):
        """mv would put one folder inside another."""
        s = self.open()
        s.set_aside()
        self.w.play("in the old leftover", f"{COPY}-was-1")
        self.w.play("played on")
        self.assertEqual(len(self.open().put_back()), 2)
        self.w.check_owners_back()
        self.assertTrue(self.w.anywhere("in the old leftover") and self.w.anywhere("played on"))

    def lease_ends(self, text="played by the owner"):
        """The other script puts the owner's folder back, as it does when its lease is over, and the owner plays."""
        if (self.files / "user").exists():
            os.rename(self.files / "user", self.files / "old-test-user")
        os.rename(self.files / "user.owner", self.files / "user")
        self.w.play(text)
        Path(f"{self.root}/base.apk").write_text("the app of the owner")
        return tree(self.files / "user")

    def in_lease(self):
        shutil.copytree(self.files / "user", self.files / "user.owner")
        s = self.open(in_lease=True)
        s.set_aside()
        s.use("new")
        s.install(f"{self.root}/other.apk")
        return s

    def test_the_lease_ends_in_the_middle(self):
        s = self.in_lease()
        self.w.play("on the copy")
        s.note_run()
        owners = self.lease_ends()
        with self.assertRaisesRegex(Refused, "lease is over"):
            s.use("old")
        with self.assertRaisesRegex(Refused, "lease is over"):
            s.install(f"{self.root}/other.apk")
        Path(f"{self.root}/playing").write_text("5")        # the owner plays: nothing of that is closed
        told = s.put_back()
        self.assertIn("lease is over", told[0])
        self.assertEqual(tree(self.files / "user"), owners)
        self.assertEqual(Path(f"{self.root}/base.apk").read_text(), "the app of the owner")
        self.assertTrue(Path(f"{self.root}/playing").exists() and not Path(f"{self.root}/ending").exists())
        self.assertEqual(sorted(p.name for p in self.files.iterdir()), ["old-test-user", "user"])
        self.assertFalse(os.path.exists(s.pending))

    def test_the_lease_ends_and_the_tested_app_is_the_owners(self):
        """The test had another app before it: that one must not go over the owner's, which is also the one that was tested."""
        s = self.in_lease()
        self.lease_ends()
        shutil.copy(f"{self.root}/other.apk", f"{self.root}/base.apk")
        self.open().put_back()
        self.assertEqual(Path(f"{self.root}/base.apk").read_text(), "the tested app")

    def test_the_lease_ends_and_another_one_begins(self):
        s = self.in_lease()
        self.lease_ends()
        os.rename(self.files / "user", self.files / "user.owner")
        shutil.copytree(self.files / "user.owner", self.files / "user")
        self.w.play("by the other test")
        others = tree(self.files / "user"), tree(self.files / "user.owner")
        self.assertIn("lease is over", s.put_back()[0])
        self.assertEqual((tree(self.files / "user"), tree(self.files / "user.owner")), others)
        self.assertEqual(Path(f"{self.root}/base.apk").read_text(), "the app of the owner")

    def test_the_lease_is_over_and_the_cleaning_up_breaks_off(self):
        done = every(lease_over_broken_off, [(n, how) for n in range(1, 40) for how in ("before", "after", "error")])
        self.assertEqual([d for d in done if d], [])
        self.assertIn(None, done)

    def test_another_lease_after_a_half_restore(self):
        """"user" was put back, the app not yet, and then the other script gave the device to somebody else."""
        s = self.in_lease()
        with mock.patch.object(Saves, "put_app_back", side_effect=NoDevice("unplugged")), self.assertRaises(NoDevice):
            s.put_back()
        Path(f"{self.root}/base.apk").write_text("the tested app")
        s.note(app="0" * 64)                # the test had started with another app
        self.assertIn("not put back", s.put_back()[-1])
        self.assertEqual(Path(f"{self.root}/base.apk").read_text(), "the tested app")

    def test_the_lease_is_gone_and_so_is_the_owners_folder(self):
        s = self.in_lease()
        shutil.rmtree(self.files / "user.owner")
        before = tree(self.files)
        with self.assertRaisesRegex(Refused, "Nothing was changed"):
            s.put_back()
        self.assertEqual(tree(self.files), before)

    def test_in_lease_without_a_lease(self):
        with self.assertRaisesRegex(Refused, "lease is over"):
            self.open(in_lease=True).set_aside()
        self.w.check_owners_back()

    def test_the_other_script_comes_in_the_middle(self):
        """It takes the test's copy for the owner's folder. Until it is done, nothing is put back; then everything."""
        s = self.open()
        s.set_aside()
        os.rename(self.files / "user", self.files / "user.owner")
        shutil.copytree(self.files / "user.owner", self.files / "user")
        before = tree(self.files)
        with self.assertRaisesRegex(Refused, "user.owner"):
            s.put_back()
        self.assertEqual(tree(self.files), before)
        shutil.rmtree(self.files / "user")
        os.rename(self.files / "user.owner", self.files / "user")
        self.open().put_back()
        self.w.check_owners_back()

    # ---- the app --------------------------------------------------------------------------------------

    def test_the_app_does_not_come_back(self):
        for broken, change in (("pm path", lambda c: c.replace(f"pm path {APP}", "false")), ("sha256sum", lambda c: c.replace("sha256sum /", "false /"))):
            with self.subTest(broken):
                s = self.open()
                s.set_aside()
                s.install(f"{self.root}/other.apk")
                self.device.change = change
                with self.assertRaises((Refused, Failed)):
                    s.put_back()
                self.assertTrue(os.path.exists(s.read()["apk"]))
                self.device.change = lambda c: c
                self.w.restore()
                self.w.check_owners_back()

    def test_an_app_that_cannot_be_installed(self):
        s = self.open()
        s.set_aside()
        s.install(f"{self.root}/other.apk")
        really = self.device.really
        self.device.really = lambda *a: (0, b"Success", b"") if a[0] == "install" else really(*a)      # says so, but does nothing
        with self.assertRaises(Failed):
            s.put_back()
        self.assertEqual(file_hash(s.read()["apk"]), s.read()["app"])
        self.assertEqual(tree(self.files / "user"), self.w.owner)

    def test_an_app_that_the_owner_installed_stays(self):
        self.open().set_aside()
        Path(f"{self.root}/base.apk").write_text("the owner updated")
        self.assertIn("it stays", self.open().put_back()[-1])
        self.assertEqual(Path(f"{self.root}/base.apk").read_text(), "the owner updated")

    def test_no_app(self):
        os.remove(f"{self.root}/base.apk")
        with self.assertRaisesRegex(Refused, "not installed"):
            self.open().set_aside()
        self.assertFalse((self.files / OWNER).exists())

    # ---- the rest -------------------------------------------------------------------------------------

    def test_lost_answer_of_the_swap(self):
        s = self.open()
        s.set_aside()
        s.use("new")
        s.use("new")
        self.device.count, self.device.fail_at, self.device.how = 0, 9, "after"
        with self.assertRaises(NoDevice):
            for _ in range(5):
                s.use("old")
                s.use("new")
        self.device.fail_at = None
        s.use("old")
        s.use("new")
        s.put_back()
        self.w.check_owners_back()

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
        for empty in (False, True):
            shutil.rmtree(self.files / "user/savedata", ignore_errors=True)
            if empty:                       # and without anything else
                shutil.rmtree(self.files / "user")
                (self.files / "user").mkdir()
            self.w.owner = tree(self.files / "user")
            s = self.open()
            self.assertEqual(s.set_aside(), {})
            s.use("new")
            s.put_back()
            self.w.check_owners_back()


if __name__ == "__main__":
    unittest.main()
