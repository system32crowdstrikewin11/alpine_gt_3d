#pragma once
#include <string>
#include <vector>
#include <cstdint>
#include <cstdarg>
#include <cstdio>

#if defined(__ANDROID__)
#include <android/log.h>
#include <android/asset_manager.h>
#define APEX_LOGI(...) __android_log_print(ANDROID_LOG_INFO, "ApexEngine", __VA_ARGS__)
#define APEX_LOGW(...) __android_log_print(ANDROID_LOG_WARN, "ApexEngine", __VA_ARGS__)
#define APEX_LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "ApexEngine", __VA_ARGS__)
#else
#define APEX_LOGI(...) do { std::printf("[I/ApexEngine] " __VA_ARGS__); std::printf("\n"); std::fflush(stdout); } while(0)
#define APEX_LOGW(...) do { std::printf("[W/ApexEngine] " __VA_ARGS__); std::printf("\n"); std::fflush(stdout); } while(0)
#define APEX_LOGE(...) do { std::fprintf(stderr, "[E/ApexEngine] " __VA_ARGS__); std::fprintf(stderr, "\n"); std::fflush(stderr); } while(0)
#endif

namespace apex {

struct PlatformIO {
#if defined(__ANDROID__)
    AAssetManager* assetManager = nullptr;
#endif
    std::string shaderDir = "shaders";
    std::string filesDir = ".";

    bool readBinaryAsset(const std::string& relPath, std::vector<uint8_t>& outBytes) const;
    bool readTextFile(const std::string& absPath, std::string& outText) const;
    bool writeTextFile(const std::string& absPath, const std::string& text) const;
    std::string loadSetting(const std::string& key) const;
    void saveSetting(const std::string& key, const std::string& value) const;
    void requestOpenModelPicker() const; // Triggers Android SAF file picker on mobile
    void setVrrTarget(bool enabled, float targetHz) const; // Requests Android VRR / high-refresh display mode
    void setMulticastLock(bool hold) const;
    void startWifiDirect() const;
    void requestNetworkPermission(bool netBlocked = false) const;
    void copyText(const std::string& text) const;
    std::string readClipboard() const;
    std::string getLocalIpv4() const;
    void requestOpenDriverPicker() const;
    void saveScreenshotToGallery(const std::string& fileName, const std::vector<uint8_t>& pngBytes) const;
};

void platformSaveToDownloads(const std::string& fileName, const std::string& content);

} // namespace apex
