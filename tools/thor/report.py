# SPDX-License-Identifier: GPL-3.0-or-later
"""What the runs of tools/thor-test.py say: numbers, verdicts, and two reports. summary.md has no picture and nothing private; report.html has the pictures."""
import getpass, html, os, re

SLOW = 50.0     # ms: a frame that is felt as a stutter
COUNTS = 3.0    # %: a smaller difference is none
ALONE = 15.0    # %: slower by so much in one pair of runs alone: somebody has to look


def numbers(section):
    """The figures of one section of one run; None when the screen showed too few frames to say anything, or none for a good part of the time."""
    t = sorted(section["intervals_ms"])
    if len(t) < 20 or sum(t) < section["seconds"] * 600:
        return None
    p, total = section["probes"], sum(t)
    of = lambda key: [q[key] for q in p if q.get(key) is not None]
    mean = lambda v: sum(v) / len(v) if v else None
    frames, busy = total and section["seconds"] * 1000 / (total / len(t)), mean(of("gpu_busy"))
    return {"fps": 1000 * len(t) / total, "p50": t[len(t) // 2], "p99": t[min(len(t) - 1, len(t) * 99 // 100)], "worst": t[-1], "slow": 100 * sum(v > SLOW for v in t) / len(t), "frames": len(t),
            "gpu_busy": busy, "gpu_ms": busy / 100 * total / len(t) if busy is not None else None, "gpu_mhz": mean(of("gpu_mhz")),
            "cpu_c": max(of("cpu_c"), default=None), "gpu_c": max(of("gpu_c"), default=None), "battery_c": max(of("battery_c"), default=None),
            "free_mb": min(of("free_mb"), default=None), "game_mb": max(of("game_mb"), default=None), "swap_mb": max(of("swap_mb"), default=None), "gpu_mb": max(of("gpu_mb"), default=None),
            "threads": {n: (a / frames, b / frames) for n, (a, b) in section["threads"].items()}}


def speed(old, new):
    """Compares frame rates, {kind of start: FPS} each: a cold start only with a cold one. (text, change in %). The runs alternate (old, new, new, old), so a
    device that gets hotter meanwhile slows one side in the first pair and the other side in the second: a real difference is in both pairs."""
    changes = {kind: (new[kind] / old[kind] - 1) * 100 for kind in old if kind in new}
    if not changes:
        return "not measured", None
    each, change = list(changes.values()), sum(changes.values()) / len(changes)
    if len(each) > 1 and (max(each) < -COUNTS or min(each) > COUNTS):
        return ("faster" if change > 0 else "SLOWER"), change
    if min(each) < -ALONE:
        return f"SLOWER in the {min(changes, key=changes.get)} start", change
    if len(each) < 2:
        return "one run each: no verdict", change
    limit = max(COUNTS, max(each) - min(each))
    if abs(change) <= limit:
        return f"no difference (less than {limit:.0f} % does not count here)", change
    return ("faster" if change > 0 else "SLOWER"), change


def n(value, digits=0):
    return "-" if value is None else f"{value:.{digits}f}"


def table(head, rows):
    return "\n".join(["| " + " | ".join(head) + " |", "|" + "---|" * len(head)] + ["| " + " | ".join(str(c).replace("|", "/") for c in r) + " |" for r in rows])


def summary(result):
    """The report without pictures, as Markdown."""
    r, runs = result, result["runs"]
    out = [f"# Test on the {r['device']['model']}: {r['sides']['new']['title']} against {r['sides']['old']['title']}", "", f"**{r['verdict']}**", ""]
    out += [f"- {line}" for line in r["findings"]]
    out += ["", "## Sections", "", table(["Section", "Picture", "FPS old (cold / warm)", "FPS new (cold / warm)", "Change", "Speed"],
                                       [[s["title"], s["picture"], s["fps_old"], s["fps_new"], s["change"], s["speed"]] for s in r["sections"]])]
    if r["unavailable"]:
        out += ["", "Not tested, because this test cannot get there from this save:", ""] + [f"- {name}: {why}" for name, why in r["unavailable"]]
    rows = []
    for run in runs:
        for s in run["sections"]:
            v = numbers(s)
            name = [run["side"], run["kind"], s["name"]]
            rows.append(name + (["too few frames"] + ["-"] * 9 if not v else [n(v["fps"], 1), n(v["p50"], 1), n(v["p99"], 1), n(v["worst"]), n(v["slow"], 1) + " %", f"{n(v['gpu_ms'], 1)} ({n(v['gpu_busy'])} %)", n(v["gpu_mhz"]),
                                f"{n(v['cpu_c'])}/{n(v['gpu_c'])}/{n(v['battery_c'])}", n(v["game_mb"]), n(v["free_mb"])]))
    out += ["", "## Every run, in the order they ran", "", table(["Side", "Start", "Section", "FPS", "median ms", "99 % ms", "worst ms", "over 50 ms", "GPU ms per frame", "GPU MHz", "CPU/GPU/battery °C", "Game MB", "Free MB"], rows)]
    out += ["", "Threads, ms per frame on a core (and ms ready, but waiting for one), warm runs in front of the Shrine:", ""]
    for side in ("old", "new"):
        v = next((numbers(s) for run in runs if run["side"] == side and run["kind"] == "warm" for s in run["sections"] if s["name"] == "shrine"), None)
        if v:
            top = sorted(v["threads"].items(), key=lambda t: -t[1][0])[:8]
            out.append(f"- {side}: " + ", ".join(f"{name} {a:.1f} ({b:.1f})" for name, (a, b) in top))
    out += ["", "## Starts", "", table(["Side", "Start", "World after s", "Cutscene after s", "Continue loads in s", "Shader files before", "after", "End"],
                                     [[run["side"], run["kind"], n(run.get("world_s"), 1), n(run.get("film_s"), 1), n(run.get("load_s"), 1), run.get("shaders_before", "-"), run.get("shaders_after", "-"), run["end"]] for run in runs])]
    out += ["", "## What was tested", "", table(["", "old", "new"], [[key, r["sides"]["old"].get(key, "-"), r["sides"]["new"].get(key, "-")] for key in
                                                                 ("version", "app", "settings", "driver", "driver's build", "backend", "patches asked for", "engine options")])]
    before, now = (r["sides"][side].get("all settings", "") for side in ("old", "new"))
    out += ["", "All settings of the game's process" + (f": `{before}`" if before == now else f", old: `{before}`\n\nNew: `{now}`")]
    d = r["device"]
    out += ["", f"Device: {d['model']}, Android {d['android']} ({d['build']}). Game: {d['game']}. Saves: a copy of the {d['save_files']} files of the owner, checked against a backup before and after.",
            f"Made {r['when']} in {r['minutes']:.0f} minutes. \"Cold\" is a start with an empty shader cache; Android's own file cache cannot be emptied."]
    return "\n".join(out) + "\n"


def without_path(setting):
    """NAME=value for the report: a value with a folder in it can name a person or a computer."""
    name, _, value = setting.partition("=")
    return f"{name}=(path removed)" if re.search(r"[/\\~]", value) else setting


def clean(text, *private):
    """The text without the user of this computer, the given words (the device's serial number, the player's name) in any spelling, and paths up to the end of
    their part of the line: a path can have spaces."""
    text = re.sub(r"(?:file:/*|~)?/(?:Users|home|Volumes|private|var|tmp|opt|mnt|media|sdcard|storage|data)/[^\n|`<>\"]*", "(path removed) ", text, flags=re.I)
    for word in {getpass.getuser(), os.path.basename(os.path.expanduser("~")), *private}:
        if word and len(word.strip()) > 2:
            text = re.sub(rf"(?<![^\W_]){re.escape(word.strip())}(?![^\W_])", "(removed)", text, flags=re.I)
    return text


CSS = """
:root { color-scheme: light dark; --line: #8884; --bad: #c22; --look: #b70; --good: #197a3a }
@media (prefers-color-scheme: dark) { :root { --bad: #f77; --look: #fb5; --good: #6c8 } }
body { font: 15px/1.5 system-ui, sans-serif; max-width: 1500px; margin: 0 auto; padding: 24px 16px }
h1 { font-size: 24px } h2 { font-size: 18px; margin-top: 36px }
.verdict { font-size: 18px; font-weight: 600 } .DIFFERENT { color: var(--bad) } .look { color: var(--look) } .same { color: var(--good) }
.pair { display: grid; grid-template-columns: 1fr 1fr; gap: 8px; margin: 8px 0 20px } .pair img { width: 100%; display: block } figure { margin: 0 } figcaption { opacity: .75; font-size: 13px }
.wide { overflow-x: auto } pre { white-space: pre-wrap }
"""


def page(result, text):
    """The report with the pictures: the old version on the left, the new one on the right, with red frames where something is different."""
    e = html.escape
    out = [f"<!doctype html><html lang=en><meta charset=utf-8><meta name=viewport content='width=device-width'><title>Thor test</title><style>{CSS}</style>",
           f"<h1>{e(result['sides']['new']['title'])} against {e(result['sides']['old']['title'])}</h1><p class='verdict {result['class']}'>{e(result['verdict'])}</p><ul>",
           *(f"<li>{e(line)}" for line in result["findings"]), "</ul>"]
    for s in result["sections"]:
        out.append(f"<h2>{e(s['title'])}</h2><p>Picture: <b class='{s['picture'].split(' ')[0]}'>{e(s['picture'])}</b>. FPS {e(s['fps_old'])} old, {e(s['fps_new'])} new: {e(s['speed'])}.</p>")
        for old, new, note in s["pairs"]:
            out.append(f"<div class=pair><figure><img loading=lazy src='{e(old)}'><figcaption>old</figcaption></figure><figure><img loading=lazy src='{e(new)}'><figcaption>new{e(note)}</figcaption></figure></div>")
    return "".join(out) + f"<h2>Everything else</h2><pre class=wide>{e(text)}</pre></html>"
