#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The comparison finds what is missing, and nothing else, in small drawn scenes: a building, two figures, and grass that is never the same twice."""
import random, sys, unittest
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
from thor import picture
from thor.picture import H, W, difference, empty, marked, nearest, read_png, score, small, verdict, write_png

HUGE = {"building", "figure", "horse"}


def scene(seed, things=HUGE, moved=0, light=1.0):
    r, fixed = random.Random(seed), random.Random(1)
    rows = [[110 + y // 6 for _ in range(W)] for y in range(H)]
    for y in range(70, H):          # grass: long soft strokes and noise
        wave = r.uniform(-6, 6)
        for x in range(W):
            rows[y][x] = 120 + wave + r.uniform(-14, 14)
    if "building" in things:
        for left in range(60, 260, 10):
            shade = [fixed.randrange(30, 220) for _ in range(12)]
            for y in range(5, 68):
                for x in range(left, left + 10):
                    rows[y][min(W - 1, max(0, x + moved))] = shade[y // 6] * (0.6 if x % 10 < 3 else 1)
    for name, left, wide, top, tall, dark in (("figure", 195, 14, 85, 60, 70), ("horse", 150, 26, 70, 50, 15)):
        if name in things:
            for y in range(top, top + tall):
                for x in range(left, left + wide):
                    rows[y][x + moved] = dark + (x - left) % 5 * 4
    return [[min(255, max(0, v * light)) for v in row] for row in rows]


def png(gray):
    return write_png(W, H, [b"".join(bytes([int(v)] * 3) for v in row) for row in gray])


class PictureTest(unittest.TestCase):
    good = [scene(s, moved=s % 3) for s in range(3)]

    def judge(self, new):
        """The tiles, one picture against the good ones."""
        return nearest([difference(old, new) for old in self.good])

    def test_the_same_place(self):
        for new in (scene(20), scene(21, moved=3), scene(22, light=0.8), scene(23, light=1.2)):
            self.assertEqual(verdict([score(self.judge(new))]), "same")

    def test_most_is_missing(self):
        self.assertEqual(verdict([score(self.judge(scene(30, {"figure"})))]), "DIFFERENT")

    def test_one_object_is_missing(self):
        tiles = self.judge(scene(31, HUGE - {"horse"}))
        self.assertIn(verdict([score(tiles)]), ("look", "DIFFERENT"))
        self.assertGreater(tiles[9 * (W // 10) + 16], picture.OTHER)       # in the middle of the horse
        self.assertLess(tiles[15 * (W // 10) + 3], picture.OTHER)          # grass

    def test_something_that_was_not_there(self):
        old = [scene(s, HUGE - {"horse"}) for s in range(3)]
        self.assertGreater(score(nearest([difference(o, scene(40)) for o in old])), picture.SAME)

    def test_one_odd_picture_does_not_decide(self):
        self.assertEqual(verdict([2, 90, 4]), "same")
        self.assertEqual(verdict([90, 100, 4]), "DIFFERENT")
        self.assertEqual(verdict([20, 21]), "look")
        self.assertEqual(verdict([40, 41], normal=30), "same")      # a place where good runs differ as much

    def test_black(self):
        black = [[0] * W for _ in range(H)]
        self.assertTrue(empty(black))
        self.assertFalse(empty(self.good[0]))
        self.assertEqual(verdict([score(self.judge(black))]), "DIFFERENT")

    def test_png(self):
        r = random.Random(3)
        rows = [bytes(r.randrange(256) for _ in range(20 * 3)) for _ in range(9)]
        self.assertEqual(read_png(write_png(20, 9, rows))[:3], (20, 9, 3))
        self.assertEqual(read_png(write_png(20, 9, rows))[3], rows)
        gray = small(png(self.good[0]))
        self.assertLess(max(abs(a - int(b)) for x, y in zip(gray, self.good[0]) for a, b in zip(x, y)), 1)
        self.assertEqual(read_png(marked(png(self.good[0]), [99.0] * 576))[:2], (W, H))

    def test_png_filters(self):
        """Every kind of line that a PNG can have, written by hand from the standard."""
        import struct, zlib
        r, w, h = random.Random(4), 13, 40
        rows = [bytes(r.randrange(256) for _ in range(w * 4)) for _ in range(h)]
        packed, above = b"", bytes(w * 4)
        for y, row in enumerate(rows):
            kind, line = y % 5, bytearray()
            for i, v in enumerate(row):
                a, b, c = row[i - 4] if i > 3 else 0, above[i], above[i - 4] if i > 3 else 0
                p = a + b - c
                near = min((abs(p - a), 0, a), (abs(p - b), 1, b), (abs(p - c), 2, c))[2]
                line.append((v - (0, a, b, (a + b) // 2, near)[kind]) & 255)
            packed, above = packed + bytes([kind]) + line, row
        chunk = lambda kind, body: struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body))
        data = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(packed)) + chunk(b"IEND", b"")
        self.assertEqual(read_png(data)[3], rows)


if __name__ == "__main__":
    unittest.main()
