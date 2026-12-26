#pragma once
#include <cstdint>
#include <vector>

namespace apex {

struct AstcMipLevel {
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t blocksX = 0;
    uint32_t blocksY = 0;
    std::vector<uint8_t> data; // 16 bytes per 4x4 block (VK_FORMAT_ASTC_4x4_*_BLOCK)
};

// Zero-dependency spec-compliant Khronos ASTC 4x4 LDR encoder & mipmap chain generator.
// Uses block_mode = 0x053 (single plane, 4x4 weight grid, 3-bit weights 0..7) +
// 1 partition + CEM 8 (LDR RGB Direct, exact 8-bit endpoints) with PCA + least-squares
// endpoint refinement and blue-contraction prevention.
// Supported natively in hardware on ARM Mali AND Qualcomm Snapdragon/Adreno Vulkan GPUs!
std::vector<AstcMipLevel> encodeAstc4x4MipChain(const uint8_t* rgba8, uint32_t width, uint32_t height,
                                                bool isSrgb, bool isNormalMap, bool generateMips = true);

// Bit-exact spec reference decoder for unit testing (computes PSNR / validates block legality).
bool decodeAstc4x4Block(const uint8_t block[16], uint8_t outRgba[16 * 4]);
double computeAstc4x4Psnr(const uint8_t* origRgba, uint32_t width, uint32_t height, const AstcMipLevel& encoded);

} // namespace apex
