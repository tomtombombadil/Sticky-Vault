#!/bin/sh
# Builds the Android app with the SDK's own tools only: no Gradle, no libraries.
# DEMO=1: with a page that shows every state (demo/), for screenshots; never released.
# Usage: build.sh <out dir>   (ANDROID_HOME and JAVA_HOME set, as on GitHub's machines)
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
OUT=$1
BT=$(ls -d "$ANDROID_HOME"/build-tools/3[5-9]* | sort -V | tail -1)
JAR="$ANDROID_HOME/platforms/android-35/android.jar"
[ -f "$JAR" ] || JAR=$(ls "$ANDROID_HOME"/platforms/android-3[6-9]*/android.jar | sort -V | tail -1)
echo "build tools: $BT, platform: $JAR"
mkdir -p "$OUT/gen" "$OUT/classes"
# The QR code reader: ZXing core (Apache 2.0), exactly this file.
ZXING=3.5.4
curl -sSfL -o "$OUT/zxing.jar" "https://repo1.maven.org/maven2/com/google/zxing/core/$ZXING/core-$ZXING.jar"
echo "71de5d89341b5fcf5dd89da7f44e84d825d0e084cdf3ec77c9abe26b0f0ceb13  $OUT/zxing.jar" | sha256sum -c -
MANIFEST="$HERE/AndroidManifest.xml"; DEMO_SRC=
if [ -n "$DEMO" ]; then
  sed 's|</application>|<activity android:name=".DemoActivity" android:exported="true" /></application>|' "$MANIFEST" > "$OUT/AndroidManifest.xml"
  MANIFEST="$OUT/AndroidManifest.xml"; DEMO_SRC="$HERE/demo"
fi
"$BT/aapt2" compile --dir "$HERE/res" -o "$OUT/res.zip"
"$BT/aapt2" link -I "$JAR" --manifest "$MANIFEST" --java "$OUT/gen" -o "$OUT/app.apk" "$OUT/res.zip"
"$JAVA_HOME/bin/javac" -Xlint:all,-options,-classfile,-deprecation -Werror --release 11 -cp "$JAR:$OUT/zxing.jar" -d "$OUT/classes" $(find "$HERE/src" "$OUT/gen" $DEMO_SRC -name '*.java')
"$BT/d8" --release --min-api 29 --lib "$JAR" --output "$OUT" $(find "$OUT/classes" -name '*.class') "$OUT/zxing.jar"
(cd "$OUT" && zip -q app.apk classes.dex)
"$BT/zipalign" -f 4 "$OUT/app.apk" "$OUT/aligned.apk"
# TEST_KEY (base64 of a PKCS12 file) and TEST_KEY_PASS: a GitHub secret, so that a
# new test version installs over the old one. Without them a throw-away key.
if [ -n "$TEST_KEY" ]; then
  printf %s "$TEST_KEY" | base64 -d > "$OUT/test.p12"
else
  TEST_KEY_PASS=$(head -c 24 /dev/urandom | base64 | tr -d '/+=')
  "$JAVA_HOME/bin/keytool" -genkeypair -keystore "$OUT/test.p12" -storetype PKCS12 -storepass "$TEST_KEY_PASS" -alias test -keyalg EC -validity 365 -dname "CN=Sticky Vault Test" 2>/dev/null
fi
export TEST_KEY_PASS
"$BT/apksigner" sign --ks "$OUT/test.p12" --ks-pass env:TEST_KEY_PASS --out "$OUT/sticky-vault.apk" "$OUT/aligned.apk"
rm -f "$OUT/test.p12"
"$BT/apksigner" verify --print-certs "$OUT/sticky-vault.apk"
"$BT/aapt2" dump badging "$OUT/sticky-vault.apk" | grep -E "^package|sdkVersion|targetSdk|uses-permission|launchable"
