#pragma once
#include <atomic>
#include <cstdint>
#include <algorithm>

namespace apex {

class AudioEngine {
public:
    bool init();
    void shutdown();
    void update(float rpm, float speedKmh, float throttle, float slip, bool racing, float pitchScale,
                float waterSplash = 0.0f, float rainIntensity = 0.0f);
    void triggerThunder();
    void chime(float freqHz, float durationSec = 0.18f);
    void setPaused(bool paused);
    bool toggleSfxMute();
    bool toggleBgmMute();
    bool isSfxMuted() const { return sfxMuted_.load(); }
    bool isBgmMuted() const { return bgmMuted_.load(); }
    void setVolumes(float sfxVol, float bgmVol) { sfxVol_.store(std::clamp(sfxVol, 0.0f, 1.5f)); bgmVol_.store(std::clamp(bgmVol, 0.0f, 1.5f)); }

    void renderPCM(float* outStereo, int32_t numFrames);

private:
    std::atomic<float> rpm_{900.0f};
    std::atomic<float> speed_{0.0f};
    std::atomic<float> throttle_{0.0f};
    std::atomic<float> slip_{0.0f};
    std::atomic<float> pitchScale_{1.0f};
    std::atomic<float> waterSplash_{0.0f};
    std::atomic<float> rainIntensity_{0.0f};
    std::atomic<float> thunderEnv_{0.0f};
    std::atomic<bool> racing_{false};
    std::atomic<bool> paused_{false};
    std::atomic<bool> sfxMuted_{false};
    std::atomic<bool> bgmMuted_{false};
    std::atomic<float> sfxVol_{1.0f};
    std::atomic<float> bgmVol_{1.0f};
    std::atomic<float> chimeFreq_{0.0f};
    std::atomic<float> chimeRemain_{0.0f};

    double engPhase1_ = 0.0, engPhase2_ = 0.0;
    double bgmTime_ = 0.0;
    double chimePhase_ = 0.0;
    float splashLpL_ = 0.0f, splashLpR_ = 0.0f;
    float splashHpL_ = 0.0f, splashHpR_ = 0.0f;
    float rainLpL_ = 0.0f, rainLpR_ = 0.0f;
    float rainHpL_ = 0.0f, rainHpR_ = 0.0f;
    float thunderLp_ = 0.0f, thunderLp2_ = 0.0f;
    uint32_t noiseRng_ = 223344u;
    float sampleRate_ = 48000.0f;
    void* stream_ = nullptr; // AAudioStream* on Android
};

} // namespace apex
