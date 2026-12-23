#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Builds macadamia-recomp for Android (ARM64, NDK r29) on an Apple Silicon Mac or on x86-64 Linux: the program that
# recompiles a game on the phone itself.
#   compiler/arm64/build-android.sh          everything
#   compiler/arm64/build-android.sh --llvm   only LLVM, the slow part (the release workflow keeps it between runs)
# Output: compiler/out/android/ with
#   macadamia-recomp   the compiler (needs only bionic's libc, libm and libdl; LLVM and LLD are inside)
#   bundle/            what the link of a recompiled library needs: x87 helpers, compiler builtins, stubs of libm and of the runtime
# Needs cmake, ninja, and an LLVM whose llvm-tblgen is version LLVM_VER: Homebrew's, or on Linux LLVM_BIN (scripts/ci-setup.sh installs one). The first run downloads about 1.2 GB into compiler/.local-deps
# and builds LLVM; later runs only build what changed. Follows arm64/build.sh and package-android.sh of the Bloodborne Android Rebuild Tool.
set -euo pipefail
cd -- "$(dirname -- "$0")/.."
root=$PWD deps=$PWD/.local-deps out=$PWD/out/android
LLVM_VER=23.1.8 LLVM_SHA=3c29e3e3f31b01df916fabbbf3590bb1901e6e88f96daa1891f9722a33916433
MIMALLOC_VER=3.6.0
API=30
SONAME=libmacadamia_cpu.so   # the default of --runtime-soname
case $(uname -sm) in
    "Darwin arm64") host=darwin-x86_64 tblgen=$(brew --prefix llvm)/bin JOBS=${JOBS:-$(($(sysctl -n hw.ncpu) - 2))} ;;
    "Linux x86_64") host=linux-x86_64 tblgen=${LLVM_BIN:-/usr/lib/llvm-${LLVM_VER%%.*}/bin} JOBS=${JOBS:-$(nproc)} ;;
    *) echo "this script is for Apple Silicon Macs and x86-64 Linux" >&2; exit 1 ;;
esac
[[ $("$tblgen/llvm-tblgen" --version) == *"version $LLVM_VER"* ]] || { echo "the LLVM in $tblgen is not $LLVM_VER: change LLVM_VER and LLVM_SHA in this script to match it" >&2; exit 1; }

./fetch-ndk.sh
ndk=$deps/android/ndk/android-ndk-r29
nbin=$ndk/toolchains/llvm/prebuilt/$host
toolchain=$ndk/build/cmake/android.toolchain.cmake
mkdir -p "$deps/dl" "$deps/src" out

llvm=$deps/src/llvm-project-$LLVM_VER.src
if [[ ! -d $llvm/llvm ]]; then
    f=$deps/dl/llvm-project-$LLVM_VER.src.tar.xz
    [[ -f $f ]] || curl -fL --no-progress-meter -C - -o "$f" "https://github.com/llvm/llvm-project/releases/download/llvmorg-$LLVM_VER/llvm-project-$LLVM_VER.src.tar.xz"
    echo "$LLVM_SHA  $f" | shasum -a 256 -c - >&2
    tar -xf "$f" -C "$deps/src" "llvm-project-$LLVM_VER.src/"{llvm,lld,cmake,third-party,libunwind,libc}
fi
mimalloc=$deps/src/mimalloc-$MIMALLOC_VER
if [[ ! -d $mimalloc ]]; then
    curl -fL --no-progress-meter -o "$deps/dl/mimalloc.tar.gz" "https://github.com/microsoft/mimalloc/archive/refs/tags/v$MIMALLOC_VER.tar.gz"
    tar -xf "$deps/dl/mimalloc.tar.gz" -C "$deps/src"
fi

# LLVM and LLD: only what the compiler links, only the AArch64 target. -ffp-contract=off keeps the floating point inside LLVM as it is on x86-64 PCs, so that
# every build of the compiler makes the same library.
lb=$deps/llvm-android
flags="-ffp-contract=off -g0"
if [[ ! -f $lb/.done-$LLVM_VER ]]; then
    nice cmake -S "$llvm/llvm" -B "$lb" -G Ninja -DCMAKE_TOOLCHAIN_FILE="$toolchain" -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-$API -DANDROID_STL=c++_static \
        "-DCMAKE_C_FLAGS=$flags" "-DCMAKE_CXX_FLAGS=$flags" -DCMAKE_BUILD_TYPE=Release -DLLVM_ENABLE_PROJECTS=lld -DLLVM_TARGETS_TO_BUILD=AArch64 \
        -DLLVM_NATIVE_TOOL_DIR="$tblgen" -DLLVM_HOST_TRIPLE=aarch64-unknown-linux-android$API -DLLVM_ENABLE_ZLIB=OFF -DLLVM_ENABLE_ZSTD=OFF -DLLVM_ENABLE_LIBXML2=OFF \
        -DLLVM_ENABLE_ASSERTIONS=OFF -DLLVM_ENABLE_PLUGINS=OFF -DLLVM_ENABLE_BINDINGS=OFF -DLLVM_ENABLE_Z3_SOLVER=OFF -DLLVM_INCLUDE_TESTS=OFF -DLLVM_INCLUDE_EXAMPLES=OFF \
        -DLLVM_INCLUDE_BENCHMARKS=OFF -DLLVM_INCLUDE_UTILS=OFF -DLLVM_INCLUDE_DOCS=OFF -DLLVM_BUILD_TOOLS=OFF -DLLD_BUILD_TOOLS=OFF \
        -DLLVM_FORCE_VC_REPOSITORY=https://github.com/llvm/llvm-project -DLLVM_FORCE_VC_REVISION=llvmorg-$LLVM_VER > out/llvm-android.log 2>&1 || { tail -30 out/llvm-android.log >&2; exit 1; }
    nice cmake --build "$lb" -j "$JOBS" --target lldELF lldCommon LLVMAArch64CodeGen LLVMAArch64AsmParser LLVMOrcJIT LLVMPasses LLVMIRReader LLVMLTO LLVMDTLTO LLVMObject \
        LLVMTargetParser LLVMOption LLVMBinaryFormat LLVMProfileData LLVMDebugInfoDWARF >> out/llvm-android.log 2>&1 || { grep -E "error:|FAILED" out/llvm-android.log | head -20 >&2; exit 1; }
    touch "$lb/.done-$LLVM_VER"
fi
[[ ${1-} != --llvm ]] || exit 0

fex=$root/out/recomp-fex
[[ -f $fex/FEXCore/CMakeLists.txt ]] || ./fetch-fex.sh "$root/third_party/FEX" "$fex"
b=$root/out/build-android
nice cmake -S . -B "$b" -G Ninja -DFEX_SOURCE_DIR="$fex" -DBB_RECOMP_TOOLCHAIN_FILE="$toolchain" -DBB_ANDROID_PLATFORM=android-$API -DBB_RECOMP_BUNDLED=ON -DBB_RECOMP_NO_X86=ON \
    -DBB_RECOMP_LLVM_DIR="$lb/lib/cmake/llvm" "-DBB_RECOMP_LLD_INCLUDE=$llvm/lld/include;$lb/tools/lld/include" -DBB_RECOMP_MIMALLOC_DIR="$mimalloc" -DBB_RECOMP_MARCH=armv8-a \
    -DBB_RECOMP_JOBS="$JOBS" > out/recomp-android.log 2>&1 || { tail -30 out/recomp-android.log >&2; exit 1; }
nice cmake --build "$b" >> out/recomp-android.log 2>&1 || { grep -E "error:|FAILED|undefined" out/recomp-android.log | head -30 >&2; exit 1; }

mkdir -p "$out/bundle"
"$nbin/bin/llvm-strip" -o "$out/macadamia-recomp" "$b/macadamia-recomp"
target=--target=aarch64-linux-android$API
"$nbin/bin/clang" $target -O2 -fPIC -fvisibility=hidden -fno-stack-protector -ffp-contract=off -c helpers/bbr_x87_all.c -o "$out/bundle/helpers-aarch64.o"
"$nbin/bin/clang" $target -shared -nostdlib -Wl,-soname,$SONAME -x c /dev/null -o "$out/bundle/runtime-stub.so"
cp "$nbin/sysroot/usr/lib/aarch64-linux-android/$API/libm.so" "$out/bundle/"
cp "$nbin"/lib/clang/*/lib/linux/libclang_rt.builtins-aarch64-android.a "$out/bundle/"
needed=$("$nbin/bin/llvm-readelf" -d "$out/macadamia-recomp" | sed -n 's/.*Shared library: \[\(.*\)\]/\1/p' | sort | tr '\n' ' ')
[[ $needed == "libc.so libdl.so libm.so " ]] || { echo "macadamia-recomp needs unexpected libraries: $needed" >&2; exit 1; }
ls -l "$out" "$out/bundle"
