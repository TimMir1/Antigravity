#!/bin/bash
set -eu
cd "$(dirname "$0")"
: "${ANDROID_HOME:?}" "${JAVA_HOME:?}" "${KEYSTORE:?}" "${KS_PASS:?}"
export PATH="$JAVA_HOME/bin:$ANDROID_HOME/build-tools/35.0.1:$PATH"
J="$ANDROID_HOME/platforms/android-35/android.jar"
D="$PWD/build"
L="$D/lib/arm64-v8a"
mkdir -p "$D/classes" "$L"
if [ ! -f "$D/loader/AndroidManifest.xml" ]; then
 curl -fsSL https://repo.maven.apache.org/maven2/org/khronos/openxr/openxr_loader_for_android/1.1.49/openxr_loader_for_android-1.1.49.aar -o "$D/xr.zip"
 unzip -qo "$D/xr.zip" -d "$D/loader"
fi
cp "$D/loader/jni/arm64-v8a/libopenxr_loader.so" "$L/"
C=(-std=c++17 -O3 -fPIC -fno-exceptions -fno-rtti -I"$D/loader/prefab/modules/headers/include")
LINK=(-shared -L"$L" -lopenxr_loader -lGLESv3 -lEGL -llog -lm -lc)
if [ -n "${CROSS_ROOT:-}" ]; then
 R="$CROSS_ROOT/sysroot"
 clang++ -target aarch64-linux-android29 --sysroot="$R" "${C[@]}" -c app/src/main/cpp/solar3d.cpp -o "$D/solar.o"
 B="$R/usr/lib/aarch64-linux-android/29"
 "$ANDROID_HOME/build-tools/35.0.1/lld-bin/lld" -flavor gnu -z max-page-size=16384 -z now -z relro --no-undefined -soname libsolarsystem.so -L"$B" "$B/crtbegin_so.o" "$D/solar.o" "${LINK[@]}" "$B/crtend_so.o" -o "$L/libsolarsystem.so"
else
 "$ANDROID_NDK_HOME/toolchains/llvm/prebuilt/$(ls "$ANDROID_NDK_HOME/toolchains/llvm/prebuilt" |head -1)/bin/aarch64-linux-android29-clang++" "${C[@]}" app/src/main/cpp/solar3d.cpp -nostdlib++ -Wl,-z,max-page-size=16384 -Wl,--no-undefined "${LINK[@]}" -o "$L/libsolarsystem.so"
fi
javac --release 11 -classpath "$J" -d "$D/classes" app/src/main/java/com/antigravity/solarsystem/MainActivity.java
d8 --min-api 29 --lib "$J" --output "$D" "$D"/classes/com/antigravity/solarsystem/*.class
aapt2 link --manifest app/src/main/AndroidManifest.xml -I "$J" -A ../quest/assets -o "$D/raw.apk"
cd "$D"
zip -q raw.apk classes.dex lib/arm64-v8a/*.so
zipalign -f 4 raw.apk aligned.apk
apksigner sign --ks "$KEYSTORE" --ks-pass env:KS_PASS --out Antigravity.apk aligned.apk
apksigner verify --verbose Antigravity.apk
