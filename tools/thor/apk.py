# SPDX-License-Identifier: GPL-3.0-or-later
"""The versions to compare, as APKs that can go back (used by tools/thor-test.py).

Android never installs an older version over a newer one without deleting the app's data, which is the game and the saves. So a version under test gets the
version code of the installed app (nothing else in it changes) and is signed again with the same key. The owner's own app then goes back over it.
"""
import glob, os, re, struct, subprocess, zipfile

REPO = "tenapato/macadamia"
KEY = os.path.expanduser("~/.android/macadamia/keystore.properties")
VERSION_CODE = 0x0101021B       # android:versionCode in every compiled manifest


def run(*args, **more):
    r = subprocess.run(args, capture_output=True, text=True, **more)
    if r.returncode:
        raise SystemExit(f"thor-test: {os.path.basename(args[0])} failed: {(r.stderr or r.stdout).strip()[-600:]}")
    return r.stdout


def code_place(manifest):
    """Where the number of android:versionCode is in a compiled AndroidManifest.xml."""
    ids, at = [], 8
    while at < len(manifest):
        kind, head, size = struct.unpack_from("<HHI", manifest, at)
        if kind == 0x0180:                      # the resource IDs of the first names
            ids = struct.unpack_from(f"<{(size - head) // 4}I", manifest, at + head)
        elif kind == 0x0102:                    # the first element is <manifest>
            start, step, count = struct.unpack_from("<HHH", manifest, at + head + 8)
            for i in range(count):
                a = at + head + start + i * step
                name, value_type = struct.unpack_from("<I", manifest, a + 4)[0], manifest[a + 15]
                if name < len(ids) and ids[name] == VERSION_CODE and value_type in (0x10, 0x11):
                    return a + 16
            break
        at += size
    raise SystemExit("thor-test: no version code in this APK's manifest")


def manifest(apk):
    with zipfile.ZipFile(apk) as z:
        return z.read("AndroidManifest.xml")


def version_code(apk):
    m = manifest(apk)
    return struct.unpack_from("<I", m, code_place(m))[0]


def build_tools():
    sdk = os.environ.get("ANDROID_HOME") or os.path.expanduser("~/Library/Android/sdk")
    found = sorted(glob.glob(f"{sdk}/build-tools/*/apksigner"), key=lambda p: [int(n) for n in re.findall(r"\d+", p.split("/")[-2])])
    if not found:
        raise SystemExit(f"thor-test: no apksigner in {sdk}/build-tools (README.md, Build the app)")
    env = dict(os.environ)
    if not env.get("JAVA_HOME"):
        env["JAVA_HOME"] = run("brew", "--prefix", "openjdk@21").strip() + "/libexec/openjdk.jdk/Contents/Home"
    return os.path.dirname(found[-1]), env


def with_code(apk, code, out):
    """The APK itself when it has that version code already, or a copy with it."""
    m = bytearray(manifest(apk))
    place = code_place(m)
    if struct.unpack_from("<I", m, place)[0] == code:
        return apk
    if not os.path.exists(KEY):
        raise SystemExit(f"thor-test: {KEY} is missing. Another version can only be installed for a test when it is signed with the app's own key")
    struct.pack_into("<I", m, place, code)
    tools, env = build_tools()
    raw = out + ".raw"
    with zipfile.ZipFile(apk) as a, zipfile.ZipFile(raw, "w") as b:
        for entry in a.infolist():
            if not re.match(r"META-INF/.*\.(SF|RSA|EC|DSA)$|META-INF/MANIFEST\.MF$", entry.filename):
                b.writestr(entry, bytes(m) if entry.filename == "AndroidManifest.xml" else a.read(entry), entry.compress_type, 6)
    run(f"{tools}/zipalign", "-f", "-P", "16", "4", raw, out)
    os.remove(raw)
    with open(KEY) as f:
        key = dict(line.strip().split("=", 1) for line in f if "=" in line)
    run(f"{tools}/apksigner", "sign", "--ks", key["storeFile"], "--ks-key-alias", key["keyAlias"], "--ks-pass", "env:THOR_STORE", "--key-pass", "env:THOR_KEY",
        "--v4-signing-enabled", "false", out, env={**env, "THOR_STORE": key["storePassword"], "THOR_KEY": key["keyPassword"]})
    return out


def find(what, folder):
    """An APK for "0.10.0" (a release on GitHub) or for the path of an APK."""
    if os.path.isfile(what):
        return what
    if not re.fullmatch(r"v?\d+\.\d+\.\d+", what):
        raise SystemExit(f"thor-test: \"{what}\" is no APK, no version number and not \"installed\"")
    version = what.lstrip("v")
    name, out = f"macadamia-{version}.apk", f"{folder}/release-{version}"
    if not os.path.exists(f"{out}/{name}"):
        os.makedirs(out, exist_ok=True)
        run("gh", "release", "download", f"v{version}", "-R", REPO, "--dir", out, "--clobber", "--pattern", name, "--pattern", "SHA256SUMS")
    with open(f"{out}/SHA256SUMS") as f:
        want = next((line.split()[0] for line in f if line.split()[-1].lstrip("*") == name), None)
    from .device import file_hash
    if file_hash(f"{out}/{name}") != want:
        os.remove(f"{out}/{name}")
        raise SystemExit(f"thor-test: {name} is not the released file (SHA256SUMS). Start again to download it again")
    return f"{out}/{name}"
