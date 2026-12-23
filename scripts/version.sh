#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# The version rules, in one place. The version is in the file VERSION; its notes are its section of CHANGELOG.md.
#   scripts/version.sh notes          prints the notes of the version
#   scripts/version.sh check [<ref>]  for a pull request into <ref> (default origin/main): fails when the app changed and the version or its notes did not
#   scripts/version.sh main           for a push to main: is this version released already?
# A build script or a test that goes with the app needs no new version when a commit message has a line
#   No-release: <reason>
# That does not work for the app's own code: every change of it is a new version.
# In GitHub Actions the results are also written as the outputs "build" and "release".
set -euo pipefail
cd -- "$(dirname -- "$0")/.."
die() { [[ ! ${GITHUB_ACTIONS-} ]] || echo "::error::$*"; echo "version: $*" >&2; exit 1; }
say() { echo "$*"; [[ ! ${GITHUB_STEP_SUMMARY-} ]] || echo "$*" >> "$GITHUB_STEP_SUMMARY"; }
output() { [[ ! ${GITHUB_OUTPUT-} ]] || echo "$1=$2" >> "$GITHUB_OUTPUT"; }
notes() { awk -v v="$version" '/^## /{on = ($2 == v); next} on' CHANGELOG.md; }
has_notes() { [[ $(notes) == *[![:space:]]* ]]; }
released() { local tag; tag=$(git ls-remote --tags origin "refs/tags/v$version") || die "cannot ask GitHub for its tags"; [[ $tag ]]; }

# File names on stdin. Text: nothing to build. Tools: worth a test build, but not part of the app.
is_text='(^|/)[^/]*\.md$|^docs/|^LICENSE$|^\.git(ignore|attributes)$|^\.githooks/'
is_tool='^\.github/|^scripts/|^tools/|^android/tests/|^android/check\.sh$'
is_code='^android/(app|externals|patches)/|^android/(about\.txt|build\.gradle|fetch-turnip\.sh)$|^compiler/(src|helpers|third_party)/'
not_text() { grep -vE "$is_text" || true; }
app_only() { grep -vE "$is_text|$is_tool" || true; }

version=$(<VERSION)
[[ $version =~ ^(0|[1-9][0-9]*)\.(0|[1-9][0-9]?)\.(0|[1-9][0-9]?)$ ]] || die "VERSION must be three numbers like 0.6.0, the last two below 100, not \"$version\""

case ${1-} in
notes)
    has_notes || die "CHANGELOG.md has no section \"## $version\" with text in it"
    notes
    ;;
check)
    base=${2:-origin/main}
    changed=$(git diff --name-only "$base...HEAD")
    old=$(git show "$base:VERSION")
    app=$(app_only <<< "$changed")
    if [[ $version != "$old" ]]; then
        [[ $(printf '%s\n' "$old" "$version" | sort -V | tail -1) == "$version" ]] || die "VERSION goes back from $old to $version"
        ! released || die "v$version is released already: take a higher number in VERSION"
        has_notes || die "CHANGELOG.md has no section \"## $version\" with text in it"
        say "Merging this releases **Macadamia $version**."
    elif [[ $app ]]; then
        reason=$(git log --format=%B "$base..HEAD" | sed -n 's/^No-release: *\([^ ].*\)/\1/p' | paste -sd ';' - | sed 's/;/; /g')
        code=$(grep -E "$is_code" <<< "$app" || true)
        [[ ! $code ]] || die "the app changed, but VERSION is still $old. Raise it and add its section to CHANGELOG.md. Changed: $(sed -n 1,5p <<< "$code" | tr '\n' ' ')"
        [[ $reason ]] || die "files that go with the app changed, but VERSION is still $old. Raise it and add its section to CHANGELOG.md, or put a line \"No-release: <reason>\" in a commit message. Changed: $(sed -n 1,5p <<< "$app" | tr '\n' ' ')"
        say "Merging this makes no release: $reason"
    else
        say "Merging this makes no release: the app did not change."
    fi
    if [[ $version != "$old" || $(not_text <<< "$changed") ]]; then output build true; else output build false; fi
    output release false
    ;;
main)
    if released; then
        say "No release: v$version exists already, and it stays as it is."
        git fetch -q --no-tags origin "refs/tags/v$version"
        app=$(git diff --name-only FETCH_HEAD HEAD | app_only)
        [[ ! $app ]] || say "Files of the app that changed since v$version: $(grep -c . <<< "$app"). They come with the next version."
        output build false
        output release false
    else
        has_notes || die "CHANGELOG.md has no section \"## $version\" with text in it"
        say "Releasing **Macadamia $version**."
        output build true
        output release true
    fi
    ;;
*)
    sed -n '3,10p' "$0"
    exit 2
    ;;
esac
