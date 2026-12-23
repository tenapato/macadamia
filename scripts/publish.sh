#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# The last step of a release: takes the folder scripts/release.sh made (build/release/v<version>), checks that the APK has the release key's
# signature, and creates the GitHub release with its tag.
#   scripts/publish.sh [--dry-run] <folder>    --dry-run stops before GitHub
# With MACADAMIA_KEYSTORE_FILE and MACADAMIA_KEYSTORE_PASSWORD it signs the APK first: the release workflow builds with a throwaway key,
# so that only this script ever sees the real one.
set -euo pipefail
dry=0
[[ ${1-} != --dry-run ]] || { dry=1; shift; }
[[ -d ${1-} ]] || { sed -n '3,7p' "$0"; exit 2; }
out=$(cd -- "$1" && pwd)
cd -- "$(dirname -- "$0")/.."
die() { [[ ! ${GITHUB_ACTIONS-} ]] || echo "::error::$*"; echo "publish: $*" >&2; exit 1; }
say() { echo "$*"; [[ ! ${GITHUB_STEP_SUMMARY-} ]] || echo "$*" >> "$GITHUB_STEP_SUMMARY"; }
# The certificate of the releases (public: it is in each APK). Android refuses an update signed with another one.
CERTIFICATE=edecf83e63c26712649b65c10d4948f8297d76b214d3f027c54887ca5776f72c

version=$(<VERSION)
tag=v$version
apk=macadamia-$version.apk
zip=macadamia-recomp-$version-android-arm64.zip
commit=$(git rev-parse HEAD)
[[ $(uname -s) != Darwin ]] || export JAVA_HOME=${JAVA_HOME_21:-$(brew --prefix openjdk@21)/libexec/openjdk.jdk/Contents/Home}
apksigner=${ANDROID_HOME:-$HOME/Library/Android/sdk}/build-tools/35.0.0/apksigner

if [[ ${MACADAMIA_KEYSTORE_FILE-} ]]; then
    [[ ${MACADAMIA_KEYSTORE_PASSWORD-} ]] || die "MACADAMIA_KEYSTORE_PASSWORD is empty"
    # (signature scheme v2, as Gradle makes it on the Mac)
    "$apksigner" sign --v2-signing-enabled true --v3-signing-enabled false --v4-signing-enabled false --ks "$MACADAMIA_KEYSTORE_FILE" --ks-key-alias macadamia --ks-pass env:MACADAMIA_KEYSTORE_PASSWORD "$out/$apk"
fi
found=$("$apksigner" verify --print-certs "$out/$apk" | sed -n 's/^Signer #1 certificate SHA-256 digest: //p')
[[ $found == "$CERTIFICATE" ]] || die "the APK is not signed with the release key (its certificate is ${found:-missing})"
(cd "$out" && shasum -a 256 "$apk" "$zip" > SHA256SUMS && cat SHA256SUMS)
say "$apk is signed with the release key."

((!dry)) || { say "Dry run: Macadamia $version is ready, and not published."; exit 0; }
git fetch -q origin main
git merge-base --is-ancestor "$commit" FETCH_HEAD || die "$commit is not on main"
existing=$(git ls-remote --tags origin "refs/tags/$tag")
[[ ! $existing ]] || { say "Not published: $tag exists already, and it stays as it is."; exit 0; }
# gh uploads into a draft and publishes it last: a failure leaves no half release, and no tag.
url=$(gh release create "$tag" --target "$commit" --prerelease --title "Macadamia $version" --notes-file "$out/notes.md" "$out/$apk" "$out/$zip" "$out/SHA256SUMS")
say "Released: $url"
