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
are put back and compared with the backup. The app is never uninstalled. --keep leaves the new version installed.
"""
import argparse, concurrent.futures, hashlib, json, os, re, shutil, signal, sys, time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from thor import apk, picture, report, route      # noqa: E402
from thor.device import APP, Device, NoDevice, Refused, Saves, file_hash      # noqa: E402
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
    count = lambda: device.sh(f"find {device.files}/user/gpu -type f 2>/dev/null | grep -vc screenshots")
    run["shaders_before"] = count()
    done = False
    try:
        game.start(nointro=kind != "menu", note_pid=saves.note_pid)
        (route.menu if kind == "menu" else route.world)(game)
        run["ok"] = done = True
    except (Stopped, Stuck) as e:
        run["end"] = str(e)
        try:
            game.screen("screen-at-the-end")
        except OSError:
            pass
    why = game.finish()
    if why:
        run["ok"], run["end"] = False, (f"{run['end']}: {why}" if not done else f"ended before the test closed it: {why}")
    run.update(env=game.env, sections=game.sections, **{k: getattr(game, k, None) for k in ("world_s", "ready_s", "film_s", "load_s")}, shaders_after=count())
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


def judge(folder, runs, pool):
    """The sections with their pictures compared and their speeds, and what needs a look."""
    sections, bad, notes, shots = [], [], [], {}
    for run in runs:
        for name in sorted(os.listdir(f"{folder}/{run['folder']}")):
            if (m := re.fullmatch(r"([a-z]+)-(\d+)\.png", name)) and m[1] in route.SECTIONS:
                shots.setdefault(m[1], {}).setdefault(run["side"], {}).setdefault(run["folder"], []).append((int(m[2]), f"{run['folder']}/{name}"))
    # Every picture against those of the same place: a new one against all the old ones, an old one against the other old runs (what is normal there).
    jobs = []
    for key, sides in shots.items():
        how = route.SECTIONS[key][1]
        for side, by_run in sides.items() if how else ():
            for folder_, own in by_run.items():
                for number, path in own:
                    olds = [p for f, pictures in sides.get("old", {}).items() if side == "new" or f != folder_ for i, p in pictures if how == "place" or abs(i - number) <= 1]
                    if olds:
                        jobs.append((key, side, folder_, path, olds))
    compared = dict(zip([j[3] for j in jobs], pool.map(compare, [(f"{folder}/{j[3]}", [f"{folder}/{o}" for o in j[4]]) for j in jobs])))
    order = ["same", "look", "DIFFERENT"]
    for key, (title, how, usual) in route.SECTIONS.items():
        fps = [{r["kind"]: v["fps"] for r in runs if r["side"] == side for x in r["sections"] if x["name"] == key and (v := report.numbers(x))} for side in ("old", "new")]
        text, change = report.speed(*fps)
        if text == "SLOWER":
            bad.append(f"{title}: slower ({change:+.1f} %), in both pairs of runs")
        have = shots.get(key, {})
        s = {"key": key, "title": title, "pairs": [], "speed": text, "change": "-" if change is None else f"{change:+.1f} %", "fps_old": " / ".join(f"{v:.1f}" for v in fps[0].values()) or "-", "fps_new": " / ".join(f"{v:.1f}" for v in fps[1].values()) or "-"}
        sections.append(s)
        if len(have) < 2:
            s["picture"] = "missing"
            bad.append(f"{title}: no picture from the {'new' if 'old' in have else 'old'} version")
            continue
        if not how:
            s["picture"] = "not compared: every run ends at another angle"
            s["pairs"] = [(o, n, "") for (_, o), (_, n) in zip(sum(have["old"].values(), []), sum(have["new"].values(), []))]
            continue
        scores = {}     # by side and run
        for k, side, folder_, path, olds in jobs:
            if k == key:
                scores.setdefault(side, {}).setdefault(folder_, []).append(picture.score(picture.nearest(compared[path][1])))
                if compared[path][0]:
                    bad.append(f"{title}: {path} is empty")
        middle = lambda v: sorted(v)[(len(v) - 1) // 2]
        normal = max(map(middle, scores.get("old", {}).values()), default=0)
        normal = max(normal, usual)
        worst = max((picture.verdict(v, normal) for v in scores["new"].values()), key=order.index)
        s["picture"] = f"{worst} ({max(map(middle, scores['new'].values()))} of 576 tiles; good runs here {normal})"
        s["scores"] = scores
        if worst != "same" and text == "faster":
            s["speed"] = "faster, but the picture is not the same"
        if worst != "same":
            bad.append(f"{title}: the picture is {'different, something is missing or too much' if worst == 'DIFFERENT' else 'a little different'}: look at the red frames")
        elif odd := [v for run in scores["new"].values() for v in run if v >= max(picture.LOOK, normal * 2 + 10)]:
            notes.append(f"{title}: {len(odd)} single picture{'s' if len(odd) > 1 else ''} of the new version differ{'s' if len(odd) == 1 else ''}, the others do not. Usually an animation; look whether something flickers")
        for k, side, folder_, path, olds in jobs:
            if k == key and side == "new":
                maps, tiles = compared[path][1], picture.nearest(compared[path][1])
                to = path.replace(".png", "-marked.png")
                with open(f"{folder}/{path}", "rb") as f, open(f"{folder}/{to}", "wb") as g:
                    g.write(picture.marked(f.read(), tiles))
                s["pairs"].append((olds[min(range(len(olds)), key=lambda i: picture.score(maps[i]))], to, f", {picture.score(tiles)} of 576 tiles are different"))
    return sections, bad, notes


def side_identity(folder, runs, sides):
    """What exactly ran on each side, from the logs of its first run."""
    for side, info in sides.items():
        run = next((r for r in runs if r["side"] == side), None)
        if not run:
            continue
        log, vulkan, android = (read(f"{folder}/{run['folder']}/{n}") for n in ("last_run.log", "m0-report.txt", "logcat.txt"))
        info["driver"] = re.sub(r" \[.*", "", first(r"^GPU driver loaded: (.*)", vulkan))
        info["driver's build"] = first(r"^driver: (.*)", vulkan)
        info["backend"] = "AOT" if re.search(r"\bAOT\b", log) else "JIT (FEX)"
        # The game writes which patches it applied only when it ends by itself: this is what it was asked for.
        asked = {**dict(re.findall(r"(\w+)=(.*?)(?=, \w+=|$)", first(r"game environment: \{(.*)\}", android, ""))), **run.get("env", {})}
        info["patches asked for"], info["engine options"] = asked.pop("SOTC_MODES", "-"), asked.pop("SOTC_CVARS", "-")
        info["all settings"] = " ".join(f"{k}={v}" for k, v in sorted(asked.items()) if v and "/" not in v and k != "BB_USER_NAME")


def device_identity(device):
    """The device, and the files of the game."""
    get = lambda name: device.sh(f"getprop {name}")
    files = device.sh(f"cd {device.files}/game && for g in */; do sha256sum $g/eboot.bin $g/sce_module/* 2>/dev/null; done; cd ../prepared 2>/dev/null && sha256sum */boot-linked.bin", timeout=180)
    hashes = {re.sub("//+", "/", p): h for h, p in re.findall(r"^(\w{64})\s+(.*)$", files, re.M)}
    eboot = next((f"{k.split('/')[0]}, eboot.bin {v[:16]}" for k, v in hashes.items() if k.endswith("eboot.bin")), "-")
    modules = [v for k, v in sorted(hashes.items()) if "sce_module" in k]
    return {"model": get("ro.product.model"), "android": get("ro.build.version.release"), "build": get("ro.build.display.id"), "hashes": hashes,
            "game": f"{eboot}, {len(modules)} modules {hashlib.sha256(''.join(modules).encode()).hexdigest()[:16]}"}


def test(device, saves, args, folder):
    begin = time.time()
    installed = device.version()
    path, installed_hash = device.apk()
    sides, apks = {}, {}
    cache = f"{ROOT}/build/thor-test/apks"
    os.makedirs(cache, exist_ok=True)
    for side, what, extra in (("old", args.old, args.old_set), ("new", args.version, args.new_set)):
        if what == "installed":
            local = f"{cache}/installed-{installed_hash[:16]}.apk"
            if not os.path.exists(local):
                device.adb("pull", path, local + ".part", timeout=300)
                os.replace(local + ".part", local)
        else:
            local = apk.find(what, cache)
        name, settings = version_name(local), [*args.both_set, *extra]
        apks[side] = apk.with_code(local, installed[0], f"{cache}/{side}.apk")
        sides[side] = {"version": name, "app": file_hash(local)[:16], "settings": " ".join(settings) or "the app's own", "title": name + (f" with {' '.join(extra)}" if extra else ""), "env": settings}
    if args.keep and apk.version_code(local) < installed[0]:
        raise Refused("--keep: that version is older than the installed one, and Android would have to delete the saves for it")
    say(f"old: {sides['old']['title']}, new: {sides['new']['title']}")
    about = device_identity(device)
    saved = saves.set_aside()
    say(f"the owner's {len(saved)} files of saves are backed up and out of the way")
    runs = []
    for number, (side, kind) in enumerate(PLAN if not args.quick else PLAN[:4], 1):
        for attempt in (1, 2):
            try:
                saves.use(side)
                saves.install(apks[side])
                say(f"run {number}/{len(PLAN) if not args.quick else 4}: {side}, {kind} start")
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
    say("comparing the pictures")
    side_identity(folder, runs, sides)
    result = {"runs": runs, "sides": sides, "device": {**about, "save_files": len(saved)}, "unavailable": route.UNAVAILABLE, "when": time.strftime("%Y-%m-%d %H:%M")}
    with concurrent.futures.ProcessPoolExecutor() as pool:
        sections, bad, notes = judge(folder, runs, pool)
    if args.quick:
        sections = [s for s in sections if s["key"] not in ("film", "inside")]
        bad = [b for b in bad if not b.startswith((route.SECTIONS["film"][0], route.SECTIONS["inside"][0]))]
        result["unavailable"] = [(route.SECTIONS[k][0], "left out with --quick") for k in ("film", "inside")] + route.UNAVAILABLE
    bad = [f"{r['side']}, {r['kind']} start: {r['end']}" for r in runs if not r["ok"]] + bad
    worst = "DIFFERENT" if any(s["picture"].startswith("DIFFERENT") for s in sections) else "stopped" if any(not r["ok"] for r in runs) else "look" if bad else "same"
    result["class"] = "DIFFERENT" if worst == "stopped" else worst
    result["verdict"] = {"DIFFERENT": "NOT GOOD: the picture is different. Do not trust the frame rates before you looked at it", "stopped": "NOT GOOD: a run did not reach its end",
                         "look": "Look at it: see below what is different", "same": "Good: nothing is missing where the computer can compare, and nothing stopped"}[worst]
    result.update(sections=sections, findings=bad + notes, new_apk=local, minutes=(time.time() - begin) / 60)
    return result


def version_name(path):
    """The version name in an APK."""
    tools, _ = apk.build_tools()
    return first(r"versionName='([^']*)'", apk.run(f"{tools}/aapt2", "dump", "badging", path), os.path.basename(path))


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
    args = p.parse_args()
    if not args.version and not args.restore:
        p.error("which version? For example: tools/thor-test.py 0.11.0")
    for s in (signal.SIGTERM, signal.SIGHUP):
        signal.signal(s, lambda *_: (_ for _ in ()).throw(KeyboardInterrupt()))
    device, result, folder = Device(), None, f"{ROOT}/build/thor-test/{time.strftime('%Y%m%d-%H%M%S')}"
    try:
        device.adb("get-state")
        saves = Saves(device, say=say)
        if saves.read() or saves.there("user.thor-test-owner"):
            say("a test broke off before: putting the owner's saves and app back first")
        for line in saves.put_back():
            say(f"NOTE: {line}")
        if args.restore:
            say("the owner's saves and app are in place")
            return 0
        os.makedirs(folder)
        try:
            result = test(device, saves, args, folder)
        finally:
            for s in (signal.SIGINT, signal.SIGTERM, signal.SIGHUP):      # a second Ctrl-C must not stop this
                signal.signal(s, signal.SIG_IGN)
            say("putting the owner's saves and app back")
            notes = saves.put_back(finished=True)
            for line in notes:
                say(f"NOTE: {line}")
            if not notes:
                say("the owner's saves are unchanged, and the app from before is back")
    except KeyboardInterrupt:
        say("stopped")
        return 2
    except (NoDevice, Refused) as e:
        say(f"the test could not be done: {e}")
        if isinstance(e, NoDevice):
            say("the owner's saves are complete on the device. Connect it, and run tools/thor-test.py --restore")
        return 2
    text = report.clean(report.summary(result), device.adb("get-serialno", check=False))
    for name, content in (("summary.md", text), ("report.html", report.page(result, text)), ("results.json", json.dumps(result))):
        with open(f"{folder}/{name}", "w") as f:
            f.write(content)
    if args.keep and result["class"] == "same":
        device.install(result["new_apk"])
        say(f"{args.version} stays installed")
    print("\n" + "\n".join([result["verdict"], *(f"- {line}" for line in result["findings"]), ""] + [f"{s['title']}: {s['picture']}; FPS {s['fps_old']} -> {s['fps_new']}, {s['speed']}" for s in result["sections"]]
                           + ["", f"{folder}/report.html"]))
    return 0 if result["class"] == "same" else 1


if __name__ == "__main__":
    sys.exit(main())
