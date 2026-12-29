#include "Platform.h"
#include <fstream>
#include <sstream>
#include <filesystem>

namespace apex {

bool PlatformIO::readBinaryAsset(const std::string& relPath, std::vector<uint8_t>& outBytes) const {
#if defined(__ANDROID__)
    if (assetManager) {
        std::string full = shaderDir.empty() ? relPath : (shaderDir + "/" + relPath);
        const char* candidates[2] = { full.c_str(), relPath.c_str() };
        int count = (full == relPath) ? 1 : 2;
        for (int i = 0; i < count; ++i) {
            AAsset* asset = AAssetManager_open(assetManager, candidates[i], AASSET_MODE_BUFFER);
            if (asset) {
                off_t len = AAsset_getLength(asset);
                outBytes.resize(len > 0 ? static_cast<size_t>(len) : 0);
                size_t total = 0;
                while (len > 0 && total < static_cast<size_t>(len)) {
                    int n = AAsset_read(asset, outBytes.data() + total, static_cast<size_t>(len) - total);
                    if (n <= 0) break;
                    total += static_cast<size_t>(n);
                }
                AAsset_close(asset);
                if (len > 0 && total != static_cast<size_t>(len)) {
                    APEX_LOGE("Short read for APK asset %s (%zu/%ld bytes)", candidates[i], total, (long)len);
                    return false;
                }
                return true;
            }
        }
        APEX_LOGE("Asset missing in APK (tried '%s' and '%s')", full.c_str(), relPath.c_str());
        return false;
    }
#endif
    std::string full = shaderDir.empty() ? relPath : (shaderDir + "/" + relPath);
    std::ifstream ifs(full, std::ios::binary | std::ios::ate);
    if (!ifs.is_open()) {
        ifs.open(relPath, std::ios::binary | std::ios::ate);
        if (!ifs.is_open()) {
            APEX_LOGE("Failed to open binary asset: %s", full.c_str());
            return false;
        }
    }
    std::streamsize sz = ifs.tellg();
    ifs.seekg(0, std::ios::beg);
    outBytes.resize(static_cast<size_t>(sz));
    if (sz > 0) ifs.read(reinterpret_cast<char*>(outBytes.data()), sz);
    return true;
}

bool PlatformIO::readTextFile(const std::string& absPath, std::string& outText) const {
    std::ifstream ifs(absPath);
    if (!ifs.is_open()) return false;
    std::ostringstream ss;
    ss << ifs.rdbuf();
    outText = ss.str();
    return true;
}

bool PlatformIO::writeTextFile(const std::string& absPath, const std::string& text) const {
    std::ofstream ofs(absPath, std::ios::trunc);
    if (!ofs.is_open()) return false;
    ofs << text;
    return ofs.good();
}

static std::string sanitizeKey(const std::string& key) {
    std::string out;
    out.reserve(key.size());
    for (char c : key) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.') {
            out.push_back(c);
        } else {
            out.push_back('_');
        }
    }
    return out;
}

std::string PlatformIO::loadSetting(const std::string& key) const {
    std::string out;
    readTextFile(filesDir + "/" + sanitizeKey(key) + ".cfg", out);
    return out;
}

void PlatformIO::saveSetting(const std::string& key, const std::string& value) const {
    writeTextFile(filesDir + "/" + sanitizeKey(key) + ".cfg", value);
}

#if !defined(__ANDROID__)
void PlatformIO::requestOpenModelPicker() const {
    APEX_LOGI("File picker requested (desktop headless build).");
}
void PlatformIO::setVrrTarget(bool enabled, float targetHz) const {
    APEX_LOGI("VRR target requested: enabled=%d targetHz=%.1f (headless stub).", enabled ? 1 : 0, targetHz);
}
void PlatformIO::setMulticastLock(bool) const {}
void PlatformIO::startWifiDirect() const {
    APEX_LOGI("Wi-Fi Direct discovery requested (headless stub).");
}
void PlatformIO::requestNetworkPermission(bool netBlocked) const {
    APEX_LOGI("Network permission prompt requested (netBlocked=%d, headless stub).", netBlocked ? 1 : 0);
}
void PlatformIO::copyText(const std::string& text) const {
    APEX_LOGI("Clipboard copy (headless stub): %s", text.c_str());
}
std::string PlatformIO::readClipboard() const { return ""; }
std::string PlatformIO::getLocalIpv4() const { return ""; }
void PlatformIO::requestOpenDriverPicker() const {
    APEX_LOGI("Custom Vulkan driver .zip picker requested (headless stub).");
}
void PlatformIO::saveScreenshotToGallery(const std::string& fileName, const std::vector<uint8_t>& pngBytes) const {
    APEX_LOGI("Screenshot saved locally (%s, %zu bytes; MediaStore stub on desktop).", fileName.c_str(), pngBytes.size());
}
#endif


void platformSaveToDownloads(const std::string& fileName, const std::string& content) {
    (void)fileName; (void)content;
}

} // namespace apex
