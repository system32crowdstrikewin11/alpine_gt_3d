#include "VkContext.h"
#include <sstream>
#include <vector>
#include <cstdio>
#include <cstring>

namespace apex {

static std::string escJson(const std::string& s) {
    std::string o; o.reserve(s.size() + 8);
    for (char c : s) {
        if (c == '"') o += "\\\"";
        else if (c == '\\') o += "\\\\";
        else if ((unsigned char)c >= 32) o.push_back(c);
    }
    return o;
}

template <typename Fn>
static Fn resolveInstFn(const VkContext& vk, const char* name) {
    if (vk.customGipa && vk.instance) {
        if (auto p = vk.customGipa(vk.instance, name)) return reinterpret_cast<Fn>(p);
    }
    if (vk.instance) {
        if (auto p = vkGetInstanceProcAddr(vk.instance, name)) return reinterpret_cast<Fn>(p);
    }
    return nullptr;
}

std::string VkContext::driverCapSummary() const {
    if (!physicalDevice) return "NO VULKAN DEVICE";
    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(physicalDevice, &props);
    uint32_t extCnt = 0;
    vkEnumerateDeviceExtensionProperties(physicalDevice, nullptr, &extCnt, nullptr);
    bool hasFp16 = false, hasBindless = false;
    std::vector<VkExtensionProperties> exts(extCnt);
    if (extCnt > 0) vkEnumerateDeviceExtensionProperties(physicalDevice, nullptr, &extCnt, exts.data());
    for (const auto& e : exts) {
        if (std::strcmp(e.extensionName, "VK_KHR_shader_float16_int8") == 0) hasFp16 = true;
        if (std::strcmp(e.extensionName, "VK_EXT_descriptor_indexing") == 0) hasBindless = true;
    }
    char buf[160];
    std::snprintf(buf, sizeof(buf), "VK %u.%u.%u * %u EXT * RT:%d FP16:%d BDL:%d VRS:%d",
                  VK_VERSION_MAJOR(props.apiVersion), VK_VERSION_MINOR(props.apiVersion), VK_VERSION_PATCH(props.apiVersion),
                  extCnt, rtSupported ? 1 : 0, hasFp16 ? 1 : 0, hasBindless ? 1 : 0, vrsSupported ? 1 : 0);
    return buf;
}

std::string VkContext::exportVulkanProfileJson() const {
    if (!physicalDevice) return "{}";

    auto fnProps2 = resolveInstFn<PFN_vkGetPhysicalDeviceProperties2>(*this, "vkGetPhysicalDeviceProperties2");
    if (!fnProps2) fnProps2 = resolveInstFn<PFN_vkGetPhysicalDeviceProperties2>(*this, "vkGetPhysicalDeviceProperties2KHR");
    auto fnFeats2 = resolveInstFn<PFN_vkGetPhysicalDeviceFeatures2>(*this, "vkGetPhysicalDeviceFeatures2");
    if (!fnFeats2) fnFeats2 = resolveInstFn<PFN_vkGetPhysicalDeviceFeatures2>(*this, "vkGetPhysicalDeviceFeatures2KHR");

    VkPhysicalDeviceProperties p{};
    vkGetPhysicalDeviceProperties(physicalDevice, &p);
    const uint32_t apiMaj = VK_VERSION_MAJOR(p.apiVersion);
    const uint32_t apiMin = VK_VERSION_MINOR(p.apiVersion);
    const bool has12 = (apiMaj > 1) || (apiMin >= 2);
    const bool has13 = (apiMaj > 1) || (apiMin >= 3);

    std::string drvName = p.deviceName;
    std::string drvInfo;
#ifdef VK_VERSION_1_2
    VkPhysicalDeviceDriverProperties drvP{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
    if (fnProps2 && has12) {
        VkPhysicalDeviceProperties2 p2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
        p2.pNext = &drvP;
        fnProps2(physicalDevice, &p2);
        if (drvP.driverName[0]) drvName = drvP.driverName;
        if (drvP.driverInfo[0]) drvInfo = drvP.driverInfo;
    }
#endif

    VkPhysicalDeviceFeatures f{};
#ifdef VK_VERSION_1_2
    VkPhysicalDeviceVulkan12Features f12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
#endif
#ifdef VK_VERSION_1_3
    VkPhysicalDeviceVulkan13Features f13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
#endif
    if (fnFeats2) {
        VkPhysicalDeviceFeatures2 f2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
#ifdef VK_VERSION_1_2
        if (has12) {
            f2.pNext = &f12;
#ifdef VK_VERSION_1_3
            if (has13) f12.pNext = &f13;
#endif
        }
#endif
        fnFeats2(physicalDevice, &f2);
        f = f2.features;
    } else {
        vkGetPhysicalDeviceFeatures(physicalDevice, &f);
    }

    uint32_t extCnt = 0;
    vkEnumerateDeviceExtensionProperties(physicalDevice, nullptr, &extCnt, nullptr);
    std::vector<VkExtensionProperties> exts(extCnt);
    if (extCnt > 0) vkEnumerateDeviceExtensionProperties(physicalDevice, nullptr, &extCnt, exts.data());

    uint32_t qCnt = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(physicalDevice, &qCnt, nullptr);
    std::vector<VkQueueFamilyProperties> qps(qCnt);
    if (qCnt > 0) vkGetPhysicalDeviceQueueFamilyProperties(physicalDevice, &qCnt, qps.data());

    auto bstr = [](VkBool32 v) { return v ? "true" : "false"; };
    char apiBuf[32];
    std::snprintf(apiBuf, sizeof(apiBuf), "%u.%u.%u", apiMaj, apiMin, VK_VERSION_PATCH(p.apiVersion));

    std::ostringstream ss;
    ss << "{\n"
       << "  \"$schema\": \"https://schema.khronos.org/vulkan/profiles-0.8-latest.json#\",\n"
       << "  \"apexExport\": {\n"
       << "    \"deviceName\": \"" << escJson(p.deviceName) << "\",\n"
       << "    \"apiVersion\": \"" << apiBuf << "\",\n"
       << "    \"vendorID\": " << p.vendorID << ",\n"
       << "    \"deviceID\": " << p.deviceID << ",\n"
       << "    \"driverVersionRaw\": " << p.driverVersion << ",\n"
       << "    \"customDriverActive\": " << (customDriverActive ? "true" : "false") << ",\n"
       << "    \"activeDriverStatus\": \"" << escJson(customDriverStatus) << "\"\n"
       << "  },\n"
       << "  \"capabilities\": {\n"
       << "    \"device\": {\n"
       << "      \"features\": {\n"
       << "        \"VkPhysicalDeviceFeatures\": {\n"
       << "          \"samplerAnisotropy\": " << bstr(f.samplerAnisotropy) << ",\n"
       << "          \"textureCompressionASTC_LDR\": " << bstr(f.textureCompressionASTC_LDR) << ",\n"
       << "          \"textureCompressionETC2\": " << bstr(f.textureCompressionETC2) << ",\n"
       << "          \"textureCompressionBC\": " << bstr(f.textureCompressionBC) << ",\n"
       << "          \"multiDrawIndirect\": " << bstr(f.multiDrawIndirect) << ",\n"
       << "          \"shaderInt16\": " << bstr(f.shaderInt16) << ",\n"
       << "          \"shaderImageGatherExtended\": " << bstr(f.shaderImageGatherExtended) << ",\n"
       << "          \"fragmentStoresAndAtomics\": " << bstr(f.fragmentStoresAndAtomics) << "\n"
       << "        }";
#ifdef VK_VERSION_1_2
    if (fnFeats2 && has12) {
        ss << ",\n        \"VkPhysicalDeviceVulkan12Features\": {\n"
           << "          \"shaderFloat16\": " << bstr(f12.shaderFloat16) << ",\n"
           << "          \"descriptorIndexing\": " << bstr(f12.descriptorIndexing) << ",\n"
           << "          \"runtimeDescriptorArray\": " << bstr(f12.runtimeDescriptorArray) << ",\n"
           << "          \"descriptorBindingPartiallyBound\": " << bstr(f12.descriptorBindingPartiallyBound) << ",\n"
           << "          \"bufferDeviceAddress\": " << bstr(f12.bufferDeviceAddress) << ",\n"
           << "          \"timelineSemaphore\": " << bstr(f12.timelineSemaphore) << ",\n"
           << "          \"scalarBlockLayout\": " << bstr(f12.scalarBlockLayout) << "\n"
           << "        }";
    }
#endif
#ifdef VK_VERSION_1_3
    if (fnFeats2 && has13) {
        ss << ",\n        \"VkPhysicalDeviceVulkan13Features\": {\n"
           << "          \"dynamicRendering\": " << bstr(f13.dynamicRendering) << ",\n"
           << "          \"synchronization2\": " << bstr(f13.synchronization2) << ",\n"
           << "          \"textureCompressionASTC_HDR\": " << bstr(f13.textureCompressionASTC_HDR) << ",\n"
           << "          \"maintenance4\": " << bstr(f13.maintenance4) << "\n"
           << "        }";
    }
#endif
    ss << ",\n        \"engineRuntimeFlags\": {\n"
       << "          \"rayQueryReady\": " << (rtSupported ? "true" : "false") << ",\n"
       << "          \"vrsReady\": " << (vrsSupported ? "true" : "false") << ",\n"
       << "          \"vrsAttachmentReady\": " << (vrsAttachmentSupported ? "true" : "false") << ",\n"
       << "          \"displayTimingReady\": " << (displayTimingSupported ? "true" : "false") << "\n"
       << "        }\n"
       << "      },\n"
       << "      \"properties\": {\n"
       << "        \"driverName\": \"" << escJson(drvName) << "\",\n"
       << "        \"driverInfo\": \"" << escJson(drvInfo) << "\",\n"
       << "        \"limits\": {\n"
       << "          \"maxPushConstantsSize\": " << p.limits.maxPushConstantsSize << ",\n"
       << "          \"maxDescriptorSetSampledImages\": " << p.limits.maxDescriptorSetSampledImages << ",\n"
       << "          \"maxSamplerAnisotropy\": " << p.limits.maxSamplerAnisotropy << ",\n"
       << "          \"maxComputeWorkGroupInvocations\": " << p.limits.maxComputeWorkGroupInvocations << ",\n"
       << "          \"maxImageDimension2D\": " << p.limits.maxImageDimension2D << "\n"
       << "        }\n"
       << "      },\n"
       << "      \"queueFamiliesProperties\": [\n";
    for (size_t i = 0; i < qps.size(); ++i) {
        ss << "        { \"queueFlags\": " << qps[i].queueFlags << ", \"queueCount\": " << qps[i].queueCount << " }"
           << (i + 1 < qps.size() ? ",\n" : "\n");
    }
    ss << "      ],\n"
       << "      \"extensions\": {\n";
    for (size_t i = 0; i < exts.size(); ++i) {
        ss << "        \"" << escJson(exts[i].extensionName) << "\": " << exts[i].specVersion
           << (i + 1 < exts.size() ? ",\n" : "\n");
    }
    ss << "      }\n    }\n  }\n}\n";
    return ss.str();
}

} // namespace apex
