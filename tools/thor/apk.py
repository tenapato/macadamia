# SPDX-License-Identifier: GPL-3.0-or-later
"""The versions to compare, as APKs that can go back (used by tools/thor-test.py).

Android never installs an older version over a newer one without deleting the app's data, which is the game and the saves. So a version under test gets the
version code of the installed app (nothing else in it changes) and is signed again with the same key. The owner's own app then goes back over it.
Everything about an APK is checked here, on the computer, before anything on the device is touched.
"""
import glob, os, re, struct, subprocess, zipfile

from .device import APP, Refused, file_hash

REPO = "tenapato/macadamia"
KEY = os.path.expanduser("~/.android/macadamia/keystore.properties")
VERSION_CODE, VERSION_CODE_MAJOR = 0x0101021B, 0x01010576       # android:versionCode and its upper half, in a compiled manifest


def run(*args, **more):
    r = subprocess.run(args, capture_output=True, text=True, **more)
    if r.returncode:
        raise Refused(f"{os.path.basename(args[0])} failed: {(r.stderr or r.stdout).strip()[-600:]}")
    return r.stdout


def code_place(manifest, attribute=VERSION_CODE):
    """Where the number of android:versionCode is in a compiled AndroidManifest.xml; None when it has no such attribute."""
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
                if name < len(ids) and ids[name] == attribute and value_type in (0x10, 0x11):
                    return a + 16
            break
        at += size
    return None


def manifest(apk):
    try:
        with zipfile.ZipFile(apk) as z:
            return z.read("AndroidManifest.xml")
    except (OSError, KeyError, zipfile.BadZipFile) as e:
        raise Refused(f"{apk} is not an APK: {e}")


def version_code(apk):
    m = manifest(apk)
    place, major = code_place(m), code_place(m, VERSION_CODE_MAJOR)
    if place is None:
        raise Refused(f"{apk} has no version code")
    if major is not None and struct.unpack_from("<I", m, major)[0]:
        raise Refused(f"{apk} has a versionCodeMajor: after it the installed app could not go back")
    return struct.unpack_from("<I", m, place)[0]


def version_name(apk):
    """The version name of an APK, which must be one of this app."""
    tools, env = build_tools()
    out = run(f"{tools}/aapt2", "dump", "badging", apk, env=env)
    package, name = re.search(r"^package: name='([^']*)'", out, re.M), re.search(r"versionName='([^']*)'", out)
    if not package or package[1] != APP:
        raise Refused(f"{apk} is another app: {package[1] if package else 'no package name'}, not {APP}")
    return name[1] if name else os.path.basename(apk)


def signer(apk):
    """The SHA-256 of the certificates that signed an APK. An APK without a valid signature is refused."""
    tools, env = build_tools()
    found = re.findall(r"certificate SHA-256 digest: ([0-9a-f]{64})", run(f"{tools}/apksigner", "verify", "--print-certs", apk, env=env))
    if not found:
        raise Refused(f"{apk} is not signed")
    return sorted(set(found))


def build_tools():
    sdk = os.environ.get("ANDROID_HOME") or os.path.expanduser("~/Library/Android/sdk")
    found = sorted(glob.glob(f"{sdk}/build-tools/*/apksigner"), key=lambda p: [int(n) for n in re.findall(r"\d+", p.split("/")[-2])])
    if not found:
        raise Refused(f"no apksigner in {sdk}/build-tools (README.md, Build the app)")
    env = dict(os.environ)
    if not env.get("JAVA_HOME"):
        env["JAVA_HOME"] = run("brew", "--prefix", "openjdk@21").strip() + "/libexec/openjdk.jdk/Contents/Home"
    return os.path.dirname(found[-1]), env


def with_code(apk, code, out):
    """The APK itself when it has that version code already, or a copy with it."""
    if version_code(apk) == code:
        return apk
    m = bytearray(manifest(apk))
    place = code_place(m)
    if not os.path.exists(KEY):
        raise Refused(f"{KEY} is missing. Another version can only be installed for a test when it is signed with the app's own key")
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
        return os.path.abspath(what)
    if not re.fullmatch(r"v?\d+\.\d+\.\d+", what):
        raise Refused(f"\"{what}\" is no APK, no version number and not \"installed\"")
    version = what.lstrip("v")
    name, out = f"macadamia-{version}.apk", f"{folder}/release-{version}"
    if not os.path.exists(f"{out}/{name}"):
        os.makedirs(out, exist_ok=True)
        run("gh", "release", "download", f"v{version}", "-R", REPO, "--dir", out, "--clobber", "--pattern", name, "--pattern", "SHA256SUMS")
    with open(f"{out}/SHA256SUMS") as f:
        want = next((line.split()[0] for line in f if line.split()[-1].lstrip("*") == name), None)
    if file_hash(f"{out}/{name}") != want:
        os.remove(f"{out}/{name}")
        raise Refused(f"{name} is not the released file (SHA256SUMS). Start again to download it again")
    return f"{out}/{name}"
