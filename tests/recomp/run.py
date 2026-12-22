#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Recompiler tests on an Apple Silicon Mac: synthetic PS4 programs, original x86-64 code against recompiled ARM64 code.

    tests/recomp/run.py [--recomp build/compiler/macadamia-recomp] [--work build/recomp-tests] [-v]

Needs Homebrew's llvm and lld, the Xcode command line tools and Rosetta. No game files are used.
"""
import argparse
import concurrent.futures as futures
import os
import re
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
ap = argparse.ArgumentParser()
ap.add_argument('--recomp', type=Path, default=ROOT / 'build/compiler/macadamia-recomp')
ap.add_argument('--work', type=Path, default=ROOT / 'build/recomp-tests')
ap.add_argument('-v', '--verbose', action='store_true')
ap.add_argument('--no-reference', action='store_true', help='do not run the x86-64 code (no Rosetta): the recompiled builds are only compared with each other')
args = ap.parse_args()
W = args.work.resolve()
RECOMP = args.recomp.resolve()


def brew(name):
    return Path(subprocess.check_output(['brew', '--prefix', name], text=True).strip()) / 'bin'


LLVM, LLD = brew('llvm'), brew('lld')
TOOLS = W / 'bin'  # clang and ld.lld in one directory, as --llvm-bin wants them
CFLAGS = ('--target=x86_64-scei-ps4 -O2 -ffreestanding -fno-builtin -fPIC -fvisibility=hidden -fasynchronous-unwind-tables '
          '-fno-stack-protector -Wall -Wextra -Werror').split()
LDFLAGS = '-m elf_x86_64 --eh-frame-hdr --hash-style=gnu -z max-page-size=0x4000 -z now -z noexecstack'.split()


class Failed(Exception):
    pass


def run(cmd, ok=True, timeout=120):
    cmd = [str(c) for c in cmd]
    r = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, timeout=timeout)
    if args.verbose:
        print('$', ' '.join(cmd))
    if ok and r.returncode:
        raise Failed(f"exit status {r.returncode}: {' '.join(cmd)}\n{r.stdout[-3000:]}{r.stderr[-3000:]}")
    return r


def parallel(jobs):
    with futures.ThreadPoolExecutor(max_workers=max(2, (os.cpu_count() or 4) // 2)) as pool:
        return [f.result() for f in [pool.submit(*j) for j in jobs]]


def host(arch):
    run(['xcrun', 'clang++', '-std=c++20', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-arch', arch, HERE / 'host/host.cpp', '-o', W / f'host-{arch}'])


def compile_c(name):
    run([LLVM / 'clang', *CFLAGS, '-c', HERE / 'programs' / name, '-o', W / (name + '.o')])


def link(out, *objects, shared=False, extra=()):
    # A PS4 executable is position independent and has an import table: for this linker that is a shared object with an entry point.
    kind = ['-shared', '-Bsymbolic', *(['-soname', out] if shared else ['-e', '_start'])]
    run([LLD / 'ld.lld', *LDFLAGS, *kind, *extra, *(W / (o + '.o') for o in objects), '-o', W / out])


def image(name, gap, *elfs):
    (W / name).mkdir(exist_ok=True)
    run([sys.executable, '-I', HERE / 'link_image.py', W / name / 'image.bin', gap, *(W / e for e in elfs)])


def recompile(program, tag, *options, elf=False, ok=True):
    """Compiles one program; returns the library's path (or the finished process when ok is False)."""
    out = W / 'out' / f'{program}-{tag}'
    out.mkdir(parents=True, exist_ok=True)
    lib = out / 'lib.so'
    source = ['--elf', W / f'{program}.elf'] + ([] if elf else ['--boot', W / program / 'image.bin', '--prx-dir', W])
    r = run([RECOMP, *source, '--so', lib, '--llvm-bin', TOOLS, '--stats', out / 'stats.txt', '--no-nice', '--jobs', 2, *options], ok=ok)
    return lib if ok else r


def values(process):
    lines = process.stdout.splitlines()
    return dict(line.split(' ', 1) for line in lines if ' ' in line), bool(lines) and lines[-1] == 'done'


REFERENCE = {}


def reference(program):
    if args.no_reference:
        got, done = values(run([W / 'host-arm64', W / program / 'image.bin', recompile(program, 'plain', '--resume-entries', '--tso=paranoid')]))
    else:
        got, done = values(run([W / 'host-x86_64', W / program / 'image.bin'], timeout=30))
    if not done or not got:
        raise Failed(f'{program}: the reference run did not finish')
    REFERENCE[program] = got


def compare(program, lib):
    r = run([W / 'host-arm64', W / program / 'image.bin', lib], ok=False, timeout=20)
    got, done = values(r)
    want = REFERENCE[program]
    bad = [f'{k}: x86-64 {v}, recompiled {got.get(k, "missing")}' for k, v in want.items() if got.get(k) != v]
    if not done and r.returncode:
        bad.append(f'the program stopped with status {r.returncode}: {r.stderr.strip()[-400:]}')
    return bad, len(want)


def check_program(program, tag, *options, elf=False, unordered=False):
    lib = recompile(program, tag, *options, elf=elf)
    bad, n = compare(program, lib)
    note = ''
    if unordered:  # a build without memory ordering may read stale data: reported, not a failure
        stale = [b for b in bad if b.startswith('order_stale_reads')]
        bad = [b for b in bad if b not in stale]
        note = ', out of order as expected: ' + stale[0].split('recompiled ')[1].lstrip('0') + ' (hex) stale reads' if stale else ', no reordering seen'
    if bad:
        raise Failed('\n'.join(bad))
    traps = re.search(r'units with bbr_trap \(unsupported ops\): (\d+)', (lib.parent / 'stats.txt').read_text())
    if not traps or int(traps[1]):
        raise Failed('some code was not translated, see ' + str(lib.parent / 'stats.txt'))
    return f'{n} values checked{note}'


def check_bases():
    """The library does not depend on the address the program was lifted at."""
    a = recompile('beta', 'base-1', '--resume-entries', '--base', '3a7700000000').read_bytes()
    b = recompile('beta', 'base-2', '--resume-entries', '--base', '4b5300000000').read_bytes()
    if a != b:
        raise Failed('two lift bases give different libraries')
    return f'{len(a)} bytes identical'


def check_repeat():
    a, b = recompile('alpha', 'repeat-1').read_bytes(), recompile('alpha', 'repeat-2').read_bytes()
    if a != b:
        raise Failed('two runs give different libraries')
    return f'{len(a)} bytes identical'


def check_lookalike():
    """alpha holds a number that looks like an image address at the first lift base. Forcing that base must break it (or this test proves nothing);
    the recompiler must avoid it by itself."""
    bad, _ = compare('alpha', recompile('alpha', 'lookalike', '--base', '3a7700000000'))
    if [b.split(':')[0] for b in bad] != ['lookalike']:
        raise Failed(f'expected only "lookalike" to differ at the bad base, got {bad}')
    if 'skipped' not in run([RECOMP, '--elf', W / 'alpha.elf', '--scan', '--no-nice']).stdout:
        raise Failed('the recompiler did not skip the bad base')
    return 'bad base breaks it, and is skipped'


def check_names():
    """Module names come from link.json: nothing is guessed."""
    d = W / 'beta-unnamed'
    d.mkdir(exist_ok=True)
    (d / 'image.bin').write_bytes((W / 'beta/image.bin').read_bytes())
    r = run([RECOMP, '--elf', W / 'beta.elf', '--boot', d / 'image.bin', '--prx-dir', W, '--scan', '--no-nice'], ok=False)
    if r.returncode == 0 or 'link.json' not in r.stdout + r.stderr:
        raise Failed('an image without link.json was accepted')
    return 'refused with a clear message'


def check_core():
    """The core names no game: titles belong in profiles."""
    core = [p for d in ('src', 'helpers') for p in (ROOT / 'compiler' / d).rglob('*') if p.is_file()]
    hits = [f'{p.relative_to(ROOT)}: {m[0]}' for p in core for m in re.finditer(r'CUSA\d{5}|"(?:libSceFios2|libc)\.prx"', p.read_text(errors='replace'))]
    if hits:
        raise Failed('game-specific names in the core: ' + ', '.join(hits))
    return f'{len(core)} files clean'


def main():
    W.mkdir(parents=True, exist_ok=True)
    TOOLS.mkdir(exist_ok=True)
    for name, target in (('clang', LLVM / 'clang'), ('ld.lld', LLD / 'ld.lld')):
        if not (TOOLS / name).exists():
            (TOOLS / name).symlink_to(target)
    sources = ['alpha.c', 'beta_main.c', 'beta_kit.c', 'beta_kit_asm.S', 'beta_shapes.c']
    parallel([(host, a) for a in ('arm64', 'x86_64')[:1 if args.no_reference else 2]] + [(compile_c, s) for s in sources])
    link('alpha.elf', 'alpha.c')
    link('beta.elf', 'beta_main.c', extra=['--image-base=0x40000'])
    link('nutKit.prx', 'beta_kit.c', 'beta_kit_asm.S', shared=True)
    link('shapes.prx', 'beta_shapes.c', shared=True)
    image('alpha', 0, 'alpha.elf')
    image('beta', 0x230000, 'beta.elf', 'shapes.prx', 'nutKit.prx')
    parallel([(reference, p) for p in ('alpha', 'beta')])

    tests = [
        ('alpha: plain ELF', check_program, 'alpha', 'elf', dict(elf=True)),
        ('alpha: image without modules', check_program, 'alpha', 'boot', {}),
        ('alpha: -O2', check_program, 'alpha', 'o2', '-O2', {}),
        ('alpha: no memory ordering', check_program, 'alpha', 'tso', '--tso=off', {}),
        ('beta: two modules', check_program, 'beta', 'o1', '--resume-entries', {}),
        ('beta: -O2', check_program, 'beta', 'o2', '--resume-entries', '-O2', {}),
        ('beta: compiler ordering only', check_program, 'beta', 'mono', '--resume-entries', '--tso=mono', dict(unordered=True)),
        ('beta: strictest ordering', check_program, 'beta', 'tso3', '--resume-entries', '--tso=paranoid', {}),
        ('independent of the lift base', check_bases, {}),
        ('same input, same library', check_repeat, {}),
        ('numbers that look like addresses', check_lookalike, {}),
        ('module names are required', check_names, {}),
        ('no game in the core', check_core, {}),
    ]

    def one(test):
        name, fn, *rest = test
        try:
            return name, True, fn(*rest[:-1], **rest[-1])
        except (Failed, subprocess.TimeoutExpired) as e:
            return name, False, str(e)

    failed = 0
    for name, ok, text in parallel([(one, t) for t in tests]):
        failed += not ok
        print(('ok    ' if ok else 'FAIL  ') + name + ('  (' + text + ')' if ok else '\n      ' + text.replace('\n', '\n      ')))
    print(f'{len(tests) - failed} of {len(tests)} passed' + (', WITHOUT the x86-64 reference' if args.no_reference else ''))
    for program in REFERENCE if args.verbose else ():
        print(program, *(f'  {k} {v}' for k, v in REFERENCE[program].items()), sep='\n')
    return 1 if failed else 0


try:
    sys.exit(main())
except Failed as e:
    sys.exit(f'setup failed: {e}')
