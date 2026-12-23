#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copies the licence of everything that is linked into a release, or shipped with it:
#   scripts/licenses.sh compiler <folder>   the recompiler for Android
#   scripts/licenses.sh app <folder>        the app, which has the recompiler inside
set -euo pipefail
cd -- "$(dirname -- "$0")/.."
kind=$1 to=$2
mkdir -p "$to"
deps=compiler/.local-deps fex=compiler/out/recomp-fex
version() { sed -n "s/^$1=\([^ ]*\).*/\1/p" compiler/arm64/build-android.sh; }
llvm=$deps/src/llvm-project-$(version LLVM_VER).src
cp "$fex/LICENSE" "$to/FEX.txt"
for lib in cephes fmt tiny-json unordered_dense xxhash; do cp "$fex/External/$lib/LICENSE" "$to/$lib.txt"; done
cp "$llvm/llvm/LICENSE.TXT" "$to/LLVM.txt"
cp "$llvm/lld/LICENSE.TXT" "$to/LLD.txt"
cp "$deps/src/mimalloc-$(version MIMALLOC_VER)/LICENSE" "$to/mimalloc.txt"
cp "$deps/android/ndk/android-ndk-r29/NOTICE" "$to/Android-NDK.txt"
cp "$deps/android/ndk/android-ndk-r29/NOTICE.toolchain" "$to/Android-NDK-toolchain.txt"
[[ $kind == app ]] || exit 0

cp android/licenses/Macadamia-Turnip.txt "$to/Macadamia-Turnip.txt"
cp android/pkg-tool/src/LICENSE "$to/ps4-pkg-tools.txt"
cp android/pkg-tool/src/externals/cryptopp/License.txt "$to/CryptoPP.txt"
ext=android/externals gpu=android/app/src/main/cpp/gpu
cp android/LICENSE "$to/ShadowOfTheColossus-Android.txt"
cp "$gpu/shadps4/LICENSE" "$to/shadPS4.txt"
cp "$ext/SDL/LICENSE.txt" "$to/SDL.txt"
cp "$ext/libadrenotools/LICENSE" "$to/libadrenotools.txt"
cp "$ext/libadrenotools/lib/linkernsbypass/LICENSE" "$to/linkernsbypass.txt"
cp "$ext/third_party/LibAtrac9/LICENSE" "$to/LibAtrac9.txt"
cp "$ext/ext-boost/LICENSE_1_0.txt" "$to/Boost.txt"
cp "$ext/zydis/LICENSE" "$to/Zydis.txt"
cp "$ext/zydis/dependencies/zycore/LICENSE" "$to/Zycore.txt"
cp "$ext/Vulkan-Headers/LICENSE.md" "$to/Vulkan-Headers.txt"
cp "$ext/VulkanMemoryAllocator/LICENSE.txt" "$to/VulkanMemoryAllocator.txt"
cp "$ext/robin-map/LICENSE" "$to/robin-map.txt"
cp "$ext/FEX/External/rpmalloc/LICENSE" "$to/rpmalloc.txt"
cp "$ext/FEX/External/range-v3/LICENSE.txt" "$to/range-v3.txt"
cp "$ext/FEX/Source/Common/cpp-optparse/LICENSE" "$to/cpp-optparse.txt"
sed -n '1,/ \*\*\**\//p' "$gpu/third_party/gcn/include/gcn/si_ci_vi_merged_offset.h" > "$to/AMD-headers.txt"
tail -40 "$gpu/third_party/stb/stb_image.h" > "$to/stb.txt"
cp "$gpu/third_party/fonts/LICENSE-DejaVu.txt" "$to/DejaVu.txt"
cp "$gpu/third_party/half/LICENSE.txt" "$to/half.txt"
cp "$gpu/third_party/imgui/LICENSE.txt" "$to/imgui.txt"
cp "$gpu/third_party/magic_enum/LICENSE" "$to/magic_enum.txt"
cp "$gpu/third_party/miniz/LICENSE" "$to/miniz.txt"
cp "$gpu/third_party/sirit/LICENSE.txt" "$to/sirit.txt"
cp "$gpu/third_party/sirit/externals/SPIRV-Headers/LICENSE" "$to/SPIRV-Headers.txt"
