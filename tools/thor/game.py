# SPDX-License-Identifier: GPL-3.0-or-later
"""One start of the game, driven by touch and recorded (used by tools/thor-test.py)."""
import os, re, shlex, threading, time
from contextlib import contextmanager

from .device import APP, NoDevice

BASE = "doIndexBufferCulling=0 doSunShadowIndexBufferCulling=0 skipSplash=1"     # as tools/bench-game.sh
WORLD = "st_gameflow() starting game"       # the game's own line when a world starts
# The on-screen buttons on the Thor's 1920x1080 screen, at the places they have when nobody moved them.
LEFT, RIGHT, CROSS, DOWN, OPTIONS = (250, 754), (1344, 841), (1678, 720), (576, 972), (1112, 141)


class Stopped(Exception):
    """The game ended, or started again, by itself."""


class Stuck(Exception):
    """It runs, but does not get where the route expects it."""


class Game:
    def __init__(self, device, folder, extra=()):
        self.d, self.folder, self.sections, self.layer = device, folder, [], None
        self.env = {"SOTC_CVARS": BASE, "SOTC_FPS": "1", "SOTC_OVERLAY": "0", "BB_FRAME_DUMP_TRIGGER": f"{device.files}/user/thor-test-shot"}
        for line in extra:
            name, value = line.split("=", 1)
            if name.endswith("+"):
                self.env[name[:-1]] = f"{self.env.get(name[:-1], '')} {value}".strip()
            else:
                self.env[name] = value
        os.makedirs(folder, exist_ok=True)

    # ---- the start, the end ---------------------------------------------------------------------------

    def start(self, nointro, note_pid=lambda pid: None):
        d = self.d
        env = dict(self.env)
        if nointro:
            env["SOTC_CVARS"] += " nointro"
        d.write("env.txt", "".join(f"{k}={v}\n" for k, v in env.items()))
        d.sh(f"am force-stop {APP}; rm -f {d.files}/user/last_run.log {d.files}/user/thor-test-shot; logcat -c")
        self.begin, self.pid = time.time(), None
        d.sh(f"am start -n {APP}/.HomeActivity --ez play true", check=True)
        while not self.pid:
            if time.time() - self.begin > 20:
                raise Stopped("the game's process did not start")
            time.sleep(0.5)
            self.pid = d.game() or None
        note_pid(self.pid)

    def alive(self):
        now = self.d.game()
        if now != self.pid:
            raise Stopped(f"the game started again by itself (process {self.pid}, now {now})" if now else "the game stopped by itself")

    def log(self, text):
        """How many lines of the game's log have this text."""
        out = self.d.sh(f"grep -acF {shlex.quote(text)} {self.d.files}/user/last_run.log")
        return int(out) if out.isdigit() else 0

    def until(self, text, limit, count=1):
        """Waits for the count-th line with this text. Returns the seconds since the start."""
        while self.log(text) < count:
            self.alive()
            if time.time() - self.begin > limit:
                raise Stuck(f"no \"{text}\" in the game's log after {limit:.0f} s")
            time.sleep(0.5)
        return round(time.time() - self.begin, 1)

    def exit_reason(self):
        """What Android noted about the end of this process; "" while it runs."""
        out = self.d.sh(f"dumpsys activity exit-info {APP}", timeout=30)
        for part in out.split("ApplicationExitInfo #")[1:]:
            if re.search(rf"\bpid={self.pid}\b", part):
                reason, status = re.search(r"reason=(\d+ \([^)]*\))", part), re.search(r"status=(-?\d+)", part)
                return f"{reason[1] if reason else '?'}, status {status[1] if status else '?'}"
        return ""

    def finish(self):
        """Keeps what the game wrote and closes it. Returns why it had ended before that, or ""."""
        d, why = self.d, ""
        if d.game() != self.pid:
            why = self.exit_reason() or "no reason given by Android"
        for name, command in (("last_run.log", f"cat {d.files}/user/last_run.log"), ("m0-report.txt", f"cat {d.files}/m0-report.txt"), 
                              ("logcat.txt", f"logcat -d -v threadtime --pid={self.pid}; logcat -d -v threadtime -s DEBUG libc lowmemorykiller")):
            with open(f"{self.folder}/{name}", "wb") as f:
                f.write(d.adb("exec-out", command, binary=True, check=False))
        d.sh(f"am force-stop {APP}; rm -f {d.files}/env.txt")
        return why

    # ---- touch ----------------------------------------------------------------------------------------

    def tap(self, at, ms=160):
        self.d.sh(f"input swipe {at[0]} {at[1]} {at[0]} {at[1]} {ms}")

    def stick(self, at, right, up, seconds):
        """Holds a stick in a direction (-1 to 1 each)."""
        x, y = at[0] + round(right * 140), at[1] - round(up * 140)
        self.d.sh(f"input motionevent DOWN {at[0]} {at[1]}; input motionevent MOVE {x} {y}; sleep {seconds}; input motionevent UP {x} {y}", timeout=seconds + 30)

    # ---- pictures -------------------------------------------------------------------------------------

    def shot(self, name):
        """Saves the game's own picture, without the app's bar and buttons on it."""
        d, there = self.d, f"{self.d.files}/user/gpu/screenshots"
        d.sh(f"rm -f {there}/*.png; touch {d.files}/user/thor-test-shot")
        end, size = time.time() + 15, None
        while time.time() < end:
            found = d.sh(f"stat -c '%s %n' {there}/*.png 2>/dev/null | head -1").split(" ", 1)
            if len(found) == 2 and int(found[0]) and found[0] == size:      # it does not grow any more
                data = d.adb("exec-out", f"cat '{found[1]}'", binary=True)
                if data.endswith(b"IEND\xaeB`\x82"):
                    with open(f"{self.folder}/{name}.png", "wb") as f:
                        f.write(data)
                    return
            size = found[0]
            time.sleep(0.15)
        self.alive()
        raise Stuck("the game saved no picture")

    def read(self, name):
        with open(f"{self.folder}/{name}.png", "rb") as f:
            return f.read()

    def screen(self, name):
        """What is on the screen, with everything on it."""
        with open(f"{self.folder}/{name}.png", "wb") as f:
            f.write(self.d.adb("exec-out", "screencap -p", binary=True))

    # ---- measuring ------------------------------------------------------------------------------------

    def threads(self):
        """{(thread, name): (ms on a core, ms ready but waiting for a core)}"""
        out = self.d.sh(f"cat /proc/{self.pid}/task/*/stat 2>/dev/null; grep -H . /proc/{self.pid}/task/*/schedstat 2>/dev/null", timeout=30)
        times = {m[1]: (int(m[2]) / 1e6, int(m[3]) / 1e6) for m in re.finditer(r"/task/(\d+)/schedstat:(\d+) (\d+)", out)}
        return {(m[1], m[2]): times.get(m[1], (sum(map(int, m[3].split()[10:12])) * 10.0, 0.0)) for m in re.finditer(r"^(\d+) \((.*)\) \w ([\d -]+)$", out, re.M)}

    def probe(self):
        """New frame times since the last call, and the state of the device."""
        if not self.layer:
            names = [n for n in self.d.sh("dumpsys SurfaceFlinger --list").split("\n") if "GameActivity" in n and "SurfaceView" in n and "Background" not in n]
            self.layer = next((n for n in names if "BLAST" in n), names[0] if names else None)
        out = self.d.sh(f"pidof {APP}:game; echo ==; dumpsys SurfaceFlinger --latency '{self.layer}'; echo ==; cat /sys/class/kgsl/kgsl-3d0/gpu_busy_percentage /sys/class/kgsl/kgsl-3d0/gpuclk; echo ==; "
                        f"grep -E 'MemAvailable|SwapFree' /proc/meminfo; grep -E 'VmRSS|VmSwap' /proc/{self.pid}/status; cat /sys/class/kgsl/kgsl/proc/{self.pid}/kernel; echo ==; "
                        "cd /sys/class/thermal; grep -H . thermal_zone*/type thermal_zone*/temp 2>/dev/null; cat /sys/class/power_supply/battery/temp", timeout=30)
        part = [p.strip() for p in (out + "\n==\n==\n==\n==\n").split("==")]
        shown = [int(line.split()[1]) for line in part[1].split("\n") if re.fullmatch(r"\d+\s+\d+\s+\d+", line)]
        gpu, mem = re.findall(r"\d+", part[2]), dict(re.findall(r"(\w+):\s+(\d+)", part[3]))
        zones = dict(re.findall(r"^thermal_zone(\d+)/type:(\S+)$", part[4], re.M))
        hot = [(zones.get(z, ""), int(t) / 1000) for z, t in re.findall(r"^thermal_zone(\d+)/temp:(\d+)$", part[4], re.M) if 10000 < int(t) < 130000]
        battery = re.search(r"^(\d+)$", part[4], re.M)
        used = re.findall(r"^\d+$", part[3], re.M)
        return {"pid": part[0], "frames": [t for t in shown if 0 < t < 1 << 62], "gpu_busy": int(gpu[0]) if gpu else None, "gpu_mhz": int(gpu[1]) // 10**6 if len(gpu) > 1 else None,
                "cpu_c": max((t for n, t in hot if n.startswith("cpu")), default=None), "gpu_c": max((t for n, t in hot if n.startswith("gpu")), default=None),
                "battery_c": int(battery[1]) / 10 if battery else None, "free_mb": int(mem.get("MemAvailable", 0)) // 1024, "game_mb": int(mem.get("VmRSS", 0)) // 1024,
                "swap_mb": int(mem.get("VmSwap", 0)) // 1024, "gpu_mb": int(used[-1]) >> 20 if used else None}

    @contextmanager
    def section(self, name):
        """Measures what happens inside."""
        self.alive()
        old, stop, probes = self.probe(), threading.Event(), []
        cpu, begin = self.threads(), time.time()

        def watch():
            while not stop.wait(1.8):       # Android keeps the times of the last 128 frames
                try:
                    probes.append(self.probe())
                except NoDevice:
                    return
        t = threading.Thread(target=watch)
        t.start()
        try:
            yield
        finally:
            seconds = time.time() - begin
            stop.set()
            t.join()
        after = self.threads()
        probes.append(self.probe())
        last = max(old["frames"], default=0)
        frames = sorted({f for p in probes for f in p["frames"] if f >= last})
        work = {}
        for key, (ran, waited) in after.items():
            before = cpu.get(key, (0.0, 0.0))
            a, b = work.get(key[1], (0.0, 0.0))
            work[key[1]] = (a + ran - before[0], b + waited - before[1])
        self.sections.append({"name": name, "seconds": round(seconds, 1), "intervals_ms": [round((b - a) / 1e6, 2) for a, b in zip(frames, frames[1:])],
                              "threads": {n: [round(a), round(b)] for n, (a, b) in work.items() if a > 5}, "probes": [{k: v for k, v in p.items() if k != "frames"} for p in probes]})
        self.alive()
