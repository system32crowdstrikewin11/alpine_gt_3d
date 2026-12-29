#include "AudioEngine.h"
#include "../platform/Platform.h"
#include <cmath>
#include <algorithm>
#if defined(__ANDROID__)
#include <aaudio/AAudio.h>
#endif

namespace apex {

#if defined(__ANDROID__)
static aaudio_data_callback_result_t aaudioCallback(AAudioStream* /*s*/, void* userData, void* audioData, int32_t numFrames) {
    static_cast<AudioEngine*>(userData)->renderPCM(static_cast<float*>(audioData), numFrames);
    return AAUDIO_CALLBACK_RESULT_CONTINUE;
}
#endif

bool AudioEngine::init() {
#if defined(__ANDROID__)
    AAudioStreamBuilder* builder = nullptr;
    if (AAudio_createStreamBuilder(&builder) != AAUDIO_OK || !builder) return false;
    AAudioStreamBuilder_setDirection(builder, AAUDIO_DIRECTION_OUTPUT);
    AAudioStreamBuilder_setPerformanceMode(builder, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
    AAudioStreamBuilder_setFormat(builder, AAUDIO_FORMAT_PCM_FLOAT);
    AAudioStreamBuilder_setChannelCount(builder, 2);
    AAudioStreamBuilder_setSampleRate(builder, 48000);
    AAudioStreamBuilder_setDataCallback(builder, aaudioCallback, this);
    AAudioStream* st = nullptr;
    aaudio_result_t res = AAudioStreamBuilder_openStream(builder, &st);
    AAudioStreamBuilder_delete(builder);
    if (res != AAUDIO_OK || !st) {
        APEX_LOGW("AAudio openStream failed: %d", (int)res);
        return false;
    }
    sampleRate_ = (float)AAudioStream_getSampleRate(st);
    stream_ = st;
    AAudioStream_requestStart(st);
    APEX_LOGI("AAudio initialized @ %.0f Hz stereo", sampleRate_);
    return true;
#else
    return true;
#endif
}

void AudioEngine::shutdown() {
#if defined(__ANDROID__)
    if (stream_) {
        auto* st = static_cast<AAudioStream*>(stream_);
        AAudioStream_requestStop(st);
        AAudioStream_close(st);
        stream_ = nullptr;
    }
#endif
}

void AudioEngine::update(float rpm, float speedKmh, float throttle, float slip, bool racing, float pitchScale,
                         float waterSplash, float rainIntensity) {
    rpm_.store(rpm); speed_.store(speedKmh); throttle_.store(throttle);
    slip_.store(slip); racing_.store(racing); pitchScale_.store(pitchScale);
    waterSplash_.store(waterSplash);
    rainIntensity_.store(std::clamp(rainIntensity, 0.0f, 1.0f));
}

void AudioEngine::triggerThunder() {
    thunderEnv_.store(1.0f);
}

void AudioEngine::chime(float freqHz, float durationSec) {
    chimeFreq_.store(freqHz);
    chimeRemain_.store(durationSec);
}

void AudioEngine::setPaused(bool p) { paused_.store(p); }
bool AudioEngine::toggleSfxMute() { bool v = !sfxMuted_.load(); sfxMuted_.store(v); return v; }
bool AudioEngine::toggleBgmMute() { bool v = !bgmMuted_.load(); bgmMuted_.store(v); return v; }

void AudioEngine::renderPCM(float* out, int32_t numFrames) {
    const float invSr = 1.0f / std::max(sampleRate_, 8000.0f);
    bool paused = paused_.load();
    bool sfxOff = sfxMuted_.load();
    bool bgmOff = bgmMuted_.load();
    float sfxGain = sfxVol_.load();
    float bgmGain = bgmVol_.load();
    bool racing = racing_.load();
    float rpm = rpm_.load();
    float th = throttle_.load();
    float sl = slip_.load();
    float ps = pitchScale_.load();
    float wsp = waterSplash_.load();
    float rain = rainIntensity_.load();
    float thund = thunderEnv_.load();
    float cFreq = chimeFreq_.load();
    float cRem = chimeRemain_.load();

    // Outrun / Alpine synthwave chord progression (Am - F - C - G)
    const float bassHz[4] = {55.0f, 43.65f, 65.41f, 49.0f};
    const float arpHz[4][4] = {
        {220.0f, 261.63f, 329.63f, 440.0f},
        {174.61f, 220.0f, 261.63f, 349.23f},
        {196.0f, 261.63f, 329.63f, 392.0f},
        {196.0f, 246.94f, 293.66f, 392.0f},
    };

    for (int32_t i = 0; i < numFrames; ++i) {
        if (paused) { out[i*2] = out[i*2+1] = 0.0f; continue; }
        float sL = 0.0f, sR = 0.0f;

        if (!sfxOff) {
            if (racing) {
                float fEng = (32.0f + (rpm / 8800.0f) * 145.0f) * ps;
                engPhase1_ += fEng * invSr; engPhase1_ -= std::floor(engPhase1_);
                engPhase2_ += fEng * 1.501f * invSr; engPhase2_ -= std::floor(engPhase2_);
                float saw1 = (float)(engPhase1_ * 2.0 - 1.0);
                float sub  = std::sin((float)(engPhase1_ * 6.2831853));
                float hrm  = std::sin((float)(engPhase2_ * 6.2831853));
                float eng  = (saw1 * 0.25f + sub * 0.45f + hrm * 0.22f) * (0.09f + th * 0.14f);
                sL += eng; sR += eng;

                if (sl > 0.2f) {
                    noiseRng_ = noiseRng_ * 1664525u + 1013904223u;
                    float wn = ((float)(noiseRng_ & 0xFFFFu) / 32768.0f) - 1.0f;
                    float screech = wn * (sl - 0.2f) * 0.08f;
                    sL += screech; sR += screech;
                }
                if (wsp > 0.02f) {
                    noiseRng_ = noiseRng_ * 1664525u + 1013904223u;
                    float wnL = ((float)(noiseRng_ & 0xFFFFu) / 32768.0f) - 1.0f;
                    noiseRng_ = noiseRng_ * 1664525u + 1013904223u;
                    float wnR = ((float)(noiseRng_ & 0xFFFFu) / 32768.0f) - 1.0f;
                    splashLpL_ = splashLpL_ * 0.78f + wnL * 0.22f;
                    splashLpR_ = splashLpR_ * 0.78f + wnR * 0.22f;
                    splashHpL_ = splashHpL_ * 0.96f + splashLpL_ * 0.04f;
                    splashHpR_ = splashHpR_ * 0.96f + splashLpR_ * 0.04f;
                    float rushL = splashLpL_ - splashHpL_ * 0.65f;
                    float rushR = splashLpR_ - splashHpR_ * 0.65f;
                    sL += rushL * wsp * 0.30f;
                    sR += rushR * wsp * 0.30f;
                }
            }
            // Stereo band-limited rain ambient hiss (active on title & driving whenever RAIN/STORM)
            if (rain > 0.02f) {
                noiseRng_ = noiseRng_ * 1664525u + 1013904223u;
                float rnL = ((float)(noiseRng_ & 0xFFFFu) / 32768.0f) - 1.0f;
                noiseRng_ = noiseRng_ * 1664525u + 1013904223u;
                float rnR = ((float)(noiseRng_ & 0xFFFFu) / 32768.0f) - 1.0f;
                rainLpL_ = rainLpL_ * 0.84f + rnL * 0.16f;
                rainLpR_ = rainLpR_ * 0.84f + rnR * 0.16f;
                rainHpL_ = rainHpL_ * 0.985f + rainLpL_ * 0.015f;
                rainHpR_ = rainHpR_ * 0.985f + rainLpR_ * 0.015f;
                float rGain = rain * 0.13f;
                sL += (rainLpL_ - rainHpL_ * 0.72f) * rGain;
                sR += (rainLpR_ - rainHpR_ * 0.72f) * rGain;
            }
            // Low-pass rolling thunder decay
            if (thund > 0.005f) {
                noiseRng_ = noiseRng_ * 1664525u + 1013904223u;
                float tn = ((float)(noiseRng_ & 0xFFFFu) / 32768.0f) - 1.0f;
                thunderLp_ = thunderLp_ * 0.992f + tn * 0.008f;
                thunderLp2_ = thunderLp2_ * 0.988f + thunderLp_ * 0.012f;
                float rumble = thunderLp2_ * thund * thund * 5.2f;
                sL += rumble;
                sR += rumble * 0.94f;
                thund *= (1.0f - invSr * 0.72f);
            }
            if (cRem > 0.0f) {
                chimePhase_ += cFreq * invSr; chimePhase_ -= std::floor(chimePhase_);
                float env = std::min(1.0f, cRem * 8.0f);
                float ch = std::sin((float)(chimePhase_ * 6.2831853)) * env * 0.22f;
                sL += ch; sR += ch;
                cRem -= invSr;
            }
        }

        sL *= sfxGain; sR *= sfxGain;
        if (!bgmOff && bgmGain > 0.001f) {
            double beat = bgmTime_ * (112.0 / 60.0);
            int bar = ((int)(beat / 4.0)) % 4;
            int step = ((int)(beat * 2.0)) % 4;
            double bFrac = beat - std::floor(beat);
            double sFrac = (beat * 2.0) - std::floor(beat * 2.0);
            float kick = (float)std::exp(-bFrac * 9.0) * std::sin((float)(bFrac * 6.2831853 * (48.0 + 75.0 * std::exp(-bFrac * 18.0))));
            float bass = std::sin((float)(bgmTime_ * bassHz[bar] * 6.2831853)) * 0.5f +
                         ((float)std::fmod(bgmTime_ * bassHz[bar] * 2.0, 1.0) - 0.5f) * 0.3f;
            float sidechain = 0.45f + 0.55f * (float)std::min(1.0, bFrac * 3.5);
            float arpF = arpHz[bar][step];
            float arp = std::sin((float)(bgmTime_ * arpF * 6.2831853)) * (float)std::exp(-sFrac * 4.5);
            float bgm = (kick * 0.14f + bass * sidechain * 0.085f) + arp * 0.045f;
            sL += (bgm + arp * 0.025f) * bgmGain;
            sR += (bgm - arp * 0.015f) * bgmGain;
            bgmTime_ += invSr;
        }

        out[i*2+0] = std::clamp(sL, -0.95f, 0.95f);
        out[i*2+1] = std::clamp(sR, -0.95f, 0.95f);
    }
    chimeRemain_.store(std::max(0.0f, cRem));
    thunderEnv_.store(thund > 0.005f ? thund : 0.0f);
}

} // namespace apex
