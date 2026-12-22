#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Makes a release of the recompiler for Android.
#   scripts/release.sh             build, pack, and test the packed files on the computer and the connected phone
#   scripts/release.sh --publish   the same, then tag the commit and create the GitHub release
# The version is BB_RECOMP_VERSION in compiler/CMakeLists.txt; the notes are that version's section of CHANGELOG.md.
# Publishing needs a clean main that is already pushed. Needs build/compiler to be configured (README.md).
set -euo pipefail
cd -- "$(dirname -- "$0")/.."
publish=0
case ${1-} in --publish) publish=1 ;; '') ;; *) sed -n '3,7p' "$0"; exit 2 ;; esac
die() { echo "release: $*" >&2; exit 1; }

version=$(sed -n 's/^set(BB_RECOMP_VERSION "\([^"]*\)").*/\1/p' compiler/CMakeLists.txt)
[[ $version ]] || die "no BB_RECOMP_VERSION in compiler/CMakeLists.txt"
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
    [[ -z $(git ls-remote --tags origin "refs/tags/$tag") ]] || die "$tag exists already: raise BB_RECOMP_VERSION"
fi

rm -rf "$out"
mkdir -p "$out/check"
awk -v v="$version" '/^## /{on = ($2 == v); next} on' CHANGELOG.md > "$out/notes.md"
grep -q '[^[:space:]]' "$out/notes.md" || die "CHANGELOG.md has no section for $version"

cmake --build build/compiler
compiler/arm64/build-android.sh
build/compiler/macadamia-recomp --version | grep -qF "recompiler $version" || die "the build does not say it is version $version"

# Everything linked into the program or copied next to it, with its licence.
p=$out/$name deps=compiler/.local-deps fex=compiler/out/recomp-fex
mkdir -p "$p/licenses"
cp -R compiler/out/android/macadamia-recomp compiler/out/android/bundle "$p/"
cp compiler/LICENSE compiler/ADDITIONAL_TERMS.md compiler/NOTICES docs/PROVENANCE.md "$p/"
cp "$fex/LICENSE" "$p/licenses/FEX.txt"
for lib in cephes fmt tiny-json unordered_dense xxhash; do cp "$fex/External/$lib/LICENSE" "$p/licenses/$lib.txt"; done
llvm=$(sed -n 's/^LLVM_VER=\([^ ]*\).*/\1/p' compiler/arm64/build-android.sh)
mimalloc=$(sed -n 's/^MIMALLOC_VER=//p' compiler/arm64/build-android.sh)
cp "$deps/src/llvm-project-$llvm.src/llvm/LICENSE.TXT" "$p/licenses/LLVM.txt"
cp "$deps/src/llvm-project-$llvm.src/lld/LICENSE.TXT" "$p/licenses/LLD.txt"
cp "$deps/src/mimalloc-$mimalloc/LICENSE" "$p/licenses/mimalloc.txt"
cp "$deps/android/ndk/android-ndk-r29/NOTICE" "$p/licenses/Android-NDK.txt"
cp "$deps/android/ndk/android-ndk-r29/NOTICE.toolchain" "$p/licenses/Android-NDK-toolchain.txt"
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
(cd "$out" && zip -qrX "$name.zip" "$name" && shasum -a 256 "$name.zip" > SHA256SUMS && unzip -q "$name.zip" -d check)

# The phone runs the unpacked files, not the build's.
python3 -u tests/recomp/run.py --device --phone-tool "$out/check/$name" | tee "$out/tests.txt"

if ((publish)); then
    git tag -a "$tag" -m "Macadamia $version" "$commit"
    git push -q origin "refs/tags/$tag"
    gh release create "$tag" --verify-tag --prerelease --title "Macadamia $version" --notes-file "$out/notes.md" "$out/$name.zip" "$out/SHA256SUMS"
else
    ls -l "$out"
    echo "Not published. Commit, push main, then: scripts/release.sh --publish"
fi
