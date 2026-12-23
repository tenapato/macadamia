#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Builds the program in the app that unpacks a PKG: ps4-pkg-tools (shadPS4's PKG and PFS code, GPL-2.0-or-later) with android/patches/pkg-tool:
#   0000, 0001   by ducvd89: the system's zlib; progress in bytes, 64-bit offsets, no file names that leave the output folder
#   0002         reads the PKG from a file descriptor, because Android gives an app the file the player picks, not its path
# It opens packages made by dumping tools ("fake" packages) only: it has no keys for the store's.
# Output: android/pkg-tool/ps4-pkg-tool. The first run downloads the sources.
set -euo pipefail
cd -- "$(dirname -- "$0")/.."
COMMIT=45baedaa29b8da42b3c6fe912800d2fa4119834b
patches=$PWD/android/patches/pkg-tool t=$PWD/android/pkg-tool
stamp="$COMMIT $(cat "$patches"/*.patch "$0" | shasum -a 256 | cut -c1-16)"
[[ ! -f $t/.done || $(<"$t/.done") != "$stamp" ]] || { echo "$t/ps4-pkg-tool is up to date"; exit 0; }
compiler/fetch-ndk.sh > /dev/null
[[ $(uname -s) == Darwin ]] && host=darwin-x86_64 || host=linux-x86_64
ndk=$PWD/compiler/.local-deps/android/ndk/android-ndk-r29 llvm=$PWD/compiler/.local-deps/android/ndk/android-ndk-r29/toolchains/llvm/prebuilt/$host
mkdir -p "$t"
fetch() { [[ -d $1/.git ]] || { git init -q "$1"; git -C "$1" fetch -q --depth 1 "$2" "$3"; }; git -C "$1" checkout -qf "$3"; }
fetch "$t/src" https://github.com/xXJSONDeruloXx/ps4-pkg-tools "$COMMIT"
for m in cryptopp cryptopp-cmake fmt zlib; do   # (zlib: only its headers)
    fetch "$t/src/externals/$m" "$(git config -f "$t/src/.gitmodules" "submodule.externals/$m.url")" "$(git -C "$t/src" ls-tree HEAD "externals/$m" | awk '{print $3}')"
done
for p in "$patches"/*.patch; do patch -d "$t/src" -p1 -s -t < "$p"; done
sed -i.orig 's|</usr/include/zlib.h>|<zlib.h>|' "$t/src/src/core/file_format/pkg.cpp"
rm -rf "$t/build"
cmake -S "$t/src" -B "$t/build" -G Ninja -DCMAKE_TOOLCHAIN_FILE="$ndk/build/cmake/android.toolchain.cmake" -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-30 \
    -DANDROID_STL=c++_static -DCMAKE_BUILD_TYPE=Release -DBUILD_PKG_QT_GUI=OFF -DCRYPTOPP_BUILD_TESTING=OFF \
    -DZLIB_LIBRARY="$llvm/sysroot/usr/lib/aarch64-linux-android/libz.a" -DZLIB_INCLUDE_DIR="$llvm/sysroot/usr/include" \
    -DCMAKE_EXE_LINKER_FLAGS=-Wl,-z,max-page-size=16384 > "$t/cmake.log" 2>&1 || { tail -20 "$t/cmake.log" >&2; exit 1; }
nice ninja -C "$t/build" ps4-pkg-tool > "$t/build.log" 2>&1 || { grep -E "error|FAILED" "$t/build.log" | head -20 >&2; exit 1; }
"$llvm/bin/llvm-strip" -o "$t/ps4-pkg-tool" "$t/build/ps4-pkg-tool"
echo "$stamp" > "$t/.done"
ls -l "$t/ps4-pkg-tool"
