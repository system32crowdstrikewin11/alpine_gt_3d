#pragma once
#include <cstdint>
#include <vector>

namespace apex {

struct AstcMipLevel {
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t blockX = 4;
    uint32_t blockY = 4;
    uint32_t blocksX = 0;
    uint32_t blocksY = 0;
    std::vector<uint8_t> data; // 16 bytes per (blockX x blockY) ASTC LDR block
};

// Zero-dependency spec-compliant Khronos ASTC LDR encoder & mipmap chain generator.
// Supports multiple hardware footprints:
//   - 4x4 (8.00 bpp, 4:1): hero/normal/road/city textures
//   - 6x6 (3.56 bpp, 9:1): concrete/rock/bark/terrain/jungle/airport textures
//   - 8x8 (2.00 bpp, 16:1): low-VRAM / potato / macro textures
// Uses block_mode = 0x053 (single plane, 4x4 weight grid, 3-bit weights 0..7) +
// 1 partition + CEM 8 (LDR RGB Direct, exact 8-bit endpoints), Khronos exact
// bilinear weight-grid infill for 6x6 & 8x8, PCA + weighted least-squares endpoint
// & coordinate-descent infill grid refinement, blue-contraction guard, and ThreadPool parallelism.
std::vector<AstcMipLevel> encodeAstcMipChain(const uint8_t* rgba8, uint32_t width, uint32_t height,
                                             uint32_t blockX, uint32_t blockY,
                                             bool isSrgb, bool isNormalMap, bool generateMips = true);

// Convenience wrapper for 4x4 footprint.
std::vector<AstcMipLevel> encodeAstc4x4MipChain(const uint8_t* rgba8, uint32_t width, uint32_t height,
                                                bool isSrgb, bool isNormalMap, bool generateMips = true);

// Bit-exact spec reference decoder for unit testing (computes PSNR / validates block legality).
bool decodeAstcBlock(const uint8_t block[16], uint32_t blockX, uint32_t blockY, uint8_t* outRgba);
bool decodeAstc4x4Block(const uint8_t block[16], uint8_t outRgba[16 * 4]);
double computeAstcPsnr(const uint8_t* origRgba, uint32_t width, uint32_t height, const AstcMipLevel& encoded);
double computeAstc4x4Psnr(const uint8_t* origRgba, uint32_t width, uint32_t height, const AstcMipLevel& encoded);

} // namespace apex
