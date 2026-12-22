#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Makes a release: the app (APK), and the recompiler alone for Android (zip).
#   scripts/release.sh             build, pack, and test the packed files on the computer and the connected phone
#   scripts/release.sh --publish   the same, then tag the commit and create the GitHub release
# The version is in the file VERSION; the notes are that version's section of CHANGELOG.md.
# Publishing needs a clean main that is already pushed. Needs build/compiler to be configured (README.md).
set -euo pipefail
cd -- "$(dirname -- "$0")/.."
publish=0
case ${1-} in --publish) publish=1 ;; '') ;; *) sed -n '3,7p' "$0"; exit 2 ;; esac
die() { echo "release: $*" >&2; exit 1; }

version=$(<VERSION)
tag=v$version
out=build/release/$tag
name=macadamia-recomp-$version-android-arm64
commit=$(git rev-parse HEAD)
[[ -z $(git status --porcelain) ]] || { commit="$commit with uncommitted changes"; dirty=1; }

if ((publish)); then
    [[ ! ${dirty-} ]] || die "there are uncommitted changes"
    [[ $(git branch --show-current) == main ]] || die "not on main"
    git fetch -q origin
    [[ $(git rev-parse origin/main) == "$commit" ]] || die "main is not the same as origin/main"
    [[ -z $(git ls-remote --tags origin "refs/tags/$tag") ]] || die "$tag exists already: raise VERSION"
fi

rm -rf "$out"
mkdir -p "$out/check"
awk -v v="$version" '/^## /{on = ($2 == v); next} on' CHANGELOG.md > "$out/notes.md"
grep -q '[^[:space:]]' "$out/notes.md" || die "CHANGELOG.md has no section for $version"

cmake --build build/compiler
android/build.sh   # the app, and the Android recompiler inside it
build/compiler/macadamia-recomp --version | grep -qF "recompiler $version" || die "the build does not say it is version $version"

# Everything linked into the program or copied next to it, with its licence.
p=$out/$name
mkdir -p "$p"
cp -R compiler/out/android/macadamia-recomp compiler/out/android/bundle "$p/"
cp compiler/LICENSE compiler/ADDITIONAL_TERMS.md compiler/NOTICES docs/PROVENANCE.md "$p/"
scripts/licenses.sh compiler "$p/licenses"
llvm=$(sed -n 's/^LLVM_VER=\([^ ]*\).*/\1/p' compiler/arm64/build-android.sh)
mimalloc=$(sed -n 's/^MIMALLOC_VER=//p' compiler/arm64/build-android.sh)
cat > "$p/README.txt" <<TXT
Macadamia recompiler $version for Android (ARM64, Android 11 or later)

This is a command-line program for developers, not an app. It cannot run a game yet.
On a computer with adb, in this folder:

  adb shell mkdir -p /data/local/tmp/macadamia
  adb push macadamia-recomp bundle /data/local/tmp/macadamia
  adb shell /data/local/tmp/macadamia/macadamia-recomp --help

Give --bundle-dir /data/local/tmp/macadamia/bundle when it makes a library (--so).

Macadamia is a modified version of the Bloodborne Android Rebuild Tool by ducvd89, not an official release of it. PROVENANCE.md lists
what was changed. Licence: GPL-3.0-or-later (LICENSE) with ADDITIONAL_TERMS.md. NOTICES comes from the original tool and also names parts
that are not in this package; licenses/ has the texts for the parts that are: FEX 2609.1, LLVM and LLD $llvm, mimalloc $mimalloc and others.

Source: https://github.com/tenapato/macadamia
Commit: $commit
TXT
apk=macadamia-$version.apk
cp android/app/build/outputs/apk/release/app-release.apk "$out/$apk"
"${ANDROID_HOME:-$HOME/Library/Android/sdk}/build-tools/35.0.0/apksigner" verify --print-certs "$out/$apk" | grep -q "CN=Macadamia" || die "the APK is not signed with the release key"
(cd "$out" && zip -qrX "$name.zip" "$name" && shasum -a 256 "$apk" "$name.zip" > SHA256SUMS && unzip -q "$name.zip" -d check)

# The phone runs the released files: the unpacked zip, and the APK.
cmake -S android/tests -B build/app-tests -G Ninja > /dev/null
cmake --build build/app-tests > /dev/null
build/app-tests/sotc_tests
python3 -u tests/recomp/run.py --device --phone-tool "$out/check/$name" | tee "$out/tests.txt"
android/check.sh "$out/$apk" | tee -a "$out/tests.txt"

if ((publish)); then
    git tag -a "$tag" -m "Macadamia $version" "$commit"
    git push -q origin "refs/tags/$tag"
    gh release create "$tag" --verify-tag --prerelease --title "Macadamia $version" --notes-file "$out/notes.md" "$out/$apk" "$out/$name.zip" "$out/SHA256SUMS"
else
    ls -l "$out"
    echo "Not published. Commit, push main, then: scripts/release.sh --publish"
fi
