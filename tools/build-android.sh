#!/usr/bin/env bash
# Builds the Android app without Gradle: build/Vindu-<version>.apk. Needs tools/build-core.sh and tools/build-tests.sh first.
#   SYSTEM=build/vindu-system.zip puts the Windows system files into it: build/Vindu-<version>-personal.apk, for the owner of
#   these files alone. Such an APK is never to be published or given away.
#   ANDROID_SDK (build-tools 29.0.3, platforms/android-30), ANDROID_NDK (r21e), JAVA_HOME (JDK 8)
set -euo pipefail
cd "$(dirname "$0")/.."
VERSION=${VERSION:-0.0.11} CODE=${CODE:-11}
NAME=Vindu-$VERSION${SYSTEM:+-personal}
SDK=${ANDROID_SDK:-/c/Users/User/Documents}
NDK=${ANDROID_NDK:-/c/Users/User/Documents/android-ndk-r21e}
JAVA_HOME=${JAVA_HOME_8:-/c/Program Files/Java/jdk1.8.0_202}
BT=$SDK/build-tools/29.0.3
JAR=$(cygpath -m "$SDK/platforms/android-30/android.jar")
CLANG=$NDK/toolchains/llvm/prebuilt/windows-x86_64/bin/clang.exe
KEY=${VINDU_KEYSTORE:-$HOME/.android/vindu-debug.keystore}
O=build/android
rm -rf $O; mkdir -p $O/{gen,classes,stub,apk/assets/stub,apk/lib/armeabi-v7a,apk/lib/arm64-v8a,dex}
d8() { "$JAVA_HOME/bin/java" -cp "$(cygpath -m "$BT/lib/d8.jar")" com.android.tools.r8.D8 "$@"; }
javac() { "$JAVA_HOME/bin/javac" -encoding UTF-8 -nowarn -source 8 -target 8 -Xlint:-options -bootclasspath "$JAR" "$@"; }

# the stub of a converted app: its one class, and a library that only says which kind of process Android has to make
javac -d $O/stub $(find android/stub/src -name "*.java")
d8 --release --min-api 21 --lib "$JAR" --output $O/apk/assets/stub $(find $O/stub -name "*.class")
echo 'int vindu_stub(void) { return 1; }' > $O/stub.c
for t in armeabi-v7a:armv7a-linux-androideabi21 arm64-v8a:aarch64-linux-android21; do
    "$CLANG" --target=${t#*:} -shared -nostdlib -Os -s -Wl,-soname,libvindustub.so -Wl,-z,max-page-size=16384 $O/stub.c -o $O/apk/assets/stub/${t%%:*}.so
done

# the app
"$BT/aapt.exe" package -f -m -J $O/gen -M android/AndroidManifest.xml -S android/res -I "$JAR" -F $O/base.apk \
    --min-sdk-version 21 --target-sdk-version 33 --version-name "$VERSION" --version-code "$CODE" -A $O/apk/assets
javac -d $O/classes $O/gen/app/vindu/R.java $(find android/src converter/src -name "*.java")
find $O/classes -name "*.class" > $O/classes.txt
d8 --release --min-api 21 --lib "$JAR" --output $O/dex $(sed "s/'/\\\\'/g" $O/classes.txt)
cp build/tests/hello.exe build/tests/winrt.exe $O/apk/assets/
MORE=()
if [ -n "${SYSTEM:-}" ]; then
    cp "$SYSTEM" $O/apk/assets/system.zip
    sha256sum "$SYSTEM" | cut -c1-64 > $O/apk/assets/system.id
    MORE=(assets/system.zip assets/system.id)
fi
# The runner is a 32-bit program of its own. A phone that prefers 64 bits unpacks only its arm64-v8a folder, so it is there too.
STRIP=$NDK/toolchains/llvm/prebuilt/windows-x86_64/bin/llvm-strip.exe
for a in armeabi-v7a arm64-v8a; do "$STRIP" build/bin/vindu-run -o $O/apk/lib/$a/libvindurun.so; done
# The activity's end of the line to it, for the process of the app, whichever that is
for t in armeabi-v7a:armv7a-linux-androideabi21:-mfpu=neon arm64-v8a:aarch64-linux-android21:; do
    IFS=: read -r a target more <<< "$t"
    "$CLANG" --target=$target $more -std=c11 -O2 -Wall -Wextra -Wno-unused-parameter -shared -fPIC -s -Wl,-soname,libvindushow.so -Wl,-z,max-page-size=16384 \
        android/jni/show.c android/jni/sound.c -landroid -lOpenSLES -o $O/apk/lib/$a/libvindushow.so
done
cp $O/base.apk $O/unsigned.apk
cp $O/dex/classes.dex $O/apk/
(cd $O/apk && "../../../$( [ -x "$BT/aapt.exe" ] && realpath --relative-to=../../.. "$BT/aapt.exe" )" add -0 zip ../unsigned.apk classes.dex assets/hello.exe assets/winrt.exe "${MORE[@]}" lib/armeabi-v7a/libvindurun.so lib/arm64-v8a/libvindurun.so lib/armeabi-v7a/libvindushow.so lib/arm64-v8a/libvindushow.so) >/dev/null
"$BT/zipalign.exe" -f -p 4 $O/unsigned.apk $O/aligned.apk
if [ ! -f "$KEY" ]; then
    "$JAVA_HOME/bin/keytool" -genkeypair -keystore "$(cygpath -m "$KEY")" -storepass android -keypass android -alias vindu -keyalg RSA -keysize 2048 \
        -validity 18000 -dname "CN=Vindu debug" 2>/dev/null
fi
"$JAVA_HOME/bin/java" -jar "$(cygpath -m "$BT/lib/apksigner.jar")" sign --ks "$(cygpath -m "$KEY")" --ks-pass pass:android --min-sdk-version 21 \
    --out "build/$NAME.apk" $O/aligned.apk
"$JAVA_HOME/bin/java" -jar "$(cygpath -m "$BT/lib/apksigner.jar")" verify --min-sdk-version 21 "build/$NAME.apk"
ls -la "build/$NAME.apk"
