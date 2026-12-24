# SPDX-License-Identifier: GPL-3.0-or-later
"""Finds missing objects in pictures of the same place (used by tools/thor-test.py). Only Python's own library: nothing to install.

Grass, clouds, light and the camera always move a little, so single pixels say nothing. Each picture is made small and cut into tiles. For each tile the
other picture is searched nearby for the same content, brighter or darker. What is left over is how much of the tile is not in the other picture, in
percent, in the direction that is worse: an object that disappeared and one that appeared count the same.
"""
import struct, zlib
from itertools import accumulate

W, H, TILE, REACH = 320, 180, 10, 8     # the small picture, its tiles, and how far their content may have moved
OTHER = 22                              # a tile with more than this is another picture there
SAME, LOOK = 12, 30                     # up to so many such tiles are normal; from so many on something big is missing (of 576)


def read_png(data):
    """(width, height, bytes per pixel, rows) of a PNG with 8 bits per channel."""
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError("not a PNG")
    at, packed = 8, []
    while at < len(data):
        size, kind = struct.unpack(">I4s", data[at:at + 8])
        body = data[at + 8:at + 8 + size]
        at += 12 + size
        if kind == b"IHDR":
            w, h, depth, colour, _, _, interlaced = struct.unpack(">IIBBBBB", body)
        elif kind == b"IDAT":
            packed.append(body)
    if depth != 8 or colour not in (2, 6) or interlaced:
        raise ValueError(f"a PNG of another kind (depth {depth}, colour {colour})")
    raw, bpp = zlib.decompress(b"".join(packed)), 3 if colour == 2 else 4
    stride = w * bpp
    low = int.from_bytes(b"\x7f" * stride, "little")
    high = low ^ ((1 << 8 * stride) - 1)
    above, rows = bytes(stride), []
    for y in range(h):
        kind, line = raw[y * (stride + 1)], raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)]
        if kind == 2:       # all bytes of the line at once
            a, b = int.from_bytes(line, "little"), int.from_bytes(above, "little")
            line = (((a & low) + (b & low)) ^ ((a ^ b) & high)).to_bytes(stride, "little")
        elif kind:
            out = bytearray(stride)
            for c in range(bpp):
                if kind == 1:
                    done = [v & 255 for v in accumulate(line[c::bpp])]
                else:
                    left = corner = 0
                    done = []
                    for v, up in zip(line[c::bpp], above[c::bpp]):
                        if kind == 3:
                            left = (v + ((left + up) >> 1)) & 255
                        else:
                            pa, pb = abs(up - corner), abs(left - corner)
                            pc = abs(up + left - 2 * corner)
                            left = (v + (left if pa <= pb and pa <= pc else up if pb <= pc else corner)) & 255
                            corner = up
                        done.append(left)
                out[c::bpp] = bytes(done)
            line = bytes(out)
        rows.append(line)
        above = line
    return w, h, bpp, rows


def write_png(w, h, rows):
    """A PNG of rows with 3 bytes per pixel."""
    def chunk(kind, body):
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(b"".join(b"\0" + r for r in rows), 6)) + chunk(b"IEND", b""))


def small(data):
    """The brightness of a PNG as H rows of W numbers, 0 to 255."""
    w, h, bpp, rows = read_png(data)
    edge = [x * w // W * bpp for x in range(W + 1)]
    out = []
    for y in range(H):
        part = rows[y * h // H:(y + 1) * h // H]
        out.append([sum(3 * sum(r[a:b:bpp]) + 6 * sum(r[a + 1:b:bpp]) + sum(r[a + 2:b:bpp]) for r in part) * bpp / (10 * len(part) * (b - a))
                    for a, b in zip(edge, edge[1:])])
    return out


def empty(picture):
    """Nothing to see: one colour everywhere. Nothing can be missing in it, so it proves nothing."""
    values = sorted(v for row in picture[::2] for v in row[::2])
    return values[len(values) * 98 // 100] - values[len(values) * 2 // 100] < 6


def not_found(a, b):
    """For each tile of b: how much of it is nowhere near the same place in a, in percent."""
    out = []
    for top in range(0, H, TILE):
        for left in range(0, W, TILE):
            want = [v + 4 for y in range(top, top + TILE) for v in b[y][left:left + TILE]]
            light, best = sum(want), 1e9
            for dy in range(-REACH, REACH + 1, 2):
                if not 0 <= top + dy <= H - TILE:
                    continue
                for dx in range(-REACH, REACH + 1, 2):
                    if not 0 <= left + dx <= W - TILE:
                        continue
                    have = [v + 4 for y in range(top + dy, top + dy + TILE) for v in a[y][left + dx:left + dx + TILE]]
                    there = sum(have)
                    gain = min(1.7, max(0.6, light / there))
                    best = min(best, sum(abs(v - gain * u) for v, u in zip(want, have)) * 100 / max(there * gain, light))
            out.append(best)
    return out


def difference(a, b):
    """For each tile, row by row: how different two small pictures are there, in percent."""
    return [max(p, q) for p, q in zip(not_found(a, b), not_found(b, a))]


def nearest(maps):
    """Against several pictures of the same thing: what differs from all of them."""
    return [min(tile) for tile in zip(*maps)]


def score(tiles):
    return sum(v > OTHER for v in tiles)


def middle(scores):
    return sorted(scores)[len(scores) // 2]     # of two the worse one


def odd(score, normal):
    """One picture that is far from normal, whatever the others of its run are."""
    return score >= max(LOOK, normal * 2 + 10)


def verdict(scores, normal=0):
    """"same", "look" (something small, or something that moves) or "DIFFERENT", for the scores of one run's pictures of one place. The middle one counts:
    something that is missing is missing in all of them, but the horse or an animation can spoil one. normal: the same for good runs among themselves."""
    n = middle(scores)
    return "same" if n <= max(SAME, normal * 1.5) else "DIFFERENT" if odd(n, normal) else "look"


def marked(data, tiles):
    """The picture as a PNG at most 960 wide, the other tiles in a red frame."""
    w, h, bpp, rows = read_png(data)
    step = max(1, round(w / 960))
    rows = [bytearray(b"".join(bytes(r[x:x + 3]) for x in range(0, w * bpp, bpp * step))) for r in rows[::step]]
    w, h = len(rows[0]) // 3, len(rows)
    across, down = W // TILE, H // TILE
    bad = {(i % across, i // across) for i, v in enumerate(tiles) if v > OTHER}
    red = b"\xff\x30\x30"
    for tx, ty in bad:
        x0, x1, y0, y1 = tx * w // across, (tx + 1) * w // across, ty * h // down, (ty + 1) * h // down
        for side, ys in (((tx, ty - 1), range(y0, y0 + 2)), ((tx, ty + 1), range(y1 - 2, y1))):
            if side not in bad:
                for y in ys:
                    rows[y][x0 * 3:x1 * 3] = red * (x1 - x0)
        for side, x in (((tx - 1, ty), x0), ((tx + 1, ty), x1 - 2)):
            if side not in bad:
                for y in range(y0, y1):
                    rows[y][x * 3:x * 3 + 6] = red * 2
    return write_png(w, h, rows)
