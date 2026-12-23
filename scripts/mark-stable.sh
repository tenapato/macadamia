#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Marks a released version as stable, after a test on a device. Releases start as pre-releases, which the builder could not test on a device.
#   scripts/mark-stable.sh <version>         for example 0.6.0, with the phone connected
#   scripts/mark-stable.sh <version> --yes   you tried that version by hand already: do not ask
# It installs the released APK on the phone (your games and saves stay), runs the app's own checks, and asks about your own test. Then it makes
# the release the latest stable one, and its notes say on which device it was tested.
set -euo pipefail
cd -- "$(dirname -- "$0")/.."
version=${1-} tag=v${1-} repo=tenapato/macadamia
[[ $version =~ ^[0-9]+\.[0-9]+\.[0-9]+$ && ( $# == 1 || ( $# == 2 && $2 == --yes ) ) ]] || { sed -n '3,7p' "$0"; exit 2; }
die() { echo "mark-stable: $*" >&2; exit 1; }

state=$(gh release view "$tag" -R "$repo" --json isDraft,isPrerelease --jq 'if .isDraft then "draft" elif .isPrerelease then "pre-release" else "stable" end') || die "there is no release $tag"
[[ $state == pre-release ]] || die "$tag is a $state release already, not a pre-release"
[[ $(adb get-state 2> /dev/null) == device ]] || die "no phone: connect it with USB debugging on"
device=$(adb shell getprop ro.product.model | tr -d '\r')

out=$(mktemp -d)
gh release download "$tag" -R "$repo" --dir "$out" --pattern "macadamia-$version.apk" --pattern SHA256SUMS --pattern '*.zip'
(cd "$out" && shasum -a 256 -c SHA256SUMS)
android/check.sh "$out/macadamia-$version.apk" || die "the checks failed on the $device: $tag stays a pre-release"
if [[ ${2-} != --yes ]]; then
    read -r -p "Macadamia $version is now on the $device. Try a game. Does it work? [y/N] " answer
    [[ $answer == [yY]* ]] || die "$tag stays a pre-release"
fi

# The notes without their old "Tests" part (scripts/release.sh writes it), and a new one.
gh release view "$tag" -R "$repo" --json body --jq .body | tr -d '\r' | sed '/^\*\*Tests\*\*$/,$d' > "$out/notes.md"
printf '\n**Tests**\n\nTested on a device after its release: the app'\''s own checks passed on the %s, and it was tried by hand.\n' "$device" >> "$out/notes.md"
# "Latest" is the highest stable version, also when an older one is marked later.
latest=$(gh release list -R "$repo" --exclude-drafts --exclude-pre-releases --limit 100 --json tagName --jq '.[].tagName' | cat - <(echo "$tag") | sort -V | tail -1)
[[ $latest == "$tag" ]] && is_latest=true || is_latest=false
gh release edit "$tag" -R "$repo" --prerelease=false --latest=$is_latest --notes-file "$out/notes.md"
echo "$tag is stable now$([[ $is_latest == true ]] && echo ", and the latest version" || echo "; $latest stays the latest version")."
