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

echo "[4/6] Fetching Shizuku API 13.1.5 libs & compiling Java sources -> classes.dex..."
SHIZUKU_CACHE="${ROOT_DIR}/build/deps/shizuku"
mkdir -p "${SHIZUKU_CACHE}"

fetch_dep_jar() {
  local name="$1" url="$2" kind="$3"
  local jar="${SHIZUKU_CACHE}/${name}.jar"
  if [[ ! -s "${jar}" ]] || ! unzip -tq "${jar}" >/dev/null 2>&1; then
    echo "  Fetching ${name} (${kind})..."
    if [[ "${kind}" == "aar" ]]; then
      local aar="${SHIZUKU_CACHE}/${name}.aar"
      curl -fsSL --retry 3 "${url}" -o "${aar}"
      unzip -p "${aar}" classes.jar > "${jar}"
      rm -f "${aar}"
    else
      curl -fsSL --retry 3 "${url}" -o "${jar}"
    fi
    unzip -tq "${jar}" >/dev/null
  fi
}

fetch_dep_jar "shizuku-aidl-13.1.5"     "https://repo1.maven.org/maven2/dev/rikka/shizuku/aidl/13.1.5/aidl-13.1.5.aar" "aar"
fetch_dep_jar "shizuku-shared-13.1.5"   "https://repo1.maven.org/maven2/dev/rikka/shizuku/shared/13.1.5/shared-13.1.5.aar" "aar"
fetch_dep_jar "shizuku-api-13.1.5"      "https://repo1.maven.org/maven2/dev/rikka/shizuku/api/13.1.5/api-13.1.5.aar" "aar"
fetch_dep_jar "shizuku-provider-13.1.5" "https://repo1.maven.org/maven2/dev/rikka/shizuku/provider/13.1.5/provider-13.1.5.aar" "aar"
fetch_dep_jar "androidx-annotation-1.5.0" "https://dl.google.com/dl/android/maven2/androidx/annotation/annotation/1.5.0/annotation-1.5.0.jar" "jar"

SHIZUKU_JARS=(
  "${SHIZUKU_CACHE}/shizuku-aidl-13.1.5.jar"
  "${SHIZUKU_CACHE}/shizuku-shared-13.1.5.jar"
  "${SHIZUKU_CACHE}/shizuku-api-13.1.5.jar"
  "${SHIZUKU_CACHE}/shizuku-provider-13.1.5.jar"
  "${SHIZUKU_CACHE}/androidx-annotation-1.5.0.jar"
)
SHIZUKU_CP="$(IFS=:; echo "${SHIZUKU_JARS[*]}")"

javac -source 11 -target 11 -cp "${PLATFORM_JAR}:${SHIZUKU_CP}" \
  -d "${WORK}/classes" \
  "${APP_DIR}/src/main/java/com/apexpass/engine/"*.java \
  "${WORK}/gen/com/apexpass/engine/R.java"

mapfile -t COMPILED_CLASSES < <(find "${WORK}/classes" -type f -name '*.class' | sort)
"${BUILD_TOOLS}/d8" --lib "${PLATFORM_JAR}" --min-api 26 --output "${WORK}/dex" \
  "${COMPILED_CLASSES[@]}" "${SHIZUKU_JARS[@]}" 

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
