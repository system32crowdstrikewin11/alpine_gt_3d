#pragma once
#include <cstdint>
#include <vector>

namespace apex {

struct BcnMipLevel {
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t blocksX = 0;
    uint32_t blocksY = 0;
    std::vector<uint8_t> data; // BC1: 8 B/block, BC3/BC5: 16 B/block
};

// Zero-dependency Khronos-spec BCn (S3TC / RGTC) encoder & mipmap generator.
// Used on Adreno/Snapdragon/desktop Vulkan GPUs exposing textureCompressionBC.
//  - BC1: 4 bpp (8:1 compression) opaque RGB / grayscale roughness
//  - BC3: 8 bpp (4:1 compression) RGBA color + alpha
//  - BC5: 8 bpp (4:1 compression) high-precision RG tangent-space normal maps
std::vector<BcnMipLevel> encodeBc1MipChain(const uint8_t* rgba8, uint32_t width, uint32_t height,
                                           bool isSrgb, bool generateMips = true);
std::vector<BcnMipLevel> encodeBc3MipChain(const uint8_t* rgba8, uint32_t width, uint32_t height,
                                           bool isSrgb, bool generateMips = true);
std::vector<BcnMipLevel> encodeBc5MipChain(const uint8_t* rgba8, uint32_t width, uint32_t height,
                                           bool isNormalMap, bool generateMips = true);

// Spec-compliant reference decoders & PSNR helpers for unit tests.
void decodeBc1Block(const uint8_t block[8], uint8_t outRgba[16 * 4]);
void decodeBc5Block(const uint8_t block[16], uint8_t outRgba[16 * 4]);
double computeBc1Psnr(const uint8_t* origRgba, uint32_t width, uint32_t height, const BcnMipLevel& encoded);
double computeBc5NormalPsnr(const uint8_t* origRgba, uint32_t width, uint32_t height, const BcnMipLevel& encoded);

} // namespace apex
