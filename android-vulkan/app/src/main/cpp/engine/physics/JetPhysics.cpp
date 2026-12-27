#include "JetPhysics.h"
#include <cmath>
#include <algorithm>

namespace apex {

void spawnJetAtAirport(JetState& jet, const TrackData& track) {
    // Park cleanly along the Alpine Airport apron/runway edge ready for dramatic takeoff!
    TrackSample ap = track.sampleAtS(0.398f * track.totalLen);
    float outSign = (ap.right.x * ap.pos.x + ap.right.z * ap.pos.z) >= 0 ? 1.0f : -1.0f;
    Vec3 apOut = ap.right * outSign;
    Vec3 p = ap.pos + apOut * 14.0f - ap.tan * 38.0f; // lined up nicely along wide runway edge!
    jet.x = p.x;
    jet.y = std::max(ap.pos.y, track.getTerrainHeight(p.x, p.z));
    jet.z = p.z;
    jet.yaw = std::atan2(ap.tan.x, ap.tan.z);
    jet.pitch = 0.0f;
    jet.roll = 0.0f;
    jet.vx = jet.vy = jet.vz = 0.0f;
    jet.throttle = 0.0f;
    jet.afterburner = false;
    jet.airbrake = false;
    jet.gearDown = true;
    jet.gearManualLock = false;
    jet.gearAnim = 1.0f;
    jet.onGround = true;
    jet.speedMs = 0.0f;
    jet.speedKmh = 0.0f;
    jet.mach = 0.0f;
    jet.altAgl = 0.0f;
    jet.gForce = 1.0f;
    jet.spawned = true;
}

void stepJetPhysics(JetState& jet, const TrackData& track, const VehicleInput& in,
                    bool pitchUp, bool pitchDown, bool toggleGearPressed, float dt) {
    if (!jet.spawned) spawnJetAtAirport(jet, track);
    if (!jet.active) {
        jet.afterburner = false;
        jet.flamePulse = 0.0f;
        return;
    }

    dt = clampf(dt, 0.001f, 0.05f);
    if (toggleGearPressed) {
        jet.gearDown = !jet.gearDown;
        jet.gearManualLock = true;
    }

    // Throttle control: GAS ramps up, BRK acts as airbrake / decel
    jet.afterburner = (in.boost && (in.gas > 0.0f || jet.throttle > 0.72f));
    if (in.gas > 0.0f) {
        jet.throttle = clampf(jet.throttle + dt * (jet.afterburner ? 0.95f : 0.62f), 0.0f, 1.0f);
    } else if (in.brk > 0.0f) {
        jet.throttle = clampf(jet.throttle - dt * 0.78f, 0.0f, 1.0f);
    } else if (!jet.onGround) {
        // Gentle cruise throttle retention airborne so touch players can focus on banking & climbing!
        jet.throttle = expLerp(jet.throttle, std::max(jet.throttle, 0.68f), 0.35f, dt);
    } else {
        jet.throttle = clampf(jet.throttle - dt * 0.25f, 0.0f, 1.0f);
    }
    jet.airbrake = (in.brk > 0.1f && jet.speedMs > 20.0f);

    // Steering / Roll / Pitch
    float bankInput = in.right - in.left; // +right bank
    float pitchInput = (pitchUp ? 1.0f : 0.0f) - (pitchDown ? 1.0f : 0.0f);

    if (jet.onGround) {
        // Runway nosewheel steering + liftoff rotation
        float steerRate = -bankInput * 0.85f * smoothstep(2.0f, 25.0f, jet.speedMs);
        jet.yaw = wrapAngle(jet.yaw + steerRate * dt);
        jet.roll = expLerp(jet.roll, 0.0f, 8.0f, dt);
        float maxRunwayPitch = (jet.speedMs > 42.0f) ? 0.34f : 0.06f;
        float tgtPitch = pitchInput > 0.0f ? maxRunwayPitch : 0.0f;
        jet.pitch = expLerp(jet.pitch, tgtPitch, 4.5f, dt);
    } else {
        // Smooth fighter-jet bank & coordinated turn
        float rollRate = 2.05f;
        if (std::fabs(bankInput) > 0.01f) {
            jet.roll = clampf(jet.roll + bankInput * rollRate * dt, -1.25f, 1.25f);
        } else {
            jet.roll = expLerp(jet.roll, 0.0f, 2.2f, dt);
        }
        // Coordinated turn yaw from bank angle + subtle direct rudder
        jet.yaw = wrapAngle(jet.yaw + (std::sin(jet.roll) * 1.15f - bankInput * 0.30f) * dt);

        float pitchCmd = pitchInput;
        // Auto slight nose-up lift assistance when banking hard
        float pitchRate = 1.28f;
        if (std::fabs(pitchCmd) > 0.01f) {
            jet.pitch = clampf(jet.pitch + pitchCmd * pitchRate * dt, -1.05f, 1.05f);
        } else {
            // Very soft horizon damping so mobile flight stays fun and stable!
            jet.pitch = expLerp(jet.pitch, 0.0f, 0.65f, dt);
        }
    }

    // Forward vector (+pitch = nose UP, yaw=0 -> +Z)
    float cp = std::cos(jet.pitch), sp = std::sin(jet.pitch);
    Vec3 fwd{std::sin(jet.yaw) * cp, sp, std::cos(jet.yaw) * cp};

    // Thrust, aerodynamic drag & speed regime (up to ~Mach 1.48 / ~1,810 km/h on Afterburner!)
    float maxThrustMs = jet.afterburner ? 126.0f : 68.0f;
    float thrust = jet.throttle * maxThrustMs;
    float dragK = jet.airbrake ? 0.0048f : (jet.gearDown ? 0.0019f : 0.00115f);
    float targetSpeed = jet.afterburner ? 504.0f : (jet.throttle * 290.0f);
    jet.speedMs += (thrust - jet.speedMs * jet.speedMs * dragK - (jet.airbrake ? 36.0f : 0.0f)) * dt;
    if (jet.speedMs > targetSpeed && !jet.afterburner) jet.speedMs = expLerp(jet.speedMs, targetSpeed, 1.2f, dt);
    jet.speedMs = clampf(jet.speedMs, 0.0f, 520.0f);

    // Gentle climb lift & stall protection
    float lift = smoothstep(32.0f, 64.0f, jet.speedMs);
    if (jet.onGround) {
        if (jet.speedMs > 46.0f && (pitchUp || jet.speedMs > 78.0f)) {
            jet.onGround = false;
            jet.pitch = std::max(jet.pitch, 0.16f);
        }
    }
    if (!jet.onGround) {
        float sink = (1.0f - lift) * 9.2f;
        Vec3 vel = fwd * jet.speedMs;
        vel.y -= sink;
        jet.vx = expLerp(jet.vx, vel.x, 5.2f, dt);
        jet.vy = expLerp(jet.vy, vel.y, 4.6f, dt);
        jet.vz = expLerp(jet.vz, vel.z, 5.2f, dt);
        jet.gForce = clampf(1.0f + std::fabs(std::sin(jet.roll)) * 3.8f + std::max(0.0f, pitchInput) * 2.6f, 0.5f, 9.0f);
    } else {
        jet.vx = fwd.x * jet.speedMs;
        jet.vy = 0.0f;
        jet.vz = fwd.z * jet.speedMs;
        jet.gForce = 1.0f;
    }

    jet.x += jet.vx * dt;
    jet.y += jet.vy * dt;
    jet.z += jet.vz * dt;

    // Keep inside expanded alpine airspace (±1450m soft wrap-bank turn back toward valley!)
    float rad = std::hypot(jet.x, jet.z);
    if (rad > 1350.0f) {
        float toCenter = std::atan2(-jet.x, -jet.z);
        jet.yaw += wrapAngle(toCenter - jet.yaw) * clampf(dt * 1.4f, 0.0f, 0.25f);
        float inv = 1350.0f / rad;
        jet.x *= inv; jet.z *= inv;
    }
    jet.y = std::min(jet.y, 1280.0f);

    // Ground & water deck clearance + runway touchdown
    float groundY = std::max(kLakeY, track.getTerrainHeight(jet.x, jet.z));
    TrackQuery q = track.queryTrackInterpolated(jet.x, jet.z);
    if (q.dist < kRoadHalfW + 16.0f && q.sample.pos.y > groundY) groundY = q.sample.pos.y;
    if (jet.y <= groundY) {
        jet.y = groundY;
        if (jet.vy < 0.0f) jet.vy = 0.0f;
        if (jet.gearDown && jet.speedMs < 115.0f) {
            jet.onGround = true;
            jet.pitch = expLerp(jet.pitch, 0.0f, 6.0f, dt);
        } else {
            // Friendly bounce-climb pullout instead of hard crash!
            jet.pitch = std::max(jet.pitch, 0.14f);
            jet.vy = std::max(jet.vy, 10.0f);
            jet.onGround = false;
        }
    }

    jet.altAgl = std::max(0.0f, jet.y - groundY);
    if (!jet.gearManualLock && !jet.onGround) {
        jet.gearDown = (jet.altAgl < 14.0f);
    }
    jet.gearAnim = expLerp(jet.gearAnim, jet.gearDown ? 1.0f : 0.0f, 3.8f, dt);
    jet.speedKmh = jet.speedMs * 3.6f;
    jet.mach = jet.speedMs / 340.3f;
    jet.aoaDeg = clampf((jet.pitch * 57.2958f) * (1.0f - lift * 0.6f) + jet.gForce * 0.8f, -8.0f, 22.0f);
    jet.flamePulse = jet.afterburner ? 1.0f : clampf((jet.throttle - 0.55f) / 0.45f, 0.0f, 0.45f);
}

} // namespace apex
