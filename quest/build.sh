#!/bin/sh
# Builds questdeck.apk without Gradle: CMake -> aapt2 -> jar -> zipalign -> apksigner.
# QUEST_DECK_TOOLS is the folder with env.sh, the SDK, the JDK and the OpenXR loader.
set -e
TOOLS=${QUEST_DECK_TOOLS:-D:/quest-deck-tools}
. "$TOOLS/env.sh"
SRC=$(cd "$(dirname "$0")" && pwd -W)
OUT=$TOOLS/out/quest
LOADER=$TOOLS/openxr/prefab/modules/openxr_loader/libs/android.arm64-v8a/libopenxr_loader.so

mkdir -p "$OUT/apk/lib/arm64-v8a"
rm -f "$OUT/unsigned.apk" "$OUT/aligned.apk" "$OUT/questdeck.apk"

cmake -G Ninja -S "$SRC" -B "$OUT/cmake" \
    -DCMAKE_TOOLCHAIN_FILE="$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake" \
    -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-34 -DANDROID_STL=c++_static \
    -DCMAKE_BUILD_TYPE=RelWithDebInfo -DOPENXR_DIR="$TOOLS/openxr"
cmake --build "$OUT/cmake"

cp "$OUT/cmake/libquestdeck.so" "$LOADER" "$OUT/apk/lib/arm64-v8a/"
aapt2 link -o "$OUT/unsigned.apk" --manifest "$SRC/AndroidManifest.xml" \
    -I "$ANDROID_HOME/platforms/android-34/android.jar"
jar uf "$OUT/unsigned.apk" -C "$OUT/apk" lib
zipalign.exe -f 4 "$OUT/unsigned.apk" "$OUT/aligned.apk"

KEY=$TOOLS/debug.keystore
[ -f "$KEY" ] || keytool -genkeypair -keystore "$KEY" -storepass android -keypass android -alias debug \
    -keyalg RSA -keysize 2048 -validity 10000 -dname "CN=Android Debug"
apksigner.bat sign --ks "$KEY" --ks-pass pass:android --out "$OUT/questdeck.apk" "$OUT/aligned.apk"
apksigner.bat verify "$OUT/questdeck.apk"
echo "BUILT $OUT/questdeck.apk"
