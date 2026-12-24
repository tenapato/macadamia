# SPDX-License-Identifier: GPL-3.0-or-later
"""The connected device, and the owner's saves during a test (used by tools/thor-test.py).

A test never runs on the owner's own data. The app's folder "user" (saves, settings of the game, shader cache) is renamed to user.thor-test-owner, and
the app gets copies of it. Nothing is ever written into the owner's folder, and it comes back by a rename: at the end, after Ctrl-C, or on the next start
when the cable or the computer failed in between.

The rule for everything here: no folder with saves is deleted, on the device or on this computer, before a copy of it was read back from this computer and
is the same, file by file. Those copies stay (STATE, below): they are small. What cannot be read is an error, never "there is nothing". In doubt it stops,
changes nothing and says what is where.
"""
import fcntl, hashlib, json, os, re, shlex, subprocess, time

APP = "io.github.tenapato.macadamia"
FILES = f"/sdcard/Android/data/{APP}/files"
OWNER = "user.thor-test-owner"      # the owner's folder during a test
COPY = "user.thor-test-copy"        # + "-old", "-new": what the app gets, one for each side, so that each keeps its own shader cache
MARK = "this-is-a-copy-for-a-test"  # a file in each copy, with its side in it: a folder "user" without it is not ours, and never deleted
LEASE = "user.owner"                # the owner's folder during a lease of the developers' other script
# On this computer, outside the checkout: a new checkout can still put everything back.
#   backups/   the owner's saves before each test, and the app while a test runs
#   rescued/   saves that somebody may have played on a copy, after a test broke off
#   by-tests/  what the tests themselves left in their copies
STATE = os.path.expanduser("~/.android/macadamia/thor-test")


class NoDevice(Exception):
    """The cable, or adb: says nothing about the game."""


class Failed(Exception):
    """The device is there, but it could not do something: storage full, a file that cannot be read, an app that cannot be installed."""


class Refused(Exception):
    """Going on could harm the owner's data. The message says what is where."""


class Device:
    ENDS_IN = 5.0       # s: a game that was closed has several GB to give back before its process is gone

    def __init__(self, files=FILES):
        self.files = files

    def raw(self, *args, timeout=60):
        """(exit code, output, errors) of adb."""
        try:
            r = subprocess.run(["adb", *args], stdin=subprocess.DEVNULL, capture_output=True, timeout=timeout)
        except subprocess.TimeoutExpired:
            raise NoDevice(f"adb {args[0]} did not answer in {timeout} s")
        return r.returncode, r.stdout, r.stderr

    def adb(self, *args, timeout=60, binary=False):
        code, out, errors = self.raw(*args, timeout=timeout)
        if code:
            text = (errors or out).decode(errors="replace").strip()[-400:]
            if args[0] == "get-state" or not self.connected():
                raise NoDevice(text or "no answer")
            raise Failed(f"adb {' '.join(args)[:160]}: {text or f'exit code {code}'}")
        return out if binary else out.decode(errors="replace").replace("\r", "").strip()

    def connected(self):
        try:
            code, out, _ = self.raw("get-state", timeout=10)
        except NoDevice:
            return False
        return code == 0 and out.strip() == b"device"

    def sh(self, command, timeout=60):
        """A command on the device that must succeed, all of it."""
        out = self.adb("shell", f"{{ {command}\n}} && echo && echo =done=", timeout=timeout)
        if not out.endswith("=done="):
            raise NoDevice("the answer of the device is not complete")
        return out[:-6].strip()

    def ask(self, command, timeout=60):
        """A command that may well fail: (its exit code, its output). Only no answer is an error."""
        out = self.sh(f"( {command}\n); code=$?; echo; echo =$code", timeout)
        out, _, code = out.rpartition("=")
        return int(code), out.strip()

    def names(self, folder=""):
        """What is in a folder of the app. A folder that cannot be listed is an error."""
        return set(self.sh(f"cd {shlex.quote(f'{self.files}/{folder}')} && ls -A").split("\n")) - {""}

    def write(self, name, text):
        self.sh(f"printf %s {shlex.quote(text)} > {self.files}/{name}")

    def wait(self, seconds):
        """Waits for a device that went away; False when it did not come back."""
        end = time.time() + seconds
        while time.time() < end:
            if self.connected():
                return True
            time.sleep(2)
        return False

    def app(self):
        """(path of the installed app on the device, its SHA-256)"""
        code, out = self.ask(f"pm path {APP}")
        paths = [line[8:] for line in out.split("\n") if line.startswith("package:")]
        if code or not paths:
            # Right after a start of the device this says nothing yet: "android" is always there.
            if self.ask("pm path android")[0]:
                raise Failed("Android is not ready yet: wait a minute")
            raise Refused(f"the app {APP} is not installed on the device")
        if len(paths) > 1:
            raise Refused("the installed app has several parts (split APKs): this test cannot put it back")
        digest = self.sh(f"sha256sum {shlex.quote(paths[0])}", timeout=120)[:64]
        if not re.fullmatch(r"[0-9a-f]{64}", digest):
            raise Failed("could not read the installed app")
        return paths[0], digest

    def version(self):
        """(version code, version name) of the installed app"""
        out = self.sh(f"dumpsys package {APP}")
        code, name = re.search(r"versionCode=(\d+)", out), re.search(r"versionName=(\S+)", out)
        if not code or not name:
            raise Refused(f"the app {APP} is not installed on the device")
        return int(code[1]), name[1]

    def install(self, apk):
        want = file_hash(apk)
        if want != self.app()[1]:
            self.adb("install", "-r", apk, timeout=300)     # never uninstalls: that would delete the game and the saves
            if want != self.app()[1]:
                raise Failed("another app is installed than the one that this test just installed")

    def game(self):
        """The process of the running game, or "" """
        code, out = self.ask(f"pidof {APP}:game")
        if code not in (0, 1) or bool(code) == bool(out):
            raise Failed(f"cannot see whether the game runs: {out or code}")
        return out

    def ends(self, but=()):
        """Waits a moment for the running game to end. The process that is still there after it (or one of "but", at once), or "" """
        end = time.time() + self.ENDS_IN
        while (pid := self.game()) and pid not in but and time.time() < end:
            time.sleep(0.2)
        return pid

    def stop_game(self):
        """Closes the game, and comes back when it is really gone."""
        self.sh(f"am force-stop {APP}")
        if self.ends():
            raise Failed("the game does not close")


def file_hash(path):
    with open(path, "rb") as f:
        return hashlib.sha256(f.read()).hexdigest()


def tree(folder):
    """{path in it: SHA-256}. A folder that is missing or cannot be read is an error."""
    def stop(error):
        raise error
    return {os.path.relpath(p, folder): file_hash(p) for d, _, names in os.walk(folder, onerror=stop) for p in (os.path.join(d, n) for n in names)}


def digest(saves):
    return hashlib.sha256(json.dumps(sorted(saves.items())).encode()).hexdigest()[:16]


class Saves:
    """The owner's folder and app: out of the way, and back."""

    def __init__(self, device, state=STATE, say=print, in_lease=False):
        self.device, self.state, self.say, self.in_lease = device, state, say, in_lease
        self.pending = f"{state}/pending.json"
        self.pid = None         # the game that this process started; "?" while it starts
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

    # ---- reading --------------------------------------------------------------------------------------

    def hashes(self, folder):
        """The checksums of the files in "savedata" of a folder on the device; None when there is no savedata. Every file, or an error."""
        out = self.device.sh(f"cd {shlex.quote(f'{self.device.files}/{folder}')} && all=$(ls -A) && {{ echo \"$all\" | grep -qx savedata; case $? in "
                             f"0) list=$(find savedata -type f) && find savedata -type f -exec sha256sum {{}} + && echo \"files $(echo \"$list\" | grep -c .)\";; "
                             "1) echo none;; *) false;; esac; }", timeout=120)       # 1: it is not there. More: grep itself broke
        *lines, last = out.split("\n")
        if last == "none" and not lines:
            return None
        saves = {}
        for line in lines:
            if not (m := re.fullmatch(r"([0-9a-f]{64})  savedata/(.+)", line)):
                raise Failed(f"could not read the saves in {folder}: {line[:200]}")
            saves[m[2]] = m[1]
        if last != f"files {len(saves)}":
            raise Failed(f"could not read all the saves in {folder}")
        return saves

    def side(self):
        """Which copy the app has as "user" now; "" when that folder is not a copy, None when there is none."""
        if "user" not in self.device.names():
            return None
        return self.device.sh(f"cat {self.device.files}/user/{MARK}") if MARK in self.device.names("user") else ""

    # ---- keeping on this computer ---------------------------------------------------------------------

    def keep(self, folder, saves, kind):
        """A copy of a folder's savedata in STATE/kind, read back and compared. It is never deleted. Returns where it is."""
        parent, name = f"{self.state}/{kind}", digest(saves)
        os.makedirs(parent, mode=0o700, exist_ok=True)
        for there in sorted(os.listdir(parent)):
            if there.endswith(name) and os.path.isdir(f"{parent}/{there}/savedata") and tree(f"{parent}/{there}/savedata") == saves:
                return f"{parent}/{there}/savedata"
        to = f"{parent}/{time.strftime('%Y%m%d-%H%M%S')}-{time.time_ns() % 10**9:09}-{name}"
        os.mkdir(f"{to}.unfinished", mode=0o700)
        self.device.adb("pull", f"{self.device.files}/{folder}/savedata", f"{to}.unfinished", timeout=300)
        copied = f"{to}.unfinished/savedata"
        if not os.path.isdir(copied) or tree(copied) != saves:
            raise Refused(f"the copy of {self.device.files}/{folder}/savedata on this computer is not the same. Nothing was deleted")
        for name in saves:
            with open(f"{copied}/{name}", "rb") as f:
                os.fsync(f.fileno())
        os.rename(f"{to}.unfinished", to)
        return f"{to}/savedata"

    def secure(self, name, owners, rescued):
        """Before a folder of a test may go: every savedata in it that is not the same as the owner's is kept on this computer. What did not come from a
        run that this script watched to its end may be somebody's progress: it is added to rescued."""
        f = self.device.files
        found = self.device.sh(f"cd {f}/{name} && find . -type d -name savedata -prune", timeout=120).split("\n")
        for path in filter(None, found):
            folder = os.path.normpath(f"{name}/{os.path.dirname(path)}")
            saves = self.hashes(folder)
            if not saves or saves == owners:
                continue
            # A "-part" is an unfinished copy of the owner's saves: the game never saw it.
            ours = "-part" in folder or digest(saves) in (self.read() or {}).get("made", [])
            place = self.keep(folder, saves, "by-tests" if ours else "rescued")
            if not ours and place not in rescued:
                rescued.append(place)
                if pending := self.read():      # also told when this breaks off before the end
                    self.note(rescued=sorted({*pending["rescued"], place}))

    def discard(self, name, owners, rescued):
        """Deletes a folder of a test, once its saves are secure. adb may rename what the app made in there, but not delete it: about 70 KB for each test stay
        in one folder until the app is uninstalled."""
        self.secure(name, owners, rescued)
        rest, room = f"{COPY}-left", time.time_ns()
        self.device.sh(f"cd {self.device.files} && mkdir -p {rest} && [ ! -e {rest}/{room} ] && mv {name} {rest}/{room}", timeout=60)
        self.device.ask(f"cd {self.device.files} && rm -rf {rest}/{room}; rmdir {rest}", timeout=300)

    # ---- what a test noted ----------------------------------------------------------------------------

    def read(self):
        try:
            with open(self.pending) as f:
                return json.load(f)
        except FileNotFoundError:
            return None

    def note(self, new=None, **more):
        with open(self.pending + ".part", "w") as out:
            json.dump(new or {**self.read(), **more}, out, indent=1)
            out.flush()
            os.fsync(out.fileno())
        os.replace(self.pending + ".part", self.pending)

    def note_run(self):
        """A run was watched from its start to its end: what is in the copy now, the test did."""
        self.pid = None
        if saves := self.hashes("user"):
            self.note(made=sorted({*self.read()["made"], digest(saves)}))

    def nobody_plays(self):
        """Closes the game that this process started. Any other one is somebody's, or was left behind by a test and may have been played since."""
        if self.pid != "?" and self.device.ends(but=[self.pid]) not in ("", self.pid):
            raise Refused("a game is running that this test did not start. If somebody plays: save in the game first. Then close it "
                          f"(or: adb shell am force-stop {APP}) and start this again")
        self.device.stop_game()
        self.pid = None

    def lease_holds(self):
        """In a lease of the other script "user" is only a copy, and the owner's folder is LEASE. When that is gone the lease is over: "user" and the app are the
        owner's again."""
        if LEASE not in self.device.names():
            raise Refused(f"the lease is over: there is no folder \"{LEASE}\" any more. \"user\" and the app are not touched")

    # ---- out of the way -------------------------------------------------------------------------------

    def set_aside(self):
        """Backs up, checks the backup, and gives the app a copy. The owner's folder is complete under one of its two names at every moment."""
        d, f = self.device, self.device.files
        if d.ends():
            raise Refused("the game is running: close it first (is somebody playing?)")
        names = d.names()
        if self.in_lease:
            self.lease_holds()
        elif LEASE in names:
            raise Refused(f"{f} has a folder \"{LEASE}\": the developers' other script uses the device, or broke off. The owner's saves are in there, \"user\" is only a copy")
        if "user" not in names:
            raise Refused(f"{f} has no folder \"user\": start the app and the game once")
        if odd := [n for n in names if n == OWNER or n.startswith(COPY) and n != f"{COPY}-left"]:
            raise Refused(f"{f} still has {', '.join(sorted(odd))} of another test")
        if self.side() != "":
            raise Refused(f"{f}/user is a copy from a test, and the owner's folder is not beside it. Backups of the saves are in {self.state}/backups")
        self.nobody_plays()
        before = self.hashes("user")
        backup = self.keep("user", before, "backups") if before else None
        path, app = d.app()
        os.makedirs(f"{self.state}/backups", mode=0o700, exist_ok=True)
        apk = f"{self.state}/backups/app-{app[:16]}.apk"
        if not os.path.exists(apk) or file_hash(apk) != app:
            d.adb("pull", path, apk + ".part", timeout=300)
            if file_hash(apk + ".part") != app:
                raise Failed("the backup of the installed app is not the same as the app on the device")
            os.replace(apk + ".part", apk)
        self.note({"backup": backup, "saves": before, "version": d.version(), "app": app, "apk": apk, "installed": [], "made": [], "rescued": [], "in_lease": self.in_lease})
        self.copy("old")
        self.copy("new")
        self.nobody_plays()
        lease = f"[ {'' if self.in_lease else '! '}-e {LEASE} ]"       # in the same command as the renames
        d.sh(f"cd {f} && {lease} && [ -d user ] && [ ! -e {OWNER} ] && [ ! -e user/{MARK} ] && mv user {OWNER} && [ ! -e user ] && mv {COPY}-old user")
        if self.hashes(OWNER) != before:
            raise Refused("the saves changed while they were copied: somebody played. No test was started")
        return before or {}

    def copy(self, side):
        """A copy of the owner's folder for one side, without the shader cache: its first start is a cold one."""
        name = f"{COPY}-{side}"
        # adb may not write into folders that the app makes, so the folders are made here, open for the app's group.
        self.device.sh(f"cd {self.device.files} && [ ! -e {name} ] && [ ! -e {name}-part ] && mkdir -p {name}-part/gpu/screenshots && printf {side} > {name}-part/{MARK} && "
                       f"for i in user/* user/.[!.]*; do [ -e \"$i\" ] || continue; case $i in */gpu|*.log) ;; *) cp -r \"$i\" {name}-part/ || exit 1;; esac; done && "
                       f"chmod -R g+rwX {name}-part && mv {name}-part {name}", timeout=300)

    def use(self, side, cold=False):
        """Puts one side's copy in place, with the owner's saves as they are now. Returns the saves that somebody may have played on the copy meanwhile (after
        a lost connection): they are safe on this computer. Safe to repeat."""
        d, f, rescued = self.device, self.device.files, []
        if self.in_lease:
            self.lease_holds()
        elif LEASE in d.names():
            raise Refused(f"another script took the device: there is a folder \"{LEASE}\" now")
        self.nobody_plays()
        owners, now = self.hashes(OWNER), self.side()
        if now == "":
            raise Refused(f"{f}/user is not the test's copy any more. Nothing was started")
        if now != side:
            if now:
                d.sh(f"cd {f} && [ ! -e {COPY}-{now} ] && mv user {COPY}-{now}")
            d.sh(f"cd {f} && [ ! -e user ] && [ -e {COPY}-{side}/{MARK} ] && mv {COPY}-{side} user")
        if self.hashes("user") != owners:
            if "savedata" in d.names("user"):
                self.secure("user", owners, rescued)
                self.discard("user/savedata", owners, rescued)
            if owners is not None:
                part = f"user/savedata-part-{time.time_ns()}"       # the name "savedata" only for a complete one
                d.sh(f"cd {f} && cp -r {OWNER}/savedata {part} && chmod -R g+rwX {part} && [ ! -e user/savedata ] && mv {part} user/savedata", timeout=120)
        if cold and "gpu" in d.names("user"):
            self.discard("user/gpu", owners, rescued)
        d.sh(f"cd {f}/user && mkdir -p gpu/screenshots && chmod -R g+rwX gpu 2>/dev/null; [ -d gpu/screenshots ]")
        if self.hashes("user") != owners:
            raise Refused("the copy of the saves is not the same as the owner's: nothing was started")
        return rescued

    def install(self, apk):
        """Notes first which app this is: only an app from a test is replaced by the owner's afterwards, never one that the owner installed since."""
        if self.in_lease:
            self.lease_holds()
        self.note(installed=sorted({*self.read()["installed"], file_hash(apk)}))
        self.device.install(apk)

    # ---- back -----------------------------------------------------------------------------------------

    def put_back(self):
        """Everything as it was. Safe to repeat, and safe when it was stopped anywhere before. Returns what the owner must know: nothing after a normal test."""
        d, f, told = self.device, self.device.files, []
        pending, names = self.read(), d.names()
        rescued = pending["rescued"] if pending else []
        mine = [n for n in sorted(names) if n.startswith(f"{COPY}-") and n != f"{COPY}-left"]
        side = self.side()
        if not pending and OWNER not in names and not mine and not side:
            return []
        in_lease = bool(pending and pending.get("in_lease"))
        if in_lease and (LEASE not in names or OWNER in names and side == ""):
            return self.after_the_lease(pending, side, [n for n in [OWNER, *mine] if n in names])
        if LEASE in names and not in_lease:
            raise Refused(f"another script took the device during the test: {f} has a folder \"{LEASE}\". Nothing was changed, and the owner's saves are complete in \"{OWNER}\" "
                          "or \"user\". Let the other script finish first")
        self.nobody_plays()
        if "env.txt" in names:
            d.sh(f"rm -f {f}/env.txt")
        if OWNER in names:
            owners = self.hashes(OWNER)
            if side == "":
                here = self.hashes("user")
                if here and here != owners:
                    raise Refused(f"{f} has two folders with different saves, \"user\" and \"{OWNER}\", and no test made \"user\". Nothing was changed. "
                                  "The one to keep must be called \"user\": look at both, rename the other one, and start this again")
                other = f"user.thor-test-other-{time.time_ns()}"
                away, stays = (OWNER, "\"user\"") if here else ("user", f"\"{OWNER}\" is \"user\" again")
                told.append(f"there were two folders \"user\" and \"{OWNER}\"{' with the same saves' if here else ', and no saves in the first'}. Kept: {stays}. The other one is now {f}/{other}")
                d.sh(f"cd {f} && [ ! -e {other} ] && mv {away} {other}" + ("" if here else f" && [ ! -e user ] && mv {OWNER} user"))
            else:
                if side:
                    self.secure("user", owners, rescued)
                    was = f"{COPY}-was-{time.time_ns()}"
                    d.sh(f"cd {f} && [ ! -e {was} ] && mv user {was}")
                    mine.append(was)
                d.sh(f"cd {f} && [ ! -e user ] && mv {OWNER} user")
        elif side != "":
            raise Refused(f"the owner's folder is missing: {f} has no \"{OWNER}\", and " + ("\"user\" is only a copy from a test" if side else "no \"user\"") +
                          f". Nothing was changed. The backup from before the test: {(pending or {}).get('backup') or self.state + '/backups'}")
        now = self.hashes("user")
        if OWNER in names and now != owners:
            raise Refused(f"the owner's saves in {f}/user changed while they were put back. The backup from before: {(pending or {}).get('backup') or self.state + '/backups'}")
        if pending and now != pending["saves"]:
            told.append(f"the saves in {f}/user are not the ones from before the test. That is right if somebody played since. The ones from before: {pending['backup']}")
        for name in mine:
            self.discard(name, now, rescued)
        told += [f"a test broke off, and the saves in its copy changed: by the test itself, or because somebody played on it since. They are safe here: {r}. In the app are the saves from before the test"
                 for r in rescued]
        if pending:
            told += self.put_app_back(pending, in_lease, OWNER in names)
            back = d.app()[1] == pending["app"]
            os.remove(self.pending)         # after the last command for the device: what was told until here is not lost
            if back and os.path.exists(pending["apk"]):
                os.remove(pending["apk"])       # 30 MB, and exactly this app is on the device
        else:
            told.append("the test that broke off was started on another computer: if the app should be another version, install it again")
        return told

    def after_the_lease(self, pending, side, left):
        """The other script gave the device back in the middle of a test, or to another test: "user", the app and a running game belong to somebody else now. Only
        what this test left beside them goes away. That is all copies: the owner's folder was never in this test's hands."""
        f = self.device.files
        if side != "":
            raise Refused(f"the lease is over, but {f} has " + ("only a copy from the test as \"user\"" if side else "no \"user\"") + f" and no \"{LEASE}\". Nothing was changed. "
                          f"The other script has backups of the owner's saves, and the ones of its copy are here: {pending['backup'] or 'there were none'}")
        before, rescued = pending["saves"], pending["rescued"]
        if before and tree(pending["backup"]) != before:
            raise Refused(f"the backup {pending['backup']} is damaged. Nothing was changed")
        for name in left:
            self.discard(name, before, rescued)
        os.remove(self.pending)
        return [f"the lease is over since the middle of the test. \"user\" and the installed app were not touched. The app from before the test, if it is missed: {pending['apk']}",
                *(f"the saves in the test's copy changed, by the test itself or because somebody played on it. They are safe here: {r}" for r in rescued)]

    def put_app_back(self, pending, in_lease=False, same_lease=True):
        d, apk = self.device, pending["apk"]
        installed = d.app()[1]
        if in_lease and installed != pending["app"]:
            if not same_lease:      # "user" was put back in an earlier try: the lease of now can be another one
                return ["the app was not put back: the other script does that at the end of its lease"]
            self.lease_holds()
        if installed != pending["app"] and installed not in pending["installed"]:
            return [f"the app on the device is not the one from before the test ({pending['version'][1]}) and not from the test: somebody installed it since, and it stays"]
        if not os.path.exists(apk) or file_hash(apk) != pending["app"]:
            if installed == pending["app"]:
                return []
            raise Refused(f"the saves are back, but the app is not: its backup {apk} is missing or damaged. Install version {pending['version'][1]} again")
        d.install(apk)
        if d.app()[1] != pending["app"]:
            raise Failed(f"the saves are back, but the app is not. It is here: {apk}")
        return []
