#!/bin/bash
# Installs the APK on the running emulator, plays the test ROM and takes screenshots.
set -eu
apk=$1
here=$(cd "$(dirname "$0")" && pwd)
out=test-output
app=org.fceux.android
mkdir -p "$out"
rm -f "$out/passed"

shot() { sleep "${2:-2}"; adb exec-out screencap -p > "$out/$1.png"; }
alive() { adb shell pidof $app > /dev/null || { echo "FCEUX is not running: $1"; exit 1; }; }
save_log() { adb logcat -d > "$out/logcat.txt" || true; }
# Small copies go into the job log, to look at a run without downloading the artifact
finish()
{
  save_log
  echo "=== log of the app"
  grep -E " (fceux|Qt|QtCore|SDL|SDL/APP|AndroidRuntime|DEBUG) *:|libfceux" "$out/logcat.txt" | cut -c1-220 | tail -150 || true
  for f in "$out"/*.png; do
    echo "=== image $(basename "$f")"
    convert "$f" -resize 25% -quality 70 jpg:- | base64 -w 180
    echo "=== end"
  done
}
trap finish EXIT

adb root; sleep 3; adb wait-for-device
adb shell settings put global hide_error_dialogs 1   # the launcher of the emulator likes to hang
adb logcat -G 8M; adb logcat -c
adb install "$apk"

# First start: the question about access to files
adb shell am start -n $app/.StartActivity
shot 01-first-start 6
adb shell am force-stop $app

adb push "$here/padtest.nes" /sdcard/Download/padtest.nes
adb shell appops set $app MANAGE_EXTERNAL_STORAGE allow

adb shell am start -n $app/.StartActivity
shot 02-no-game 15
alive "after the start"
adb shell input tap 174 1051
shot 02b-open-first 4
# Holding a folder and moving the finger must not move the folder into another one
before=$(adb shell ls /sdcard)
adb shell input draganddrop 380 920 380 970 2500; sleep 1
adb shell input swipe 380 920 380 970 1500; sleep 1
shot 02c-after-drag 1
[ "$before" = "$(adb shell ls /sdcard)" ] || { echo "a folder was moved by dragging"; exit 1; }
adb shell ls /sdcard/FCEUX /sdcard/FCEUX/palettes /sdcard/FCEUX/luaScripts | head -60
adb shell am force-stop $app; sleep 2

adb shell am start -n $app/.FceuxActivity -e applicationArguments /sdcard/Download/padtest.nes
shot 03-game 12
alive "after loading a ROM"

read -r w h < <(adb shell wm size | sed -n 's/.*: \([0-9]*\)x\([0-9]*\).*/\1 \2/p')
echo "screen $w x $h"
# Hold a finger on the right of the D-pad
adb shell input swipe $((w * 42 / 100)) $((h * 79 / 100)) $((w * 42 / 100)) $((h * 79 / 100)) 5000 &
shot 04-dpad-held 2
wait
# The status bar is not always as high: the menu bar is the first light row below it
top=$(convert "$out/03-game.png" -crop 1x400+640+0 +repage -colorspace Gray -depth 8 txt:- |
  awk -F'[,: ()]+' 'NR > 1 && $3 + 0 > 200 { print $2; exit }')
echo "menu bar at ${top:=130}"
tap() { adb shell input tap "$1" $(($2 - 130 + top)); }
# Open the Debug menu
tap 619 160
shot 05-menu 2
# Hex editor: select a cell, open the keyboard, type A5 (positions for 1080 x 2400)
tap 708 290
shot 06-hex-editor 4
tap 155 672; sleep 1
tap 857 168; sleep 2
tap 52 1579; sleep 1
tap 483 1436
shot 06b-hex-typed 2
adb shell input swipe 400 600 400 600 1500
shot 06c-long-press 1
adb shell input keyevent BACK; sleep 1
tap 1033 168; sleep 2
tap 174 1051
shot 06d-open-rom 4
alive "after using the windows"
adb shell input keyevent BACK
shot 06e-closed 2
adb shell settings put system accelerometer_rotation 0
adb shell settings put system user_rotation 1
shot 07-landscape 4
alive "after rotating"

adb shell input keyevent HOME; sleep 3
adb shell am start -n $app/.StartActivity
shot 08-after-background 5
alive "after coming back"

adb shell dumpsys gfxinfo $app | head -30 > "$out/gfxinfo.txt" || true
adb shell top -b -n 1 -H -p "$(adb shell pidof $app)" | head -25 | tee "$out/top.txt"
save_log
if grep -E "FATAL EXCEPTION|Fatal signal" -A 25 "$out/logcat.txt" | grep -E "fceux|qtproject|libsdl"; then
  echo "a crash of FCEUX was logged"
  exit 1
fi
touch "$out/passed"
