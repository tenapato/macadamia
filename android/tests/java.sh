#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Tests the app's Java code that needs no Android, on the computer.
set -euo pipefail
cd -- "$(dirname -- "$0")/../.."
[[ $(uname -s) != Darwin ]] || JAVA_HOME=${JAVA_HOME_21:-$(brew --prefix openjdk@21)/libexec/openjdk.jdk/Contents/Home}
out=build/app-tests/java
rm -rf $out
"$JAVA_HOME/bin/javac" -d $out android/app/src/main/java/io/github/tenapato/macadamia/TouchButtons.java android/tests/TouchButtonsTest.java
"$JAVA_HOME/bin/java" -cp $out io.github.tenapato.macadamia.TouchButtonsTest
