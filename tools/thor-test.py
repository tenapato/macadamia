#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests a version of the app on the connected AYN Thor, against the version before it:
  tools/thor-test.py 0.11.0                            a release, against the app that is installed
  tools/thor-test.py my.apk 0.10.0                     any two: a version number, the path of an APK, or "installed"
  tools/thor-test.py installed --new SOTC_GUEST_SYNC=0 the same app twice, the second one with other settings (NAME=value, or NAME+=more to add)
  tools/thor-test.py --restore                         only puts the owner's saves and app back, after a test that broke off

It takes about 10 minutes. Nobody touches the device meanwhile. It drives the game itself, in alternating runs (old, new, new, old), measures the frame
rate, compares the pictures, and writes build/thor-test/<time>/report.html (with pictures: stays on this computer) and summary.md (without: may be shared).
Ends with 0 when nothing is missing and nothing stopped, with 1 when something needs a look, with 2 when the test could not be done.

The owner's saves are never used: the game gets copies. At the end, after Ctrl-C, or on the next start after a pulled cable, the owner's folder and app
are put back and compared with the backup. The app is never uninstalled. --keep leaves the new version installed. If somebody played after a test broke
off, those saves are kept too, and the test says where instead of starting again: ~/.android/macadamia/thor-test
"""
import argparse, concurrent.futures, hashlib, json, os, re, shutil, signal, sys, time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from thor import apk, picture, report, route      # noqa: E402
from thor.device import OWNER, Device, Failed, NoDevice, Refused, Saves, file_hash      # noqa: E402
from thor.game import Game, Stopped, Stuck      # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PLAN = [("old", "cold"), ("new", "cold"), ("new", "warm"), ("old", "warm"), ("old", "menu"), ("new", "menu")]     # cold first: a warm start needs its shaders


def say(text):
    print(f"{time.strftime('%H:%M:%S')} {text}", flush=True)


def first(pattern, text, default="-"):
    m = re.search(pattern, text, re.M)
    return m[1].strip() if m else default


def read(path):
    try:
        with open(path, errors="replace") as f:
            return f.read()
    except FileNotFoundError:
        return ""


def one_run(device, saves, side, kind, settings, folder):
    """One start of the game through its part of the route. Never raises for what the game does wrong: that is a result."""
    shutil.rmtree(folder, ignore_errors=True)       # of a first try, when the cable was pulled
    game = Game(device, folder, settings)
    run = {"side": side, "kind": kind, "folder": os.path.basename(folder), "end": "closed by the test", "ok": False}
    count = lambda: device.ask(f"find {device.files}/user/gpu -type f | grep -vc screenshots")[1]
    run["shaders_before"] = count()
    done = False
    try:
        game.start(nointro=kind != "menu", saves=saves)
        (route.menu if kind == "menu" else route.world)(game)
        run["ok"] = done = True
    except (Stopped, Stuck) as e:
        run["end"] = str(e)
        try:
            game.screen("screen-at-the-end")
        except Failed:
            pass
    why = game.finish()
    if why:
        run["ok"], run["end"] = False, (f"{run['end']}: {why}" if not done else f"ended before the test closed it: {why}")
    run.update(env=game.env, sections=game.sections, **{k: getattr(game, k, None) for k in ("world_s", "ready_s", "film_s", "load_s")}, shaders_after=count())
    if kind == "cold" and run["shaders_before"] != "0":
        run["ok"], run["end"] = False, f"no cold start: {run['shaders_before']} shader files were there already"
    saves.note_run()
    with open(f"{folder}/run.json", "w") as f:
        json.dump(run, f)
    return run


def compare(job):
    """Runs in its own process: one new picture against all the old ones."""
    pictures = []
    for path in (job[0], *job[1]):
        with open(path, "rb") as f:
            pictures.append(picture.small(f.read()))
    new, *olds = pictures
    return picture.empty(new), [picture.difference(o, new) for o in olds]


def report_folder():
    """A new folder named after the time. Two tests can start in the same second (one that ends at once, or our own tests)."""
    first = f"{ROOT}/build/thor-test/{time.strftime('%Y%m%d-%H%M%S')}"
    for folder in (first, *(f"{first}-{i}" for i in range(2, 100))):
        try:
            os.makedirs(folder)
            return folder
        except FileExistsError:
            pass
    raise OSError(f"there are too many folders like {first}")


def judge(folder, runs, pool, left_out=()):
    """The sections with their pictures compared and their speeds, and what needs a look."""
    sections, bad, shots = [], [], {}
    for run in runs:
        for name in sorted(os.listdir(f"{folder}/{run['folder']}")):
            if (m := re.fullmatch(r"([a-z]+)-(\d+)\.png", name)) and m[1] in route.SECTIONS:
                shots.setdefault(m[1], {}).setdefault(run["side"], {}).setdefault(run["folder"], []).append((int(m[2]), f"{run['folder']}/{name}"))
    # Every picture against those of the same place: a new one against all the old ones, an old one against the other old runs (what is normal there).
    jobs = []
    for key, sides in shots.items():
        how = route.SECTIONS[key][1]
        for side, by_run in sides.items():
            for folder_, own in by_run.items():
                for number, path in own:
                    olds = [p for f, pictures in sides.get("old", {}).items() if side == "new" or f != folder_ for i, p in pictures if how == "place" or abs(i - number) <= 1]
                    if olds or not how:         # those that are not compared are still looked at: is there anything in them?
                        jobs.append((key, side, folder_, path, olds if how else []))
    compared = dict(zip([j[3] for j in jobs], pool.map(compare, [(f"{folder}/{j[3]}", [f"{folder}/{o}" for o in j[4]]) for j in jobs])))
    order = ["same", "look", "DIFFERENT"]
    for key, (title, how, usual, measured) in route.SECTIONS.items():
        if key in left_out:
            continue
        fps = [{r["kind"]: v["fps"] for r in runs if r["side"] == side for x in r["sections"] if x["name"] == key and (v := report.numbers(x))} for side in ("old", "new")]
        text, change = report.speed(*fps)
        if text.startswith("SLOWER"):
            bad.append(f"{title}: {text} ({change:+.1f} %)")
        if measured:
            expected = [r for r in runs if (r["kind"] == "menu") == (key in route.MENU)]
            if gone := [f"{r['side']}, {r['kind']}" for r in expected if r["kind"] not in fps[r["side"] == "new"]]:
                bad.append(f"{title}: no frame rate from {'; '.join(gone)}: too few frames, or none for a good part of the time")
        for k, side, folder_, path, _ in jobs:
            if k == key and compared[path][0]:
                bad.append(f"{title}: the game drew an empty picture (black, or one colour), {path}")
        have = shots.get(key, {})
        s = {"key": key, "title": title, "pairs": [], "speed": text, "change": "-" if change is None else f"{change:+.1f} %", "fps_old": " / ".join(f"{v:.1f}" for v in fps[0].values()) or "-", "fps_new": " / ".join(f"{v:.1f}" for v in fps[1].values()) or "-"}
        sections.append(s)
        if len(have) < 2:
            s["picture"] = "missing"
            bad.append(f"{title}: no picture from the {'new' if 'old' in have else 'old'} version")
            continue
        if not how:
            s["picture"] = "not compared: every run ends a little elsewhere"
            s["pairs"] = [(o, n, "") for (_, o), (_, n) in zip(sum(have["old"].values(), []), sum(have["new"].values(), []))]
            continue
        scores = {}     # by side and run
        for k, side, folder_, path, olds in jobs:
            if k == key:
                scores.setdefault(side, {}).setdefault(folder_, []).append(picture.score(picture.nearest(compared[path][1])))
        # How much the old version differs from itself is normal, but not without end: a broken picture there would excuse everything.
        measured_normal = max(map(picture.middle, scores.get("old", {}).values()), default=0)
        normal = min(max(measured_normal, usual), usual * 2)
        if measured_normal > usual * 2:
            bad.append(f"{title}: the old version differs from itself by {measured_normal} tiles, usual are {usual}: look at both")
        worst = max((picture.verdict(v, normal) for v in scores["new"].values()), key=order.index)
        s["picture"] = f"{worst} ({max(map(picture.middle, scores['new'].values()))} of 576 tiles; good runs here {normal})"
        s["scores"] = scores
        if worst != "same" and text == "faster":
            s["speed"] = "faster, but the picture is not the same"
        if worst != "same":
            bad.append(f"{title}: the picture is {'different, something is missing or too much' if worst == 'DIFFERENT' else 'a little different'}: look at the red frames")
        elif odd := sum(picture.odd(v, normal) for run in scores["new"].values() for v in run):
            s["picture"] = "look" + s["picture"][4:]
            bad.append(f"{title}: {odd} of the pictures of the new version differ{'s' if odd == 1 else ''} much, the others do not: an animation, or something that flickers")
        for k, side, folder_, path, olds in jobs:
            if k == key and side == "new":
                maps, tiles = compared[path][1], picture.nearest(compared[path][1])
                to = path.replace(".png", "-marked.png")
                with open(f"{folder}/{path}", "rb") as f, open(f"{folder}/{to}", "wb") as g:
                    g.write(picture.marked(f.read(), tiles))
                s["pairs"].append((olds[min(range(len(olds)), key=lambda i: picture.score(maps[i]))], to, f", {picture.score(tiles)} of 576 tiles are different"))
    return sections, bad


def side_identity(folder, runs, sides):
    """What exactly ran on each side, from the logs of its first run. Returns the player's names in them: private."""
    private = set()
    for side, info in sides.items():
        run = next((r for r in runs if r["side"] == side), None)
        if not run:
            continue
        log, vulkan, android = (read(f"{folder}/{run['folder']}/{n}") for n in ("last_run.log", "m0-report.txt", "logcat.txt"))
        info["driver"] = re.sub(r" \[.*", "", first(r"^GPU driver loaded: (.*)", vulkan))
        info["driver's build"] = first(r"^driver: (.*)", vulkan)
        info["backend"] = "AOT" if re.search(r"\bAOT\b", log) else "JIT (FEX)"
        info["backend"] = info["backend"] if log else "-"
        # The game writes which patches it applied only when it ends by itself: this is what it was asked for.
        known = r"(?:SOTC|BB|TU|MESA|FD|VK)_\w+|HOME"
        asked = {**dict(re.findall(rf"({known})=(.*?)(?=, (?:{known})=|$)", first(r"game environment: \{(.*)\}", android, ""))), **run.get("env", {})}
        private.add(asked.pop("BB_USER_NAME", ""))
        info["patches asked for"], info["engine options"] = asked.pop("SOTC_MODES", "-"), asked.pop("SOTC_CVARS", "-")
        info["all settings"] = " ".join(f"{k}={v}" for k, v in sorted(asked.items()) if v and "/" not in v)
    return private


def device_identity(device):
    """The device, and the files of the game."""
    get = lambda name: device.sh(f"getprop {name}")
    files = device.ask(f"cd {device.files}/game && for g in */; do sha256sum $g/eboot.bin $g/sce_module/* 2>/dev/null; done; cd ../prepared 2>/dev/null && sha256sum */boot-linked.bin", timeout=180)[1]
    hashes = {re.sub("//+", "/", p): h for h, p in re.findall(r"^(\w{64})\s+(.*)$", files, re.M)}
    eboot = next((f"{k.split('/')[0]}, eboot.bin {v[:16]}" for k, v in hashes.items() if k.endswith("eboot.bin")), "-")
    modules = [v for k, v in sorted(hashes.items()) if "sce_module" in k]
    return {"model": get("ro.product.model"), "android": get("ro.build.version.release"), "build": get("ro.build.display.id"), "hashes": hashes,
            "game": f"{eboot}, {len(modules)} modules {hashlib.sha256(''.join(modules).encode()).hexdigest()[:16]}"}


def prepare(device, args):
    """The two sides, with everything about their APKs checked. Only reads the device. Raises Refused for what could not be put back later."""
    code, _ = device.version()
    path, installed = device.app()
    cache = f"{ROOT}/build/thor-test/apks"
    os.makedirs(cache, exist_ok=True)
    own = f"{cache}/installed-{installed[:16]}.apk"
    if not os.path.exists(own) or file_hash(own) != installed:
        device.adb("pull", path, own + ".part", timeout=300)
        if file_hash(own + ".part") != installed:
            raise Failed("the copy of the installed app is not the same as the app on the device")
        os.replace(own + ".part", own)
    signer, sides = apk.signer(own), {}
    for side, what, extra in (("old", args.old, args.old_set), ("new", args.version, args.new_set)):
        local = own if what == "installed" else apk.find(what, cache)
        name, settings = apk.version_name(local), [*args.both_set, *extra]
        for setting in settings:
            if not re.match(r"\w+\+?=", setting):
                raise Refused(f"\"{setting}\" is no setting: NAME=value or NAME+=more")
        if apk.signer(local) != signer:
            raise Refused(f"{what} is signed with another key than the installed app: Android would only take it after deleting the game and the saves")
        ready = apk.with_code(local, code, f"{cache}/{side}.apk")
        if apk.signer(ready) != signer or apk.version_code(ready) != code or apk.version_name(ready) != name:
            raise Refused(f"{what} could not be prepared: the installed app has another signature than the key on this computer")
        shown = [report.without_path(x) for x in extra]
        sides[side] = {"version": name, "app": file_hash(local)[:16], "settings": " ".join(report.without_path(x) for x in settings) or "the app's own",
                       "title": name + (f" with {' '.join(shown)}" if shown else ""), "env": settings, "original": local, "apk": ready}
    if args.keep and apk.version_code(sides["new"]["original"]) < code:
        raise Refused("--keep: that version is older than the installed one, and Android would have to delete the saves for it")
    return sides


def drive(device, saves, plan, sides, folder):
    """All the runs, one after the other."""
    runs = []
    for number, (side, kind) in enumerate(plan, 1):
        for attempt in (1, 2):
            try:
                for place in saves.use(side, cold=kind == "cold"):
                    say(f"NOTE: the saves in the copy changed while the device was away. They are safe here: {place}")
                saves.install(sides[side]["apk"])
                say(f"run {number}/{len(plan)}: {side}, {kind} start")
                run = one_run(device, saves, side, kind, sides[side]["env"], f"{folder}/{number}-{side}-{kind}")
                break
            except NoDevice as e:
                say(f"the device is gone ({e}); waiting up to 2 minutes for it, then this run starts again")
                if attempt == 2 or not device.wait(120):
                    raise
        runs.append(run)
        for s in run["sections"]:
            v = report.numbers(s)
            say(f"    {s['name']:9} " + (f"{v['fps']:.1f} FPS, 99 % of frames in {v['p99']:.0f} ms, CPU {report.n(v['cpu_c'])} C" if v else "too few frames"))
        if not run["ok"]:
            say(f"    {run['end']}")
    return runs


def conclude(folder, runs, sides, device, serial, minutes):
    """Compares, and writes the reports. Needs no device."""
    left_out = () if any(r["kind"] == "menu" for r in runs) else route.MENU
    private = side_identity(folder, runs, sides) | {serial}
    with concurrent.futures.ProcessPoolExecutor() as pool:
        sections, bad = judge(folder, runs, pool, left_out)
    bad = [f"{r['side']}, {r['kind']} start: {r['end']}" for r in runs if not r["ok"]] + bad
    worst = "DIFFERENT" if any(s["picture"].startswith("DIFFERENT") for s in sections) else "stopped" if any(not r["ok"] for r in runs) else "look" if bad else "same"
    result = {"runs": runs, "sides": sides, "device": device, "sections": sections, "findings": bad, "when": time.strftime("%Y-%m-%d %H:%M"), "minutes": minutes,
              "unavailable": [(route.SECTIONS[k][0], "left out with --quick") for k in left_out] + route.UNAVAILABLE, "class": "DIFFERENT" if worst == "stopped" else worst,
              "verdict": {"DIFFERENT": "NOT GOOD: the picture is different. Do not trust the frame rates before you looked at it", "stopped": "NOT GOOD: a run did not reach its end",
                          "look": "Look at it: see below what is different", "same": "Good: nothing is missing where the computer can compare, and nothing stopped"}[worst]}
    text = report.clean(report.summary(result), *private)
    for name, content in (("summary.md", text), ("report.html", report.page(result, text)), ("results.json", json.dumps(result))):
        with open(f"{folder}/{name}", "w") as f:
            f.write(content)
    return result


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("version", nargs="?", help="the new version: a number, an APK, or \"installed\"")
    p.add_argument("old", nargs="?", default="installed", help="what to compare with (default: the installed app)")
    p.add_argument("--new", dest="new_set", action="append", default=[], metavar="NAME=value", help="a setting for the new side only")
    p.add_argument("--old", dest="old_set", action="append", default=[], metavar="NAME=value", help="a setting for the old side only")
    p.add_argument("--set", dest="both_set", action="append", default=[], metavar="NAME=value", help="a setting for both sides")
    p.add_argument("--quick", action="store_true", help="without the opening cutscene and Continue: about 7 minutes")
    p.add_argument("--keep", action="store_true", help="leave the new version installed when nothing is wrong with it")
    p.add_argument("--restore", action="store_true", help="only put the owner's saves and app back")
    p.add_argument("--in-lease", action="store_true", help="for the developers: the folder user.owner is there because this test runs inside a lease of their other script")
    args = p.parse_args()
    if not args.version and not args.restore:
        p.error("which version? For example: tools/thor-test.py 0.11.0")
    for s in (signal.SIGTERM, signal.SIGHUP):
        signal.signal(s, lambda *_: (_ for _ in ()).throw(KeyboardInterrupt()))
    device, runs, problem, begin = Device(), None, None, time.time()
    try:
        device.adb("get-state")
        saves = Saves(device, say=say, in_lease=args.in_lease)
        if told := saves.put_back():
            say("a test broke off before. Its folders are cleaned up, and the owner's saves are in place:")
            for line in told:
                say(f"NOTE: {line}")
            if not args.restore:
                say("no test was started, so that you can read this. The same command again starts it")
                return 2
        if args.restore:
            say("the owner's saves and app are in place")
            return 0
        sides, about, serial = prepare(device, args), device_identity(device), device.adb("get-serialno")
        say(f"old: {sides['old']['title']}, new: {sides['new']['title']}")
        folder = report_folder()
        try:
            about["save_files"] = len(saves.set_aside())
            say(f"the owner's {about['save_files']} files of saves are backed up and out of the way")
            runs = drive(device, saves, PLAN[:4] if args.quick else PLAN, sides, folder)
        finally:
            for s in (signal.SIGINT, signal.SIGTERM, signal.SIGHUP):      # a second Ctrl-C must not stop this
                signal.signal(s, signal.SIG_IGN)
            try:
                if saves.read():        # else nothing on the device was touched yet
                    say("putting the owner's saves and app back")
                    told = saves.put_back()
                    for line in told:
                        say(f"NOTE: {line}")
                    if not told:
                        say("the owner's saves are unchanged, and the app from before is back")
            except (NoDevice, Refused, Failed, OSError) as e:      # OSError: no space on this computer, for example
                problem = e         # the report of finished runs is still written
            signal.signal(signal.SIGINT, signal.default_int_handler)
        if runs:
            say("comparing the pictures (the device is not needed any more)")
            result = conclude(folder, runs, sides, about, serial, (time.time() - begin) / 60)
            print("\n" + "\n".join([result["verdict"], *(f"- {line}" for line in result["findings"]), ""] + [f"{s['title']}: {s['picture']}; FPS {s['fps_old']} -> {s['fps_new']}, {s['speed']}" for s in result["sections"]]
                                   + ["", f"{folder}/report.html"]), flush=True)
            if args.keep and result["class"] == "same" and not problem:
                device.install(sides["new"]["original"])
                say(f"{sides['new']['version']} stays installed")
    except KeyboardInterrupt:
        say("stopped")
        problem = problem or "stopped"
    except (NoDevice, Refused, Failed, OSError) as e:
        say(f"the test could not be done: {e}")
        problem = problem or "not done"
    if isinstance(problem, Exception):
        say(f"NOT PUT BACK YET: {problem}")
        say(f"The owner's saves are complete on the device, in \"user\" or \"{OWNER}\", and backed up in {saves.state}/backups. Then run: tools/thor-test.py --restore")
    return 2 if problem else 0 if result["class"] == "same" else 1


if __name__ == "__main__":
    sys.exit(main())
