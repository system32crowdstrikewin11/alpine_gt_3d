#pragma once
#include "VehiclePhysics.h"
#include "../scene/Track.h"

namespace apex {

struct JetState {
    bool active = false;       // true when player is flying the Fighter Jet!
    bool spawned = false;      // true once placed on Alpine Airport apron/runway (visible even while driving!)
    float x = 0.0f, y = 20.0f, z = 0.0f;
    float vx = 0.0f, vy = 0.0f, vz = 0.0f;
    float yaw = 0.0f;          // heading (rad, +Z when yaw=0)
    float pitch = 0.0f;        // +pitch = nose UP (rad)
    float roll = 0.0f;         // +roll = bank right (rad)
    float throttle = 0.0f;     // 0..1
    bool afterburner = false;
    bool airbrake = false;
    bool gearDown = true;
    bool gearManualLock = false;
    float gearAnim = 1.0f;     // 1=deployed, 0=retracted
    bool onGround = true;
    float speedMs = 0.0f;
    float speedKmh = 0.0f;
    float mach = 0.0f;
    float altAgl = 0.0f;
    float gForce = 1.0f;
    float aoaDeg = 0.0f;
    float flamePulse = 0.0f;
    float trailCd = 0.0f;
};

void spawnJetAtAirport(JetState& jet, const TrackData& track);
void stepJetPhysics(JetState& jet, const TrackData& track, const VehicleInput& in,
                    bool pitchUp, bool pitchDown, bool toggleGearPressed, float dt);

} // namespace apex
