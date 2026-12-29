#pragma once
#include "Track.h"

namespace apex {

// Builds the full open-world sub-route network (Outer Alpine Ring, Valley Cross-Roads,
// Radial Mountain Connectors & Peak Spurs) and its 64x64 O(1) spatial acceleration grid.
void buildSubRoutes(TrackData& track);

// Builds unified GPU meshes for paved asphalt sub-routes & scenic valley dirt tracks (2 draw calls total!)
void buildSubRouteMeshes(VkContext& vk, const TrackData& track, WorldMeshes& wm);

} // namespace apex
