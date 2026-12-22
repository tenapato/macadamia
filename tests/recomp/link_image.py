#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Links the synthetic programs' ELF files into the image format the recompiler reads (BBPROBE5, see ElfImage::loadBoot).

    link_image.py <out.bin> <gap> <main.elf> [<module.elf> ...]

Writes <out.bin> and link.json next to it (the module file names in link order). Modules are placed <gap> bytes after the end of
the previous image, rounded up to 64 KiB. Undefined symbols that no module exports become imports of the test host.
"""
import json
import struct
import sys
from pathlib import Path

# setjmp has to carry its PS4 name: the recompiler finds functions that return twice by it.
NAMES = {'kit_setjmp': 'gNQ1V2vfXDE#kit#kit'}
R_64, R_GLOB_DAT, R_JUMP_SLOT, R_RELATIVE = 1, 6, 7, 8


def load(path):
    data = Path(path).read_bytes()
    entry, phoff, shoff = struct.unpack_from('<3Q', data, 24)
    phentsize, phnum, shentsize, shnum = struct.unpack_from('<4H', data, 54)
    segments, sections = [], []
    for i in range(phnum):
        kind, flags, offset, vaddr, _, filesz, memsz, _ = struct.unpack_from('<2I6Q', data, phoff + i * phentsize)
        if kind == 1:
            segments.append((vaddr, offset, filesz, memsz, flags))
    for i in range(shnum):
        sections.append(struct.unpack_from('<2I4Q2I2Q', data, shoff + i * shentsize))
    symbols, relocs = [], []
    for s in sections:
        if s[1] == 11:  # SHT_DYNSYM
            strings = data[sections[s[6]][4]:]
            for at in range(s[4], s[4] + s[5], 24):
                name, info, _, shndx, value, _ = struct.unpack_from('<IBBHQQ', data, at)
                symbols.append((strings[name:strings.index(0, name)].decode(), info & 15, shndx, value))
        elif s[1] == 4:  # SHT_RELA
            relocs += [struct.unpack_from('<QQq', data, at) for at in range(s[4], s[4] + s[5], 24)]
    return dict(name=Path(path).name, data=data, entry=entry, segments=segments, symbols=symbols, relocs=relocs,
                size=max(v + m for v, _, _, m, _ in segments))


def main():
    out, gap, files = Path(sys.argv[1]), int(sys.argv[2], 0), [load(p) for p in sys.argv[3:]]
    image, base = bytearray(), 0
    for f in files:
        f['base'] = base
        image.extend(bytes(base + f['size'] - len(image)))
        for vaddr, offset, filesz, _, _ in f['segments']:
            image[base + vaddr:base + vaddr + filesz] = f['data'][offset:offset + filesz]
        base = (len(image) + gap + 0xffff) & ~0xffff
    exports = {name: (f['base'] + value, 2 if kind == 1 else 1)
               for f in files[1:] for name, kind, shndx, value in f['symbols'] if shndx and name}
    imports, relocs = {}, []
    for f in files:
        for target, info, addend in f['relocs']:
            kind, symbol = info & 0xffffffff, info >> 32
            target += f['base']
            if kind == R_RELATIVE:
                relocs.append((target, 0, f['base'] + addend, 0))
            elif kind in (R_64, R_GLOB_DAT, R_JUMP_SLOT):
                name, _, shndx, value = f['symbols'][symbol]
                if shndx:
                    relocs.append((target, 0, f['base'] + value + addend, 0))
                else:
                    index = imports.setdefault(name, len(imports))
                    relocs.append((target, exports.get(name, (0, 1))[1], index, addend))
            else:
                raise SystemExit(f"{f['name']}: relocation type {kind}")
    bindings = [(i, *exports[n]) for n, i in imports.items() if n in exports]
    segments = [(f['base'] + v, m, flags) for f in files for v, _, _, m, flags in f['segments']]
    with out.open('wb') as o:
        o.write(struct.pack('<8s7Q4QQ', b'BBPROBE5', len(image), files[0]['entry'], len(segments), len(relocs), len(imports), 0, 0,
                            0, 0, 0, 0, len(files) - 1))
        for f in files[1:]:
            o.write(struct.pack('<7Q', f['base'], f['size'], 0, 0, 0, 0, 0))
        o.write(struct.pack('<Q', len(bindings)))
        for row in bindings + segments:
            o.write(struct.pack('<3Q', *row))
        for name in imports:
            o.write(NAMES.get(name, name).encode().ljust(128, b'\0'))
        for row in relocs:
            o.write(struct.pack('<3Qq', *row))
        o.write(image)
    (out.parent / 'link.json').write_text(json.dumps({'modules': [{'file': f['name'], 'base': f['base']} for f in files[1:]]}, indent=1))


main()
