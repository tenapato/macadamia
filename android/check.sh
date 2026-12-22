#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Runs the app's own checks on the connected device and prints the results; the exit status is 0 when all pass.
#   android/check.sh [<apk>]    installs the APK first when one is given
# The renderer is checked with the driver that is chosen in the app.
set -euo pipefail
app=io.github.tenapato.macadamia
dir=/sdcard/Android/data/$app/files/checks
[[ ! ${1-} ]] || adb install -r "$1" > /dev/null
adb shell "am force-stop $app"
adb shell "rm -f '${dir:?}'/*.txt"   # results of an earlier run
adb shell "am start -n $app/.HomeActivity --ez checks true" > /dev/null
file() { adb shell "cat $dir/$1.txt 2> /dev/null" < /dev/null || true; }
for ((i = 0; i < 40; ++i)); do
    sleep 1
    grep -qE '^(ready|failed)' <<< "$(file renderer)" && break
    # the game process ended, or never started after the recompiler's result
    if ((i > 5)) && [[ $(file recompiler) && ! $(adb shell "pidof $app:game" < /dev/null) ]]; then sleep 1; break; fi
done
failed=0
result() { if [[ $2 ]]; then echo "ok    app, $1  ($3)"; else echo "FAIL  app, $1  ($3)"; failed=1; fi; }
has() { grep -qE "$1" <<< "$2" && echo yes || true; }
recompiler=$(file recompiler | head -1) cpu=$(file cpu) frames=$(file frames) vulkan=$(file vulkan) renderer=$(file renderer)
driver=$(sed -n 's/^GPU driver loaded: //p' <<< "$vulkan" | sed 's/ \[.*//')
result recompiler "$(has '^PASS' "$recompiler")" "${recompiler#* }"
result 'processor (JIT)' "$(has '^M1 OK' "$cpu")" "$(grep -c '\[PASS\]' <<< "$cpu") tests passed"
result graphics "$([[ $(has '^failed 0' "$frames") && $(has '^done' "$frames") ]] && echo yes)" "$(tr '\n' ' ' <<< "$frames")"
result 'game renderer' "$(has '^ready' "$renderer")" "${driver:-no driver}"
exit $failed
