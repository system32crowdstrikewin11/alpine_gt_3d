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
#if defined(APEX_HAS_LINKERNSBYPASS)
#include <android_linker_ns.h>
#endif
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
// AdrenoTools / AOSP GraphicsEnv-compatible linker namespace APIs (gives PanVK/Turnip access to sphal libhardware.so!)
using CreateNsFn      = struct android_namespace_t* (*)(const char*, const char*, const char*, uint64_t, const char*, struct android_namespace_t*);
using GetExportedNsFn = struct android_namespace_t* (*)(const char*);
using LinkNsFn        = bool (*)(struct android_namespace_t*, struct android_namespace_t*, const char*);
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
#if defined(APEX_HAS_LINKERNSBYPASS)
    // Primary path: liblinkernsbypass creates a SHARED namespace parented to sphal (resolves /vendor/lib64/libhardware.so on Android 10-16!)
    if (linkernsbypass_load_status()) {
        android_namespace_t* sphalNs = android_get_exported_namespace("sphal");
        if (sphalNs) {
            android_namespace_t* ns = android_create_namespace(
                "apex_panvk", info.dirPath.c_str(), nullptr,
                ANDROID_NAMESPACE_TYPE_SHARED, nullptr, sphalNs);
            if (ns) {
                android_link_namespaces(ns, nullptr,
                    "libandroid.so:libnativewindow.so:liblog.so:libdl.so:libc.so:libm.so:libz.so:libsync.so:libvulkan.so");
                handle_ = linkernsbypass_namespace_dlopen(info.libName.c_str(), RTLD_NOW | RTLD_LOCAL, ns);
                if (!handle_) {
                    handle_ = linkernsbypass_namespace_dlopen(info.libPath.c_str(), RTLD_NOW | RTLD_LOCAL, ns);
                }
                if (!handle_) {
                    APEX_LOGW("linkernsbypass sphal dlopen failed: %s", dlerror());
                } else {
                    APEX_LOGI("Loaded '%s' via liblinkernsbypass sphal namespace!", info.libName.c_str());
                }
            }
        } else {
            APEX_LOGW("liblinkernsbypass: sphal namespace unavailable");
        }
    } else {
        APEX_LOGW("liblinkernsbypass init failed");
    }
#endif
    if (!handle_) {
    // 1) AdrenoTools / AOSP GraphicsEnv namespace loader: link sphal/vendor/vndk so PanVK finds libhardware.so, libsync.so, libdrm.so!
    void* dlAndroid = dlopen("libdl_android.so", RTLD_NOW | RTLD_LOCAL);
    auto findLinkerSym = [&](const char* sym) -> void* {
        void* p = dlsym(RTLD_DEFAULT, sym);
        if (!p && dlAndroid) p = dlsym(dlAndroid, sym);
        return p;
    };
    auto fnCreateNs = reinterpret_cast<CreateNsFn>(findLinkerSym("android_create_namespace"));
    auto fnGetNs    = reinterpret_cast<GetExportedNsFn>(findLinkerSym("android_get_exported_namespace"));
    auto fnLinkNs   = reinterpret_cast<LinkNsFn>(findLinkerSym("android_link_namespaces"));

    struct android_namespace_t* vendorNs = nullptr;
    struct android_namespace_t* sphalNs  = nullptr;
    struct android_namespace_t* defNs    = nullptr;
    if (fnGetNs) {
        sphalNs = fnGetNs("sphal");
        defNs   = fnGetNs("default");
        for (const char* nm : {"sphal", "vendor", "vndk", "default"}) {
            if (auto* cand = fnGetNs(nm)) { vendorNs = cand; break; }
        }
    }
    const char* kSharedLibs =
        "libhardware.so:libsync.so:libnativewindow.so:liblog.so:libdl.so:libc.so:libm.so:"
        "libz.so:libdrm.so:libion.so:libdmabufheap.so:libutils.so:libcutils.so:libbase.so:"
        "libvulkan.so:libandroid.so:libEGL.so:libGLESv2.so:libstdc++.so:libc++.so:libvndksupport.so";
    std::string search = info.dirPath + ":/vendor/lib64:/vendor/lib64/hw:/odm/lib64:/system/lib64";
    std::string lastNsErr;

    if (fnCreateNs) {
        for (uint64_t nsType : {0x3ULL /* SHARED|ISOLATED */, 0x2ULL /* SHARED */, 0x1ULL /* ISOLATED */}) {
            auto* ns = fnCreateNs("apex_custom_vk", search.c_str(), search.c_str(),
                                  nsType, "/:/system/:/vendor/:/odm/:/product/:/data/", vendorNs);
            if (!ns) continue;
            if (fnLinkNs) {
                if (sphalNs) fnLinkNs(ns, sphalNs, kSharedLibs);
                if (defNs)   fnLinkNs(ns, defNs,   kSharedLibs);
            }
            android_dlextinfo ext{};
            ext.flags = ANDROID_DLEXT_USE_NAMESPACE;
            ext.library_namespace = ns;
            handle_ = android_dlopen_ext(info.libPath.c_str(), RTLD_NOW | RTLD_LOCAL, &ext);
            if (handle_) break;
            const char* e = dlerror();
            if (e) lastNsErr = e;
            APEX_LOGW("android_dlopen_ext ns(type=%llu) failed: %s", (unsigned long long)nsType, e ? e : "?");
        }
    }
    if (!handle_ && vendorNs) {
        android_dlextinfo ext{};
        ext.flags = ANDROID_DLEXT_USE_NAMESPACE;
        ext.library_namespace = vendorNs;
        handle_ = android_dlopen_ext(info.libPath.c_str(), RTLD_NOW | RTLD_LOCAL, &ext);
        if (!handle_) { const char* e = dlerror(); if (e) lastNsErr = e; }
    }
    if (dlAndroid) dlclose(dlAndroid);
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
        status_ = dlsym(handle_, "HMI") ? "HAL-ONLY (HMI) — NEEDS LIBADRENOTOOLS" : "MISSING vkGetInstanceProcAddr";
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
