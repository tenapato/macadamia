#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The driver of the game keeps its hands off a folder "user" that is not a test's copy, with the simulated device of test_saves.py."""
import sys, unittest
from pathlib import Path
from unittest import mock
sys.path[:0] = [str(Path(__file__).resolve().parents[2] / "tools"), str(Path(__file__).resolve().parent)]
from test_saves import World
from thor.device import MARK, Failed, tree
from thor.game import Game, Stopped


class GameTest(unittest.TestCase):
    def setUp(self):
        w = self.w = World()
        self.addCleanup(w.close)
        self.user = w.files / "user"
        (self.user / "gpu/screenshots").mkdir()
        (self.user / "gpu/screenshots/of the owner.png").write_text("a picture")
        self.game, self.saves = Game(w.device, f"{w.root}/run"), w.open()

    def test_the_owners_folder(self):
        before = tree(self.w.files)
        with self.assertRaisesRegex(Failed, "not a test's copy"):
            self.game.start(True, self.saves)
        with self.assertRaisesRegex(Failed, "not a test's copy"):
            self.game.shot("shrine-1")
        self.assertEqual(tree(self.w.files), before)        # no log, no picture is deleted, and no settings are left for the owner's next game

    def test_a_copy(self):
        (self.user / MARK).write_text("new")
        clock = iter(range(0, 10000, 15))
        with mock.patch("thor.game.time", mock.Mock(time=lambda: next(clock), sleep=lambda _: None)), self.assertRaises(Stopped):
            self.game.start(True, self.saves)               # the simulated am starts nothing
        self.assertFalse((self.user / "last_run.log").exists() or list(self.user.glob("gpu/screenshots/*")))
        self.assertIn("nointro", (self.w.files / "env.txt").read_text())


if __name__ == "__main__":
    unittest.main()
