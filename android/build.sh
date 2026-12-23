#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Builds the app on an Apple Silicon Mac, or on x86-64 Linux (scripts/ci-setup.sh installs what that needs).
#   android/build.sh            the APK: android/app/build/outputs/apk/release/app-release.apk
#   android/build.sh --install  the same, then installs it on the connected device
# On a Mac it needs Homebrew's openjdk@21 and glslang, the Android SDK with platform 36, NDK 28.2.13676358 and CMake 3.31.5 (README.md), and a configured
# build/compiler. The first run fetches the submodules and builds LLVM.
set -euo pipefail
cd -- "$(dirname -- "$0")/.."
if [[ $(uname -s) == Darwin ]]; then
    export JAVA_HOME=${JAVA_HOME_21:-$(brew --prefix openjdk@21)/libexec/openjdk.jdk/Contents/Home}
    export ANDROID_HOME=${ANDROID_HOME:-$HOME/Library/Android/sdk}
fi
: "${JAVA_HOME:?}" "${ANDROID_HOME:?}"
[[ -d $ANDROID_HOME/ndk/28.2.13676358 ]] || { echo "no NDK 28.2.13676358 in $ANDROID_HOME" >&2; exit 1; }

# Only the submodules the build needs: FEX's others are test programs.
ext=android/externals
if [[ ! -e $ext/zydis/dependencies/zycore/CMakeLists.txt ]]; then
    git submodule update --init --depth 1 --jobs 6
    git -C $ext/FEX submodule update --init --depth 1 --jobs 6 External/unordered_dense External/rpmalloc External/xxhash External/fmt External/range-v3 Source/Common/cpp-optparse
    git -C $ext/libadrenotools submodule update --init --depth 1
    git -C $ext/zydis submodule update --init --depth 1
fi
for patch in "$PWD"/android/patches/fex/*.patch; do
    git -C $ext/FEX apply --reverse --check "$patch" 2> /dev/null || git -C $ext/FEX apply "$patch"
done

# What goes into the APK besides the app: the recompiler, its self-test, the licences.
cmake --build build/compiler > /dev/null
compiler/arm64/build-android.sh > /dev/null
pre=android/prebuilt
rm -rf $pre
mkdir -p $pre/assets/licenses $pre/jniLibs/arm64-v8a
tests/recomp/run.py --export $pre
mv $pre/selftest $pre/assets/selftest
mv $pre/lib/* $pre/jniLibs/arm64-v8a/
rmdir $pre/lib
cp compiler/out/android/macadamia-recomp $pre/jniLibs/arm64-v8a/libmacadamia_recomp.so
cp -R compiler/out/android/bundle $pre/assets/bundle
cp android/about.txt $pre/assets/about.txt
android/fetch-turnip.sh > /dev/null
android/build-pkg-tool.sh > /dev/null
cp android/pkg-tool/ps4-pkg-tool $pre/jniLibs/arm64-v8a/libmacadamia_unpack.so
cp android/turnip/turnip-macadamia.zip $pre/assets/
scripts/licenses.sh app $pre/assets/licenses
{
    echo "Macadamia: GNU General Public License, version 3 or later, with the additional terms below."
    for f in compiler/ADDITIONAL_TERMS.md LICENSE $pre/assets/licenses/*.txt; do
        case $f in */Android-NDK*) continue ;; esac   # long: in the APK as assets/licenses/Android-NDK*.txt
        printf '\n\n======== %s ========\n\n' "$(basename "$f" .txt)"
        cat "$f"
    done
} > $pre/assets/licenses.txt

android/make-keystore.sh
android/gradlew -p android --console=plain -q testReleaseUnitTest assembleRelease
apk=android/app/build/outputs/apk/release/app-release.apk
ls -l $apk
[[ ${1-} != --install ]] || adb install -r $apk
