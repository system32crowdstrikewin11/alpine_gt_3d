#include "VehiclePhysics.h"
#include "../core/ThreadPool.h"
#include "../core/ObjectPool.h"
#include <cmath>
#include <algorithm>

namespace apex {



static float sampleRenderedTerrainY(const TrackData& track, float x, float z) {
    constexpr float kGridN = 256.0f;
    constexpr float kCell  = kTerrainSpan / kGridN;
    float gx = clampf((x + kTerrainSpan * 0.5f) / kCell, 0.0f, kGridN - 1.001f);
    float gz = clampf((z + kTerrainSpan * 0.5f) / kCell, 0.0f, kGridN - 1.001f);
    int ix = (int)std::floor(gx), iz = (int)std::floor(gz);
    float fx = gx - (float)ix, fz = gz - (float)iz;
    float x0 = -kTerrainSpan * 0.5f + (float)ix * kCell;
    float z0 = -kTerrainSpan * 0.5f + (float)iz * kCell;
    float h00 = track.getTerrainHeight(x0,         z0);
    float h10 = track.getTerrainHeight(x0 + kCell, z0);
    float h01 = track.getTerrainHeight(x0,         z0 + kCell);
    float h11 = track.getTerrainHeight(x0 + kCell, z0 + kCell);
    if (fx >= fz) return h00 + (h10 - h00) * fx + (h11 - h10) * fz;
    return h00 + (h01 - h00) * fz + (h11 - h01) * fx;
}

static const char* computeOpenWorldLandmark(const TrackData& track, float x, float y, float z) {
    TrackQuery lq = track.queryNearest(x, z);
    if (lq.dist > kRoadHalfW + 24.0f) {
        SubRouteHit lsr = track.querySubRoute(x, z);
        bool onSub = lsr.valid && (lsr.dist <= lsr.halfW + 1.2f);
        float radDist = std::hypot(x, z);
        float ox = x + std::sin(z * 0.015f) * 48.0f;
        float oz = z + std::cos(x * 0.015f) * 48.0f;
        if (radDist > 760.0f) return (y > 75.0f) ? "SNOW MOUNTAIN RING" : "OUTER ALPINE RING";
        if (onSub) return lsr.isDirt ? "VALLEY DIRT TRAIL" : "VALLEY CROSSROAD";
        if (std::hypot(x + 135.0f, z - 365.0f) < 185.0f && y < kLakeY + 7.5f) return "ALPINE LAKE BEACH";
        if (ox > 20.0f && ox < 270.0f && oz > -195.0f && oz < 120.0f) return "MUSTARD FIELDS";
        if (ox > -235.0f && ox < 20.0f && oz > -140.0f && oz < 180.0f) return "PADDY TERRACES";
        if (x > 420.0f && z > 220.0f) return "WATERFALL VALLEY";
        return (y > 68.0f) ? "HIGH ALPINE PEAKS" : "ALPINE BACKCOUNTRY";
    }
    return track.getLandmarkName(lq.sample.frac);
}

const TuningParams kPresetStock   = {295, 32, 1.65f, 1.0f, 38, 2.05f,  8.4f, 1.0f, 0.032f, 1.0f, 1.0f};
const TuningParams kPresetDrift   = {275, 36, 1.55f, 1.4f, 34, 2.60f,  5.2f, 2.6f, 0.034f, 1.25f, 1.12f};
const TuningParams kPresetHyper   = {450, 54, 2.15f, 1.5f, 52, 2.25f, 10.6f, 0.9f, 0.018f, 0.72f, 1.32f};
const TuningParams kPresetRally   = {240, 38, 1.45f, 1.3f, 44, 2.45f,  7.0f, 1.8f, 0.042f, 1.85f, 0.92f};
const TuningParams kPresetCruiser = {235, 22, 1.35f, 0.9f, 30, 1.45f,  6.8f, 1.0f, 0.045f, 1.40f, 0.78f};

static inline bool isPointInLake(float x, float z) {
    float ex = (x - kLakeCX) / kLakeRX;
    float ez = (z - kLakeCZ) / kLakeRZ;
    return (ex * ex + ez * ez) <= 1.06f;
}

static inline bool isPointInRiver(float x, float z) {
    return (x >= kRiverXMin && x <= kRiverXMax &&
            std::fabs(z - riverCenterZ(x)) < (kRiverHalfW + 24.0f));
}

static inline float sampleWalkableHeight(float x, float z, const TrackData& track, const TrackQuery& q) {
    float roadDist = std::fabs((x - q.sample.pos.x) * q.sample.right.x + (z - q.sample.pos.z) * q.sample.right.z);
    if (roadDist <= kRoadHalfW + 0.6f) {
        return q.sample.pos.y;
    }
    return track.getTerrainHeight(x, z, &q);
}

static float hashRand(float seed) {
    float s = std::sin(seed * 12.9898f + 78.233f) * 43758.5453f;
    return s - std::floor(s);
}

std::vector<TrafficCar> createTrafficFleet(const TrackData& track, int count) {
    const Vec3 cols[] = {
        {0.82f,0.84f,0.88f}, {0.18f,0.22f,0.32f}, {0.65f,0.16f,0.16f},
        {0.14f,0.38f,0.52f}, {0.72f,0.68f,0.58f}, {0.20f,0.24f,0.22f}
    };
    std::vector<TrafficCar> out;
    int n = std::clamp(count, 0, 28);
    if (n == 0) return out;
    out.reserve(n);
    for (int i = 0; i < n; ++i) {
        TrafficCar tc;
        tc.s = ((float)i / (float)n) * track.totalLen;
        bool oncoming = (i % 2 == 1);
        bool fastLane = ((i / 2) % 2 == 1);
        tc.laneOffset = oncoming ? (fastLane ? -2.0f : -5.2f) : (fastLane ? 2.0f : 5.2f);
        tc.speed = (oncoming ? -1.0f : 1.0f) * (15.5f + (i % 5) * 3.1f + (fastLane ? 4.5f : 0.0f));
        tc.color = cols[i % 6];
        auto sp = track.sampleAtS(tc.s);
        tc.pos = sp.pos + sp.right * tc.laneOffset;
        float dir = tc.speed >= 0 ? 1.0f : -1.0f;
        tc.yaw = std::atan2(sp.tan.x * dir, sp.tan.z * dir);
        tc.pitch = std::asin(clampf(sp.tan.y * dir, -0.35f, 0.35f));
        out.push_back(tc);
    }
    return out;
}

void resetBarriers(CarState& car) {
    car.brokenRails.assign(kTrackN * 2, 0);
    car.debris.clear();
    car.brokenBarrierCount = 0;
}

void resetCarToStart(CarState& car, const TrackData& track) {
    auto sp = track.sampleAtS(12.0f);
    car.x = sp.pos.x + sp.right.x * 1.9f;
    car.y = sp.pos.y;
    car.z = sp.pos.z + sp.right.z * 1.9f;
    car.yaw = std::atan2(sp.tan.x, sp.tan.z);
    car.pitch = std::asin(clampf(sp.tan.y, -0.4f, 0.4f));
    car.roll = 0; car.vx = 0; car.vz = 0; car.speed = 0; car.vForward = 0;
    car.steer = 0; car.suspPitch = 0; car.suspRoll = 0;
    car.rpm = 900.0f; car.gear = 1; car.nitro = 1.0f; car.impactCd = 0;
    car.s = 12.0f; car.lap = 1; car.nextCp = 1; car.raceTime = 0; car.lapStart = 0;
    car.nearMisses = 0; car.combo = 0; car.comboTimer = 0; car.physAccum = 0;
    car.driftAngle = 0.0f; car.driftScore = 0.0f; car.driftHold = 0.0f; car.driftMult = 1;
    car.offRoad = false; car.lockedBrakes = false;
    car.inWater = false; car.waterDepth = 0.0f; car.wetness = 0.0f; car.hydroplane = 0.0f;
    car.entrySplash = 0.0f; car.wakeStrength = 0.0f; car.wakeEmitTimer = 0.0f; car.wakeCursor = 0;
    for (int i = 0; i < 4; ++i) car.wheelWaterDepth[i] = 0.0f;
    for (int i = 0; i < CarState::kWakeNodeCount; ++i) car.wakeNodes[i] = {505.0f, kLakeY, 335.0f, 0.0f};
    if (car.brokenRails.size() != kTrackN * 2) resetBarriers(car);
    car.landmark = track.getLandmarkName(sp.frac);
}

void respawnCarOnTrack(CarState& car, const TrackData& track) {
    auto q = track.queryTrackInterpolated(car.x, car.z);
    const auto& sp = q.sample;
    car.x = sp.pos.x + sp.right.x * 1.9f;
    car.y = sp.pos.y;
    car.z = sp.pos.z + sp.right.z * 1.9f;
    car.yaw = std::atan2(sp.tan.x, sp.tan.z);
    car.pitch = std::asin(clampf(sp.tan.y, -0.4f, 0.4f));
    car.roll = 0; car.vx = 0; car.vz = 0; car.speed = 0; car.vForward = 0; car.steer = 0; car.physAccum = 0;
    car.offRoad = false; car.lockedBrakes = false;
    car.inWater = false; car.waterDepth = 0.0f; car.hydroplane = 0.0f; car.entrySplash = 0.0f;
}

void enterOnFoot(PlayerState& pl, const CarState& car, const TrackData& track) {
    float rgtX = std::cos(car.yaw), rgtZ = -std::sin(car.yaw);
    pl.active = true;
    pl.x = car.x - rgtX * 1.85f;
    pl.z = car.z - rgtZ * 1.85f;
    TrackQuery q = track.queryTrackInterpolated(pl.x, pl.z);
    pl.y = std::max(sampleWalkableHeight(pl.x, pl.z, track, q), kLakeY - 0.55f);
    pl.vx = pl.vy = pl.vz = 0.0f;
    pl.yaw = car.yaw;
    pl.pitch = -0.05f;
    pl.walkPhase = 0.0f;
    pl.onGround = true;
    pl.inWater = false;
    pl.moving = false;
    pl.sprinting = false;
    pl.splashCd = 0.0f;
}

void stepOnFootPhysics(PlayerState& pl, const CarState& car, const TrackData& track,
                       std::vector<SmokePuff>& smoke, const VehicleInput& in,
                       float dt, float smokeDensity) {
    if (!pl.active) return;
    dt = std::min(dt, 0.05f);
    // Smooth 360-degree camera-relative Virtual Joystick OR classic WASD fallback!
    float joyMag = std::hypot(in.joyX, in.joyY);
    float tgtVx = 0.0f, tgtVz = 0.0f;
    if (joyMag > 0.16f) {
        // Crisp, drift-free thumbstick with 16% deadzone & instant stop when released!
        float raw = clampf((joyMag - 0.16f) / 0.84f, 0.0f, 1.0f);
        float mag = 0.30f * raw + 0.70f * raw * raw;
        float cFwdX = std::sin(in.camYaw), cFwdZ = std::cos(in.camYaw);
        float cRgtX = -cFwdZ, cRgtZ = cFwdX;
        float wx = cFwdX * (-in.joyY) + cRgtX * in.joyX;
        float wz = cFwdZ * (-in.joyY) + cRgtZ * in.joyX;
        float wl = std::hypot(wx, wz);
        if (wl > 1e-4f) {
            wx /= wl; wz /= wl;
            float desiredYaw = std::atan2(wx, wz);
            pl.yaw += wrapAngle(desiredYaw - pl.yaw) * (1.0f - std::exp(-9.5f * dt));
            pl.sprinting = in.boost && raw > 0.22f;
            float moveSpd = (pl.sprinting ? 5.8f : 2.55f) * mag;
            if (pl.inWater) moveSpd *= 0.68f;
            tgtVx = wx * moveSpd;
            tgtVz = wz * moveSpd;
        }
    } else {
        float turn = (in.left - in.right) * 2.15f;
        pl.yaw += turn * dt;
        float fwdX = std::sin(pl.yaw), fwdZ = std::cos(pl.yaw);
        float moveIn = in.gas - in.brk;
        pl.sprinting = in.boost && std::fabs(moveIn) > 0.05f;
        float moveSpd = pl.sprinting ? 9.8f : 4.8f;
        if (pl.inWater) moveSpd *= 0.65f;
        tgtVx = fwdX * moveIn * moveSpd;
        tgtVz = fwdZ * moveIn * moveSpd;
    }
    pl.vx = expLerp(pl.vx, tgtVx, 10.0f, dt);
    pl.vz = expLerp(pl.vz, tgtVz, 10.0f, dt);
    pl.x = clampf(pl.x + pl.vx * dt, -980.0f, 980.0f);
    pl.z = clampf(pl.z + pl.vz * dt, -980.0f, 980.0f);

    // Light collision avoidance against parked player car footprint
    float dxC = pl.x - car.x, dzC = pl.z - car.z;
    float dC = std::hypot(dxC, dzC);
    if (dC < 1.55f && dC > 1e-4f) {
        pl.x = car.x + (dxC / dC) * 1.55f;
        pl.z = car.z + (dzC / dC) * 1.55f;
    }

    TrackQuery q = track.queryTrackInterpolated(pl.x, pl.z);
    float groundY = sampleWalkableHeight(pl.x, pl.z, track, q);
    float floorY = std::max(groundY, kLakeY - 0.55f);
    bool inLake = isPointInLake(pl.x, pl.z) && groundY < kLakeY + 0.05f;
    bool inRiv = isPointInRiver(pl.x, pl.z) && groundY < kLakeY + 0.05f;
    pl.inWater = (inLake || inRiv) && pl.y < kLakeY + 0.25f;

    if (in.handbrake && pl.onGround) {
        pl.vy = 6.2f;
        pl.onGround = false;
    }
    pl.vy -= 16.0f * dt;
    pl.y += pl.vy * dt;
    if (pl.y <= floorY) {
        pl.y = floorY;
        pl.vy = 0.0f;
        pl.onGround = true;
    }

    float spd = std::hypot(pl.vx, pl.vz);
    pl.moving = spd > 0.25f;
    if (pl.moving && pl.onGround) {
        pl.walkPhase += dt * (pl.sprinting ? 11.5f : 7.2f) * clampf(spd / 4.5f, 0.4f, 1.4f);
    }

    pl.splashCd -= dt;
    if (pl.inWater && pl.moving && pl.splashCd <= 0.0f && smokeDensity > 0.05f && smoke.size() < 120) {
        pl.splashCd = pl.sprinting ? 0.08f : 0.14f;
        for (float s : {-0.22f, 0.22f}) {
            float rgtX = std::cos(pl.yaw), rgtZ = -std::sin(pl.yaw);
            smoke.push_back({pl.x + rgtX * s, kLakeY + 0.10f, pl.z + rgtZ * s,
                             0.0f, 0.42f, 0.35f * clampf(smokeDensity, 0.4f, 1.6f), 1,
                             rgtX * s * 4.5f, 1.9f, rgtZ * s * 4.5f, 0.86f, 0.94f, 1.0f});
        }
    }
}

static void spawnBarrierShatter(CarState& car, std::vector<SmokePuff>& smoke,
                                float x, float y, float z, float outNx, float outNz,
                                float spd, float smokeDensity) {
    // 3 spinning corrugated steel debris beams flying outward
    for (int i = 0; i < 3 && car.debris.size() < 36; ++i) {
        float seed = car.waterSimTime * 19.3f + (float)i * 7.13f + x * 0.11f;
        float r1 = hashRand(seed) - 0.5f;
        float r2 = hashRand(seed + 3.7f);
        float spread = r1 * 6.5f;
        float tX = -outNz, tZ = outNx;
        float boostV = clampf(spd * 0.55f, 5.5f, 18.0f);
        car.debris.push_back({
            x + tX * (float)(i - 1) * 1.4f, y + 0.55f + r2 * 0.25f, z + tZ * (float)(i - 1) * 1.4f,
            outNx * (boostV + r2 * 5.0f) + tX * spread,
            4.5f + r2 * 4.2f,
            outNz * (boostV + r2 * 5.0f) + tZ * spread,
            r1 * 2.0f, std::atan2(outNx, outNz), r2 * 1.5f,
            (hashRand(seed + 5.1f) - 0.5f) * 9.0f,
            (hashRand(seed + 8.3f) - 0.5f) * 8.0f,
            (hashRand(seed + 2.9f) - 0.5f) * 10.0f,
            0.0f, 4.8f
        });
    }
    if (smokeDensity <= 0.05f) return;
    int spkN = (int)(12 * clampf(smokeDensity, 0.3f, 1.8f));
    for (int i = 0; i < spkN && smoke.size() < 160; ++i) {
        float seed = car.waterSimTime * 31.7f + (float)i * 4.19f + z * 0.13f;
        float r1 = hashRand(seed) - 0.5f;
        float r2 = hashRand(seed + 1.9f);
        float r3 = hashRand(seed + 4.3f) - 0.5f;
        smoke.push_back({
            x + r1 * 0.8f, y + 0.65f + r2 * 0.25f, z + r3 * 0.8f,
            0.0f, 0.35f + r2 * 0.35f, 0.32f + r2 * 0.22f, 5,
            outNx * (4.0f + r2 * 9.0f) + r1 * 7.0f,
            2.2f + r2 * 6.0f,
            outNz * (4.0f + r2 * 9.0f) + r3 * 7.0f,
            1.0f, 0.68f, 0.24f
        });
    }
    for (int i = 0; i < 6 && smoke.size() < 160; ++i) {
        float r1 = hashRand(car.waterSimTime * 11.1f + i * 2.7f) - 0.5f;
        smoke.push_back({
            x + r1 * 1.4f, y + 0.45f, z - r1 * 1.4f,
            0.0f, 1.05f, 0.85f, 4,
            outNx * 2.2f + r1 * 2.0f, 1.6f + std::fabs(r1) * 1.4f, outNz * 2.2f - r1 * 2.0f,
            0.72f, 0.70f, 0.66f
        });
    }
}

static TrackSample substep(CarState& car, std::vector<SmokePuff>& smoke,
                           const TrackData& track, const std::vector<Checkpoint>& checkpoints,
                           std::vector<TrafficCar>& traffic,
                           const TuningParams& tune, const VehicleInput& in,
                           float halfW, float halfL, float offX, float offZ,
                           bool racing, bool timeTrial, float dt, bool& outFinished, int& outChimeHz,
                           int barrierMode, float smokeDensity, float weatherSnow) {
    if (!racing) return track.queryTrackInterpolated(car.x, car.z).sample;
    if (car.brokenRails.size() != kTrackN * 2) resetBarriers(car);

    bool wantBoost = in.boost && car.nitro > 0.05f && in.gas > 0.0f;
    if (wantBoost) car.nitro = std::max(0.0f, car.nitro - dt * (0.28f / std::max(tune.nitroRegen, 0.25f)));
    else car.nitro = std::min(1.0f, car.nitro + dt * (in.handbrake ? 0.14f : 0.06f) * tune.nitroRegen);

    float fwdX = std::sin(car.yaw), fwdZ = std::cos(car.yaw);
    float rgtX = std::cos(car.yaw), rgtZ = -std::sin(car.yaw);
    float vF = car.vx * fwdX + car.vz * fwdZ;
    float vR = car.vx * rgtX + car.vz * rgtZ;
    float speedAbs = std::hypot(car.vx, car.vz);

    // Pre-query BOTH main highway AND all 11 open-world sub-routes so paved new roads handle like real asphalt!
    TrackQuery qPre = track.queryTrackInterpolated(car.x, car.z);
    float latPre = (car.x - qPre.sample.pos.x) * qPre.sample.right.x + (car.z - qPre.sample.pos.z) * qPre.sample.right.z;
    SubRouteHit srPre = track.querySubRoute(car.x, car.z);
    bool onPavedSub = srPre.valid && !srPre.isDirt && (srPre.dist <= srPre.halfW + 0.85f);
    bool onDirtSub  = srPre.valid &&  srPre.isDirt && (srPre.dist <= srPre.halfW + 0.85f);
    bool offRoadNow = (std::fabs(latPre) > (kRoadHalfW + 0.65f)) && !onPavedSub;
    car.offRoad = offRoadNow && !onDirtSub;
    float terrPreY = (std::fabs(latPre) > (kRoadHalfW + 0.65f)) ? track.getTerrainHeight(car.x, car.z, &qPre) : qPre.sample.pos.y;
    bool onSnowOff = car.offRoad && (terrPreY > 56.0f || weatherSnow > 0.35f);
    bool onJungleOff = car.offRoad && qPre.sample.isJungle;
    float surfaceGripMul = 1.0f;
    float surfaceDragMul = 1.0f;
    if (onDirtSub) {
        surfaceGripMul = 0.86f; surfaceDragMul = 1.12f; // Crisp rally gravel road handling!
    } else if (car.offRoad) {
        if (onSnowOff) { surfaceGripMul = 0.62f; surfaceDragMul = 1.38f; }
        else if (onJungleOff) { surfaceGripMul = 0.66f; surfaceDragMul = 1.65f; }
        else { surfaceGripMul = 0.76f; surfaceDragMul = 1.40f; }
    }

    float topMs = tune.topSpeed / 3.6f;
    float revMaxMs = clampf(35.0f * (tune.topSpeed / 295.0f), 30.0f, 50.0f) / 3.6f;
    float baseAccel = tune.accel * (wantBoost ? tune.nitroThrust : 1.0f);
    float effTop = wantBoost ? topMs * 1.12f : topMs;
    float accel = baseAccel * (1.0f - clampf(speedAbs / std::max(effTop * 1.02f, 10.0f), 0.0f, 0.92f));

    if (in.gas > 0.0f) {
        if (vF < -0.6f) vF += tune.brakeForce * dt;
        else vF += accel * dt;
    }
    if (in.brk > 0.0f) {
        if (vF > 0.8f) vF -= tune.brakeForce * dt;
        else vF = std::max(-revMaxMs, vF - 10.0f * dt);
    }
    if (in.handbrake) vF *= std::exp(-2.2f * dt);

    vF -= vF * (tune.aeroDrag * surfaceDragMul + tune.aeroDrag * 0.052f * std::fabs(vF)) * dt;
    if (vF > effTop * 1.06f) vF = expLerp(vF, effTop * 1.06f, 3.5f, dt);
    if (vF < -revMaxMs) vF = -revMaxMs;
    if (in.gas == 0.0f && in.brk == 0.0f && std::hypot(vF, vR) < 0.15f) { vF = 0; vR = 0; }

    float steerLim = lerpf(1.0f, 0.56f, smoothstep(15.0f, 78.0f, speedAbs));
    float steerTgt = (in.left - in.right) * steerLim;
    float steerK = std::fabs(steerTgt) < std::fabs(car.steer) ? 18.0f : 14.0f;
    car.steer = expLerp(car.steer, steerTgt, steerK, dt);
    float dirSign = vF >= -0.35f ? 1.0f : -1.0f;
    float turnRate = car.steer * tune.steerAgility * (in.handbrake ? 1.38f : 1.0f) * smoothstep(0.0f, 7.5f, speedAbs) * dirSign;
    car.yaw += turnRate * dt;

    float gSteerT = smoothstep(0.08f, 0.55f, std::fabs(car.steer));
    float gSpeedT = smoothstep(22.0f, 58.0f, speedAbs);
    float normGrip = lerpf(tune.grip, tune.grip * 0.67f, gSteerT * gSpeedT) * surfaceGripMul;
    float grip = in.handbrake ? std::max(1.2f, tune.grip * 0.25f) : normGrip;
    vR *= std::exp(-grip * dt);
    vR -= turnRate * vF * (in.handbrake ? 0.044f : 0.0085f) * tune.driftSlip * dt;
    if (in.gas == 0.0f && in.brk == 0.0f && std::hypot(vF, vR) < 0.15f) { vF = 0; vR = 0; }

    float nfX = std::sin(car.yaw), nfZ = std::cos(car.yaw);
    float nrX = std::cos(car.yaw), nrZ = -std::sin(car.yaw);
    car.vx = nfX * vF + nrX * vR;
    car.vz = nfZ * vF + nrZ * vR;
    car.x += car.vx * dt;
    car.z += car.vz * dt;
    car.slip = clampf(std::fabs(vR) / 9.5f, 0.0f, 1.0f);
    float slipDeg = (speedAbs > 6.0f) ? (std::atan2(vR, std::max(std::fabs(vF), 2.8f)) * (180.0f / kPi)) : 0.0f;
    car.driftAngle = expLerp(car.driftAngle, slipDeg, 12.0f, dt);
    car.drifting = (car.slip > 0.38f && std::fabs(car.driftAngle) > 15.0f && speedAbs > 10.0f)
                || (in.handbrake && car.slip > 0.26f && speedAbs > 9.0f);
    car.lockedBrakes = (in.handbrake && speedAbs > 10.0f) || (in.brk > 0.90f && vF > 22.0f && car.slip > 0.18f);
    if (std::fabs(car.driftAngle) > 14.0f && car.slip > 0.30f && speedAbs > 9.5f && !car.inWater) {
        car.driftHold = 1.85f;
        car.driftScore += std::fabs(car.driftAngle) * speedAbs * 0.45f * dt;
        car.driftMult = std::min(5, 1 + (int)(car.driftScore / 6500.0f));
    } else if (car.driftHold > 0.0f) {
        car.driftHold = std::max(0.0f, car.driftHold - dt);
        if (car.driftHold <= 0.0f) { car.driftScore = 0.0f; car.driftMult = 1; }
    }

    // Soft world heightfield containment so car never drives off the edge
    if (std::fabs(car.x) > 1145.0f) { car.x = clampf(car.x, -1145.0f, 1145.0f); car.vx *= -0.3f; }
    if (std::fabs(car.z) > 1145.0f) { car.z = clampf(car.z, -1145.0f, 1145.0f); car.vz *= -0.3f; }

    // Breakable / Solid / Off guardrail handling (4-corner containment only when rail is intact!)
    TrackQuery q = track.queryTrackInterpolated(car.x, car.z);
    TrackSample sp = q.sample;
    float rx = sp.right.x, rz = sp.right.z;
    const float safeWall = kRoadHalfW - 0.15f;
    float maxCenterLat = std::max(1.2f, safeWall - halfW);
    float latCenter = (car.x - sp.pos.x) * rx + (car.z - sp.pos.z) * rz;
    float mnC = 1e9f, mxC = -1e9f;
    for (float sx : {-halfW + offX, halfW + offX}) {
        for (float sz : {-halfL + offZ, halfL + offZ}) {
            float wx = car.x + nrX * sx + nfX * sz, wz = car.z + nrZ * sx + nfZ * sz;
            float cl = (wx - sp.pos.x) * rx + (wz - sp.pos.z) * rz;
            mnC = std::min(mnC, cl); mxC = std::max(mxC, cl);
        }
    }

    // Only collide with guardrail if we are near the road surface band (not already deep off-road returning from far away!)
    bool atSubJunction = !sp.isBridge && !sp.isTunnel && track.isNearSubRoute(car.x, car.z, 6.2f);
    bool inRailBand = !atSubJunction && (std::fabs(latCenter) < kRoadHalfW + 3.2f) && (std::fabs(car.y - sp.pos.y) < 3.5f);
    if (barrierMode != 2 && inRailBand) {
        float push = 0.0f, hitSign = 0.0f;
        if (mxC > safeWall) { push = safeWall - mxC; hitSign = 1.0f; }
        else if (mnC < -safeWall) { push = -safeWall - mnC; hitSign = -1.0f; }
        if (latCenter + push > maxCenterLat && latCenter <= maxCenterLat + 1.4f) { push = maxCenterLat - latCenter; hitSign = 1.0f; }
        else if (latCenter + push < -maxCenterLat && latCenter >= -maxCenterLat - 1.4f) { push = -maxCenterLat - latCenter; hitSign = -1.0f; }

        if (hitSign != 0.0f) {
            int sideIdx = (hitSign > 0.0f) ? 1 : 0;
            bool alreadyBroken = (car.brokenRails[q.idx * 2 + sideIdx] != 0);
            bool allowBreak = (barrierMode == 0) && !sp.isBridge && !sp.isTunnel;
            float vOut = (car.vx * rx + car.vz * rz) * hitSign;

            if (!alreadyBroken) {
                if (allowBreak && vOut > 8.8f) {
                    // SHATTER barrier segments! Let the car burst straight through into off-road free roam!
                    for (int di = -1; di <= 1; ++di) {
                        int segIdx = (q.idx + di + kTrackN) % kTrackN;
                        if (car.brokenRails[segIdx * 2 + sideIdx] == 0) {
                            car.brokenRails[segIdx * 2 + sideIdx] = 1;
                            car.brokenBarrierCount++;
                        }
                    }
                    spawnBarrierShatter(car, smoke,
                                        sp.pos.x + rx * hitSign * kRoadHalfW, sp.pos.y, sp.pos.z + rz * hitSign * kRoadHalfW,
                                        rx * hitSign, rz * hitSign, speedAbs, smokeDensity);
                    car.vx *= 0.80f;
                    car.vz *= 0.80f;
                    car.hitWallThisStep = true;
                    outChimeHz = 140;
                } else {
                    // Solid bounce/scrape containment
                    car.hitWallThisStep = true;
                    car.x += rx * push; car.z += rz * push;
                    if (vOut > 0.0f) {
                        float bounce = vOut > 6.0f ? vOut * 0.16f : 0.0f;
                        car.vx -= rx * hitSign * (vOut + bounce);
                        car.vz -= rz * hitSign * (vOut + bounce);
                        if (vOut > 2.8f && smokeDensity > 0.05f && smoke.size() < 150) {
                            smoke.push_back({car.x + rx * hitSign * halfW, car.y + 0.5f, car.z + rz * hitSign * halfW,
                                             0.0f, 0.28f, 0.28f, 5,
                                             -rx * hitSign * 3.0f - nfX * 2.5f, 2.4f, -rz * hitSign * 3.0f - nfZ * 2.5f,
                                             1.0f, 0.72f, 0.28f});
                        }
                    }
                    float scrape = std::exp(-3.5f * dt);
                    car.vx *= scrape; car.vz *= scrape;
                    float roadYaw = std::atan2(sp.tan.x, sp.tan.z);
                    float yDiff = wrapAngle(car.yaw - roadYaw);
                    float align = std::cos(yDiff) >= 0 ? roadYaw : wrapAngle(roadYaw + kPi);
                    car.yaw += wrapAngle(align - car.yaw) * (1.0f - std::exp(-6.5f * dt));
                    if (std::hypot(car.vx, car.vz) < 0.25f && in.gas == 0.0f && in.brk == 0.0f) { car.vx = 0; car.vz = 0; }
                    q = track.queryTrackInterpolated(car.x, car.z);
                    sp = q.sample;
                    latCenter = (car.x - sp.pos.x) * sp.right.x + (car.z - sp.pos.z) * sp.right.z;
                }
            }
        }
    }

    // Dual-axle sphere collision against AI traffic
    if (car.impactCd > 0) car.impactCd -= dt;
    if (car.comboTimer > 0) { car.comboTimer -= dt; if (car.comboTimer <= 0) car.combo = 0; }
    float pAx = halfL * 0.56f, pRad = clampf(halfW * 0.96f, 0.85f, 1.45f), tAx = 1.25f, tRad = 1.05f;
    float minSep = pRad + tRad;
    for (auto& tc : traffic) {
        float dxC = car.x - tc.pos.x, dzC = car.z - tc.pos.z;
        float distC = std::hypot(dxC, dzC);
        if (distC > halfL + 5.3f) continue;
        float tfX = std::sin(tc.yaw), tfZ = std::cos(tc.yaw);
        float bestPen = 0.0f, bestNx = 0.0f, bestNz = 0.0f;
        for (float ps : {-pAx, pAx}) {
            float px = car.x + nfX * ps, pz = car.z + nfZ * ps;
            for (float ts : {-tAx, tAx}) {
                float dx = px - (tc.pos.x + tfX * ts), dz = pz - (tc.pos.z + tfZ * ts);
                float d = std::hypot(dx, dz);
                if (d < minSep && (minSep - d) > bestPen) {
                    bestPen = minSep - d;
                    float inv = d > 1e-4f ? 1.0f / d : 1.0f;
                    bestNx = d > 1e-4f ? dx * inv : (dxC / std::max(distC, 1.0f));
                    bestNz = d > 1e-4f ? dz * inv : (dzC / std::max(distC, 1.0f));
                }
            }
        }
        if (bestPen > 0.0f) {
            car.x += bestNx * (bestPen + 0.04f);
            car.z += bestNz * (bestPen + 0.04f);
            float relVn = (car.vx - tfX * tc.speed) * bestNx + (car.vz - tfZ * tc.speed) * bestNz;
            if (relVn < 0.0f) { car.vx -= bestNx * relVn * 1.15f; car.vz -= bestNz * relVn * 1.15f; }
            float drag = std::exp(-3.0f * dt); car.vx *= drag; car.vz *= drag;
            if (car.impactCd <= 0.0f) { car.impactCd = 0.35f; outChimeHz = 180; }
        } else if (distC < 5.0f && speedAbs > 22.0f && tc.nearMissCd <= 0.0f) {
            tc.nearMissCd = 4.0f; car.nearMisses++; car.combo++; car.comboTimer = 4.2f;
            outChimeHz = 580 + car.combo * 55;
        }
    }

    // Recompute ground height (smooth highway deck on road, terrain height + slope normal off-road!)
    SubRouteHit srNow = track.querySubRoute(car.x, car.z);
    bool onSubRoadNow = srNow.valid && (srNow.dist <= srNow.halfW + 0.85f);
    bool awayFromMain = (std::fabs(latCenter) > kRoadHalfW + 0.65f);
    car.offRoad = awayFromMain && (!onSubRoadNow || srNow.isDirt);
    float targetY = sp.pos.y;
    float targetPitch = std::asin(clampf((sp.tan.x * nfX + sp.tan.z * nfZ) * sp.tan.y, -0.35f, 0.35f));
    float targetRoll = 0.0f;
    if (awayFromMain) {
        const float ax = halfW * 0.87f, az = halfL * 0.62f;
        auto wheelH = [&](float ox, float oz) {
            float wx = car.x + nrX * ox + nfX * oz;
            float wz = car.z + nrZ * ox + nfZ * oz;
            return onSubRoadNow ? track.getTerrainHeight(wx, wz) : sampleRenderedTerrainY(track, wx, wz);
        };
        const float hFL = wheelH(-ax, az), hFR = wheelH(ax, az);
        const float hRL = wheelH(-ax, -az), hRR = wheelH(ax, -az);
        const float hC  = onSubRoadNow ? track.getTerrainHeight(car.x, car.z, &q) : sampleRenderedTerrainY(track, car.x, car.z);
        const float lift = onSubRoadNow ? 0.12f : 0.05f;
        const float hAvg = 0.25f * (hFL + hFR + hRL + hRR);
        targetY = std::max(std::max(hC, hAvg) + lift, kLakeY - 0.58f);
        targetPitch = clampf(std::atan(0.5f * ((hFL + hFR) - (hRL + hRR)) / (2.0f * az)), -0.42f, 0.42f);
        targetRoll  = clampf(std::atan(0.5f * ((hFR + hRR) - (hFL + hRL)) / (2.0f * ax)), -0.34f, 0.34f);
    }
    // Hard ground floor (never sinks into upslopes) + rapid downhill settle (no hovering/flying)
    if (car.y < targetY) {
        car.y = targetY;
    } else {
        float drop = std::min(car.y - targetY, (18.0f + 0.40f * speedAbs) * dt);
        car.y = expLerp(car.y - drop, targetY, 28.0f, dt);
        if (car.y < targetY) car.y = targetY;
    }
    car.waterSimTime += dt;

    // ---- Realistic 4-Wheel Hydrodynamic Water Splash Physics (BOTH Alpine Lake AND River Ford!) ----
    bool nearRiver = isPointInRiver(car.x, car.z);
    bool nearLake = isPointInLake(car.x, car.z);
    float wheelOffX[4] = {-halfW * 0.86f, halfW * 0.86f, -halfW * 0.88f, halfW * 0.88f};
    float wheelOffZ[4] = { halfL * 0.62f, halfL * 0.62f, -halfL * 0.62f, -halfL * 0.62f};
    float sumDepth = 0.0f, maxDepth = 0.0f;
    float leftDrag = 0.0f, rightDrag = 0.0f;
    for (int wi = 0; wi < 4; ++wi) {
        float wx = car.x + nrX * wheelOffX[wi] + nfX * wheelOffZ[wi];
        float wz = car.z + nrZ * wheelOffX[wi] + nfZ * wheelOffZ[wi];
        float wSurf = riverWaveHeight(wx, wz, car.waterSimTime);
        float wGroundY = car.y - std::sin(car.pitch) * wheelOffZ[wi];
        bool wInWaterZone = (nearRiver && std::fabs(wz - riverCenterZ(wx)) < (kRiverHalfW + 22.0f)) ||
                            (nearLake && isPointInLake(wx, wz));
        float wd = (wInWaterZone && wGroundY < wSurf + 0.04f) ? clampf(wSurf - wGroundY, 0.0f, 0.65f) : 0.0f;
        car.wheelWaterDepth[wi] = expLerp(car.wheelWaterDepth[wi], wd, 20.0f, dt);
        sumDepth += car.wheelWaterDepth[wi];
        maxDepth = std::max(maxDepth, car.wheelWaterDepth[wi]);
        if (wi == 0 || wi == 2) leftDrag += car.wheelWaterDepth[wi];
        else rightDrag += car.wheelWaterDepth[wi];
    }
    float avgDepth = sumDepth * 0.25f;
    bool wasInWater = car.inWater;
    car.inWater = maxDepth > 0.014f;
    car.waterDepth = expLerp(car.waterDepth, avgDepth, 16.0f, dt);
    car.entrySplash = std::max(0.0f, car.entrySplash - dt * 2.4f);

    for (int ni = 0; ni < CarState::kWakeNodeCount; ++ni) {
        car.wakeNodes[ni].w = std::max(0.0f, car.wakeNodes[ni].w - dt * 0.52f);
    }

    if (car.inWater) {
        car.wetness = clampf(car.wetness + dt * 4.5f, 0.0f, 1.0f);
        float dragCoeff = car.waterDepth * (2.2f + 0.21f * speedAbs + 0.0012f * speedAbs * speedAbs);
        float damp = std::exp(-clampf(dragCoeff * dt, 0.0f, 0.45f));
        car.vx *= damp; car.vz *= damp;

        float asym = (rightDrag - leftDrag);
        car.yaw -= asym * clampf(speedAbs / 32.0f, 0.0f, 1.2f) * 0.55f * dt;

        // Downstream current force inside the mountain river channel
        if (nearRiver) {
            Vec2 cur = riverCurrentDir(car.x);
            float curForce = car.waterDepth * (3.6f + 1.4f * std::sin(car.waterSimTime * 2.7f));
            car.vx += cur.x * curForce * dt;
            car.vz += cur.y * curForce * dt;
        }

        // Dynamic hydroplaning model
        float critHydro = 13.0f + (1.0f - clampf(car.waterDepth * 3.0f, 0.0f, 0.65f)) * 22.0f;
        float targetHydro = smoothstep(critHydro * 0.72f, critHydro * 1.45f, speedAbs) * clampf(car.waterDepth * 5.2f, 0.0f, 0.85f);
        car.hydroplane = expLerp(car.hydroplane, targetHydro, 9.0f, dt);
        if (car.hydroplane > 0.05f && std::fabs(car.steer) > 0.08f) {
            float slideMul = 1.0f + car.hydroplane * 0.65f;
            float currLat = car.vx * nrX + car.vz * nrZ;
            car.vx += nrX * currLat * (slideMul - 1.0f) * dt * 2.1f;
            car.vz += nrZ * currLat * (slideMul - 1.0f) * dt * 2.1f;
        }

        float waveBob = (riverWaveHeight(car.x, car.z, car.waterSimTime) - kLakeY) * 0.90f;
        car.suspRoll += std::sin(car.waterSimTime * 8.3f + car.x * 0.17f) * car.waterDepth * 0.10f * tune.suspScale * dt;
        car.suspPitch += waveBob * 0.30f * tune.suspScale * dt;

        car.wakePos = {car.x, kLakeY, car.z};
        car.wakeStrength = clampf(car.wakeStrength + dt * (2.4f + speedAbs * 0.10f), 0.0f, 1.0f);
        car.wakeEmitTimer -= dt;
        if (car.wakeEmitTimer <= 0.0f) {
            car.wakeEmitTimer = clampf(0.14f - speedAbs * 0.0016f, 0.05f, 0.14f);
            car.wakeNodes[car.wakeCursor] = {car.x, kLakeY, car.z, clampf(0.48f + speedAbs / 34.0f, 0.48f, 1.0f)};
            car.wakeCursor = (car.wakeCursor + 1) % CarState::kWakeNodeCount;
        }
        if (!wasInWater && speedAbs > 5.0f) {
            car.entrySplash = clampf(speedAbs / 38.0f, 0.45f, 1.0f);
            car.suspPitch -= (0.025f + car.entrySplash * 0.018f) * tune.suspScale;
            // Big initial splash burst crown!
            if (smokeDensity > 0.05f) {
                int burstN = (int)(10 * clampf(smokeDensity, 0.3f, 1.6f));
                for (int i = 0; i < burstN && smoke.size() < 160; ++i) {
                    float a = ((float)i / burstN) * kTwoPi;
                    smoke.push_back({car.x + std::cos(a) * 1.4f, kLakeY + 0.22f, car.z + std::sin(a) * 1.4f,
                                     0.0f, 0.72f, 0.88f * car.entrySplash, 1,
                                     std::cos(a) * (4.5f + speedAbs * 0.14f), 4.6f + car.entrySplash * 2.8f, std::sin(a) * (4.5f + speedAbs * 0.14f),
                                     0.90f, 0.96f, 1.0f});
                }
            }
        }
    } else {
        car.wakeStrength = std::max(0.0f, car.wakeStrength - dt * 0.55f);
        car.hydroplane = expLerp(car.hydroplane, 0.0f, 7.0f, dt);
        car.wetness = std::max(0.0f, car.wetness - dt * (0.12f + speedAbs * 0.0022f));
    }

    car.pitch = expLerp(car.pitch, targetPitch, 24.0f, dt);
    car.roll = expLerp(car.roll, targetRoll, 20.0f, dt);
    float accelG = in.gas - in.brk * 1.4f + (wantBoost ? 0.55f : 0.0f) - (car.inWater ? 0.42f : 0.0f);
    car.suspPitch = expLerp(car.suspPitch, -accelG * 0.022f * tune.suspScale, 10.0f, dt);
    car.suspRoll = expLerp(car.suspRoll, -car.steer * clampf(speedAbs / 55.0f, 0.0f, 1.0f) * 0.055f * tune.suspScale, 10.0f, dt);

    // ---- Rich Multi-Kind Particle Emission (Scaled by smokeDensity; disabled at 0.0 for Potato!) ----
    if (smokeDensity > 0.04f) {
        size_t maxPuffs = (size_t)std::clamp(135.0f * smokeDensity, 24.0f, 190.0f);
        // 1) Water splash plumes & bow-wave droplets (Lake + River!)
        if (car.inWater && speedAbs > 2.0f && smoke.size() < maxPuffs && std::fmod(car.waterSimTime, 0.032f) < dt) {
            float sprayScale = clampf(0.45f + speedAbs / 30.0f + car.entrySplash * 0.50f, 0.45f, 1.75f);
            for (float s : {-1.0f, 1.0f}) {
                float outSpd = (3.8f + speedAbs * 0.18f) * s;
                smoke.push_back({car.x + nfX * 1.42f + nrX * s * 1.15f, kLakeY + 0.15f, car.z + nfZ * 1.42f + nrZ * s * 1.15f,
                                 0.0f, 0.54f, 0.56f * sprayScale, 1,
                                 nrX * outSpd - nfX * 1.8f, 3.2f + speedAbs * 0.052f, nrZ * outSpd - nfZ * 1.8f,
                                 0.88f, 0.95f, 1.0f});
                smoke.push_back({car.x - nfX * 1.65f + nrX * s * 0.95f, kLakeY + 0.24f, car.z - nfZ * 1.65f + nrZ * s * 0.95f,
                                 0.0f, 0.66f, 0.70f * sprayScale, 1,
                                 nrX * s * 1.8f - nfX * 3.4f, 3.8f + speedAbs * 0.06f, nrZ * s * 1.8f - nfZ * 3.4f,
                                 0.90f, 0.97f, 1.0f});
            }
        } else if (!car.inWater && car.wetness > 0.15f && speedAbs > 14.0f && smoke.size() < maxPuffs && std::fmod(car.waterSimTime, 0.055f) < dt) {
            for (float s : {-0.92f, 0.92f}) {
                smoke.push_back({car.x - nfX * 1.65f + nrX * s, car.y + 0.18f, car.z - nfZ * 1.65f + nrZ * s,
                                 0.0f, 0.48f, 0.52f * car.wetness, 2,
                                 -nfX * 1.2f, 0.85f, -nfZ * 1.2f, 0.86f, 0.92f, 0.98f});
            }
        }
        // 2) Billowing Drift & Burnout tyre smoke (kind=0)
        if ((car.drifting || (wantBoost && speedAbs < 34.0f)) && !car.inWater && smoke.size() < maxPuffs && std::fmod(car.waterSimTime, 0.025f) < dt) {
            float sz = clampf(0.75f + car.slip * 0.55f, 0.75f, 1.35f) * clampf(smokeDensity, 0.6f, 1.4f);
            for (float s : {-0.92f, 0.92f}) {
                float jx = (hashRand(car.waterSimTime * 29.1f + s) - 0.5f) * 0.25f;
                smoke.push_back({car.x - nfX * 1.45f + nrX * s + jx, car.y + 0.24f, car.z - nfZ * 1.45f + nrZ * s,
                                 0.0f, 1.25f, sz, 0,
                                 -nfX * 1.4f + nrX * s * 0.45f, 1.45f + car.slip * 0.6f, -nfZ * 1.4f + nrZ * s * 0.45f,
                                 0.92f, 0.93f, 0.96f});
            }
        }
        // 3) Hard-Braking Lockup Tyre Smoke (kind=3 — billows off BOTH front & rear locked tires!)
        if (car.lockedBrakes && !car.inWater && smoke.size() < maxPuffs && std::fmod(car.waterSimTime, 0.028f) < dt) {
            float sz = clampf(0.68f + speedAbs / 60.0f, 0.68f, 1.30f) * clampf(smokeDensity, 0.6f, 1.4f);
            for (float ax : {1.30f, -1.34f}) {
                for (float s : {-0.92f, 0.92f}) {
                    smoke.push_back({car.x + nfX * ax + nrX * s, car.y + 0.22f, car.z + nfZ * ax + nrZ * s,
                                     0.0f, 1.05f, sz, 3,
                                     -nfX * 0.8f + nrX * s * 0.55f, 1.35f + speedAbs * 0.02f, -nfZ * 0.8f + nrZ * s * 0.55f,
                                     0.86f, 0.87f, 0.90f});
                }
            }
        }
        // 4) Off-Road Biome Dust / Mud / Snow Rooster-Tail (kind=4)
        if (car.offRoad && !car.inWater && speedAbs > 4.5f && smoke.size() < maxPuffs && std::fmod(car.waterSimTime, 0.042f) < dt) {
            float dr = 0.72f, dg = 0.63f, db = 0.46f; // meadow dust
            if (onSnowOff) { dr = 0.94f; dg = 0.96f; db = 1.0f; }
            else if (onJungleOff) { dr = 0.40f; dg = 0.30f; db = 0.19f; }
            for (float s : {-0.92f, 0.92f}) {
                smoke.push_back({car.x - nfX * 1.50f + nrX * s, car.y + 0.26f, car.z - nfZ * 1.50f + nrZ * s,
                                 0.0f, 0.95f, 0.72f + clampf(speedAbs / 45.0f, 0.0f, 0.75f), 4,
                                 -nfX * 1.8f + nrX * s * 0.9f, 1.7f + speedAbs * 0.03f, -nfZ * 1.8f + nrZ * s * 0.9f,
                                 dr, dg, db});
            }
        }
    }

    car.raceTime += dt; car.s = sp.s;
    if (timeTrial && !checkpoints.empty()) {
        const auto& cp = checkpoints[car.nextCp];
        if (std::hypot(car.x - cp.pos.x, car.z - cp.pos.z) < 24.0f) {
            if (car.nextCp == 0) {
                float lapT = car.raceTime - car.lapStart;
                car.lapStart = car.raceTime;
                if (car.bestLap == 0.0f || lapT < car.bestLap) car.bestLap = lapT;
                if (car.lap >= car.maxLap) { outFinished = true; outChimeHz = 880; }
                else { car.lap++; outChimeHz = 780; }
            } else {
                outChimeHz = 580;
            }
            car.nextCp = (car.nextCp + 1) % (int)checkpoints.size();
        }
    }
    return sp;
}

void stepVehiclePhysics(CarState& car, std::vector<TrafficCar>& traffic, std::vector<SmokePuff>& smoke,
                        const TrackData& track, const std::vector<Checkpoint>& checkpoints,
                        const TuningParams& tune, const VehicleInput& in,
                        float halfW, float halfL, float offX, float offZ, float wheelR,
                        bool racing, bool timeTrial, float dt, bool& outFinished, int& outChimeHz,
                        float weatherGripMul, int barrierMode, float smokeDensity, float weatherSnow) {
    outFinished = false;
    outChimeHz = 0;
    car.hitWallThisStep = false;
    float clampedDt = std::min(dt, 0.05f);

    // True multi-threaded outer-frame AI traffic integration!
    ThreadPool::global().parallelFor(traffic.size(), 3, [&](size_t begin, size_t end) {
        for (size_t i = begin; i < end; ++i) {
            auto& tc = traffic[i];
            tc.s = std::fmod(tc.s + tc.speed * clampedDt + track.totalLen, track.totalLen);
            auto sp = track.sampleAtS(tc.s);
            tc.pos = sp.pos + sp.right * tc.laneOffset;
            float dir = tc.speed >= 0 ? 1.0f : -1.0f;
            tc.yaw = std::atan2(sp.tan.x * dir, sp.tan.z * dir);
            tc.pitch = std::asin(clampf(sp.tan.y * dir, -0.35f, 0.35f));
            if (tc.nearMissCd > 0) tc.nearMissCd -= clampedDt;
        }
    });

    // Update debris chunks (spinning gravity physics + ground bounce)
    for (int i = (int)car.debris.size() - 1; i >= 0; --i) {
        auto& d = car.debris[i];
        d.age += clampedDt;
        d.x += d.vx * clampedDt;
        d.y += d.vy * clampedDt;
        d.z += d.vz * clampedDt;
        d.vy -= 14.5f * clampedDt;
        d.rx += d.vrx * clampedDt;
        d.ry += d.vry * clampedDt;
        d.rz += d.vrz * clampedDt;
        float gY = track.getTerrainHeight(d.x, d.z) + 0.20f;
        if (d.y < gY) {
            d.y = gY;
            if (d.vy < -1.0f) d.vy *= -0.32f;
            else d.vy = 0.0f;
            d.vx *= 0.78f; d.vz *= 0.78f;
            d.vrx *= 0.78f; d.vry *= 0.78f; d.vrz *= 0.78f;
        }
    }
    poolEraseIfSwapPop(car.debris, [](const RailDebris& d) { return d.age >= d.life; });

    // Parallel smoke/spray/spark advection when pool is active
    if (smoke.size() >= 32) {
        ThreadPool::global().parallelFor(smoke.size(), 16, [&](size_t begin, size_t end) {
            for (size_t i = begin; i < end; ++i) {
                auto& p = smoke[i];
                p.age += clampedDt;
                if (p.kind == 1 || p.kind == 5) {
                    p.x += p.vx * clampedDt; p.z += p.vz * clampedDt; p.y += p.vy * clampedDt;
                    p.vy -= (p.kind == 5 ? 12.5f : 9.4f) * clampedDt;
                    p.vx *= std::exp(-2.0f * clampedDt); p.vz *= std::exp(-2.0f * clampedDt);
                    p.size += clampedDt * (p.kind == 5 ? 0.15f : 1.95f);
                } else {
                    p.x += p.vx * clampedDt; p.z += p.vz * clampedDt; p.y += p.vy * clampedDt;
                    p.vx *= std::exp(-1.2f * clampedDt); p.vz *= std::exp(-1.2f * clampedDt);
                    p.size += clampedDt * (p.kind == 2 ? 2.4f : 2.25f);
                }
            }
        });
    } else {
        for (auto& p : smoke) {
            p.age += clampedDt;
            if (p.kind == 1 || p.kind == 5) {
                p.x += p.vx * clampedDt; p.z += p.vz * clampedDt; p.y += p.vy * clampedDt;
                p.vy -= (p.kind == 5 ? 12.5f : 9.4f) * clampedDt;
                p.vx *= std::exp(-2.0f * clampedDt); p.vz *= std::exp(-2.0f * clampedDt);
                p.size += clampedDt * (p.kind == 5 ? 0.15f : 1.95f);
            } else {
                p.x += p.vx * clampedDt; p.z += p.vz * clampedDt; p.y += p.vy * clampedDt;
                p.vx *= std::exp(-1.2f * clampedDt); p.vz *= std::exp(-1.2f * clampedDt);
                p.size += clampedDt * (p.kind == 2 ? 2.4f : 2.25f);
            }
        }
    }
    poolEraseIfSwapPop(smoke, [](const SmokePuff& p) { return p.age >= p.life; });

    // Subtle AI traffic river wakes when oncoming traffic crosses the ford!
    if (std::fmod(car.waterSimTime + clampedDt, 0.18f) < clampedDt) {
        for (const auto& tc : traffic) {
            if (isPointInRiver(tc.pos.x, tc.pos.z) && tc.pos.y < kLakeY + 0.02f &&
                std::hypot(tc.pos.x - car.x, tc.pos.z - car.z) < 95.0f) {
                car.wakeNodes[car.wakeCursor] = {tc.pos.x, kLakeY, tc.pos.z, 0.62f};
                car.wakeCursor = (car.wakeCursor + 1) % CarState::kWakeNodeCount;
            }
        }
    }

    bool wantBoost = in.boost && car.nitro > 0.05f && in.gas > 0.0f;
    car.braking = in.brk > 0.0f;
    car.boosting = wantBoost;

    TuningParams effTune = tune;
    effTune.grip *= clampf(weatherGripMul, 0.55f, 1.25f);
    effTune.brakeForce *= lerpf(0.84f, 1.0f, clampf(weatherGripMul, 0.55f, 1.0f));

    if (!racing) {
        substep(car, smoke, track, checkpoints, traffic, effTune, in, halfW, halfL, offX, offZ,
                false, timeTrial, clampedDt, outFinished, outChimeHz, barrierMode, smokeDensity, weatherSnow);
        return;
    }

    constexpr float kFixedDt = 1.0f / 120.0f;
    float prevX = car.x, prevZ = car.z;
    car.physAccum = std::min(car.physAccum + clampedDt, 0.05f);
    int steps = 0;
    TrackSample lastSp;
    while (car.physAccum >= kFixedDt) {
        lastSp = substep(car, smoke, track, checkpoints, traffic, effTune, in, halfW, halfL, offX, offZ,
                         true, timeTrial, kFixedDt, outFinished, outChimeHz, barrierMode, smokeDensity, weatherSnow);
        car.physAccum -= kFixedDt;
        steps++;
    }
    if (steps > 0) {
        float totDt = steps * kFixedDt;
        float dx = car.x - prevX, dz = car.z - prevZ;
        float rawMs = std::hypot(dx, dz) / std::max(totDt, 1e-4f);
        float nfX = std::sin(car.yaw), nfZ = std::cos(car.yaw);
        float rawFwd = (dx * nfX + dz * nfZ) / std::max(totDt, 1e-4f);
        if (rawMs < 0.18f) {
            car.speed = 0.0f; car.vForward = 0.0f;
            if (in.gas == 0.0f && in.brk == 0.0f && std::hypot(car.vx, car.vz) < 0.18f) { car.vx = 0; car.vz = 0; }
        } else {
            float a = 1.0f - std::exp(-16.0f * totDt);
            car.speed = lerpf(car.speed, rawMs * 3.6f, a);
            car.vForward = lerpf(car.vForward, rawFwd, a);
        }
        car.peakSpeed = std::max(car.peakSpeed, car.speed);
        car.wheelSpin += (car.vForward / std::max(wheelR, 0.15f)) * totDt;

        float gScale = tune.topSpeed / 295.0f;
        float gearMax[7] = {0, 48 * gScale, 86 * gScale, 128 * gScale, 174 * gScale, 224 * gScale, 295 * gScale};
        float absKmh = std::fabs(car.vForward) * 3.6f;
        int g = 1;
        if (car.vForward >= 0.4f) {
            while (g < 6 && absKmh > gearMax[g] * 0.94f) g++;
        }
        int prevG = car.gear;
        car.gear = g;
        car.backfire = std::max(0.0f, car.backfire - totDt * 5.2f);
        if ((car.vForward >= 0.4f && g > prevG && in.gas > 0.0f && car.speed > 38.0f) || (car.prevBoost && !wantBoost && car.speed > 30.0f)) {
            car.backfire = 0.92f;
        }
        car.prevBoost = wantBoost;
        float prevTop = (car.vForward < -0.4f || g == 1) ? 0.0f : gearMax[g - 1] * 0.72f;
        float curTop = car.vForward < -0.4f ? std::max(35.0f * gScale, 30.0f) : gearMax[g];
        float fracG = clampf((absKmh - prevTop) / std::max(curTop - prevTop, 1.0f), 0.0f, 1.0f);
        float targetRpm = car.speed < 1.5f ? 900.0f : (2400.0f + fracG * 5800.0f + (wantBoost ? 450.0f : 0.0f));
        car.rpm = expLerp(car.rpm, targetRpm, 11.0f, totDt);
    car.landmark = computeOpenWorldLandmark(track, car.x, car.y, car.z);
    }
}

} // namespace apex
