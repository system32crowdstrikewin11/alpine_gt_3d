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
    VkPhysicalDeviceProperties2 p2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
#ifdef VK_VERSION_1_2
    VkPhysicalDeviceDriverProperties drvP{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
    if (VK_VERSION_MINOR(apiVersionUsed) >= 2 || VK_VERSION_MAJOR(apiVersionUsed) > 1) p2.pNext = &drvP;
#endif
    vkGetPhysicalDeviceProperties2(physicalDevice, &p2);
    const auto& p = p2.properties;

    VkPhysicalDeviceFeatures2 f2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
#ifdef VK_VERSION_1_2
    VkPhysicalDeviceVulkan12Features f12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    if (VK_VERSION_MINOR(p.apiVersion) >= 2) f2.pNext = &f12;
#endif
#ifdef VK_VERSION_1_3
    VkPhysicalDeviceVulkan13Features f13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    if (VK_VERSION_MINOR(p.apiVersion) >= 3) {
        f12.pNext = &f13;
    }
#endif
    vkGetPhysicalDeviceFeatures2(physicalDevice, &f2);
    const auto& f = f2.features;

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
    std::snprintf(apiBuf, sizeof(apiBuf), "%u.%u.%u",
                  VK_VERSION_MAJOR(p.apiVersion), VK_VERSION_MINOR(p.apiVersion), VK_VERSION_PATCH(p.apiVersion));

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
    if (VK_VERSION_MINOR(p.apiVersion) >= 2) {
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
    if (VK_VERSION_MINOR(p.apiVersion) >= 3) {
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
       << "        \"driverName\": \""
#ifdef VK_VERSION_1_2
       << escJson(drvP.driverName)
#else
       << escJson(p.deviceName)
#endif
       << "\",\n"
       << "        \"driverInfo\": \""
#ifdef VK_VERSION_1_2
       << escJson(drvP.driverInfo)
#endif
       << "\",\n"
       << "        \"limits\": {\n"
       << "          \"maxPushConstantsSize\": " << p.limits.maxPushConstantsSize << ",\n"
       << "          \"maxDescriptorSetSampledImages\": " << p.limits.maxDescriptorSetSampledImages << ",\n"
       << "          \"maxSamplerAnisotropy\": " << p.limits.maxSamplerAnisotropy << ",\n"
       << "          \"maxComputeWorkGroupInvocations\": " << p.limits.maxComputeWorkGroupInvocations << ",\n"
       << "          \"maxImageDimension2D\": " << p.limits.maxImageDimension2D << "\n"
       << "        }\n"
       << "      },\n"
       << "      \"extensions\": {\n";
    for (size_t i = 0; i < exts.size(); ++i) {
        ss << "        \"" << escJson(exts[i].extensionName) << "\": " << exts[i].specVersion
           << (i + 1 < exts.size() ? ",\n" : "\n");
    }
    ss << "      }\n    }\n  }\n}\n";
    return ss.str();
}

} // namespace apex
