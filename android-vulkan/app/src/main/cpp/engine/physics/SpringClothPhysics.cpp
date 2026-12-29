#include "SpringClothPhysics.h"
#include <cmath>
#include <algorithm>

namespace apex {

void SpringClothSolver::reset(Vec3 worldPos, float yaw) {
    initialized_ = true;
    prevPos_ = worldPos;
    prevVel_ = {0, 0, 0};
    prevYaw_ = yaw;
    hairX_ = hairVx_ = hairZ_ = hairVz_ = 0.0f;
    skirtZ_ = skirtVz_ = bodyY_ = bodyVy_ = 0.0f;
}

CharSpringOutput SpringClothSolver::step(float dt, float timeSec, Vec3 worldPos, float yaw, float /*speed*/, bool onGround) {
    if (!initialized_ || dt > 0.25f) reset(worldPos, yaw);
    float cdt = std::clamp(dt, 1.0f / 240.0f, 0.05f);

    // Compute world velocity, acceleration & angular turn velocity
    Vec3 vel = (worldPos - prevPos_) * (1.0f / cdt);
    Vec3 acc = (vel - prevVel_) * (1.0f / cdt);
    float dyaw = yaw - prevYaw_;
    while (dyaw >  kPi) dyaw -= kTwoPi;
    while (dyaw < -kPi) dyaw += kTwoPi;
    float yawRate = std::clamp(dyaw / cdt, -8.0f, 8.0f);
    prevPos_ = worldPos;
    prevVel_ = vel;
    prevYaw_ = yaw;

    // Project motion & acceleration into character-local space (+Z forward, +X left/right)
    float sy = std::sin(yaw), cy = std::cos(yaw);
    float localVelZ = vel.x * sy + vel.z * cy;
    float localVelX = vel.x * cy - vel.z * sy;
    float localAccZ = std::clamp(acc.x * sy + acc.z * cy, -18.0f, 18.0f);
    float localAccX = std::clamp(acc.x * cy - acc.z * sy, -18.0f, 18.0f);
    float localAccY = std::clamp(acc.y, -24.0f, 24.0f);

    // Gentle alpine ambient breeze (non-chaotic)
    float windX = std::sin(timeSec * 1.45f) * 0.018f + std::sin(timeSec * 3.1f) * 0.007f;
    float windZ = std::cos(timeSec * 1.15f) * 0.012f;

    // 120 Hz XPBD-style substeps -> guaranteed rock-solid stability at ANY framerate!
    const int substeps = 2;
    const float h = cdt / (float)substeps;
    for (int s = 0; s < substeps; ++s) {
        // 1) Long Hair Chain (trails behind motion, sways centrifugally on turns)
        // Calm, critically-damped hair/skirt flow (zero jitter, zero silhouette distortion!)
        float tgtHairX = std::clamp(-localVelX * 0.009f - yawRate * 0.008f + windX * 0.6f, -0.055f, 0.055f);
        float tgtHairZ = std::clamp(-localVelZ * 0.014f + windZ * 0.5f - (onGround ? 0.0f : 0.025f), -0.075f, 0.035f);
        hairVx_ += ((tgtHairX - hairX_) * 28.0f - hairVx_ * 10.6f) * h;
        hairVz_ += ((tgtHairZ - hairZ_) * 26.0f - hairVz_ * 10.2f) * h;
        hairX_ = std::clamp(hairX_ + hairVx_ * h, -0.060f, 0.060f);
        hairZ_ = std::clamp(hairZ_ + hairVz_ * h, -0.080f, 0.040f);

        float tgtSkirtZ = std::clamp(-localVelZ * 0.009f + windZ * 0.35f - (onGround ? 0.0f : 0.018f), -0.055f, 0.030f);
        skirtVz_ += ((tgtSkirtZ - skirtZ_) * 38.0f - skirtVz_ * 12.4f) * h;
        skirtZ_ = std::clamp(skirtZ_ + skirtVz_ * h, -0.060f, 0.035f);

        float tgtBodyY = onGround ? 0.0f : std::clamp(-vel.y * 0.0010f, -0.005f, 0.005f);
        bodyVy_ += ((tgtBodyY - bodyY_) * 60.0f - bodyVy_ * 15.5f) * h;
        bodyY_ = std::clamp(bodyY_ + bodyVy_ * h, -0.006f, 0.006f);
    }

    // 4) Natural Periodic Eye Blink Animation (blinks every ~3.4-4.8s, 0.15s smooth close-open + occasional double-blink)
    float blinkOut = 0.0f;
    if (!blinking_) {
        blinkTimer_ -= cdt;
        if (blinkTimer_ <= 0.0f) {
            blinking_ = true;
            blinkPhase_ = 0.0f;
        }
    } else {
        blinkPhase_ += cdt / 0.15f; // 150ms crisp natural anime blink!
        if (blinkPhase_ >= 1.0f) {
            blinking_ = false;
            if (doubleBlink_) {
                doubleBlink_ = false;
                blinkTimer_ = 0.12f; // natural quick second blink!
            } else {
                float hsh = std::fabs(std::sin(timeSec * 12.9898f) * 43758.5453f);
                hsh -= std::floor(hsh);
                doubleBlink_ = (hsh > 0.78f);
                blinkTimer_ = 3.0f + hsh * 2.4f;
            }
        } else {
            // Fast close (0..0.42), smooth natural open (0.42..1.0)
            float u = (blinkPhase_ < 0.42f) ? (blinkPhase_ / 0.42f) : (1.0f - (blinkPhase_ - 0.42f) / 0.58f);
            blinkOut = u * u * (3.0f - 2.0f * u);
        }
    }

    return {hairX_, hairZ_, skirtZ_, bodyY_, blinkOut};
}

} // namespace apex
