#pragma once
#include <cstdint>
#include <vector>

namespace apex {

struct Etc2MipLevel {
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t blocksX = 0;
    uint32_t blocksY = 0;
    std::vector<uint8_t> data; // ETC2 RGB8: 8 B/block, EAC RG11: 16 B/block
};

// Zero-dependency Khronos-spec ETC2 RGB8 & EAC RG11 encoder + mipmap generator.
// Completes universal compressed texture coverage alongside ASTC 4x4 and BC1/BC5
// (mandatory on Vulkan 1.0+ devices exposing textureCompressionETC2).
//  - ETC2 RGB8: 4 bpp (8:1 compression) opaque albedo & roughness maps
//  - EAC RG11:  8 bpp (4:1 compression) high-precision RG tangent-space normal maps
std::vector<Etc2MipLevel> encodeEtc2RgbMipChain(const uint8_t* rgba8, uint32_t width, uint32_t height,
                                                bool isSrgb, bool generateMips = true);
std::vector<Etc2MipLevel> encodeEacRg11MipChain(const uint8_t* rgba8, uint32_t width, uint32_t height,
                                                bool isNormalMap, bool generateMips = true);

// Spec-compliant reference decoders & PSNR helpers for unit testing.
void decodeEtc2RgbBlock(const uint8_t block[8], uint8_t outRgba[16 * 4]);
void decodeEacR11Block(const uint8_t block[8], uint8_t out16[16]);
void decodeEacRg11Block(const uint8_t block[16], uint8_t outRgba[16 * 4]);
double computeEtc2RgbPsnr(const uint8_t* origRgba, uint32_t width, uint32_t height, const Etc2MipLevel& encoded);
double computeEacRg11NormalPsnr(const uint8_t* origRgba, uint32_t width, uint32_t height, const Etc2MipLevel& encoded);

} // namespace apex
