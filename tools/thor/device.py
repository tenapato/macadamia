# SPDX-License-Identifier: GPL-3.0-or-later
"""The connected device, and the owner's saves during a test (used by tools/thor-test.py).

A test never runs on the owner's own data. The app's folder "user" (saves, settings of the game, shader cache) is renamed to user.thor-test-owner, and
the app gets copies of it. Nothing is ever written into the owner's folder, and it comes back by a rename: at the end, after Ctrl-C, or on the next start
when the cable or the computer failed in between. Its checksums and a copy on the computer show that nothing changed. A folder that this script did not
make is never deleted.
"""
import fcntl, hashlib, json, os, re, shlex, shutil, subprocess, time

APP = "io.github.tenapato.macadamia"
FILES = f"/sdcard/Android/data/{APP}/files"
OWNER = "user.thor-test-owner"      # the owner's folder during a test
COPY = "user.thor-test-copy"        # + "-old", "-new": what the app gets, one for each side, so that each keeps its own shader cache
MARK = "this-is-a-copy-for-a-test"  # a file in each copy: a folder "user" without it is never thrown away
STATE = os.path.expanduser("~/.android/macadamia/thor-test")    # outside the checkout: a new checkout can still put everything back


class NoDevice(Exception):
    """The cable, or adb: says nothing about the game."""


class Refused(Exception):
    """Going on could harm the owner's data. The message says what to do."""


class Device:
    def __init__(self, files=FILES):
        self.files = files

    def adb(self, *args, timeout=60, binary=False, check=True):
        try:
            r = subprocess.run(["adb", *args], stdin=subprocess.DEVNULL, capture_output=True, timeout=timeout)
        except subprocess.TimeoutExpired:
            raise NoDevice(f"adb {args[0]} did not answer in {timeout} s")
        if r.returncode and re.search(rb"no devices|device .*not found|offline|unauthorized|closed|more than one", r.stderr):
            raise NoDevice(r.stderr.decode(errors="replace").strip())
        if r.returncode and check:
            raise NoDevice(f"adb {' '.join(args)[:120]}: {(r.stderr or r.stdout).decode(errors='replace').strip()[:400]}")
        return r.stdout if binary else r.stdout.decode(errors="replace").replace("\r", "").strip()

    def sh(self, command, **more):
        """A command on the device. One that fails there is no error here unless check=True: many only ask."""
        return self.adb("shell", command, **{"check": False, **more})

    def write(self, name, text):
        self.sh(f"printf %s {shlex.quote(text)} > {self.files}/{name}", check=True)

    def wait(self, seconds):
        """Waits for a device that went away; False when it did not come back."""
        end = time.time() + seconds
        while time.time() < end:
            try:
                if self.adb("get-state", timeout=10) == "device":
                    return True
            except NoDevice:
                pass
            time.sleep(2)
        return False

    def version(self):
        out = self.sh(f"dumpsys package {APP} | grep -E 'versionCode|versionName'")
        code, name = re.search(r"versionCode=(\d+)", out), re.search(r"versionName=(\S+)", out)
        return (int(code[1]), name[1]) if code and name else None

    def apk(self):
        """(path of the installed app on the device, its SHA-256)"""
        path = self.sh(f"pm path {APP}").replace("package:", "").split("\n")[0]
        return path, self.sh(f"sha256sum {path}", timeout=120).split(" ")[0] if path else ""

    def install(self, apk):
        if file_hash(apk) != self.apk()[1]:
            self.adb("install", "-r", apk, timeout=300)     # never uninstalls: that would delete the game and the saves

    def game(self):
        return self.sh(f"pidof {APP}:game")


def file_hash(path):
    with open(path, "rb") as f:
        return hashlib.sha256(f.read()).hexdigest()


def tree(folder):
    """{path in it: SHA-256}"""
    return {os.path.relpath(p, folder): file_hash(p) for d, _, names in os.walk(folder) for p in (os.path.join(d, n) for n in names)}


class Saves:
    """The owner's folder and app: out of the way, and back."""

    def __init__(self, device, state=STATE, say=print):
        self.device, self.state, self.say = device, state, say
        self.pending = f"{state}/pending.json"
        os.makedirs(state, mode=0o700, exist_ok=True)
        self.lock = open(f"{state}/lock", "w")
        try:
            fcntl.flock(self.lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except OSError:
            self.lock.close()
            raise Refused("another thor-test.py is running")

    def close(self):
        fcntl.flock(self.lock, fcntl.LOCK_UN)
        self.lock.close()

    def there(self, name):
        return self.device.sh(f"[ -e {self.device.files}/{name} ] && echo yes; echo", check=True) == "yes"

    def hashes(self, folder):
        """The checksums of the saves in a folder on the device."""
        out = self.device.sh(f"cd {self.device.files}/{folder} && [ ! -d savedata ] || find savedata -type f -exec sha256sum {{}} +; echo done", timeout=120, check=True)
        if not out.endswith("done"):
            raise NoDevice(f"could not read {folder}")
        return {line[66:]: line[:64] for line in out.split("\n")[:-1]}

    def read(self):
        try:
            with open(self.pending) as f:
                return json.load(f)
        except FileNotFoundError:
            return None

    def note(self, **more):
        with open(self.pending + ".part", "w") as out:
            json.dump({**self.read(), **more}, out, indent=1)
        os.replace(self.pending + ".part", self.pending)

    def note_pid(self, pid):
        self.note(pid=pid)

    def install(self, apk):
        """Notes first which app this is: only an app from a test is replaced by the owner's afterwards, never one that the owner installed since."""
        self.note(installed=sorted({*self.read()["installed"], file_hash(apk)}))
        self.device.install(apk)

    def set_aside(self):
        """Backs up, checks the backup, and gives the app a copy. The owner's folder is complete under one of its two names at every moment."""
        d, f = self.device, self.device.files
        if d.game():
            raise Refused("the game is running: close it first (is somebody playing?)")
        if not self.there("user") or self.there(OWNER):
            raise Refused(f"{f} has no folder \"user\", or still a \"{OWNER}\"")
        if self.there(f"user/{MARK}"):
            raise Refused(f"{f}/user is a copy from a test, but the owner's folder is not beside it")
        backup = f"{self.state}/backups/{time.strftime('%Y%m%d-%H%M%S')}-{time.time_ns() % 10**9:09}"
        os.makedirs(backup, mode=0o700)
        before = self.hashes("user")
        if before:
            d.adb("pull", f"{f}/user/savedata", backup, timeout=300)
        if {f"savedata/{k}": v for k, v in tree(f"{backup}/savedata").items()} != before:
            raise Refused("the backup of the saves on the computer is not the same as the saves on the device")
        path, _ = d.apk()
        d.adb("pull", path, f"{backup}/app.apk", timeout=300)
        with open(self.pending + ".part", "w") as out:
            json.dump({"backup": backup, "saves": before, "version": d.version(), "installed": [], "pid": None}, out, indent=1)
        os.replace(self.pending + ".part", self.pending)
        self.copy("old", "user")
        self.copy("new", "user")
        d.sh(f"am force-stop {APP}; cd {f} && mv user {OWNER} && mv {COPY}-old user", check=True)
        self.using = "old"
        return before

    def away(self, names):
        """Moves folders of a test out of the way and deletes them. What the app itself made in there, about 70 KB each time, only the app may delete:
        that stays in one folder, until the app is uninstalled."""
        rest = f"{COPY}-left"
        self.device.sh(f"cd {self.device.files} && mkdir -p {rest} && n={time.time_ns()} && for i in {names}; do [ ! -e $i ] || [ $i = {rest} ] || {{ n=$((n+1)); mv $i {rest}/$n; }} || exit 1; done; "
                       f"rm -rf {rest} 2>/dev/null; true", check=True, timeout=300)

    def copy(self, side, source):
        """A copy of the saves for one side, without the shader cache: its first start is a cold one."""
        name = f"{COPY}-{side}"
        self.away(name)
        # adb may not write into folders that the app makes, so the folders are made here, open for the app's group.
        self.device.sh(f"cd {self.device.files} && mkdir -p {name}/gpu/screenshots && echo {side} > {name}/{MARK} && "
                       f"for i in {source}/*; do case $i in */gpu|*.log|*/{MARK}) ;; *) cp -r \"$i\" {name}/ || exit 1;; esac; done && chmod -R g+rwX {name}", check=True, timeout=300)

    def use(self, side):
        """Puts the other side's copy in place, with its saves as they were at the start."""
        d, f = self.device, self.device.files
        d.sh(f"am force-stop {APP}", check=True)
        if self.using != side:
            d.sh(f"cd {f} && [ -e user/{MARK} ] && [ -e {COPY}-{side} ] && mv user {COPY}-{self.using} && mv {COPY}-{side} user", check=True)
            self.using = side
        d.sh(f"cd {f} && [ -e user/{MARK} ] && if [ -e user/savedata ]; then mv user/savedata user/used-{time.time_ns()}; fi && {{ rm -rf user/used-* 2>/dev/null; true; }} && if [ -d {OWNER}/savedata ]; then cp -r {OWNER}/savedata user/ && chmod -R g+rwX user/savedata; fi", check=True, timeout=120)
        if self.hashes("user") != self.hashes(OWNER):
            raise Refused("the copy of the saves is not the same as the owner's: nothing was started")

    def put_back(self, finished=False):
        """Everything as it was. Safe to repeat, and safe when it was stopped anywhere before. Returns what the owner should know."""
        d, f, told = self.device, self.device.files, []
        pending = self.read()
        if pending and d.game() not in ("", pending["pid"]):
            raise Refused("a game is running that no test started. Close it, then start this again")
        if pending or self.there(OWNER):
            d.sh(f"am force-stop {APP}; rm -f {f}/env.txt", check=True)
        if self.there(OWNER):
            if self.there("user") and not self.there(f"user/{MARK}"):
                # Not a copy from here. Only a folder without saves is one that the app made just now; another one is never moved away.
                here, other = self.hashes("user"), f"{OWNER}-2-{time.time_ns()}"
                if here and here != self.hashes(OWNER):
                    raise Refused(f"{f} has two folders with different saves, \"user\" and \"{OWNER}\", and no test made \"user\". Nothing was changed. "
                                  f"The one to keep must be called \"user\": look at both, rename the other one, and start this again")
                if here:
                    told.append(f"there were two folders with the same saves. \"user\" stays as it is, the other one is now {other}")
                    d.sh(f"cd {f} && mv {OWNER} {other}", check=True)
                else:
                    d.sh(f"cd {f} && mv user {COPY}-empty-{time.time_ns()} && mv {OWNER} user", check=True)
            elif self.there("user"):
                self.away(f"{COPY}-last")
                d.sh(f"cd {f} && mv user {COPY}-last && mv {OWNER} user", check=True)
            else:
                d.sh(f"cd {f} && mv {OWNER} user", check=True)
        if pending:
            now = self.hashes("user")
            if now != pending["saves"]:
                told.append(f"the saves are not the ones from before the test. If nobody played since then, report this. The copy from before: {pending['backup']}/savedata")
            if not finished:
                told += self.rescue(pending)
            backup = f"{pending['backup']}/app.apk"
            if os.path.exists(backup) and d.apk()[1] in pending["installed"]:
                d.install(backup)
        self.away(f"{COPY}-*")
        if pending:
            os.remove(self.pending)
            if os.path.exists(backup):
                os.remove(backup)       # 30 MB, and the app is back on the device
            self.tidy()
        return told

    def rescue(self, pending):
        """When the computer was gone, the owner may have played on a copy without knowing: those saves are kept."""
        told = []
        for name in self.device.sh(f"cd {self.device.files} && ls -d {COPY}-last {COPY}-old {COPY}-new 2>/dev/null").split():
            saves = self.hashes(name)
            if saves and saves != pending["saves"]:
                to = f"{pending['backup']}/{name}"
                shutil.rmtree(to, ignore_errors=True)      # half of it, when the cable was pulled here
                os.makedirs(to)
                self.device.adb("pull", f"{self.device.files}/{name}/savedata", to, timeout=300)
                told.append(f"the game changed the copy of the saves (normal for a test). If somebody played on the device since the test broke off, that progress is in {to}")
        return told

    def tidy(self, keep=10):
        """Old backups go, the newest ones stay."""
        folder = f"{self.state}/backups"
        for name in sorted(os.listdir(folder))[:-keep]:
            shutil.rmtree(f"{folder}/{name}")
