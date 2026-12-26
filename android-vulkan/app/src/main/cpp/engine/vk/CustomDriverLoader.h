#pragma once
#include "../platform/Platform.h"
#include <vulkan/vulkan.h>
#include <string>
#include <vector>

namespace apex {

struct CustomDriverInfo {
    std::string id;          // sanitized folder name
    std::string name;        // display name from meta.json or filename
    std::string author;      // optional author from meta.json
    std::string version;     // optional driverVersion
    std::string libName;     // e.g. vulkan.freedreno.so / vulkan.panfrost.so / vulkan.radeon.so
    std::string libPath;     // full extracted path to .so
    std::string dirPath;     // directory holding .so & companion libs
    int minApi = 26;
};

// Universal GPU-agnostic AdrenoTools-compatible custom Vulkan driver loader.
// Accepts ANY driver.zip (Turnip, PanVK-Kbase, Xclipse RADV, PowerVR, custom Mesa ICDs)
// with zero GPU vendor gatekeeping, plus crash-safe boot rollback to System Vulkan.
class CustomDriverLoader {
public:
    static std::string driversRootDir(const std::string& filesDir);
    static std::vector<CustomDriverInfo> listInstalled(const std::string& filesDir);
    static bool getActive(const std::string& filesDir, CustomDriverInfo& out);
    static bool setActive(const std::string& filesDir, const std::string& driverId); // "" = System Vulkan
    static bool removeDriver(const std::string& filesDir, const std::string& driverId);

    // Crash-safe rollback sentinel: armed before dlopen/vkCreateInstance, cleared after first presented frame.
    static bool consumeBootCrashSentinel(const std::string& filesDir);
    static void armBootSentinel(const std::string& filesDir);
    static void clearBootSentinel(const std::string& filesDir);

    // Loads active custom ICD .so (if selected & valid) using android_dlopen_ext / isolated namespace
    // fallback or standard dlopen(). Works across Snapdragon/Turnip, Mali/PanVK-Kbase, Exynos/Xclipse RADV.
    bool tryOpenActive(const std::string& filesDir);
    void close();

    bool active() const { return active_; }
    const CustomDriverInfo& info() const { return activeInfo_; }
    PFN_vkGetInstanceProcAddr gipa() const { return customGipa_; }
    const std::string& status() const { return status_; }

private:
    void* handle_ = nullptr;
    PFN_vkGetInstanceProcAddr customGipa_ = nullptr;
    bool active_ = false;
    CustomDriverInfo activeInfo_;
    std::string status_ = "SYSTEM VULKAN";
};

} // namespace apex
