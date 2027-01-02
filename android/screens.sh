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
for S in locking lost failed pair camera result_added result_failed ask asks; do
  adb shell am start -W -S -n $ID/.DemoActivity --es show $S > /dev/null; shot "dark-$S"
done
# The vault door moving, as a film.
adb shell screenrecord --time-limit 18 --size 540x1200 /sdcard/moving.mp4 & sleep 1
adb shell am start -W -S -n $ID/.DemoActivity --es show moving > /dev/null; wait
adb pull /sdcard/moving.mp4 "$OUT/moving.mp4"
adb shell settings put system font_scale 1.5; adb shell cmd uimode night no
adb shell am start -W -S -n $ID/.DemoActivity --es show unlocked > /dev/null; shot big-text
adb shell am start -W -S -n $ID/.DemoActivity --es show ask > /dev/null; shot light-ask
adb shell am start -W -S -n $ID/.DemoActivity --es show asks > /dev/null; shot light-asks
adb shell settings put system font_scale 1.0
# Does the home page fit, and scroll when it doesn't? Tom's Pixel 10a (1080 x 2424), with gestures and with
# three buttons, with Android's larger display size, and on a small phone.
fit() {
  adb shell wm size "$2"; adb shell wm density "$3"; adb shell cmd overlay enable-exclusive --category "$4" > /dev/null; sleep 3
  adb shell am start -W -S -n $ID/.DemoActivity --es show asks > /dev/null; shot "fit-$1"
  adb shell input swipe 500 1500 500 300 300; sleep 1; adb shell input swipe 500 1500 500 300 300; shot "fit-$1-scrolled"
}
G=com.android.internal.systemui.navbar.gestural; B3=com.android.internal.systemui.navbar.threebutton
fit gestures 1080x2424 420 $G
fit buttons 1080x2424 420 $B3
fit larger 1080x2424 480 $B3
adb shell settings put system font_scale 1.15; fit text 1080x2424 420 $G; adb shell settings put system font_scale 1.0
fit small 1080x1920 480 $B3
adb shell wm size reset; adb shell wm density reset; adb shell cmd overlay enable-exclusive --category $G > /dev/null; sleep 3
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
tap() {
  adb shell uiautomator dump /sdcard/u.xml > /dev/null
  set -- $(adb shell cat /sdcard/u.xml | tr '>' '\n' | grep "text=\"$1\"" | sed 's/.*bounds="\[\([0-9]*\),\([0-9]*\)\]\[\([0-9]*\),\([0-9]*\)\]".*/\1 \2 \3 \4/')
  adb shell input tap $((($1 + $3) / 2)) $((($2 + $4) / 2))
}
tap "How it works"; shot real-help
adb shell input keyevent KEYCODE_BACK; sleep 1
tap "Details"; shot real-details
adb shell input keyevent KEYCODE_BACK; sleep 1
tap "Stay connected"; shot real-turn-off
adb shell input keyevent KEYCODE_HOME; shot launcher
# The way to Android's keyboard settings, also on a phone whose maker left that page out.
keyboard() {
  adb shell am force-stop com.android.settings
  adb shell am start -W -n $ID/.MainActivity > /dev/null; sleep 2
  tap "Details"; sleep 2; tap "Phone keyboard missing?"; shot "$1-help"
  tap "Open settings"; shot "$1"
  adb shell dumpsys activity activities | grep -m1 -i resumedactivity | tee "$OUT/$1.txt"
  grep -q com.android.settings "$OUT/$1.txt"
}
adb shell am force-stop $ID; keyboard keyboard-page
adb root; sleep 3; adb wait-for-device
PAGE=$(adb shell cmd package resolve-activity --brief -a android.settings.HARD_KEYBOARD_SETTINGS | tail -1 | tr -d '\r')
adb shell "pm disable '$PAGE'"
adb shell am force-stop $ID; keyboard keyboard-page-gone
adb shell "pm enable '$PAGE'"
adb logcat -d -b crash > "$OUT/crashes.txt"
if grep -q "$ID" "$OUT/crashes.txt"; then cat "$OUT/crashes.txt"; exit 1; fi
