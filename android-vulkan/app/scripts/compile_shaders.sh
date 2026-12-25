#!/usr/bin/env bash
set -euo pipefail
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
APP_DIR="$(cd "${SCRIPT_DIR}/.." && pwd)"
SHADER_SRC="${APP_DIR}/src/main/cpp/shaders"
OUT_DIR="${APP_DIR}/src/main/assets/shaders"
mkdir -p "${OUT_DIR}"

GLSLC="$(command -v glslc || true)"
if [[ -z "${GLSLC}" && -d "/opt/android-sdk/ndk/27.3.13750724/shader-tools/linux-x86_64" ]]; then
  GLSLC="/opt/android-sdk/ndk/27.3.13750724/shader-tools/linux-x86_64/glslc"
fi
if [[ -z "${GLSLC}" ]]; then
  echo "ERROR: glslc not found" >&2
  exit 1
fi

echo "Compiling Vulkan GLSL 450 shaders (Vulkan 1.1 baseline) -> SPIR-V using ${GLSLC}..."
for src in "${SHADER_SRC}"/*.vert "${SHADER_SRC}"/*.frag; do
  name="$(basename "${src}")"
  "${GLSLC}" -O --target-env=vulkan1.1 "${src}" -o "${OUT_DIR}/${name}.spv"
  echo "  OK  ${name}.spv ($(stat -c%s "${OUT_DIR}/${name}.spv") bytes)"
done

echo "Compiling VK_KHR_ray_query RT shaders (Vulkan 1.2 / SPIR-V 1.4)..."
"${GLSLC}" -O --target-env=vulkan1.2 --target-spv=spv1.4 -DUSE_RAY_QUERY=1 "${SHADER_SRC}/pbr.frag"  -o "${OUT_DIR}/pbr_rt.frag.spv"
echo "  OK  pbr_rt.frag.spv ($(stat -c%s "${OUT_DIR}/pbr_rt.frag.spv") bytes)"
"${GLSLC}" -O --target-env=vulkan1.2 --target-spv=spv1.4 -DUSE_RAY_QUERY=1 "${SHADER_SRC}/inst.frag" -o "${OUT_DIR}/inst_rt.frag.spv"
echo "  OK  inst_rt.frag.spv ($(stat -c%s "${OUT_DIR}/inst_rt.frag.spv") bytes)"

if command -v spirv-val >/dev/null 2>&1; then
  echo "Validating RT SPIR-V 1.4 binaries with spirv-val..."
  spirv-val --target-env vulkan1.2 "${OUT_DIR}/pbr_rt.frag.spv"
  spirv-val --target-env vulkan1.2 "${OUT_DIR}/inst_rt.frag.spv"
  echo "  OK  spirv-val passed!"
fi
echo "All shaders compiled cleanly."
