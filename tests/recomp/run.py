#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Recompiler tests on an Apple Silicon Mac or x86-64 Linux: synthetic PS4 programs, original x86-64 code against recompiled ARM64 code.

    tests/recomp/run.py [--recomp build/compiler/macadamia-recomp] [--work build/recomp-tests] [--no-reference] [--device] [--bench] [-v]

--device repeats the tests on a phone connected with adb: the phone recompiles the programs itself (compiler/arm64/build-android.sh builds the
compiler for it) and runs the result. --bench measures speed, on the phone too with --device.

On a Mac: needs Homebrew's llvm and lld, the Xcode command line tools and Rosetta, which runs the x86-64 code.
On Linux: needs clang and lld (LLVM_BIN), the AArch64 cross libraries of GCC, and qemu-user-static, which runs the ARM64 code
(scripts/ci-setup.sh installs them). No game files are used.
"""
import argparse
import concurrent.futures as futures
import os
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(HERE))
sys.dont_write_bytecode = True
import x86_rules  # noqa: E402
ap = argparse.ArgumentParser()
ap.add_argument('--recomp', type=Path, default=ROOT / 'build/compiler/macadamia-recomp')
ap.add_argument('--work', type=Path, default=ROOT / 'build/recomp-tests')
ap.add_argument('-v', '--verbose', action='store_true')
ap.add_argument('--no-reference', action='store_true', help='do not run the x86-64 code (no Rosetta): the recompiled builds are only compared with each other')
ap.add_argument('--device', action='store_true', help='also recompile and run on the phone connected with adb')
ap.add_argument('--phone-tool', type=Path, default=ROOT / 'compiler/out/android', help='folder with the Android recompiler and its bundle')
ap.add_argument('--export', type=Path, help='only build the programs and write them, their expected values and the Android test host there: the self-test of the app')
ap.add_argument('--bench', action='store_true', help='measure the speed of recompiled code')
args = ap.parse_args()
W = args.work.resolve()
RECOMP = args.recomp.resolve()


MAC = sys.platform == 'darwin'
NDK_HOST = 'darwin-x86_64' if MAC else 'linux-x86_64'
LIFT_BASE = '3a7700000000' if MAC else '2b00000000'   # the recompiler's first choice here (compiler/src/elf_image.h)
ARM64 = [] if MAC else ['qemu-aarch64-static']   # what runs an ARM64 program here


def tools(name):
    if not MAC:
        return Path(os.environ.get('LLVM_BIN', '/usr/lib/llvm-23/bin'))
    return Path(subprocess.check_output(['brew', '--prefix', name], text=True).strip()) / 'bin'


LLVM, LLD = tools('llvm'), tools('lld')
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
    if MAC:
        cxx = ['xcrun', 'clang++', '-arch', arch]
    else:   # (static: qemu then needs no ARM64 system)
        cxx = [LLVM / 'clang++', '-static', '-pthread', '--target=' + {'arm64': 'aarch64-linux-gnu', 'x86_64': 'x86_64-linux-gnu'}[arch]]
    run([*cxx, '-std=c++20', '-O1', '-g', '-Wall', '-Wextra', '-Werror', HERE / 'host/host.cpp', '-o', W / f'host-{arch}'])


def compile_c(name):
    # (the app's self-test is the same wherever it is built)
    base = [] if args.export else [f'-DLIFT_BASE=0x{LIFT_BASE}ull', f'-DQUIET={1 if MAC else 64}']
    run([LLVM / 'clang', *CFLAGS, *base, '-c', HERE / 'programs' / name, '-o', W / (name + '.o')])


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
        got, done = values(run([*ARM64, W / 'host-arm64', W / program / 'image.bin', recompile(program, 'plain', '--resume-entries', '--tso=paranoid')]))
    else:
        got, done = values(run([W / 'host-x86_64', W / program / 'image.bin'], timeout=30))
    if not done or not got:
        raise Failed(f'{program}: the reference run did not finish')
    REFERENCE[program] = got


# x86's own NaN (0/0) has its sign bit set, ARM's has not, and CPUs without FEAT_AFP (the Thor's) cannot change that: correcting it would cost
# instructions after every float operation. A program sees it only when it looks at the bits. Exact values: anything else still fails.
KNOWN = {k: ('fff8000000000000', '7ff8000000000000') for k in ('corner_zero_over_zero', 'corner_inf_minus_inf')}


def differences(program, r):
    got, done = values(r)
    want = {k: KNOWN[k][1] if KNOWN.get(k, ('',))[0] == v else v for k, v in REFERENCE[program].items()}
    bad = [f'{k}: expected {v}, got {got.get(k, "nothing")}' for k, v in want.items() if got.get(k) != v]
    if not done:
        bad.append(f'the program stopped with status {r.returncode}: {(r.stderr or r.stdout).strip()[-400:]}')
    return bad


def judge(program, r, unordered=False):
    bad, note = differences(program, r), ''
    if unordered:  # a build without memory ordering may read stale data: reported, not a failure
        stale = [b for b in bad if b.startswith('order_')]
        bad = [b for b in bad if b not in stale]
        note = ', ' + ' and '.join(f"{int(x.split('got ')[1], 16)} {' '.join(x.split(':')[0].split('_')[1:])}" for x in stale) + ' as expected' if stale and not any('nothing' in x for x in stale) else ', no reordering seen'
    if bad:
        raise Failed('\n'.join(bad))
    known = sum(KNOWN.get(k, ('',))[0] == v for k, v in REFERENCE[program].items())
    return f'{len(REFERENCE[program])} values checked{note}' + (f', {known} with a known difference' if known else '')


def local_run(program, lib):
    return run([*ARM64, W / 'host-arm64', W / program / 'image.bin', lib], ok=False, timeout=30 if MAC else 120)


def check_program(program, tag, *options, elf=False, unordered=False):
    lib = recompile(program, tag, *options, elf=elf)
    text = judge(program, local_run(program, lib), unordered)
    traps = re.search(r'units with bbr_trap \(unsupported ops\): (\d+)', (lib.parent / 'stats.txt').read_text())
    if not traps or int(traps[1]):
        raise Failed('some code was not translated, see ' + str(lib.parent / 'stats.txt'))
    return text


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
    bad = differences('alpha', local_run('alpha', recompile('alpha', 'lookalike', '--base', LIFT_BASE)))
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


# ---------------------------------------------------------------- the phone
NDK = ROOT / 'compiler/.local-deps/android/ndk/android-ndk-r29/toolchains/llvm/prebuilt' / NDK_HOST / 'bin'
PHONE_TOOL = args.phone_tool.resolve()
THERE = '/data/local/tmp/macadamia'
NDK_CXX = [NDK / 'clang++', '--target=aarch64-linux-android30', '-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror', '-static-libstdc++']


def shell(command, ok=True, timeout=120):
    return run(['adb', 'shell', command], ok=ok, timeout=timeout)


def build_phone_host():
    d = W / 'phone'
    d.mkdir(exist_ok=True)
    run([*NDK_CXX, '-fPIC', '-shared', '-Wl,-soname,libmacadamia_cpu.so', HERE / 'host/host.cpp', '-o', d / 'libmacadamia_cpu.so'])
    run([*NDK_CXX, HERE / 'host/launcher.cpp', '-L', d, '-lmacadamia_cpu', '-o', d / 'host-android'])
    return d


def export(to):
    """<to>/selftest: the programs, their modules and <program>.expected; <to>/lib: the test host, named as Android wants the programs of an app."""
    d, t, lib = build_phone_host(), to / 'selftest', to / 'lib'
    lib.mkdir(parents=True, exist_ok=True)
    for program in REFERENCE:
        (t / program).mkdir(parents=True, exist_ok=True)
        for f in ('image.bin', 'link.json'):
            shutil.copy(W / program / f, t / program / f)
        want = {k: KNOWN[k][1] if KNOWN.get(k, ('',))[0] == v else v for k, v in REFERENCE[program].items()}
        (t / f'{program}.expected').write_text(''.join(f'{k} {v}\n' for k, v in want.items()) + 'done\n')
    for f in ('alpha.elf', 'beta.elf', 'nutKit.prx', 'shapes.prx'):
        shutil.copy(W / f, t / f)
    shutil.copy(d / 'libmacadamia_cpu.so', lib / 'libmacadamia_cpu.so')
    shutil.copy(d / 'host-android', lib / 'libmacadamia_testhost.so')


def setup_phone():
    state = run(['adb', 'get-state'], ok=False)
    if state.stdout.strip() != 'device':
        raise Failed('no phone: connect it with USB debugging on, and accept the prompt on its screen (adb says: ' + (state.stderr or state.stdout).strip() + ')')
    if not (PHONE_TOOL / 'macadamia-recomp').exists():
        raise Failed('run compiler/arm64/build-android.sh first')
    d = build_phone_host()
    shell(f'mkdir -p {THERE}/images {THERE}/out')
    run(['adb', 'push', '--sync', PHONE_TOOL / 'macadamia-recomp', PHONE_TOOL / 'bundle', d / 'host-android', d / 'libmacadamia_cpu.so', W / 'alpha', W / 'beta', W / 'bench',
         *(W / f for f in ('alpha.elf', 'beta.elf', 'bench.elf', 'nutKit.prx', 'shapes.prx')), *(W / (p + e) for p in x86_rules.PROGRAMS for e in ('', '.elf')), THERE])
    shell(f'chmod 755 {THERE}/macadamia-recomp {THERE}/host-android')
    info = shell('getprop ro.product.model; getprop ro.soc.model; getprop ro.build.version.release; uname -r; getconf PAGE_SIZE').stdout.split('\n')
    print('phone:', ', '.join(x for x in info if x))


def phone_library(program, tag, *options):
    lib = f'{THERE}/out/{program}-{tag}.so'
    shell(f'cd {THERE} && ./macadamia-recomp --elf {program}.elf --boot {program}/image.bin --prx-dir . --so {lib} --bundle-dir {THERE}/bundle --stats {lib}.txt '
          f'--clean-work {" ".join(options)} > {lib}.log 2>&1 || (tail -5 {lib}.log; false)')
    return lib


def phone_run(program, lib, cores=''):
    return shell(f'cd {THERE} && LD_LIBRARY_PATH={THERE} {"taskset " + cores if cores else ""} ./host-android {program}/image.bin {lib}', ok=False, timeout=60)


def check_phone(program, tag, *options, unordered=False):
    r = phone_run(program, phone_library(program, tag, *options))
    return judge(program, r, unordered)


# ---------------------------------------------------------------- speed
def bench(where, compile_, run_):
    columns = {}
    for level in ('full', 'mono', 'off'):
        lib = compile_('bench', 'bench-' + level, '--tso=' + level, '-O2')
        got, done = values(run_('bench', lib))
        if not done:
            raise Failed(f'bench did not finish with --tso={level}')
        columns[level] = got
    results = [{k: v for k, v in c.items() if not k.startswith('ns_')} for c in columns.values()]
    if any(r != results[0] for r in results):
        raise Failed('the benchmark gives different results at different ordering levels')
    print(f'\n{where}: milliseconds per kernel (best of 25), by memory ordering')
    print(f"  {'':10}{'full':>9}{'mono':>9}{'off':>9}   cost of full over off")
    for k in results[0]:
        ms = [int(columns[c]['ns_' + k], 16) / 1e6 for c in columns]
        print(f'  {k:10}' + ''.join(f'{x:9.3f}' for x in ms) + f'   {100 * (ms[0] / ms[2] - 1):+.0f} %')


def main():
    W.mkdir(parents=True, exist_ok=True)
    TOOLS.mkdir(exist_ok=True)
    for name, target in (('clang', LLVM / 'clang'), ('ld.lld', LLD / 'ld.lld')):
        if not (TOOLS / name).exists():
            (TOOLS / name).symlink_to(target)
    if not MAC:   # clang must not find the computer's own C headers when it builds for Android (a Mac has none in /usr/include)
        (TOOLS / 'clang').unlink()
        (TOOLS / 'clang').write_text(f'#!/bin/sh\nexec {LLVM}/clang -nostdlibinc "$@"\n')
        (TOOLS / 'clang').chmod(0o755)
    sources = ['bench.c', 'alpha.c', 'beta_main.c', 'beta_kit.c', 'beta_kit_asm.S', 'beta_shapes.c', *(p + '.c' for p in x86_rules.PROGRAMS)]
    parallel([(host, a) for a in ('arm64', 'x86_64')[:1 if args.no_reference else 2]] + [(compile_c, s) for s in sources])
    link('alpha.elf', 'alpha.c')
    link('bench.elf', 'bench.c')
    link('beta.elf', 'beta_main.c', extra=['--image-base=0x40000'])
    link('nutKit.prx', 'beta_kit.c', 'beta_kit_asm.S', shared=True)
    link('shapes.prx', 'beta_shapes.c', shared=True)
    image('alpha', 0, 'alpha.elf')
    image('bench', 0, 'bench.elf')
    image('beta', 0x230000, 'beta.elf', 'shapes.prx', 'nutKit.prx')
    for p in x86_rules.PROGRAMS:
        link(p + '.elf', p + '.c')
        image(p, 0, p + '.elf')
    parallel([(reference, p) for p in ('alpha', 'beta')])
    if args.export:
        export(args.export.resolve())
        return 0
    rules = x86_rules.Rules(sys.modules[__name__], not args.no_reference)

    tests = [
        ('alpha: plain ELF', check_program, 'alpha', 'elf', dict(elf=True)),
        ('alpha: image without modules', check_program, 'alpha', 'boot', {}),
        ('alpha: -O2', check_program, 'alpha', 'o2', '-O2', {}),
        ('alpha: no memory ordering', check_program, 'alpha', 'tso', '--tso=off', {}),
        ('beta: two modules', check_program, 'beta', 'o1', '--resume-entries', {}),
        ('beta: -O2', check_program, 'beta', 'o2', '--resume-entries', '-O2', {}),
        ('beta: compiler ordering only', check_program, 'beta', 'mono', '--resume-entries', '--tso=mono', dict(unordered=True)),
        ('beta: every float load ordered', check_program, 'beta', 'nofloat', '--resume-entries', '--no-float-runs', {}),
        ('beta: vectors ordered across calls', check_program, 'beta', 'vecall', '--resume-entries', '--vector-order=all', {}),
        ('beta: strictest ordering', check_program, 'beta', 'tso3', '--resume-entries', '--tso=paranoid', {}),
        ('independent of the lift base', check_bases, {}),
        ('same input, same library', check_repeat, {}),
        ('numbers that look like addresses', check_lookalike, {}),
        ('module names are required', check_names, {}),
        ('no game in the core', check_core, {}),
    ]

    def one(test):
        name, fn, *rest = test
        start = time.monotonic()
        try:
            text = fn(*rest[:-1], **rest[-1])
            return name, True, f'{text}, {time.monotonic() - start:.0f} s'
        except (Failed, subprocess.TimeoutExpired) as e:
            return name, False, str(e)

    def report(results):
        failed = 0
        for name, ok, text in results:
            failed += not ok
            print(('ok    ' if ok else 'FAIL  ') + name + ('  (' + text + ')' if ok else '\n      ' + text.replace('\n', '\n      ')))
        print(f'{len(results) - failed} of {len(results)} passed' + (', WITHOUT the x86-64 reference' if args.no_reference else ''))
        return failed

    failed = report(parallel([(one, t) for t in tests]))
    if not args.no_reference:
        print('x86-64 reference:', x86_rules.reference_machine())
    failed += report([one(t) for t in rules.tests()])   # one at a time: threads that race need cores of their own
    if args.device:
        setup_phone()
        failed += report([one(t) for t in [
            ('phone, alpha', check_phone, 'alpha', 'o1', {}),
            ('phone, alpha -O2', check_phone, 'alpha', 'o2', '-O2', {}),
            ('phone, beta', check_phone, 'beta', 'o1', '--resume-entries', {}),
            ('phone, beta -O2', check_phone, 'beta', 'o2', '--resume-entries', '-O2', {}),
            ('phone, beta, compiler ordering only', check_phone, 'beta', 'mono', '--resume-entries', '--tso=mono', dict(unordered=True)),
            ('phone, beta, strictest ordering', check_phone, 'beta', 'strict', '--resume-entries', '--tso=paranoid', {}),
            *rules.tests('phone, '),
        ]])
    if args.bench:
        bench('this computer', recompile, local_run)
        if args.device:
            bench('the phone', phone_library, phone_run)
    for program in REFERENCE if args.verbose else ():
        print(program, *(f'  {k} {v}' for k, v in REFERENCE[program].items()), sep='\n')
    return 1 if failed else 0


try:
    sys.exit(main())
except Failed as e:
    sys.exit(f'setup failed: {e}')
