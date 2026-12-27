#pragma once
#include "../vk/VkContext.h"
#include <cstdint>

namespace apex {

struct TextureSet {
    GpuImage roadAlb, roadNrm, roadRgh;
    GpuImage concrete, concreteNrm, concreteRgh;
    GpuImage guardrail, guardrailRgh;
    GpuImage terrain, rock, rockNrm;
    GpuImage bark, barkNrm;
    GpuImage cityAlb, cityNrm, cityRgh;
    GpuImage jungleAlb, jungleNrm;
    GpuImage airportAlb, airportNrm;
    GpuImage noise256;
    GpuImage flatNrm, white;
    GpuImage fontAtlas; // 16x6 ASCII 32..127

    void destroy(VkContext& vk);
};

TextureSet buildProceduralTextures(VkContext& vk, bool prefer8x8 = false);

} // namespace apex
