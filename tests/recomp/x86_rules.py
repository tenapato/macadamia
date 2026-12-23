# SPDX-License-Identifier: GPL-3.0-or-later
"""Checks of the rules of x86 that ARM64 does not share: the order of memory accesses between threads (programs/litmus.c), floating point
(programs/floats.c) and locked operations on numbers that cross 16 bytes (programs/split.c). run.py builds the programs and runs Rules.tests();
compiler/docs/COMPILER.md, "What x86 promises and a build keeps", has the results and what they mean for a game.
"""
import platform
import re
from pathlib import Path

PROGRAMS = ('litmus', 'floats', 'split')
HERE = Path(__file__).resolve().parent

# The builds, and which races (by the start of their name) must never show what x86 forbids. The others are counted and reported.
STRICT = {
    'default': (['--resume-entries'], ('order_', 'whole_')),                                   # what the app uses
    'default -O2': (['--resume-entries', '-O2'], ('order_', 'whole_')),
    'vector-order=all': (['--resume-entries', '--vector-order=all'], ('order_', 'whole_', 'call_')),
    'no-float-runs': (['--resume-entries', '--no-float-runs'], ('order_', 'whole_', 'loose_float_run')),
    'paranoid': (['--resume-entries', '--tso=paranoid'], ('order_', 'call_', 'loose_')),       # (two halves of a vector: not whole)
}
RACES = ('order_', 'whole_', 'call_', 'loose_')
# Builds without ordering must FAIL each race, or it proves nothing. Not asked of these, for a reason:
#   - what orders them is the instruction itself (a locked operation, mfence), which every build has: order_buffer_*, order_message_locked, and
#     order_message_failed (it does go wrong on the Thor, not on a Mac). witness_store_buffer shows that the same race without such an instruction goes wrong
#   - ARM allows it, but no core here does it: order_load_buffer
#   - one access is one instruction in these builds: order_torn_*, whole_torn_16 (paranoid shows that the test sees a torn vector)
WEAK = (['--resume-entries', '--tso=mono'], ['--resume-entries', '--tso=off'])
WEAK_MUST_FAIL = re.compile(r'(?!order_(buffer_|load_buffer|message_locked|message_failed|torn_)|whole_)')
# The default without its vector barriers: these two races are what the barriers are for. (On the phone only: an Apple CPU hardly ever shows it.)
NO_BARRIERS = (['--resume-entries', '--vector-order=off'],)
NO_BARRIERS_MUST_FAIL = re.compile(r'order_(vector|half)_flag')
WEAK_ROUNDS = 12
# Four or more cores each (a race has up to four threads, which wait for each other in loops). For the AYN Thor: 0-2 Cortex-A510, 3-4 A715, 5-6 A710, 7 X3.
CORES = ('f8', '78', '87', '1f')


def reference_machine():
    if platform.system() == 'Darwin':
        return 'Rosetta (not an x86-64 CPU)'
    names = re.findall(r'model name\s*:\s*(.*)', Path('/proc/cpuinfo').read_text())
    return f'{names[0] if names else "unknown"}, {platform.machine()}, native'


def known_floats():
    lines = [x.split() for x in (HERE / 'floats_known.txt').read_text().splitlines() if x and x[0] != '#']
    return {name: (x86, arm) for name, x86, arm in lines}


def number(got, name, failed):
    if name not in got:
        raise failed(f'{name}: nothing was reported')
    return int(got[name], 16)


class Rules:
    def __init__(self, r, reference=True):
        """r: run.py, for its tools."""
        self.r, self.want, self.hardware = r, {}, r.MAC   # (qemu on an x86-64 computer runs ARM64 code in x86's order: it cannot show a race)
        for program in PROGRAMS if reference else ():
            got, done = r.values(r.run([r.W / 'host-x86_64', r.W / program / 'image.bin'], ok=False, timeout=120))
            if not done and program == 'split':   # (Linux can be set to stop a program that does this)
                continue
            if not done:
                raise r.Failed(f'{program}: the reference run did not finish')
            self.want[program] = got

    # ---------------------------------------------------------------- the races
    def finished(self, program, process):
        got, done = self.r.values(process)
        if not done:
            raise self.r.Failed(f'{program} stopped with status {process.returncode}: {(process.stderr or process.stdout).strip()[-400:]}')
        return got

    def x86_races(self):
        """The CPU that defines the rules must keep them: else the test is wrong."""
        got = self.want['litmus']
        bad = [f'{k}: {int(v, 16)}' for k, v in got.items() if k.startswith(RACES) and int(v, 16)]
        if bad:
            raise self.r.Failed('x86-64 itself shows what this test calls forbidden: ' + ', '.join(bad))
        return f"{sum(k.startswith(RACES) for k in got)} races held, {number(got, 'witness_store_buffer', self.r.Failed)} allowed reorderings seen"

    def strict(self, library, run, name, runs):
        options, kept = STRICT[name]
        lib, total = library('litmus', name.replace(' ', '').replace('=', '-'), *options), {}
        for cores in runs:
            got = self.finished('litmus', run('litmus', lib, cores))
            wrong = [f'{k}: expected {v}, got {got.get(k)}' for k, v in self.want.get('litmus', {}).items() if k.startswith('locked_') and got.get(k) != v]
            wrong += [f'{k}: {int(v, 16)} times what x86 forbids (cores {cores or "any"})' for k, v in got.items()
                      if k.startswith(kept) and int(v, 16) and (self.hardware or not k.startswith('whole_'))]
            if wrong:
                raise self.r.Failed('\n'.join(wrong))
            for k, v in got.items():
                if k.startswith(RACES + ('witness_',)):
                    total[k] = total.get(k, 0) + int(v, 16)
        lost = [f'{k} {v}' for k, v in total.items() if v and not k.startswith('witness_')]
        text = f'{sum(k.startswith(kept) for k in total)} races held in {len(runs)} runs'
        return text + (', not kept by this build: ' + ', '.join(lost) if lost else '')

    def weak(self, library, run, cores, name, builds, must_fail):
        """Without ordering these races must go wrong at least once: the proof that the test above can fail."""
        libs, seen, runs = [library('litmus', f'{name}{n}', *o) for n, o in enumerate(builds)], {}, 0
        for n in range(WEAK_ROUNDS):
            runs += 1
            for k, v in self.finished('litmus', run('litmus', libs[n % len(libs)], cores[n // len(libs) % len(cores)])).items():
                if k.startswith(RACES + ('witness_',)):
                    seen[k] = seen.get(k, 0) + int(v, 16)
            missing = [k for k, v in seen.items() if not v and must_fail.match(k)]
            if not missing and runs >= len(libs):
                return f'{sum(v > 0 and bool(must_fail.match(k)) for k, v in seen.items())} races went wrong in {runs} runs, as they must'
        raise self.r.Failed(f'never seen to fail in {runs} runs, so the test proves nothing about: ' + ', '.join(missing))

    # ---------------------------------------------------------------- numbers
    def floats(self, library, run, *options):
        got, known, wrong, differs = self.finished('floats', run('floats', library('floats', 'o1' + ''.join(options), '--resume-entries', *options), '')), known_floats(), [], 0
        want = self.want.get('floats') or {k: known.get(k, (v,))[0] for k, v in got.items()}
        for k, v in want.items():
            x86, arm = known.get(k, (None, None))
            differs += v == x86
            expected = arm if v == x86 else v
            if got.get(k) != expected:
                wrong.append(f'{k}: x86-64 gives {v}, expected {expected}, got {got.get(k)}')
        if wrong:
            raise self.r.Failed('\n'.join(wrong))
        return f'{len(want)} values checked, {differs} with a known difference'

    def split(self, library, run):
        """Known: recompiled code stops there. A build that can do it must give x86's values."""
        r = run('split', library('split', 'o1', '--resume-entries'), '')
        got, done = self.r.values(r)
        if done:
            if got != self.want.get('split', got):
                raise self.r.Failed(f"x86-64 gives {self.want['split']}, got {got}")
            if self.hardware:
                raise self.r.Failed('this works now: take the known fault out of x86_rules.py and COMPILER.md')
            return 'done in one piece by qemu'
        if r.returncode not in (-7, -10, 135, 138):   # SIGBUS here, on a Mac, from a shell
            raise self.r.Failed(f'expected SIGBUS, got status {r.returncode}: {(r.stderr or r.stdout).strip()[-300:]}')
        return 'known fault: SIGBUS, the program stops'

    # ---------------------------------------------------------------- what run.py runs
    def tests(self, where=''):
        r = self.r
        if where:
            self.hardware = True
            library, cores = r.phone_library, CORES
            run = r.phone_run
        else:
            library, cores = r.recompile, ('',)

            def run(program, lib, _):
                return r.local_run(program, lib)
        tests = [] if where or not self.want else [('order: the x86-64 reference', self.x86_races, {})]
        tests += [(f'{where}order: {name}', self.strict, library, run, name, cores, {}) for name in STRICT]
        if self.hardware:
            tests.append((f'{where}order: builds without it fail', self.weak, library, run, cores, 'weak', WEAK, WEAK_MUST_FAIL, {}))
        if where:
            tests.append((f'{where}order: no vector barriers fails', self.weak, library, run, cores, 'nobarriers', NO_BARRIERS, NO_BARRIERS_MUST_FAIL, {}))
        tests += [(f'{where}floats', self.floats, library, run, {}), (f'{where}floats: -O2', self.floats, library, run, '-O2', {}), (f'{where}locked across 16 bytes', self.split, library, run, {})]
        return tests
