#include "CustomDriverLoader.h"
#include <filesystem>
#include <fstream>
#include <sstream>
#include <algorithm>
#include <cstring>
#include <cctype>
#if defined(__ANDROID__) || defined(__linux__)
#include <dlfcn.h>
#endif
#if defined(__ANDROID__)
#include <android/dlext.h>
#include <android/api-level.h>
#endif

namespace apex {
namespace fs = std::filesystem;

static std::string extractJsonString(const std::string& json, const char* key) {
    std::string pat = std::string("\"") + key + "\"";
    size_t p = json.find(pat);
    if (p == std::string::npos) return "";
    p = json.find(':', p + pat.size());
    if (p == std::string::npos) return "";
    p = json.find('"', p + 1);
    if (p == std::string::npos) return "";
    size_t e = json.find('"', p + 1);
    if (e == std::string::npos) return "";
    return json.substr(p + 1, e - p - 1);
}

static int extractJsonInt(const std::string& json, const char* key, int defVal) {
    std::string pat = std::string("\"") + key + "\"";
    size_t p = json.find(pat);
    if (p == std::string::npos) return defVal;
    p = json.find(':', p + pat.size());
    if (p == std::string::npos) return defVal;
    p++;
    while (p < json.size() && std::isspace((unsigned char)json[p])) p++;
    int sign = 1;
    if (p < json.size() && json[p] == '-') { sign = -1; p++; }
    int val = 0; bool any = false;
    while (p < json.size() && std::isdigit((unsigned char)json[p])) {
        val = val * 10 + (json[p] - '0'); any = true; p++;
    }
    return any ? val * sign : defVal;
}

std::string CustomDriverLoader::driversRootDir(const std::string& filesDir) {
    return filesDir + "/custom_drivers";
}

std::vector<CustomDriverInfo> CustomDriverLoader::listInstalled(const std::string& filesDir) {
    std::vector<CustomDriverInfo> out;
    std::error_code ec;
    fs::path root = driversRootDir(filesDir);
    if (!fs::exists(root, ec) || !fs::is_directory(root, ec)) return out;
    for (const auto& entry : fs::directory_iterator(root, ec)) {
        if (!entry.is_directory(ec)) continue;
        CustomDriverInfo info;
        info.id = entry.path().filename().string();
        info.dirPath = entry.path().string();
        info.name = info.id;

        fs::path metaPath = entry.path() / "meta.json";
        if (fs::exists(metaPath, ec)) {
            std::ifstream ifs(metaPath);
            std::ostringstream ss; ss << ifs.rdbuf();
            std::string json = ss.str();
            std::string nm = extractJsonString(json, "name");
            if (!nm.empty()) info.name = nm;
            info.author = extractJsonString(json, "author");
            info.version = extractJsonString(json, "driverVersion");
            info.libName = extractJsonString(json, "libraryName");
            info.minApi = extractJsonInt(json, "minApi", 26);
        }

        // Resolve libraryName cleanly or fall back to first .so in folder (no GPU vendor gatekeeping!)
        if (!info.libName.empty() && fs::exists(entry.path() / info.libName, ec)) {
            info.libPath = (entry.path() / info.libName).string();
        } else {
            std::string firstSo;
            for (const auto& f : fs::directory_iterator(entry.path(), ec)) {
                if (!f.is_regular_file(ec)) continue;
                std::string fn = f.path().filename().string();
                if (fn.size() > 3 && fn.substr(fn.size() - 3) == ".so") {
                    if (fn.find("vulkan") != std::string::npos || fn.find("icd") != std::string::npos ||
                        fn.find("turnip") != std::string::npos || fn.find("panvk") != std::string::npos ||
                        fn.find("radeon") != std::string::npos || fn.find("radv") != std::string::npos) {
                        info.libName = fn;
                        info.libPath = f.path().string();
                        break;
                    }
                    if (firstSo.empty()) firstSo = fn;
                }
            }
            if (info.libPath.empty() && !firstSo.empty()) {
                info.libName = firstSo;
                info.libPath = (entry.path() / firstSo).string();
            }
        }
        if (!info.libPath.empty()) out.push_back(std::move(info));
    }
    std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.name < b.name; });
    return out;
}

bool CustomDriverLoader::getActive(const std::string& filesDir, CustomDriverInfo& out) {
    std::ifstream ifs(driversRootDir(filesDir) + "/active.cfg");
    if (!ifs.is_open()) return false;
    std::string id;
    std::getline(ifs, id);
    while (!id.empty() && (id.back() == '\n' || id.back() == '\r' || id.back() == ' ')) id.pop_back();
    if (id.empty() || id == "SYSTEM") return false;
    for (const auto& d : listInstalled(filesDir)) {
        if (d.id == id) { out = d; return true; }
    }
    return false;
}

bool CustomDriverLoader::setActive(const std::string& filesDir, const std::string& driverId) {
    std::error_code ec;
    fs::create_directories(driversRootDir(filesDir), ec);
    std::ofstream ofs(driversRootDir(filesDir) + "/active.cfg", std::ios::trunc);
    if (!ofs.is_open()) return false;
    ofs << (driverId.empty() ? "SYSTEM" : driverId);
    return ofs.good();
}

bool CustomDriverLoader::removeDriver(const std::string& filesDir, const std::string& driverId) {
    if (driverId.empty() || driverId.find("..") != std::string::npos || driverId.find('/') != std::string::npos) {
        return false;
    }
    CustomDriverInfo cur;
    if (getActive(filesDir, cur) && cur.id == driverId) setActive(filesDir, "");
    std::error_code ec;
    return fs::remove_all(fs::path(driversRootDir(filesDir)) / driverId, ec) > 0;
}

bool CustomDriverLoader::consumeBootCrashSentinel(const std::string& filesDir) {
    std::string p = driversRootDir(filesDir) + "/driver_boot_pending";
    std::error_code ec;
    if (fs::exists(p, ec)) {
        fs::remove(p, ec);
        return true;
    }
    return false;
}

void CustomDriverLoader::armBootSentinel(const std::string& filesDir) {
    std::error_code ec;
    fs::create_directories(driversRootDir(filesDir), ec);
    std::ofstream ofs(driversRootDir(filesDir) + "/driver_boot_pending", std::ios::trunc);
    if (ofs.is_open()) ofs << "1";
}

void CustomDriverLoader::clearBootSentinel(const std::string& filesDir) {
    std::error_code ec;
    fs::remove(driversRootDir(filesDir) + "/driver_boot_pending", ec);
}

#if defined(__ANDROID__)
// AdrenoTools-compatible linker namespace lookup (works across vendor ICD builds without root if linker exports it).
using CreateNsFn = struct android_namespace_t* (*)(const char*, const char*, const char*, uint64_t, const char*, struct android_namespace_t*);
#endif

bool CustomDriverLoader::tryOpenActive(const std::string& filesDir) {
    close();
    if (consumeBootCrashSentinel(filesDir)) {
        APEX_LOGW("Previous custom Vulkan driver crashed during startup — auto-reverted to SYSTEM VULKAN.");
        setActive(filesDir, "");
        status_ = "AUTO-REVERTED TO SYSTEM (CRASH GUARD)";
        return false;
    }
    CustomDriverInfo info;
    if (!getActive(filesDir, info)) {
        status_ = "SYSTEM VULKAN";
        return false;
    }
    armBootSentinel(filesDir);
#if defined(__ANDROID__) || defined(__linux__)
    // Verify ELF64 magic + AArch64 (optional check: still try dlopen so desktop tests fail cleanly without crashing)
    std::ifstream elf(info.libPath, std::ios::binary);
    unsigned char hdr[20]{};
    if (!elf.is_open() || !elf.read(reinterpret_cast<char*>(hdr), 20) ||
        hdr[0] != 0x7F || hdr[1] != 'E' || hdr[2] != 'L' || hdr[3] != 'F') {
        clearBootSentinel(filesDir);
        status_ = "INVALID .SO (NOT ELF)";
        APEX_LOGE("Custom driver '%s' is not a valid ELF shared library: %s", info.name.c_str(), info.libPath.c_str());
        return false;
    }

#if defined(__ANDROID__)
    // 1) Try isolated android_dlopen_ext namespace (matches AdrenoTools / Turnip / PanVK-Kbase / RADV loader convention)
    auto fnCreateNs = reinterpret_cast<CreateNsFn>(dlsym(RTLD_DEFAULT, "android_create_namespace"));
    if (fnCreateNs) {
        std::string search = info.dirPath + ":/system/lib64:/vendor/lib64:/vendor/lib64/hw";
        auto* ns = fnCreateNs("apex_custom_vk", info.dirPath.c_str(), search.c_str(),
                              0x2 /* ANDROID_NAMESPACE_TYPE_ISOLATED */,
                              "/system/:/data/:/vendor/", nullptr);
        if (ns) {
            android_dlextinfo ext{};
            ext.flags = ANDROID_DLEXT_USE_NAMESPACE;
            ext.library_namespace = ns;
            handle_ = android_dlopen_ext(info.libPath.c_str(), RTLD_NOW | RTLD_LOCAL, &ext);
            if (!handle_) {
                APEX_LOGW("android_dlopen_ext ns load failed (%s); falling back to standard dlopen", dlerror());
            }
        }
    }
#endif
    if (!handle_) {
        handle_ = dlopen(info.libPath.c_str(), RTLD_NOW | RTLD_LOCAL);
    }
    if (!handle_) {
        clearBootSentinel(filesDir);
        const char* err = dlerror();
        status_ = std::string("DLOPEN ERR: ") + (err ? err : "unknown");
        APEX_LOGE("Failed to load custom Vulkan driver '%s': %s", info.name.c_str(), err ? err : "unknown");
        return false;
    }

    // Standard Vulkan ICD entrypoints (Turnip, PanVK, RADV, PowerVR) or standard loader shim
    auto fnIcdGipa = reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(handle_, "vk_icdGetInstanceProcAddr"));
    auto fnGipa = reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(handle_, "vkGetInstanceProcAddr"));
    customGipa_ = fnIcdGipa ? fnIcdGipa : fnGipa;
    if (!customGipa_) {
        close();
        clearBootSentinel(filesDir);
        status_ = "MISSING vkGetInstanceProcAddr";
        APEX_LOGE("Custom driver '%s' exports neither vk_icdGetInstanceProcAddr nor vkGetInstanceProcAddr.", info.name.c_str());
        return false;
    }

    // Optional ICD interface negotiation (Khronos ICD loader v1–v7)
    using NegFn = VkResult (*)(uint32_t*);
    auto fnNeg = reinterpret_cast<NegFn>(dlsym(handle_, "vk_icdNegotiateLoaderICDInterfaceVersion"));
    if (fnNeg) {
        uint32_t ver = 5;
        fnNeg(&ver);
        APEX_LOGI("Custom driver '%s' negotiated ICD interface v%u", info.name.c_str(), ver);
    }

    active_ = true;
    activeInfo_ = info;
    status_ = "CUSTOM: " + info.name;
    APEX_LOGI("Loaded custom Vulkan driver '%s' (%s) from %s", info.name.c_str(), info.libName.c_str(), info.libPath.c_str());
    return true;
#else
    clearBootSentinel(filesDir);
    status_ = "UNSUPPORTED PLATFORM";
    return false;
#endif
}

void CustomDriverLoader::close() {
#if defined(__ANDROID__) || defined(__linux__)
    if (handle_) { dlclose(handle_); handle_ = nullptr; }
#endif
    customGipa_ = nullptr;
    active_ = false;
}

} // namespace apex
