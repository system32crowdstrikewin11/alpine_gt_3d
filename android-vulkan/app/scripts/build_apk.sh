#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
APP_DIR="$(cd "${SCRIPT_DIR}/.." && pwd)"
ROOT_DIR="$(cd "${APP_DIR}/.." && pwd)"

SDK="${ANDROID_HOME:-/opt/android-sdk}"
NDK="${SDK}/ndk/27.3.13750724"
CMAKE_BIN="${SDK}/cmake/3.22.1/bin/cmake"
BUILD_TOOLS="${SDK}/build-tools/35.0.0"
PLATFORM_JAR="${SDK}/platforms/android-35/android.jar"

OUT_DIR="${ROOT_DIR}/build/apk"
WORK="${ROOT_DIR}/build/apk_work"
CMAKE_BUILD="${ROOT_DIR}/build/android-arm64"
rm -rf "${WORK}" "${OUT_DIR}"
mkdir -p "${WORK}/res_compiled" "${WORK}/classes" "${WORK}/dex" "${WORK}/stage/lib/arm64-v8a" "${OUT_DIR}"

echo "[1/6] Compiling GLSL 450 shaders -> SPIR-V..."
"${SCRIPT_DIR}/compile_shaders.sh"

echo "[2/6] Building native C++20 Vulkan engine (arm64-v8a)..."
"${CMAKE_BIN}" -S "${APP_DIR}/src/main/cpp" -B "${CMAKE_BUILD}" -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="${NDK}/build/cmake/android.toolchain.cmake" \
  -DANDROID_ABI=arm64-v8a \
  -DANDROID_PLATFORM=android-26 \
  -DANDROID_STL=c++_static \
  -DCMAKE_BUILD_TYPE=Release
"${CMAKE_BIN}" --build "${CMAKE_BUILD}" -j"$(nproc)"
cp "${CMAKE_BUILD}/libapexpass.so" "${WORK}/stage/lib/arm64-v8a/libapexpass.so"
"${NDK}/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-strip" --strip-unneeded "${WORK}/stage/lib/arm64-v8a/libapexpass.so"

for h in libmain_hook.so libhook_impl.so libfile_redirect.so; do
  H_PATH="$(find "${CMAKE_BUILD}" -name "$h" -print -quit)"
  if [ -n "${H_PATH}" ] && [ -f "${H_PATH}" ]; then
    cp "${H_PATH}" "${WORK}/stage/lib/arm64-v8a/"
  fi
done

echo "[3/6] Compiling Android resources with aapt2..."
"${BUILD_TOOLS}/aapt2" compile --dir "${APP_DIR}/src/main/res" -o "${WORK}/res_compiled.zip"
"${BUILD_TOOLS}/aapt2" link \
  -I "${PLATFORM_JAR}" \
  --manifest "${APP_DIR}/src/main/AndroidManifest.xml" \
  -A "${APP_DIR}/src/main/assets" \
  --java "${WORK}/gen" \
  -o "${WORK}/base.apk" \
  "${WORK}/res_compiled.zip"

echo "[4/6] Compiling Java sources -> classes.dex..."
javac -source 11 -target 11 -cp "${PLATFORM_JAR}" \
  -d "${WORK}/classes" \
  "${APP_DIR}/src/main/java/com/apexpass/engine/"*.java \
  "${WORK}/gen/com/apexpass/engine/R.java"
"${BUILD_TOOLS}/d8" --lib "${PLATFORM_JAR}" --min-api 26 --output "${WORK}/dex" \
  "${WORK}/classes/com/apexpass/engine/"*.class

echo "[5/6] Packaging native library & DEX into APK + zipalign..."
cp "${WORK}/base.apk" "${WORK}/unaligned.apk"
(cd "${WORK}/dex" && zip -q -u "${WORK}/unaligned.apk" classes.dex)
(cd "${WORK}/stage" && zip -q -r -u -0 "${WORK}/unaligned.apk" lib/arm64-v8a/*.so)
"${BUILD_TOOLS}/zipalign" -P 16 -f 4 "${WORK}/unaligned.apk" "${WORK}/aligned.apk"

echo "[6/6] Signing & verifying APK..."
KEYSTORE="${APEX_KEYSTORE_PATH:-${ROOT_DIR}/build/debug.keystore}"
KS_PASS="${APEX_KS_PASS:-android}"
KEY_PASS="${APEX_KEY_PASS:-android}"
KEY_ALIAS="${APEX_KEY_ALIAS:-androiddebugkey}"
if [[ ! -f "${KEYSTORE}" ]]; then
  echo "Generating fallback keystore at ${KEYSTORE}..."
  keytool -genkeypair -v -keystore "${KEYSTORE}" -storepass "${KS_PASS}" -keypass "${KEY_PASS}" \
    -alias "${KEY_ALIAS}" -keyalg RSA -keysize 2048 -validity 10000 \
    -dname "CN=APEX PASS Dev,O=ApexEngine,C=US" >/dev/null 2>&1
fi
FINAL_APK="${OUT_DIR}/apex-pass-vulkan-arm64.apk"
"${BUILD_TOOLS}/apksigner" sign \
  --ks "${KEYSTORE}" --ks-pass "pass:${KS_PASS}" --key-pass "pass:${KEY_PASS}" \
  --ks-key-alias "${KEY_ALIAS}" \
  --out "${FINAL_APK}" "${WORK}/aligned.apk"
"${BUILD_TOOLS}/zipalign" -c -P 16 4 "${FINAL_APK}"
"${BUILD_TOOLS}/apksigner" verify --verbose --print-certs "${FINAL_APK}" | head -n 16
"${NDK}/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-nm" -D "${WORK}/stage/lib/arm64-v8a/libapexpass.so" | grep -E "ANativeActivity_onCreate|nativeOnModelPicked"
"${NDK}/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-readelf" -l "${WORK}/stage/lib/arm64-v8a/libapexpass.so" | grep -E "LOAD|0x4000" | head -n 6
ls -lh "${FINAL_APK}"
echo "SUCCESS: ${FINAL_APK}"
