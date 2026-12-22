#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Builds the graphics driver in the app: Mesa's Turnip (Vulkan for Adreno) with android/patches/turnip:
#   sotc_barycentric.py    VK_KHR_fragment_shader_barycentric. Without it the renderer needs a geometry shader for most of the picture.
#   sotc_second_queue.py   a second queue, for copies that should not wait for the frame
# Output: android/turnip/turnip-macadamia.zip (the format of libadrenotools). The first run downloads Mesa (about 340 MB on disk).
# Needs Homebrew's meson, ninja, bison and flex, python3, and the NDK of compiler/fetch-ndk.sh.
set -euo pipefail
cd -- "$(dirname -- "$0")/.."
MESA=fdae82f0e23f21a649e27f296b623be6304a87ef
patches=$PWD/android/patches/turnip t=$PWD/android/turnip
stamp="$MESA $(cat "$patches"/*.py "$patches"/*.c "$0" | shasum -a 256 | cut -c1-16)"
[[ ! -f $t/.done || $(<"$t/.done") != "$stamp" ]] || { echo "$t/turnip-macadamia.zip is up to date"; exit 0; }
compiler/fetch-ndk.sh > /dev/null
ndk=$PWD/compiler/.local-deps/android/ndk/android-ndk-r29/toolchains/llvm/prebuilt/darwin-x86_64/bin
mkdir -p "$t"
if [[ ! -d $t/mesa/.git ]]; then
    git init -q "$t/mesa"
    git -C "$t/mesa" fetch -q --depth 1 https://gitlab.freedesktop.org/mesa/mesa.git "$MESA"
fi
git -C "$t/mesa" checkout -qf "$MESA"
(cd "$t/mesa" && python3 "$patches/sotc_barycentric.py" && python3 "$patches/sotc_second_queue.py")
[[ -x $t/venv/bin/python3 ]] || { python3 -m venv "$t/venv"; "$t/venv/bin/pip" -q install mako pyyaml packaging; }
export PATH="$(brew --prefix bison)/bin:$(brew --prefix flex)/bin:$t/venv/bin:$PATH"
cat > "$t/cross.ini" <<INI
[binaries]
ar = '$ndk/llvm-ar'
c = ['$ndk/aarch64-linux-android33-clang', '-O2']
cpp = ['$ndk/aarch64-linux-android33-clang++', '-O2', '-fno-exceptions', '-fno-unwind-tables', '-fno-asynchronous-unwind-tables']
c_ld = 'lld'
cpp_ld = 'lld'
strip = '$ndk/llvm-strip'
pkg-config = ['/usr/bin/env', 'PKG_CONFIG_LIBDIR=/nonexistent', '$(command -v pkg-config || echo false)']
[built-in options]
cpp_link_args = ['-static-libstdc++', '-Wl,-z,max-page-size=16384']
[host_machine]
system = 'android'
cpu_family = 'aarch64'
cpu = 'armv8'
endian = 'little'
INI
rm -rf "$t/build"
# android-strict=false: do not hide the extensions that Android 13 does not know
meson setup "$t/build" "$t/mesa" --cross-file "$t/cross.ini" -Dbuildtype=release -Dplatforms=android -Dplatform-sdk-version=33 -Dandroid-stub=true -Dandroid-strict=false \
    -Dgallium-drivers= -Dvulkan-drivers=freedreno -Dvulkan-beta=true -Dfreedreno-kmds=kgsl -Degl=disabled > "$t/setup.log" 2>&1 || { tail -20 "$t/setup.log" >&2; exit 1; }
nice ninja -C "$t/build" src/freedreno/vulkan/libvulkan_freedreno.so > "$t/build.log" 2>&1 || { grep -E "error|FAILED" "$t/build.log" | head -20 >&2; exit 1; }
rm -rf "$t/package" "$t/turnip-macadamia.zip"
mkdir "$t/package"
"$ndk/llvm-strip" -o "$t/package/libvulkan_freedreno.so" "$t/build/src/freedreno/vulkan/libvulkan_freedreno.so"
cat > "$t/package/meta.json" <<JSON
{"schemaVersion": 1, "name": "Turnip for Macadamia", "description": "Mesa ${MESA:0:7} with barycentrics", "author": "Mesa, AjncSystem, Macadamia", "packageVersion": "1", "vendor": "Mesa", "driverVersion": "27.0.0-devel", "minApi": 31, "libraryName": "libvulkan_freedreno.so"}
JSON
(cd "$t/package" && zip -qX ../turnip-macadamia.zip meta.json libvulkan_freedreno.so)
echo "$stamp" > "$t/.done"
ls -l "$t/turnip-macadamia.zip"
