#include "VehiclePhysics.h"
#include <cmath>
#include <algorithm>

namespace apex {

const TuningParams kPresetStock   = {295, 32, 1.65f, 1.0f, 38, 2.05f,  8.4f, 1.0f, 0.032f, 1.0f, 1.0f};
const TuningParams kPresetDrift   = {275, 36, 1.55f, 1.4f, 34, 2.60f,  5.2f, 2.6f, 0.034f, 1.25f, 1.12f};
const TuningParams kPresetHyper   = {450, 54, 2.15f, 1.5f, 52, 2.25f, 10.6f, 0.9f, 0.018f, 0.72f, 1.32f};
const TuningParams kPresetRally   = {240, 38, 1.45f, 1.3f, 44, 2.45f,  7.0f, 1.8f, 0.042f, 1.85f, 0.92f};
const TuningParams kPresetCruiser = {235, 22, 1.35f, 0.9f, 30, 1.45f,  6.8f, 1.0f, 0.045f, 1.40f, 0.78f};

std::vector<TrafficCar> createTrafficFleet(const TrackData& track) {
    const Vec3 cols[] = {
        {0.82f,0.84f,0.88f}, {0.18f,0.22f,0.32f}, {0.65f,0.16f,0.16f},
        {0.14f,0.38f,0.52f}, {0.72f,0.68f,0.58f}, {0.20f,0.24f,0.22f}
    };
    std::vector<TrafficCar> out;
    for (int i = 0; i < 12; ++i) {
        TrafficCar tc;
        tc.s = ((float)i / 12.0f) * track.totalLen;
        bool oncoming = (i % 2 == 1);
        tc.laneOffset = oncoming ? -4.2f : 4.2f;
        tc.speed = (oncoming ? -1.0f : 1.0f) * (16.0f + (i % 4) * 3.2f);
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
    car.inWater = false; car.waterDepth = 0.0f; car.wetness = 0.0f; car.hydroplane = 0.0f;
    car.entrySplash = 0.0f; car.wakeStrength = 0.0f; car.wakeEmitTimer = 0.0f; car.wakeCursor = 0;
    for (int i = 0; i < 4; ++i) car.wheelWaterDepth[i] = 0.0f;
    for (int i = 0; i < CarState::kWakeNodeCount; ++i) car.wakeNodes[i] = {505.0f, kLakeY, 335.0f, 0.0f};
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
    car.vx = 0; car.vz = 0; car.speed = 0; car.vForward = 0; car.steer = 0; car.physAccum = 0;
    car.inWater = false; car.waterDepth = 0.0f; car.hydroplane = 0.0f; car.entrySplash = 0.0f;
}

static TrackSample substep(CarState& car, std::vector<TrafficCar>& traffic, std::vector<SmokePuff>& smoke,
                           const TrackData& track, const std::vector<Checkpoint>& checkpoints,
                           const TuningParams& tune, const VehicleInput& in,
                           float halfW, float halfL, float offX, float offZ,
                           bool racing, bool timeTrial, float dt, bool& outFinished, int& outChimeHz) {
    for (auto& tc : traffic) {
        tc.s = std::fmod(tc.s + tc.speed * dt + track.totalLen, track.totalLen);
        auto sp = track.sampleAtS(tc.s);
        tc.pos = sp.pos + sp.right * tc.laneOffset;
        float dir = tc.speed >= 0 ? 1.0f : -1.0f;
        tc.yaw = std::atan2(sp.tan.x * dir, sp.tan.z * dir);
        tc.pitch = std::asin(clampf(sp.tan.y * dir, -0.35f, 0.35f));
        if (tc.nearMissCd > 0) tc.nearMissCd -= dt;
    }
    if (!racing) return track.queryTrackInterpolated(car.x, car.z).sample;

    bool wantBoost = in.boost && car.nitro > 0.05f && in.gas > 0.0f;
    if (wantBoost) car.nitro = std::max(0.0f, car.nitro - dt * (0.28f / std::max(tune.nitroRegen, 0.25f)));
    else car.nitro = std::min(1.0f, car.nitro + dt * (in.handbrake ? 0.14f : 0.06f) * tune.nitroRegen);

    float fwdX = std::sin(car.yaw), fwdZ = std::cos(car.yaw);
    float rgtX = std::cos(car.yaw), rgtZ = -std::sin(car.yaw);
    float vF = car.vx * fwdX + car.vz * fwdZ;
    float vR = car.vx * rgtX + car.vz * rgtZ;
    float speedAbs = std::hypot(car.vx, car.vz);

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

    vF -= vF * (tune.aeroDrag + tune.aeroDrag * 0.052f * std::fabs(vF)) * dt;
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
    float normGrip = lerpf(tune.grip, tune.grip * 0.67f, gSteerT * gSpeedT);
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
    car.drifting = car.slip > 0.32f && speedAbs > 12.0f;

    // Solid 4-corner guardrail containment strictly inside ROAD_HALF_W - 0.15
    TrackQuery q = track.queryTrackInterpolated(car.x, car.z);
    TrackSample sp = q.sample;
    float rx = sp.right.x, rz = sp.right.z;
    const float safeWall = kRoadHalfW - 0.15f;
    float maxCenterLat = std::max(1.2f, safeWall - halfW);
    float latCenter = (car.x - sp.pos.x)*rx + (car.z - sp.pos.z)*rz;
    float mnC = 1e9f, mxC = -1e9f;
    for (float sx : {-halfW + offX, halfW + offX}) {
        for (float sz : {-halfL + offZ, halfL + offZ}) {
            float wx = car.x + nrX*sx + nfX*sz, wz = car.z + nrZ*sx + nfZ*sz;
            float cl = (wx - sp.pos.x)*rx + (wz - sp.pos.z)*rz;
            mnC = std::min(mnC, cl); mxC = std::max(mxC, cl);
        }
    }
    float push = 0.0f, hitSign = 0.0f;
    if (mxC > safeWall) { push = safeWall - mxC; hitSign = 1.0f; }
    else if (mnC < -safeWall) { push = -safeWall - mnC; hitSign = -1.0f; }
    if (latCenter + push > maxCenterLat) { push = maxCenterLat - latCenter; hitSign = 1.0f; }
    else if (latCenter + push < -maxCenterLat) { push = -maxCenterLat - latCenter; hitSign = -1.0f; }
    if (hitSign != 0.0f) {
        car.hitWallThisStep = true;
        car.x += rx * push; car.z += rz * push;
        float vOut = (car.vx * rx + car.vz * rz) * hitSign;
        if (vOut > 0.0f) {
            float bounce = vOut > 6.0f ? vOut * 0.16f : 0.0f;
            car.vx -= rx * hitSign * (vOut + bounce);
            car.vz -= rz * hitSign * (vOut + bounce);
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
            float px = car.x + nfX*ps, pz = car.z + nfZ*ps;
            for (float ts : {-tAx, tAx}) {
                float dx = px - (tc.pos.x + tfX*ts), dz = pz - (tc.pos.z + tfZ*ts);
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
            float relVn = (car.vx - tfX*tc.speed)*bestNx + (car.vz - tfZ*tc.speed)*bestNz;
            if (relVn < 0.0f) { car.vx -= bestNx*relVn*1.15f; car.vz -= bestNz*relVn*1.15f; }
            float drag = std::exp(-3.0f * dt); car.vx *= drag; car.vz *= drag;
            auto rq = track.queryTrackInterpolated(car.x, car.z);
            float rLat = (car.x - rq.sample.pos.x)*rq.sample.right.x + (car.z - rq.sample.pos.z)*rq.sample.right.z;
            if (std::fabs(rLat) > maxCenterLat) {
                float clp = (rLat > 0 ? maxCenterLat : -maxCenterLat) - rLat;
                car.x += rq.sample.right.x * clp; car.z += rq.sample.right.z * clp;
            }
            if (car.impactCd <= 0.0f) { car.impactCd = 0.35f; outChimeHz = 180; }
        } else if (distC < 5.0f && speedAbs > 22.0f && tc.nearMissCd <= 0.0f) {
            tc.nearMissCd = 4.0f; car.nearMisses++; car.combo++; car.comboTimer = 4.2f;
            outChimeHz = 580 + car.combo * 55;
        }
    }

    car.y = expLerp(car.y, sp.pos.y, 22.0f, dt);
    car.waterSimTime += dt;

    // ---- Upgraded 4-Wheel Hydrodynamic Water Physics inside the Alpine River Ford ----
    bool nearRiver = (car.x >= kRiverXMin && car.x <= kRiverXMax &&
                      std::fabs(car.z - riverCenterZ(car.x)) < (kRiverHalfW + 28.0f));
    float wheelOffX[4] = {-halfW * 0.86f, halfW * 0.86f, -halfW * 0.88f, halfW * 0.88f};
    float wheelOffZ[4] = { halfL * 0.62f, halfL * 0.62f, -halfL * 0.62f, -halfL * 0.62f};
    float sumDepth = 0.0f, maxDepth = 0.0f;
    float leftDrag = 0.0f, rightDrag = 0.0f;
    for (int wi = 0; wi < 4; ++wi) {
        float wx = car.x + nrX * wheelOffX[wi] + nfX * wheelOffZ[wi];
        float wz = car.z + nrZ * wheelOffX[wi] + nfZ * wheelOffZ[wi];
        float wSurf = riverWaveHeight(wx, wz, car.waterSimTime);
        float wRoadY = sp.pos.y - std::sin(car.pitch) * wheelOffZ[wi];
        bool wInRiv = nearRiver && (std::fabs(wz - riverCenterZ(wx)) < (kRiverHalfW + 20.0f));
        float wd = (wInRiv && wRoadY < wSurf + 0.02f) ? clampf(wSurf - wRoadY, 0.0f, 0.60f) : 0.0f;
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

    // Decay existing wake trail nodes smoothly
    for (int ni = 0; ni < CarState::kWakeNodeCount; ++ni) {
        car.wakeNodes[ni].w = std::max(0.0f, car.wakeNodes[ni].w - dt * 0.55f);
    }

    if (car.inWater) {
        // Tire wetness spikes immediately
        car.wetness = clampf(car.wetness + dt * 4.5f, 0.0f, 1.0f);
        // Hydrodynamic bow-wave drag proportional to depth * speed^2 + buoyancy wave surge
        float dragCoeff = car.waterDepth * (2.4f + 0.23f * speedAbs + 0.0014f * speedAbs * speedAbs);
        float damp = std::exp(-clampf(dragCoeff * dt, 0.0f, 0.48f));
        car.vx *= damp; car.vz *= damp;

        // Asymmetrical pull torque when one side dips deeper into the river edge!
        float asym = (rightDrag - leftDrag); // positive = deeper on right -> pulls right
        car.yaw -= asym * clampf(speedAbs / 32.0f, 0.0f, 1.2f) * 0.58f * dt;

        // Flowing downstream Alpine River current drift force (strongest at lower speed / deeper ford)
        Vec2 cur = riverCurrentDir(car.x);
        float curForce = car.waterDepth * (3.8f + 1.4f * std::sin(car.waterSimTime * 2.7f));
        car.vx += cur.x * curForce * dt;
        car.vz += cur.y * curForce * dt;

        // Dynamic hydroplaning model: high speed over deeper water breaks lateral tire traction!
        float critHydro = 13.0f + (1.0f - clampf(car.waterDepth * 3.0f, 0.0f, 0.65f)) * 22.0f;
        float targetHydro = smoothstep(critHydro * 0.72f, critHydro * 1.45f, speedAbs) * clampf(car.waterDepth * 5.2f, 0.0f, 0.85f);
        car.hydroplane = expLerp(car.hydroplane, targetHydro, 9.0f, dt);
        if (car.hydroplane > 0.05f && std::fabs(car.steer) > 0.08f) {
            float slideMul = 1.0f + car.hydroplane * 0.65f;
            float currLat = car.vx * nrX + car.vz * nrZ;
            car.vx += nrX * currLat * (slideMul - 1.0f) * dt * 2.1f;
            car.vz += nrZ * currLat * (slideMul - 1.0f) * dt * 2.1f;
        }

        // Subtle flowing-water chassis wave bobbing & splash nose-dive impulse on entry
        float waveBob = (riverWaveHeight(car.x, car.z, car.waterSimTime) - kLakeY) * 0.85f;
        car.suspRoll += std::sin(car.waterSimTime * 8.3f + car.x * 0.17f) * car.waterDepth * 0.08f * tune.suspScale * dt;
        car.suspPitch += waveBob * 0.28f * tune.suspScale * dt;

        car.wakePos = {car.x, kLakeY, car.z};
        car.wakeStrength = clampf(car.wakeStrength + dt * (2.2f + speedAbs * 0.09f), 0.0f, 1.0f);
        car.wakeEmitTimer -= dt;
        if (car.wakeEmitTimer <= 0.0f) {
            car.wakeEmitTimer = clampf(0.16f - speedAbs * 0.0018f, 0.055f, 0.16f);
            car.wakeNodes[car.wakeCursor] = {car.x, kLakeY, car.z, clampf(0.45f + speedAbs / 38.0f, 0.45f, 1.0f)};
            car.wakeCursor = (car.wakeCursor + 1) % CarState::kWakeNodeCount;
        }
        if (!wasInWater && speedAbs > 6.0f) {
            car.entrySplash = clampf(speedAbs / 42.0f, 0.35f, 1.0f);
            car.suspPitch -= (0.022f + car.entrySplash * 0.016f) * tune.suspScale;
        }
    } else {
        car.wakeStrength = std::max(0.0f, car.wakeStrength - dt * 0.55f);
        car.hydroplane = expLerp(car.hydroplane, 0.0f, 7.0f, dt);
        // Tires dry out progressively over ~6 seconds on dry asphalt
        car.wetness = std::max(0.0f, car.wetness - dt * (0.12f + speedAbs * 0.0022f));
    }

    // Subtle AI traffic river wakes when oncoming traffic crosses the ford!
    if (std::fmod(car.waterSimTime, 0.18f) < dt) {
        for (const auto& tc : traffic) {
            if (tc.pos.x >= kRiverXMin && tc.pos.x <= kRiverXMax && tc.pos.y < kLakeY + 0.02f &&
                std::fabs(tc.pos.z - riverCenterZ(tc.pos.x)) < (kRiverHalfW + 18.0f) &&
                std::hypot(tc.pos.x - car.x, tc.pos.z - car.z) < 95.0f) {
                car.wakeNodes[car.wakeCursor] = {tc.pos.x, kLakeY, tc.pos.z, 0.62f};
                car.wakeCursor = (car.wakeCursor + 1) % CarState::kWakeNodeCount;
            }
        }
    }

    float targetPitch = std::asin(clampf((sp.tan.x*nfX + sp.tan.z*nfZ)*sp.tan.y, -0.35f, 0.35f));
    car.pitch = expLerp(car.pitch, targetPitch, 14.0f, dt);
    float accelG = in.gas - in.brk * 1.4f + (wantBoost ? 0.55f : 0.0f) - (car.inWater ? 0.42f : 0.0f);
    car.suspPitch = expLerp(car.suspPitch, -accelG * 0.022f * tune.suspScale, 10.0f, dt);
    car.suspRoll = expLerp(car.suspRoll, -car.steer * clampf(speedAbs / 55.0f, 0.0f, 1.0f) * 0.055f * tune.suspScale, 10.0f, dt);

    // Emit directional ±45 deg bow-wave V-sheets + arcing rooster-tail spray (~28 Hz cadence so crisp splashes reveal V-wake!)
    if (car.inWater && speedAbs > 2.2f && smoke.size() < 72 && std::fmod(car.waterSimTime, 0.036f) < dt) {
        float sprayScale = clampf(0.42f + speedAbs / 32.0f + car.entrySplash * 0.45f, 0.42f, 1.65f);
        for (float s : {-1.0f, 1.0f}) {
            float outSpd = (3.4f + speedAbs * 0.16f) * s;
            smoke.push_back({car.x + nfX*1.38f + nrX*s*1.12f, kLakeY + 0.14f, car.z + nfZ*1.38f + nrZ*s*1.12f,
                             0.0f, 0.48f, 0.52f * sprayScale, 1,
                             nrX*outSpd - nfX*1.8f, 2.8f + speedAbs*0.045f, nrZ*outSpd - nfZ*1.8f});
            smoke.push_back({car.x - nfX*1.65f + nrX*s*0.95f, kLakeY + 0.22f, car.z - nfZ*1.65f + nrZ*s*0.95f,
                             0.0f, 0.62f, 0.66f * sprayScale, 1,
                             nrX*s*1.5f - nfX*3.2f, 3.4f + speedAbs*0.055f, nrZ*s*1.5f - nfZ*3.2f});
        }
    } else if (!car.inWater && car.wetness > 0.15f && speedAbs > 14.0f && smoke.size() < 72 && std::fmod(car.waterSimTime, 0.055f) < dt) {
        // Subtle residual tire mist trail drying off on the highway after exiting the ford
        for (float s : {-0.92f, 0.92f}) {
            smoke.push_back({car.x - nfX*1.65f + nrX*s, car.y + 0.18f, car.z - nfZ*1.65f + nrZ*s,
                             0.0f, 0.46f, 0.48f * car.wetness, 2,
                             -nfX*1.2f, 0.75f, -nfZ*1.2f});
        }
    }
    if ((car.drifting || (wantBoost && speedAbs < 32.0f)) && !car.inWater && smoke.size() < 96) {
        for (float s : {-0.88f, 0.88f}) {
            smoke.push_back({car.x - nfX*1.45f + nrX*s, car.y + 0.25f, car.z - nfZ*1.45f + nrZ*s, 0.0f, 0.85f, 0.65f, 0, 0, 1.25f, 0});
        }
    }
    for (int i = (int)smoke.size() - 1; i >= 0; --i) {
        smoke[i].age += dt;
        if (smoke[i].kind == 1) {
            // Ballistic water spray arcs with gravity & air drag
            smoke[i].x += smoke[i].vx * dt;
            smoke[i].z += smoke[i].vz * dt;
            smoke[i].y += smoke[i].vy * dt;
            smoke[i].vy -= 9.4f * dt;
            smoke[i].vx *= std::exp(-2.2f * dt);
            smoke[i].vz *= std::exp(-2.2f * dt);
            smoke[i].size += dt * 1.85f;
        } else if (smoke[i].kind == 2) {
            smoke[i].x += smoke[i].vx * dt;
            smoke[i].z += smoke[i].vz * dt;
            smoke[i].y += smoke[i].vy * dt;
            smoke[i].size += dt * 2.4f;
        } else {
            smoke[i].y += dt * 1.25f;
            smoke[i].size += dt * 2.1f;
        }
        if (smoke[i].age >= smoke[i].life) smoke.erase(smoke.begin() + i);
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
                        float weatherGripMul) {
    outFinished = false;
    outChimeHz = 0;
    car.hitWallThisStep = false;
    bool wantBoost = in.boost && car.nitro > 0.05f && in.gas > 0.0f;
    car.braking = in.brk > 0.0f;
    car.boosting = wantBoost;

    TuningParams effTune = tune;
    effTune.grip *= clampf(weatherGripMul, 0.55f, 1.25f);
    effTune.brakeForce *= lerpf(0.84f, 1.0f, clampf(weatherGripMul, 0.55f, 1.0f));

    if (!racing) {
        substep(car, traffic, smoke, track, checkpoints, effTune, in, halfW, halfL, offX, offZ, false, timeTrial, dt, outFinished, outChimeHz);
        return;
    }

    constexpr float kFixedDt = 1.0f / 120.0f;
    float prevX = car.x, prevZ = car.z;
    car.physAccum = std::min(car.physAccum + dt, 0.05f);
    int steps = 0;
    TrackSample lastSp;
    while (car.physAccum >= kFixedDt) {
        lastSp = substep(car, traffic, smoke, track, checkpoints, effTune, in, halfW, halfL, offX, offZ, true, timeTrial, kFixedDt, outFinished, outChimeHz);
        car.physAccum -= kFixedDt;
        steps++;
    }
    if (steps > 0) {
        float totDt = steps * kFixedDt;
        float dx = car.x - prevX, dz = car.z - prevZ;
        float rawMs = std::hypot(dx, dz) / std::max(totDt, 1e-4f);
        float nfX = std::sin(car.yaw), nfZ = std::cos(car.yaw);
        float rawFwd = (dx*nfX + dz*nfZ) / std::max(totDt, 1e-4f);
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
        float gearMax[7] = {0, 48*gScale, 86*gScale, 128*gScale, 174*gScale, 224*gScale, 295*gScale};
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
        car.landmark = track.getLandmarkName(lastSp.frac);
    }
}

} // namespace apex
