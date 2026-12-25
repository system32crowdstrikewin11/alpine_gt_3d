#pragma once
#include "../scene/Track.h"
#include "../assets/ModelImporter.h"
#include <vector>

namespace apex {

struct TuningParams {
    float topSpeed = 295.0f;    // km/h
    float accel = 32.0f;        // m/s^2
    float nitroThrust = 1.65f;
    float nitroRegen = 1.0f;
    float brakeForce = 38.0f;
    float steerAgility = 2.05f;
    float grip = 8.4f;
    float driftSlip = 1.0f;
    float aeroDrag = 0.032f;
    float suspScale = 1.0f;
    float enginePitch = 1.0f;
};

struct TrafficCar {
    float s = 0, speed = 18.0f, laneOffset = -3.8f;
    Vec3 pos{0,0,0};
    float yaw = 0, pitch = 0;
    Vec3 color{0.8f,0.8f,0.8f};
    float nearMissCd = 0;
};

struct SmokePuff {
    float x, y, z, age, life, size;
    int kind = 0; // 0 = tire smoke, 1 = water splash / rooster-tail spray, 2 = wet-tire road mist
    float vx = 0.0f, vy = 0.0f, vz = 0.0f;
};

struct VehicleInput {
    float gas = 0, brk = 0, left = 0, right = 0;
    bool handbrake = false, boost = false;
};

struct CarState {
    float x = 0, y = 0, z = 0, vx = 0, vz = 0;
    float yaw = 0, pitch = 0, roll = 0;
    float speed = 0;    // km/h true ground-relative post-collision speed
    float vForward = 0; // m/s signed post-collision forward velocity
    float steer = 0, wheelSpin = 0;
    float rpm = 900.0f;
    int gear = 1;
    float nitro = 1.0f;
    bool braking = false, boosting = false, drifting = false;
    float slip = 0, suspPitch = 0, suspRoll = 0, backfire = 0;
    bool prevBoost = false;
    float impactCd = 0;
    bool inWater = false;
    float waterDepth = 0.0f;
    float wheelWaterDepth[4]{0.0f, 0.0f, 0.0f, 0.0f}; // FL, FR, RL, RR
    float wetness = 0.0f;      // 0..1 residual tire wetness (dries over ~6s on asphalt)
    float hydroplane = 0.0f;   // 0..1 dynamic hydroplane slip factor
    float entrySplash = 0.0f;  // 0..1 punchy splash slam impulse on water entry
    float wakeStrength = 0.0f;
    Vec3 wakePos{505.0f, 0.0f, 335.0f};
    static constexpr int kWakeNodeCount = 6;
    Vec4 wakeNodes[kWakeNodeCount]{}; // xyz = pos, w = strength (0..1)
    float wakeEmitTimer = 0.0f;
    int wakeCursor = 0;
    float waterSimTime = 0.0f;
    float s = 0;
    int lap = 1, maxLap = 3, nextCp = 1;
    float raceTime = 0, lapStart = 0, bestLap = 0, peakSpeed = 0;
    int nearMisses = 0, combo = 0;
    float comboTimer = 0;
    float physAccum = 0;
    bool hitWallThisStep = false;
    const char* landmark = "START STRAIGHT";
    const char* gearLabel() const {
        if (speed < 1.5f) return "N";
        if (vForward < -0.4f) return "R";
        if (vForward >= 0.4f) {
            static const char* gStr[] = {"1","1","2","3","4","5","6"};
            return gStr[std::clamp(gear, 1, 6)];
        }
        return "N";
    }
};

extern const TuningParams kPresetStock;
extern const TuningParams kPresetDrift;
extern const TuningParams kPresetHyper;
extern const TuningParams kPresetRally;
extern const TuningParams kPresetCruiser;

std::vector<TrafficCar> createTrafficFleet(const TrackData& track);
void resetCarToStart(CarState& car, const TrackData& track);
void respawnCarOnTrack(CarState& car, const TrackData& track);
void stepVehiclePhysics(CarState& car, std::vector<TrafficCar>& traffic, std::vector<SmokePuff>& smoke,
                        const TrackData& track, const std::vector<Checkpoint>& checkpoints,
                        const TuningParams& tune, const VehicleInput& in,
                        float halfW, float halfL, float offX, float offZ, float wheelR,
                        bool racing, bool timeTrial, float dt, bool& outFinished, int& outChimeHz,
                        float weatherGripMul = 1.0f);

} // namespace apex
