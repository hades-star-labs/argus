#!/bin/sh
# Pulls every APK of the installed game from the phone into /out, and its version code into /out/build. Read-only on
# the phone. Runs in the adb image. Usage: pull.sh <phone ip>:<wireless debugging port>
set -e
package=com.ParallelSpace.Cerberus2
adb connect "$1"
adb -s "$1" wait-for-device
build=$(adb -s "$1" shell dumpsys package $package | tr -d '\r' | sed -n 's/.*versionCode=\([0-9]*\).*/\1/p' | head -1)
[ -n "$build" ] || { echo "the game is not installed on $1"; exit 1; }
adb -s "$1" shell pm path $package | tr -d '\r' | sed 's/^package://' | while read -r apk; do
  adb -s "$1" pull "$apk" /out/ < /dev/null
done
echo "$build" > /out/build
