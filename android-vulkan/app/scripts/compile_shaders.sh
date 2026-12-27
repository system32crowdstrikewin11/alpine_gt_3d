#!/usr/bin/env bash
set -euo pipefail
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
APP_DIR="$(cd "${SCRIPT_DIR}/.." && pwd)"
SHADER_SRC="${APP_DIR}/src/main/cpp/shaders"
TP_DIR="${APP_DIR}/src/main/cpp/third_party"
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

echo "Compiling engine GLSL 450/460 shaders -> SPIR-V using ${GLSLC}..."
for src in "${SHADER_SRC}"/*.vert "${SHADER_SRC}"/*.frag; do
  name="$(basename "${src}")"
  "${GLSLC}" -O --target-env=vulkan1.1 "${src}" -o "${OUT_DIR}/${name}.spv"
  echo "  OK  ${name}.spv ($(stat -c%s "${OUT_DIR}/${name}.spv") bytes)"
done

for src in "${SHADER_SRC}"/*.comp; do
  name="$(basename "${src}")"
  if [[ "${name}" == "rt_refl_hw.comp" || "${name}" == "pt_trace_hw.comp" ]]; then
    continue
  fi
  "${GLSLC}" -O --target-env=vulkan1.1 "${src}" -o "${OUT_DIR}/${name}.spv"
  echo "  OK  ${name}.spv ($(stat -c%s "${OUT_DIR}/${name}.spv") bytes)"
done

echo "Compiling VK_KHR_ray_query RT & Path Tracing shaders (Vulkan 1.2 / SPIR-V 1.4)..."
"${GLSLC}" -O --target-env=vulkan1.2 --target-spv=spv1.4 -DUSE_RAY_QUERY=1 "${SHADER_SRC}/pbr.frag"      -o "${OUT_DIR}/pbr_rt.frag.spv"
"${GLSLC}" -O --target-env=vulkan1.2 --target-spv=spv1.4 -DUSE_RAY_QUERY=1 "${SHADER_SRC}/inst.frag"     -o "${OUT_DIR}/inst_rt.frag.spv"
"${GLSLC}" -O --target-env=vulkan1.2 --target-spv=spv1.4 "${SHADER_SRC}/rt_refl_hw.comp" -o "${OUT_DIR}/rt_refl_hw.comp.spv"
"${GLSLC}" -O --target-env=vulkan1.2 --target-spv=spv1.4 "${SHADER_SRC}/pt_trace_hw.comp" -o "${OUT_DIR}/pt_trace_hw.comp.spv"
echo "  OK  pbr_rt.frag.spv, inst_rt.frag.spv, rt_refl_hw.comp.spv, pt_trace_hw.comp.spv"

echo "Compiling official Qualcomm SGSR2 3-pass CS shaders (BSD-3-Clause)..."
for name in sgsr2_convert.comp sgsr2_activate.comp sgsr2_upscale.comp; do
  "${GLSLC}" -O --target-env=vulkan1.1 "${TP_DIR}/sgsr2/${name}" -o "${OUT_DIR}/${name}.spv"
  echo "  OK  ${name}.spv ($(stat -c%s "${OUT_DIR}/${name}.spv") bytes)"
done

echo "Compiling official AMD FidelityFX SDK v1.1.4 shaders (MIT)..."
FFX_INC=(-I"${TP_DIR}/fidelityfx/gpu" -I"${TP_DIR}/fidelityfx/gpu/fsr3upscaler" -I"${TP_DIR}/fidelityfx/gpu/opticalflow" -I"${TP_DIR}/fidelityfx/gpu/frameinterpolation" -I"${TP_DIR}/fidelityfx/gpu/spd" -I"${TP_DIR}/fidelityfx/gpu/fsr1")
FS_DEFS=(-DFFX_GPU=1 -DFFX_GLSL=1 -DFFX_HALF=0
  -DFFX_FSR3UPSCALER_OPTION_UPSAMPLE_SAMPLERS_USE_DATA_HALF=0
  -DFFX_FSR3UPSCALER_OPTION_ACCUMULATE_SAMPLERS_USE_DATA_HALF=0
  -DFFX_FSR3UPSCALER_OPTION_REPROJECT_SAMPLERS_USE_DATA_HALF=0
  -DFFX_FSR3UPSCALER_OPTION_POSTPROCESSLOCKSTATUS_SAMPLERS_USE_DATA_HALF=0
  -DFFX_FSR3UPSCALER_OPTION_UPSAMPLE_USE_LANCZOS_TYPE=2
  -DFFX_FSR3UPSCALER_OPTION_REPROJECT_USE_LANCZOS_TYPE=0
  -DFFX_FSR3UPSCALER_OPTION_HDR_COLOR_INPUT=1
  -DFFX_FSR3UPSCALER_OPTION_LOW_RESOLUTION_MOTION_VECTORS=1
  -DFFX_FSR3UPSCALER_OPTION_JITTERED_MOTION_VECTORS=0
  -DFFX_FSR3UPSCALER_OPTION_INVERTED_DEPTH=0
  -DFFX_FSR3UPSCALER_OPTION_APPLY_SHARPENING=1)
OF_DEFS=(-DFFX_GPU=1 -DFFX_GLSL=1 -DFFX_HALF=0 -DFFX_OPTICALFLOW_OPTION_HDR_COLOR_INPUT=0)
FI_DEFS=(-DFFX_GPU=1 -DFFX_GLSL=1 -DFFX_HALF=0
  -DFFX_FRAMEINTERPOLATION_OPTION_UPSAMPLE_SAMPLERS_USE_DATA_HALF=0
  -DFFX_FRAMEINTERPOLATION_OPTION_ACCUMULATE_SAMPLERS_USE_DATA_HALF=0
  -DFFX_FRAMEINTERPOLATION_OPTION_REPROJECT_SAMPLERS_USE_DATA_HALF=0
  -DFFX_FRAMEINTERPOLATION_OPTION_POSTPROCESSLOCKSTATUS_SAMPLERS_USE_DATA_HALF=0
  -DFFX_FRAMEINTERPOLATION_OPTION_UPSAMPLE_USE_LANCZOS_TYPE=2
  -DFFX_FRAMEINTERPOLATION_OPTION_LOW_RES_MOTION_VECTORS=1
  -DFFX_FRAMEINTERPOLATION_OPTION_JITTER_MOTION_VECTORS=0
  -DFFX_FRAMEINTERPOLATION_OPTION_INVERTED_DEPTH=0)

for p in prepare_inputs luma_pyramid shading_change_pyramid shading_change prepare_reactivity luma_instability accumulate rcas; do
  "${GLSLC}" -O --target-env=vulkan1.2 -fshader-stage=comp "${FFX_INC[@]}" "${FS_DEFS[@]}" \
    "${TP_DIR}/fidelityfx/shaders/fsr3upscaler/ffx_fsr3upscaler_${p}_pass.glsl" \
    -o "${OUT_DIR}/ffx_fsr3_${p}.comp.spv"
  echo "  OK  ffx_fsr3_${p}.comp.spv"
done

for p in prepare_luma compute_luminance_pyramid generate_scd_histogram compute_scd_divergence compute_optical_flow_advanced_v5 filter_optical_flow_v5 scale_optical_flow_advanced_v5; do
  case "${p}" in
    compute_optical_flow_advanced_v5) srcf="ffx_opticalflow_compute_optical_flow_advanced_pass_v5.glsl" ;;
    filter_optical_flow_v5)           srcf="ffx_opticalflow_filter_optical_flow_pass_v5.glsl" ;;
    scale_optical_flow_advanced_v5)   srcf="ffx_opticalflow_scale_optical_flow_advanced_pass_v5.glsl" ;;
    *)                                srcf="ffx_opticalflow_${p}_pass.glsl" ;;
  esac
  "${GLSLC}" -O --target-env=vulkan1.2 -fshader-stage=comp "${FFX_INC[@]}" "${OF_DEFS[@]}" \
    "${TP_DIR}/fidelityfx/shaders/opticalflow/${srcf}" \
    -o "${OUT_DIR}/ffx_of_${p}.comp.spv"
  echo "  OK  ffx_of_${p}.comp.spv"
done

for p in setup reconstruct_previous_depth reconstruct_and_dilate game_motion_vector_field compute_game_vector_field_inpainting_pyramid optical_flow_vector_field disocclusion_mask compute_inpainting_pyramid inpainting; do
  "${GLSLC}" -O --target-env=vulkan1.2 -fshader-stage=comp "${FFX_INC[@]}" "${FI_DEFS[@]}" \
    "${TP_DIR}/fidelityfx/shaders/frameinterpolation/ffx_frameinterpolation_${p}_pass.glsl" \
    -o "${OUT_DIR}/ffx_fi_${p}.comp.spv"
  echo "  OK  ffx_fi_${p}.comp.spv"
done
"${GLSLC}" -O --target-env=vulkan1.2 -fshader-stage=comp "${FFX_INC[@]}" "${FI_DEFS[@]}" \
  "${TP_DIR}/fidelityfx/shaders/frameinterpolation/ffx_frameinterpolation_pass.glsl" \
  -o "${OUT_DIR}/ffx_fi_interpolate.comp.spv"
echo "  OK  ffx_fi_interpolate.comp.spv"

# Remove stale v1.3 placeholder SPVs if present
rm -f "${OUT_DIR}"/fsr3_motion.comp.spv "${OUT_DIR}"/fsr3_upscale.comp.spv "${OUT_DIR}"/fsr3_rcas.comp.spv "${OUT_DIR}"/fsr3_framegen.comp.spv "${OUT_DIR}"/sgsr2_framegen.comp.spv

if command -v spirv-val >/dev/null 2>&1; then
  echo "Validating SPIR-V binaries with spirv-val..."
  spirv-val --target-env vulkan1.2 "${OUT_DIR}/pbr_rt.frag.spv"
  spirv-val --target-env vulkan1.2 "${OUT_DIR}/inst_rt.frag.spv"
  spirv-val --target-env vulkan1.2 "${OUT_DIR}/rt_refl_hw.comp.spv"
  spirv-val --target-env vulkan1.2 "${OUT_DIR}/pt_trace_hw.comp.spv"
  spirv-val --target-env vulkan1.1 "${OUT_DIR}/rt_refl_cs.comp.spv"
  spirv-val --target-env vulkan1.1 "${OUT_DIR}/rt_denoise.comp.spv"
  spirv-val --target-env vulkan1.1 "${OUT_DIR}/mfg_interp.comp.spv"
  spirv-val --target-env vulkan1.1 "${OUT_DIR}/mv_gen.comp.spv"
  spirv-val --target-env vulkan1.1 "${OUT_DIR}/voxel_inject.comp.spv"
  spirv-val --target-env vulkan1.1 "${OUT_DIR}/voxel_diffuse.comp.spv"
  spirv-val --target-env vulkan1.1 "${OUT_DIR}/particles_sim.comp.spv"
  spirv-val --target-env vulkan1.1 "${OUT_DIR}/particles.vert.spv"
  spirv-val --target-env vulkan1.1 "${OUT_DIR}/particles.frag.spv"
  for s in "${OUT_DIR}"/sgsr2_*.comp.spv; do spirv-val --target-env vulkan1.1 "${s}"; done
  for s in "${OUT_DIR}"/ffx_*.comp.spv;   do spirv-val --target-env vulkan1.2 "${s}"; done
  echo "  OK  ALL SPIR-V binaries passed spirv-val!"
fi
echo "All shaders compiled cleanly."
