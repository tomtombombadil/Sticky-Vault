#!/bin/sh
# Screenshots of every page on a simulated phone. Usage: screens.sh <demo apk> <out dir>
# The phone runs already (adb).
set -e
APK=$1; OUT=$2; ID=io.github.tomtombombadil.stickyvault
mkdir -p "$OUT"
adb install -r "$APK"
adb shell settings put global window_animation_scale 0
adb shell settings put global transition_animation_scale 0
shot() { sleep 2; adb exec-out screencap -p > "$OUT/$1.png"; }
adb logcat -c
for MODE in no yes; do
  adb shell cmd uimode night $MODE; sleep 2
  [ $MODE = no ] && T=light || T=dark
  for S in locked unlocked scan away off; do
    adb shell am start -W -S -n $ID/.DemoActivity --es show $S > /dev/null; shot "$T-$S"
  done
done
for S in locking lost failed pair camera result_added result_failed tap key_add key_unlock key_failed; do
  adb shell am start -W -S -n $ID/.DemoActivity --es show $S > /dev/null; shot "dark-$S"
done
# The vault door moving, as a film.
adb shell screenrecord --time-limit 18 --size 540x1200 /sdcard/moving.mp4 & sleep 1
adb shell am start -W -S -n $ID/.DemoActivity --es show moving > /dev/null; wait
adb pull /sdcard/moving.mp4 "$OUT/moving.mp4"
adb shell settings put system font_scale 1.5; adb shell cmd uimode night no
adb shell am start -W -S -n $ID/.DemoActivity --es show unlocked > /dev/null; shot big-text
adb shell settings put system font_scale 1.0
# The app itself: started, turned on (no Sticky here), and its Details page.
adb shell am start -W -S -n $ID/.MainActivity > /dev/null; shot real-off
adb shell pm grant $ID android.permission.BLUETOOTH_CONNECT
adb shell pm grant $ID android.permission.POST_NOTIFICATIONS
adb shell uiautomator dump /sdcard/u.xml > /dev/null
B=$(adb shell cat /sdcard/u.xml | tr '>' '\n' | grep 'text="Turn on"' | sed 's/.*bounds="\[\([0-9]*\),\([0-9]*\)\]\[\([0-9]*\),\([0-9]*\)\]".*/\1 \2 \3 \4/')
echo "Turn on is at: $B"
set -- $B
[ -n "$1" ] && adb shell input tap $((($1 + $3) / 2)) $((($2 + $4) / 2))
shot real-on
tap() {  # again until the page is there
  for TRY in 1 2 3 4 5 6; do
    adb shell uiautomator dump /sdcard/u.xml > /dev/null 2>&1 || true
    AT=$(adb shell cat /sdcard/u.xml | tr '>' '\n' | grep "text=\"$1\"" | head -1 | sed 's/.*bounds="\[\([0-9]*\),\([0-9]*\)\]\[\([0-9]*\),\([0-9]*\)\]".*/\1 \2 \3 \4/')
    [ -n "$AT" ] && break
    sleep 1
  done
  [ -n "$AT" ] || { echo "not on the page: $1"; shot not-found; adb shell dumpsys activity exit-info $ID | head -40; adb shell uiautomator dump /sdcard/u.xml; adb shell dumpsys activity activities | grep -i resumed; adb logcat -d | grep -iE "stickyvault|AndroidRuntime" | tail -40; exit 1; }
  set -- $AT
  adb shell input tap $((($1 + $3) / 2)) $((($2 + $4) / 2))
}
tap "How it works"; shot real-help
adb shell input keyevent KEYCODE_BACK; sleep 1
tap "Details"; shot real-details
adb shell input keyevent KEYCODE_BACK; sleep 1
tap "Stay connected"; shot real-turn-off
# Adding a security key: its PIN, then the first tap.
# Stop and start apart: with the service running, "start -S" killed the new one too.
adb shell am force-stop $ID; sleep 3; adb shell am start -W -n $ID/.DemoActivity --es show key_add > /dev/null; sleep 2
for K in 7 0 5 1 Delete 2; do tap $K; done; shot key-pin
tap Next; shot key-hold
adb shell am force-stop $ID; sleep 3; adb shell am start -W -n $ID/.DemoActivity --es show key_add > /dev/null; sleep 2
tap Letters; shot key-letters
adb shell input keyevent KEYCODE_HOME; shot launcher
adb logcat -d -b crash > "$OUT/crashes.txt"
if grep -q "$ID" "$OUT/crashes.txt"; then cat "$OUT/crashes.txt"; exit 1; fi
