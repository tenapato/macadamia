#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Installs what the build needs on Ubuntu 24.04, x86-64: for the release workflow (.github/workflows/release.yml), on a machine that starts empty.
#   scripts/ci-setup.sh build     to build and test the app
#   scripts/ci-setup.sh publish   only to sign it and make the GitHub release
# Not for the Mac: README.md has the Homebrew commands.
set -euo pipefail
[[ $(uname -sm) == "Linux x86_64" && $(. /etc/os-release; echo "$VERSION_CODENAME") == noble ]] || { echo "ci-setup.sh is for Ubuntu 24.04 on x86-64" >&2; exit 1; }
kind=${1-}
[[ $kind == build || $kind == publish ]] || { sed -n '3,6p' "$0"; exit 2; }
LLVM=23                         # the major version of LLVM_VER in compiler/arm64/build-android.sh
GLSLANG=16.7.0 GLSLANG_COMMIT=d1af4663be4afac702c852479b233a93272165b9
SDK_TOOLS=17093898 SDK_TOOLS_SHA1=004febf4fc1c08a429c3a8bb9811ce5b48c69652

work=$(mktemp -d)   # (left behind: the machine is thrown away after the job)
setenv() { export "$1=$2"; [[ ! ${GITHUB_ENV-} ]] || echo "$1=$2" >> "$GITHUB_ENV"; }
export DEBIAN_FRONTEND=noninteractive
apt() { sudo -E apt-get -qq -o DPkg::Lock::Timeout=120 -o Acquire::Retries=3 "$@" > "$work/apt.log" 2>&1 || { tail -30 "$work/apt.log" >&2; exit 1; }; }

apt update
if [[ $kind == publish ]]; then
    apt install -y --no-install-recommends ca-certificates curl gh git openjdk-21-jre-headless perl unzip
else
    apt install -y --no-install-recommends ca-certificates cmake curl g++ g++-aarch64-linux-gnu git gpg libzstd-dev ninja-build openjdk-21-jdk-headless patch perl pkg-config \
        python3 python3-setuptools qemu-user-static unzip xz-utils zip zlib1g-dev
    curl -fsSL --retry 3 https://apt.llvm.org/llvm-snapshot.gpg.key -o "$work/llvm.asc"
    gpg --batch --quiet --show-keys --with-colons "$work/llvm.asc" 2> /dev/null | grep '^fpr:.*:6084F3CF814B57C1CF12EFD515CF4D18AF4F7421:' > /dev/null || { echo "this is not the key of apt.llvm.org" >&2; exit 1; }
    sudo install -D -m 644 "$work/llvm.asc" /etc/apt/keyrings/llvm.asc
    echo "deb [signed-by=/etc/apt/keyrings/llvm.asc] https://apt.llvm.org/noble/ llvm-toolchain-noble-$LLVM main" | sudo tee /etc/apt/sources.list.d/llvm.list > /dev/null
    apt update
    apt install -y --no-install-recommends "clang-$LLVM" "lld-$LLVM" "llvm-$LLVM" "llvm-$LLVM-dev"
    setenv LLVM_BIN "/usr/lib/llvm-$LLVM/bin"

    # The version the Mac uses: Ubuntu's own is older, and would make other shaders.
    if ! glslangValidator --version 2> /dev/null | grep -F "$GLSLANG" > /dev/null; then
        git init -q "$work/glslang"
        git -C "$work/glslang" fetch -q --depth 1 https://github.com/KhronosGroup/glslang.git "$GLSLANG_COMMIT"
        git -C "$work/glslang" checkout -q FETCH_HEAD
        cmake -S "$work/glslang" -B "$work/glslang/build" -G Ninja -DCMAKE_BUILD_TYPE=Release -DENABLE_OPT=OFF -DGLSLANG_TESTS=OFF > /dev/null
        cmake --build "$work/glslang/build" > "$work/glslang.log" 2>&1 || { grep -vE '^\[[0-9]+/[0-9]+\] (Building|Linking)' "$work/glslang.log" | head -40 >&2; exit 1; }
        sudo install "$work/glslang/build/StandAlone/glslang" /usr/local/bin/glslangValidator
    fi
    glslangValidator --version | sed -n 1p
fi

setenv JAVA_HOME /usr/lib/jvm/java-21-openjdk-amd64
setenv ANDROID_HOME "$HOME/android-sdk"
sdkmanager=$ANDROID_HOME/cmdline-tools/latest/bin/sdkmanager
if [[ ! -x $sdkmanager ]]; then
    curl -fsSL --retry 3 -o "$work/tools.zip" "https://dl.google.com/android/repository/commandlinetools-linux-${SDK_TOOLS}_latest.zip"
    echo "$SDK_TOOLS_SHA1  $work/tools.zip" | sha1sum -c - > /dev/null
    unzip -q "$work/tools.zip" -d "$work"
    mkdir -p "$ANDROID_HOME/cmdline-tools"
    mv "$work/cmdline-tools" "$ANDROID_HOME/cmdline-tools/latest"
fi
# The unit tests need Robolectric, hundreds of MB: from Google's copy of Maven Central, because Maven Central refuses a machine that asks too often (error 429).
if [[ $kind == build ]]; then
    mkdir -p ~/.gradle/init.d
    cat > ~/.gradle/init.d/robolectric-mirror.gradle <<'GRADLE'
def mirror = 'https://maven-central.storage-download.googleapis.com/maven2/'
beforeSettings { settings ->   // before the project's own repositories: asked first
    settings.dependencyResolutionManagement.repositories.maven {
        name = 'MavenCentralMirror'
        url = mirror
        content { includeGroupByRegex 'org\\.robolectric.*' }
    }
}
allprojects { tasks.withType(Test).configureEach { systemProperty 'robolectric.dependency.repo.url', mirror } }   // what Robolectric gets by itself while testing
GRADLE
fi

packages=("build-tools;35.0.0")
[[ $kind == publish ]] || packages+=("platforms;android-36" "ndk;28.2.13676358" "cmake;3.31.5")
(set +o pipefail; yes | "$sdkmanager" --licenses > /dev/null 2>&1)
"$sdkmanager" "${packages[@]}" > "$work/sdk.log" 2>&1 || { tail -20 "$work/sdk.log" >&2; exit 1; }
df -h "$HOME" | tail -1
