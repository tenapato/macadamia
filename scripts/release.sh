#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Makes a release: the app (APK), and the recompiler alone for Android (zip).
# Merging a new version into main does all of this without you (.github/workflows/release.yml, CONTRIBUTING.md). By hand, on the Mac:
#   scripts/release.sh               build, pack, and test the packed files on the computer and the connected phone
#   scripts/release.sh --no-device   the same without the phone; the release notes then say so
#   scripts/release.sh --publish     also create the GitHub release and its tag (add --no-device when there is no phone)
#   scripts/release.sh --ci          what the workflow runs: --no-device, and scripts/publish.sh signs the APK later, on another machine
# The version is in the file VERSION; the notes are that version's section of CHANGELOG.md.
# Publishing needs a clean main that is already pushed. Needs build/compiler to be configured (README.md).
set -euo pipefail
cd -- "$(dirname -- "$0")/.."
publish=0 device=1 ci=0
for option; do
    case $option in
        --publish) publish=1 ;;
        --no-device) device=0 ;;
        --ci) ci=1 device=0 ;;
        *) sed -n '3,10p' "$0"; exit 2 ;;
    esac
done
die() { echo "release: $*" >&2; exit 1; }
((!(publish && ci))) || die "--ci does not publish: scripts/publish.sh does"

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
scripts/version.sh notes > "$out/notes.md"

cmake --build build/compiler
android/build.sh   # the app, and the Android recompiler inside it
[[ $(build/compiler/macadamia-recomp --version) == *"recompiler $version"* ]] || die "the build does not say it is version $version"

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
(cd "$out" && zip -qrX "$name.zip" "$name" && unzip -q "$name.zip" -d check)
scripts/check-paths.py "$out/$apk" "$out/$name.zip"

cmake -S android/tests -B build/app-tests -G Ninja > /dev/null
cmake --build build/app-tests > /dev/null
build/app-tests/sotc_tests
android/tests/saves.sh
android/tests/java.sh
python3 -m unittest discover -s tests/thor
if ((device)); then
    # The phone runs the released files: the unpacked zip, and the APK.
    python3 -u tests/recomp/run.py --device --phone-tool "$out/check/$name" | tee "$out/tests.txt"
    android/check.sh "$out/$apk" | tee -a "$out/tests.txt"
    tested="The recompiler's tests and the app's own checks passed on a device ($(sed -n 's/^phone: \([^,]*\),.*/\1/p' "$out/tests.txt"))."
else
    python3 -u tests/recomp/run.py | tee "$out/tests.txt"
    tested="The recompiler's tests passed on a computer. **This build was not tested on a device before its release.**"
fi
printf '\n**Tests**\n\n%s\n' "$tested" >> "$out/notes.md"

((!ci)) || { ls -l "$out"; exit 0; }
if ((publish)); then
    scripts/publish.sh "$out"
else
    scripts/publish.sh --dry-run "$out"
    ls -l "$out"
    echo "To release it: merge it into main (CONTRIBUTING.md)."
fi
