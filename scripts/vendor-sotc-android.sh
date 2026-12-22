#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Puts a version of ShadowOfTheColossus-Android on the branch vendor/sotc-android, without the parts that may not be in this repository:
#   scripts/vendor-sotc-android.sh <commit>
# Then: git subtree merge --prefix=android vendor/sotc-android   (the first time: git subtree add)
# Nothing in the working tree changes. The upstream's own history is not kept, because it holds artwork of the game.
set -euo pipefail
cd -- "$(dirname -- "$0")/.."
url=https://github.com/AjncSystem/ShadowOfTheColossus-Android.git
branch=refs/heads/vendor/sotc-android
[[ ${1-} ]] || { sed -n '3,6p' "$0"; exit 2; }
git fetch -q --no-tags "$url" "$1"
commit=$(git rev-parse FETCH_HEAD)

keep=(app cmake gradle patches tests .clang-format LICENSE build.gradle gradle.properties gradlew settings.gradle)
drop=(
    # Artwork of the game
    app/src/main/res app/src/main/res-src
    # The software mixer from HayatoG/tlg_pc, marked "GPL-2.0" without "or later": it cannot be combined with GPL-3.0
    app/src/main/cpp/runtime/runtime_ngs2.c
    # Replaces the app with the upstream's releases
    app/src/main/java/io/github/ajncsystem/sotc/Updater.java
    # Launcher tests and translations of the upstream's launcher
    app/src/androidTest app/src/main/assets
)
GIT_INDEX_FILE=$(mktemp -d)/index
export GIT_INDEX_FILE
git read-tree --empty
for path in "${keep[@]}"; do git ls-tree -r "$commit" -- "$path"; done | git update-index --index-info
git rm -rq --cached --ignore-unmatch -- "${drop[@]}"
tree=$(git write-tree)
parent=$(git rev-parse -q --verify "$branch" || true)
[[ $parent && $(git rev-parse "$parent^{tree}") == "$tree" ]] && { echo "no change"; exit 0; }
new=$(git commit-tree "$tree" ${parent:+-p "$parent"} -m "ShadowOfTheColossus-Android ${commit:0:7}, without the parts left out by scripts/vendor-sotc-android.sh

By AjncSystem and contributors, GPL-2.0-or-later. $url
Upstream commit $commit ($(git log -1 --format=%cs "$commit"))")
git update-ref "$branch" "$new"
git log -1 --stat --format='%h %s' "$branch" | tail -1
