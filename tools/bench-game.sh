#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Measures the frame rate of Shadow of the Colossus in front of the Shrine, with nobody touching the controls, on the connected device:
#   tools/bench-game.sh [-s <screenshot.png>] [NAME=value ...]      the renderer's environment variables, over the app's own
# Needs the game in the app, but no save: "nointro" makes the game start in the world by itself (this heavy scene) and leave its saves alone. It does not
# look for them, so after Quit Game its title menu has no Continue. Test saves without "nointro". Prints the average of the last 10 s, thread and GPU load.
set -euo pipefail
app=io.github.tenapato.macadamia dir=/sdcard/Android/data/io.github.tenapato.macadamia/files
shot=
[[ ${1-} != -s ]] || { shot=$2; shift 2; }
adb shell "am force-stop $app"
printf '%s\n' 'SOTC_CVARS=doIndexBufferCulling=0 doSunShadowIndexBufferCulling=0 skipSplash=1 nointro' "$@" | adb shell "cat > $dir/env.txt"
trap 'adb shell "rm -f /sdcard/Android/data/io.github.tenapato.macadamia/files/env.txt" < /dev/null' EXIT
adb shell "am start -n $app/.HomeActivity --ez play true" > /dev/null
sleep "${BOOT:-24}"
for _ in 1 2; do adb shell input swipe 1680 722 1680 722 180; sleep 4; done     # the on-screen cross: starts the game
sleep "${SETTLE:-16}"   # the area loads, and new shaders are compiled
pid=$(adb shell "pidof $app:game" < /dev/null) || { echo "the game stopped: $*"; exit 1; }
cpu() { adb shell "for t in /proc/$pid/task/*; do echo \$(cat \$t/comm | tr ' ' _) \$(cut -d')' -f2 \$t/stat | cut -d' ' -f13,14); done" < /dev/null; }
before=$(cpu)
busy=0; for _ in 1 2 3 4 5; do b=$(adb shell cat /sys/class/kgsl/kgsl-3d0/gpu_busy_percentage < /dev/null | tr -dc 0-9); busy=$((busy + b)); sleep 2.8; done
after=$(cpu)
[[ -z $shot ]] || adb exec-out screencap -p > "$shot"
# The last 10 values: a longer load at the start must not count (the loading screen runs at 30).
adb shell "grep 'SCREEN FPS' $dir/user/last_run.log | tail -10 | awk '{s+=\$NF;n++; if (!m || \$NF<m) m=\$NF; if (\$NF>x) x=\$NF} END {printf \"%.1f FPS (%d-%d)  \", s/n, m, x}'"
echo "GPU $((busy / 5))%  $*"
paste -d' ' <(echo "$before") <(echo "$after") | awk '$1==$4 {d=($5+$6-$2-$3)/14.5; if (d>4) printf "    %-16s %3.0f%%\n", $1, d}' | sort -k2 -rn | head -"${THREADS:-7}"
adb shell "am force-stop $app"
