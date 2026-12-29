#pragma once
#include "Track.h"

namespace apex {

struct TrainCarTransform {
    Mat4 model;
    Vec3 pos;
    float yaw = 0.0f;
};

struct AlpineTrainState {
    static constexpr int kCarCount = 4; // 1 Locomotive + 3 Passenger Coaches
    TrainCarTransform cars[kCarCount];
    Vec3 headPos{0, 0, 0};
};

// Builds elevated alpine viaduct railway track + detailed locomotive, passenger coach & glow meshes
void buildAlpineTrainMeshes(VkContext& vk, const TrackData& track, WorldMeshes& wm);

// Evaluates articulated locomotive + 3 passenger coach transforms at elapsed time t (seconds)
AlpineTrainState evaluateAlpineTrain(const TrackData& track, float timeSec);

} // namespace apex
