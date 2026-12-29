#pragma once
#include "../math/Math.h"

namespace apex {

struct CharSpringOutput {
    float hairSwayX = 0.0f;   // lateral hair sway (m, character-local)
    float hairSwayZ = 0.0f;   // fore-aft hair trail (m, character-local)
    float skirtSwayZ = 0.0f;  // skirt/coat hem flow + flare (m)
    float bodyBounceY = 0.0f; // subtle critically-damped torso/bust inertia (m)
    float blinkAmt = 0.0f;    // 0 = eyes open, 1 = eyes closed (natural periodic blink!)
};

class SpringClothSolver {
public:
    void reset(Vec3 worldPos, float yaw);
    CharSpringOutput step(float dt, float timeSec, Vec3 worldPos, float yaw, float speed, bool onGround);

private:
    bool initialized_ = false;
    Vec3 prevPos_{0, 0, 0};
    Vec3 prevVel_{0, 0, 0};
    float prevYaw_ = 0.0f;

    // Critically-damped spring state (local character space, strictly clamped so composition never breaks!)
    float hairX_ = 0.0f, hairVx_ = 0.0f;
    float hairZ_ = 0.0f, hairVz_ = 0.0f;
    float skirtZ_ = 0.0f, skirtVz_ = 0.0f;
    float bodyY_ = 0.0f, bodyVy_ = 0.0f;
    float blinkTimer_ = 2.6f;
    float blinkPhase_ = 0.0f;
    bool blinking_ = false;
    bool doubleBlink_ = false;
};

} // namespace apex
