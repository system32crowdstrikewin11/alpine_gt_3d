#include "Platform.h"
#include <fstream>
#include <sstream>
#include <filesystem>

namespace apex {

bool PlatformIO::readBinaryAsset(const std::string& relPath, std::vector<uint8_t>& outBytes) const {
#if defined(__ANDROID__)
    if (assetManager) {
        AAsset* asset = AAssetManager_open(assetManager, relPath.c_str(), AASSET_MODE_BUFFER);
        if (asset) {
            off_t len = AAsset_getLength(asset);
            outBytes.resize(static_cast<size_t>(len));
            if (len > 0) {
                AAsset_read(asset, outBytes.data(), static_cast<size_t>(len));
            }
            AAsset_close(asset);
            return true;
        }
        APEX_LOGW("Asset missing in APK: %s", relPath.c_str());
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
#endif

} // namespace apex
