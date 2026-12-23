#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Tests "Save a copy" and "Restore" (SaveCopy.java) on the computer: damaged and wrong files, no space, a stop at every step, and a round trip with saves
# that the runtime's own code writes and reads. Needs a JDK 17 or later and a C compiler.
set -euo pipefail
cd -- "$(dirname -- "$0")/../.."
if [[ $(uname -s) == Darwin && ! ${JAVA_HOME-} ]]; then JAVA_HOME=${JAVA_HOME_21:-$(brew --prefix openjdk@21)/libexec/openjdk.jdk/Contents/Home}; fi
: "${JAVA_HOME:?}"
# The builder has no locale, and then Java on Linux only takes ASCII file names. Android always uses UTF-8 for them, and so does a Mac.
[[ $(uname -s) == Darwin ]] || export LC_ALL=C.UTF-8
out=build/saves-tests
rm -rf "$out"
mkdir -p "$out"
"$JAVA_HOME/bin/javac" --release 17 -encoding UTF-8 -d "$out/classes" android/app/src/main/java/io/github/tenapato/macadamia/SaveCopy.java android/tests/SaveCopyTest.java
java() { "$JAVA_HOME/bin/java" -ea -cp "$out/classes" io.github.tenapato.macadamia.SaveCopyTest "$@"; }

# An uninstall and a new installation: the user folder is deleted, and only the copy is left.
reinstall() {
    ${CC:-cc} -std=gnu11 -O1 -w -o "$out/runtime" android/tests/saves_runtime.c -lpthread
    local user=$out/phone/user id=CUSA00001
    mkdir -p "$user"
    "$out/runtime" make "$user" $id > /dev/null
    show() { "$out/runtime" show "$user" $id | grep -v '^Runtime:'; }   # without the runtime's log
    show > "$out/before.txt"
    java copy "$user" $id "$out/copy.zip"
    rm -rf "$out/phone"
    sleep 2   # the restored files must not get the time of now
    java restore "$user" $id "$out/copy.zip"
    show > "$out/after.txt"
    grep -q '^3 saves' "$out/before.txt"
    [[ $(grep -m 1 '^SAVE' "$out/before.txt") == SAVE01:*"backup there" ]]
    grep -q '^memory: memory$' "$out/before.txt"
    diff "$out/before.txt" "$out/after.txt"
    echo "saves: the runtime sees the same saves after deleting everything and restoring the copy"
}

# The parts do not depend on each other.
java damaged & damaged=$!
java rest & rest=$!
(reinstall) & reinstall=$!
failed=0
for part in $damaged $rest $reinstall; do wait "$part" || failed=1; done
((!failed)) || { echo "saves: FAILED" >&2; exit 1; }
