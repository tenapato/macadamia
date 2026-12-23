#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Fails when a file for release holds a folder name of the computer that built it (they contain the user's name).

    scripts/check-paths.py <APK, zip or other file>...

Looks inside zips, also zips in zips. Searches for any /Users/<name>/ and /home/<name>/, this repository's folder and the home folder.
"""
import io
import os
import re
import sys
import zipfile
from collections import Counter
from pathlib import Path

folders = {str(Path(__file__).resolve().parents[1]), str(Path.home())}
own = [re.escape(f.encode()) + rb'/' for f in sorted(folders) if len(f) > 1]
PATTERN = re.compile(rb'(?:/(?:Users|home)/[\w.-]+/|' + b'|'.join(own) + rb')[\x20-\x7e]*')
found = {}


def check(name, data):
    if data[:4] == b'PK\x03\x04':
        with zipfile.ZipFile(io.BytesIO(data)) as z:
            for entry in z.infolist():
                if not entry.is_dir():
                    check(f'{name}: {entry.filename}', z.read(entry))
        return
    hits = Counter(m.group().decode('ascii') for m in PATTERN.finditer(data))
    if hits:
        found[name] = hits


if len(sys.argv) < 2:
    sys.exit(__doc__)
for path in sys.argv[1:]:
    check(os.path.basename(path), Path(path).read_bytes())
for name, hits in found.items():
    print(f'{name}: {sum(hits.values())} build paths, for example {next(iter(hits))}', file=sys.stderr)
if found:
    sys.exit('check-paths: map these folders away in the build (-ffile-prefix-map, android/app/src/main/cpp/CMakeLists.txt)')
print('no build paths in ' + ', '.join(os.path.basename(p) for p in sys.argv[1:]))
