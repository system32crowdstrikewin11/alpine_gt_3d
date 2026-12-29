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
    GpuImage trimSheet, trimNrm;   // 512x512 8-band PBR architectural trim atlas (steel/concrete/hazard/curb/vents/chrome/LED/plinth)
    GpuImage lightmapTex;          // 256x256 baked horizon AO + static sun shadow + indirect warm bounce
    GpuImage noise256;
    GpuImage flatNrm, white;
    GpuImage fontAtlas; // 16x6 ASCII 32..127
    GpuImage toonBodyDiff, toonBodyLm, toonBodyRamp;
    GpuImage toonHairDiff, toonHairLm, toonHairRamp;
    GpuImage toonFaceDiff, toonFaceSdf, toonMetalMap;
    GpuImage leafCardTex;
    GpuImage skyHdriTex;
    GpuImage satMap;

    void destroy(VkContext& vk);
};

struct TrackData;
struct PlatformIO;
TextureSet buildProceduralTextures(VkContext& vk, bool prefer8x8 = false, const PlatformIO* io = nullptr);
GpuImage bakeWorldLightmap(VkContext& vk, const TrackData& track, bool prefer8x8 = false);
GpuImage buildSatelliteMap(VkContext& vk, const TrackData& track);
void loadToonCharacterTextures(VkContext& vk, const PlatformIO* io, const char* charId, TextureSet& ts);

} // namespace apex
