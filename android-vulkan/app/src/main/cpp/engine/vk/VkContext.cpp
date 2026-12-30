#include "VkContext.h"
#include "../assets/AstcEncoder.h"
#include "../assets/BcnEncoder.h"
#include "../assets/Etc2Encoder.h"
#if defined(__ANDROID__)
#include <vulkan/vulkan_android.h>
#include <android/native_window.h>
#endif
#include <cstring>
#include <fstream>
#include <algorithm>
#include <array>

namespace apex {

static VKAPI_ATTR VkBool32 VKAPI_CALL vkDebugCallback(
    VkDebugUtilsMessageSeverityFlagBitsEXT severity,
    VkDebugUtilsMessageTypeFlagsEXT /*type*/,
    const VkDebugUtilsMessengerCallbackDataEXT* data,
    void* userData) {
    auto* ctx = static_cast<VkContext*>(userData);
    if (severity >= VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) {
        if (ctx) ctx->validationErrors++;
        APEX_LOGE("[VK VALIDATION] %s", data->pMessage);
    } else if (severity >= VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT) {
        APEX_LOGW("[VK WARN] %s", data->pMessage);
    }
    return VK_FALSE;
}

bool VkContext::createInstanceCommon(const std::vector<const char*>& baseExts, bool enableValidation) {
    std::vector<const char*> exts = baseExts;
    std::vector<const char*> layers;

    if (customGipa) {
        volkInitializeCustom(customGipa);
    } else if (volkInitialize() != VK_SUCCESS) {
        APEX_LOGE("No system Vulkan loader");
        return false;
    }

    if (enableValidation) {
        uint32_t lc = 0;
        vkEnumerateInstanceLayerProperties(&lc, nullptr);
        std::vector<VkLayerProperties> avail(lc);
        vkEnumerateInstanceLayerProperties(&lc, avail.data());
        for (const auto& lp : avail) {
            if (std::strcmp(lp.layerName, "VK_LAYER_KHRONOS_validation") == 0) {
                layers.push_back("VK_LAYER_KHRONOS_validation");
                hasValidation = true;
                break;
            }
        }
        if (hasValidation) {
            exts.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
        }
    }

    uint32_t instVer = VK_API_VERSION_1_1;
    auto fnEnumVer = reinterpret_cast<PFN_vkEnumerateInstanceVersion>(
        vkGetInstanceProcAddr(nullptr, "vkEnumerateInstanceVersion"));
    if (fnEnumVer) fnEnumVer(&instVer);
    apiVersionUsed = (instVer >= VK_API_VERSION_1_2) ? VK_API_VERSION_1_2 : VK_API_VERSION_1_1;

    VkApplicationInfo appInfo{};
    appInfo.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    appInfo.pApplicationName = "APEX PASS";
    appInfo.applicationVersion = VK_MAKE_VERSION(1, 9, 1);
    appInfo.pEngineName = "ApexEngine";
    appInfo.engineVersion = VK_MAKE_VERSION(1, 9, 1);
    appInfo.apiVersion = apiVersionUsed;

    VkInstanceCreateInfo ci{};
    ci.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    ci.pApplicationInfo = &appInfo;
    ci.enabledExtensionCount = static_cast<uint32_t>(exts.size());
    ci.ppEnabledExtensionNames = exts.data();
    ci.enabledLayerCount = static_cast<uint32_t>(layers.size());
    ci.ppEnabledLayerNames = layers.data();

    VkResult r = vkCreateInstance(&ci, nullptr, &instance);
    if (r != VK_SUCCESS && customGipa) {
        APEX_LOGW("Custom driver vkCreateInstance failed (%d); using SYSTEM VULKAN.", (int)r);
        customGipa = nullptr;
        customDriverActive = false;
        customDriverStatus = "FALLBACK (INSTANCE ERR " + std::to_string((int)r) + ")";
        if (volkInitialize() != VK_SUCCESS) return false;
        r = vkCreateInstance(&ci, nullptr, &instance);
    }
    if (r != VK_SUCCESS) {
        APEX_LOGE("vkCreateInstance failed: %d", (int)r);
        return false;
    }

    volkLoadInstance(instance);

    if (hasValidation) {
        auto fn = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(
            vkGetInstanceProcAddr(instance, "vkCreateDebugUtilsMessengerEXT"));
        if (fn) {
            VkDebugUtilsMessengerCreateInfoEXT dci{};
            dci.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
            dci.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT |
                                  VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT;
            dci.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
                              VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                              VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
            dci.pfnUserCallback = vkDebugCallback;
            dci.pUserData = this;
            fn(instance, &dci, nullptr, &debugMessenger);
        }
    }
    return true;
}

VkFormat VkContext::pickDepthFormat() const {
    const VkFormat cands[] = {
        VK_FORMAT_D32_SFLOAT,
        VK_FORMAT_D24_UNORM_S8_UINT,
        VK_FORMAT_D32_SFLOAT_S8_UINT,
        VK_FORMAT_D16_UNORM
    };
    const VkFormatFeatureFlags wanted = VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
    for (VkFormat f : cands) {
        VkFormatProperties props{};
        vkGetPhysicalDeviceFormatProperties(physicalDevice, f, &props);
        if ((props.optimalTilingFeatures & wanted) == wanted) {
            return f;
        }
    }
    for (VkFormat f : cands) {
        VkFormatProperties props{};
        vkGetPhysicalDeviceFormatProperties(physicalDevice, f, &props);
        if (props.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) {
            APEX_LOGW("Depth format %d lacks SAMPLED_IMAGE_BIT; fallback selected", (int)f);
            return f;
        }
    }
    return VK_FORMAT_D16_UNORM;
}

bool VkContext::pickDeviceAndCreate(bool needSurface) {
    uint32_t dc = 0;
    vkEnumeratePhysicalDevices(instance, &dc, nullptr);
    if (dc == 0) {
        APEX_LOGE("No Vulkan physical devices found.");
        return false;
    }
    std::vector<VkPhysicalDevice> devs(dc);
    vkEnumeratePhysicalDevices(instance, &dc, devs.data());

    int bestScore = -1;
    for (auto d : devs) {
        VkPhysicalDeviceProperties props{};
        vkGetPhysicalDeviceProperties(d, &props);
        uint32_t qfc = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(d, &qfc, nullptr);
        std::vector<VkQueueFamilyProperties> qfs(qfc);
        vkGetPhysicalDeviceQueueFamilyProperties(d, &qfc, qfs.data());
        int chosenQ = -1;
        for (uint32_t i = 0; i < qfc; ++i) {
            if (!(qfs[i].queueFlags & VK_QUEUE_GRAPHICS_BIT)) continue;
            if (needSurface) {
                VkBool32 sup = VK_FALSE;
                vkGetPhysicalDeviceSurfaceSupportKHR(d, i, surface, &sup);
                if (!sup) continue;
            }
            chosenQ = (int)i;
            break;
        }
        if (chosenQ < 0) continue;
        int score = 10;
        if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) score = 100;
        else if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU) score = 80;
        else if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU) score = 40;
        if (score > bestScore) {
            bestScore = score;
            physicalDevice = d;
            queueFamily = (uint32_t)chosenQ;
            gpuName = props.deviceName;
        }
    }
    if (physicalDevice == VK_NULL_HANDLE) {
        APEX_LOGE("No suitable Vulkan device with graphics/present queue found.");
        return false;
    }
    APEX_LOGI("Using Vulkan GPU: %s (queue family %u)", gpuName.c_str(), queueFamily);

    depthFormat = pickDepthFormat();
    VkFormatProperties hdrProps{};
    vkGetPhysicalDeviceFormatProperties(physicalDevice, VK_FORMAT_R16G16B16A16_SFLOAT, &hdrProps);
    const VkFormatFeatureFlags hdrReq = VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
    hdrSupported = (hdrProps.optimalTilingFeatures & hdrReq) == hdrReq;
    if (hdrSupported) {
        VkImageFormatProperties ifp{};
        VkResult hr = vkGetPhysicalDeviceImageFormatProperties(
            physicalDevice, VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL,
            VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
            VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT, &ifp);
        if (hr != VK_SUCCESS) {
            APEX_LOGW("RGBA16F cube render target unsupported (%d); falling back to RGBA8_UNORM", (int)hr);
            hdrSupported = false;
        }
    }
    const VkFormat cubeFmtCheck = hdrSupported ? VK_FORMAT_R16G16B16A16_SFLOAT : VK_FORMAT_R8G8B8A8_UNORM;
    VkFormatProperties cmProps{};
    vkGetPhysicalDeviceFormatProperties(physicalDevice, cubeFmtCheck, &cmProps);
    const VkFormatFeatureFlags blitReq = VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
    hdrMipSupported = (cmProps.optimalTilingFeatures & blitReq) == blitReq;

    VkFormatProperties stHdrProps{};
    vkGetPhysicalDeviceFormatProperties(physicalDevice, VK_FORMAT_R16G16B16A16_SFLOAT, &stHdrProps);
    const VkFormatFeatureFlags stReq = VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
    storageHdrSupported = (stHdrProps.optimalTilingFeatures & stReq) == stReq;

    VkFormatProperties stRgProps{};
    vkGetPhysicalDeviceFormatProperties(physicalDevice, VK_FORMAT_R16G16_SFLOAT, &stRgProps);
    storageRg16fSupported = (stRgProps.optimalTilingFeatures & stReq) == stReq;

    VkFormatProperties stR32uiProps{};
    vkGetPhysicalDeviceFormatProperties(physicalDevice, VK_FORMAT_R32_UINT, &stR32uiProps);
    const VkFormatFeatureFlags stIntReq = VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
    storageR32uiSupported = (stR32uiProps.optimalTilingFeatures & stIntReq) == stIntReq;

    VkPhysicalDeviceProperties devProps{};
    vkGetPhysicalDeviceProperties(physicalDevice, &devProps);
    vendorID = devProps.vendorID;
    isMali = (vendorID == 0x13B5u);
    isAdreno = (vendorID == 0x5143u);
    VkPhysicalDeviceFeatures availFeats{};
    vkGetPhysicalDeviceFeatures(physicalDevice, &availFeats);
    VkPhysicalDeviceFeatures feats{};
    if (availFeats.samplerAnisotropy) {
        feats.samplerAnisotropy = VK_TRUE;
        maxAnisotropy = std::min(16.0f, devProps.limits.maxSamplerAnisotropy);
    }
    if (availFeats.shaderImageGatherExtended) {
        feats.shaderImageGatherExtended = VK_TRUE;
        imageGatherExtended = true;
    }
    if (availFeats.shaderStorageImageReadWithoutFormat) {
        feats.shaderStorageImageReadWithoutFormat = VK_TRUE;
        storageReadNoFmt = true;
    }
    if (availFeats.shaderStorageImageWriteWithoutFormat) {
        feats.shaderStorageImageWriteWithoutFormat = VK_TRUE;
        storageWriteNoFmt = true;
    }
    if (availFeats.shaderStorageImageExtendedFormats) {
        feats.shaderStorageImageExtendedFormats = VK_TRUE;
    }
    if (availFeats.shaderInt16) {
        feats.shaderInt16 = VK_TRUE;
    }
    if (availFeats.textureCompressionETC2) {
        VkFormatProperties eRgb{}, eSrgb{}, eRg{};
        vkGetPhysicalDeviceFormatProperties(physicalDevice, VK_FORMAT_ETC2_R8G8B8_UNORM_BLOCK, &eRgb);
        vkGetPhysicalDeviceFormatProperties(physicalDevice, VK_FORMAT_ETC2_R8G8B8_SRGB_BLOCK, &eSrgb);
        vkGetPhysicalDeviceFormatProperties(physicalDevice, VK_FORMAT_EAC_R11G11_UNORM_BLOCK, &eRg);
        const VkFormatFeatureFlags eReq = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
        if ((eRgb.optimalTilingFeatures & eReq) == eReq &&
            (eSrgb.optimalTilingFeatures & eReq) == eReq &&
            (eRg.optimalTilingFeatures & eReq) == eReq) {
            feats.textureCompressionETC2 = VK_TRUE;
            etc2Supported = true;
        }
    }
    {
        VkPhysicalDeviceMemoryProperties mp{};
        vkGetPhysicalDeviceMemoryProperties(physicalDevice, &mp);
        for (uint32_t i = 0; i < mp.memoryTypeCount; ++i) {
            VkMemoryPropertyFlags pf = mp.memoryTypes[i].propertyFlags;
            if ((pf & (VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT | VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) ==
                (VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT | VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) {
                umaZeroCopy = true;
            }
            if ((pf & VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT) != 0) {
                lazyTransientSupported = true;
            }
        }
    }
    if (availFeats.textureCompressionASTC_LDR) {
        const VkFormatFeatureFlags aReq = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
        auto chkPair = [&](VkFormat u, VkFormat s) {
            VkFormatProperties pu{}, ps{};
            vkGetPhysicalDeviceFormatProperties(physicalDevice, u, &pu);
            vkGetPhysicalDeviceFormatProperties(physicalDevice, s, &ps);
            return (pu.optimalTilingFeatures & aReq) == aReq && (ps.optimalTilingFeatures & aReq) == aReq;
        };
        if (chkPair(VK_FORMAT_ASTC_4x4_UNORM_BLOCK, VK_FORMAT_ASTC_4x4_SRGB_BLOCK)) {
            feats.textureCompressionASTC_LDR = VK_TRUE;
            astcLdrSupported = true;
            astc6x6Supported = chkPair(VK_FORMAT_ASTC_6x6_UNORM_BLOCK, VK_FORMAT_ASTC_6x6_SRGB_BLOCK);
            astc8x8Supported = chkPair(VK_FORMAT_ASTC_8x8_UNORM_BLOCK, VK_FORMAT_ASTC_8x8_SRGB_BLOCK);
        }
    }
    if (availFeats.textureCompressionBC) {
        VkFormatProperties b1{}, b5{};
        vkGetPhysicalDeviceFormatProperties(physicalDevice, VK_FORMAT_BC1_RGB_UNORM_BLOCK, &b1);
        vkGetPhysicalDeviceFormatProperties(physicalDevice, VK_FORMAT_BC5_UNORM_BLOCK, &b5);
        const VkFormatFeatureFlags bReq = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
        if ((b1.optimalTilingFeatures & bReq) == bReq && (b5.optimalTilingFeatures & bReq) == bReq) {
            feats.textureCompressionBC = VK_TRUE;
            bcSupported = true;
        }
    }
    {
        VkFormatProperties pf{};
        vkGetPhysicalDeviceFormatProperties(physicalDevice, VK_FORMAT_B10G11R11_UFLOAT_PACK32, &pf);
        const VkFormatFeatureFlags r11Req = VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT |
                                            VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT |
                                            VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT;
        b10g11r11Supported = (pf.optimalTilingFeatures & r11Req) == r11Req;
    }

    // Runtime probe for hardware Ray Query RT, VRS, ASTC decode mode, Display Timing & Vulkan 1.1+ subgroups
    auto fnGetFeats2 = reinterpret_cast<PFN_vkGetPhysicalDeviceFeatures2>(
        vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceFeatures2"));
    if (!fnGetFeats2) {
        fnGetFeats2 = reinterpret_cast<PFN_vkGetPhysicalDeviceFeatures2>(
            vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceFeatures2KHR"));
    }
    auto fnGetProps2 = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties2>(
        vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceProperties2"));
    if (!fnGetProps2) {
        fnGetProps2 = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties2>(
            vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceProperties2KHR"));
    }
    if (fnGetProps2) {
        VkPhysicalDeviceDriverProperties drv{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
        VkPhysicalDeviceProperties2 p2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
        p2.pNext = &drv;
        fnGetProps2(physicalDevice, &p2);
        APEX_LOGI("Vulkan driver: %s | %s (id %d)", drv.driverName, drv.driverInfo, (int)drv.driverID);
        // adrenotools silently loads the stock driver if the custom .so fails to load
        if (customDriverActive && drv.driverID == VK_DRIVER_ID_ARM_PROPRIETARY) {
            customDriverActive = false;
            customDriverStatus = "FALLBACK (STOCK MALI LOADED, SEE logcat hook_impl)";
        }
    }
    if (apiVersionUsed >= VK_API_VERSION_1_1 && fnGetProps2) {
        VkPhysicalDeviceSubgroupProperties sgProps{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES};
        VkPhysicalDeviceProperties2 qSg{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
        qSg.pNext = &sgProps;
        fnGetProps2(physicalDevice, &qSg);
        const VkSubgroupFeatureFlags needSg = VK_SUBGROUP_FEATURE_BASIC_BIT | VK_SUBGROUP_FEATURE_BALLOT_BIT |
                                              VK_SUBGROUP_FEATURE_ARITHMETIC_BIT | VK_SUBGROUP_FEATURE_SHUFFLE_BIT;
        subgroupComputeOk = (sgProps.supportedStages & VK_SHADER_STAGE_COMPUTE_BIT) &&
                            ((sgProps.supportedOperations & needSg) == needSg);
    }

    uint32_t extCount = 0;
    vkEnumerateDeviceExtensionProperties(physicalDevice, nullptr, &extCount, nullptr);
    std::vector<VkExtensionProperties> availExts(extCount);
    vkEnumerateDeviceExtensionProperties(physicalDevice, nullptr, &extCount, availExts.data());
    auto hasExt = [&](const char* name) {
        for (const auto& e : availExts) if (std::strcmp(e.extensionName, name) == 0) return true;
        return false;
    };
    const bool hasRtExts = hasExt(VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME) &&
                           hasExt(VK_KHR_RAY_QUERY_EXTENSION_NAME) &&
                           hasExt(VK_KHR_BUFFER_DEVICE_ADDRESS_EXTENSION_NAME) &&
                           hasExt(VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME) &&
                           (apiVersionUsed >= VK_API_VERSION_1_2 || hasExt(VK_KHR_SPIRV_1_4_EXTENSION_NAME));

    VkPhysicalDeviceBufferDeviceAddressFeatures availBda{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES};
    VkPhysicalDeviceAccelerationStructureFeaturesKHR availAs{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR};
    VkPhysicalDeviceRayQueryFeaturesKHR availRq{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR};
    VkPhysicalDeviceFeatures2 qFeats2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
    if (hasRtExts && fnGetFeats2 && fnGetProps2) {
        qFeats2.pNext = &availBda;
        availBda.pNext = &availAs;
        availAs.pNext = &availRq;
        fnGetFeats2(physicalDevice, &qFeats2);
        if (availBda.bufferDeviceAddress && availAs.accelerationStructure && availRq.rayQuery) {
            rtSupported = true;
            VkPhysicalDeviceAccelerationStructurePropertiesKHR asProps{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR};
            VkPhysicalDeviceProperties2 qProps2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
            qProps2.pNext = &asProps;
            fnGetProps2(physicalDevice, &qProps2);
            asScratchAlign = std::max(16u, asProps.minAccelerationStructureScratchOffsetAlignment);
        }
    }

    // Probe ASTC decode mode (faster UNORM8 decode on Mali & Snapdragon!) & ASTC HDR extension
    astcDecodeModeExt = astcLdrSupported && hasExt(VK_EXT_ASTC_DECODE_MODE_EXTENSION_NAME);
    astcHdrExt = astcLdrSupported && hasExt(VK_EXT_TEXTURE_COMPRESSION_ASTC_HDR_EXTENSION_NAME);

    // Probe VRS (VK_KHR_fragment_shading_rate — works on both ARM Mali-G615+ and Snapdragon Adreno 7xx/8xx!)
    const bool hasRp2 = (apiVersionUsed >= VK_API_VERSION_1_2) ||
                        (hasExt(VK_KHR_CREATE_RENDERPASS_2_EXTENSION_NAME) && hasExt(VK_KHR_MULTIVIEW_EXTENSION_NAME) && hasExt(VK_KHR_MAINTENANCE2_EXTENSION_NAME));
    VkPhysicalDeviceFragmentShadingRateFeaturesKHR availVrs{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADING_RATE_FEATURES_KHR};
    if (hasExt(VK_KHR_FRAGMENT_SHADING_RATE_EXTENSION_NAME) && hasRp2 && fnGetFeats2 && fnGetProps2) {
        VkPhysicalDeviceFeatures2 qVrs{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
        qVrs.pNext = &availVrs;
        fnGetFeats2(physicalDevice, &qVrs);
        if (availVrs.pipelineFragmentShadingRate || availVrs.attachmentFragmentShadingRate) {
            vrsSupported = (availVrs.pipelineFragmentShadingRate == VK_TRUE);
            vrsAttachmentSupported = (availVrs.attachmentFragmentShadingRate == VK_TRUE);
            VkPhysicalDeviceFragmentShadingRatePropertiesKHR vrsProps{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADING_RATE_PROPERTIES_KHR};
            VkPhysicalDeviceProperties2 qVp{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
            qVp.pNext = &vrsProps;
            fnGetProps2(physicalDevice, &qVp);
            vrsNonTrivialOps = (vrsProps.fragmentShadingRateNonTrivialCombinerOps == VK_TRUE);
            uint32_t txW = std::clamp(16u, std::max(1u, vrsProps.minFragmentShadingRateAttachmentTexelSize.width),
                                           std::max(1u, vrsProps.maxFragmentShadingRateAttachmentTexelSize.width));
            uint32_t txH = std::clamp(16u, std::max(1u, vrsProps.minFragmentShadingRateAttachmentTexelSize.height),
                                           std::max(1u, vrsProps.maxFragmentShadingRateAttachmentTexelSize.height));
            vrsTexelSize = {txW, txH};
        }
    }

    // Probe Android Display Timing (VK_GOOGLE_display_timing — tear-free VRR & even FG half-frame spacing!)
    displayTimingSupported = needSurface && hasExt(VK_GOOGLE_DISPLAY_TIMING_EXTENSION_NAME);

    APEX_LOGI("GPU vendor=0x%04x (%s) depthFmt=%d hdr=%d r11=%d mip=%d r32ui=%d gather=%d noFmtRW=%d/%d sg=%d aniso=%.1f rt=%d align=%u astc=%d(6=%d,8=%d,hdr=%d,dec=%d) bc=%d etc2=%d uma=%d lazy=%d vrs=%d(att=%d,%ux%u) dt=%d",
              vendorID, isMali ? "Mali" : (isAdreno ? "Adreno" : "Other"),
              (int)depthFormat, hdrSupported ? 1 : 0, b10g11r11Supported ? 1 : 0, hdrMipSupported ? 1 : 0,
              storageR32uiSupported ? 1 : 0, imageGatherExtended ? 1 : 0,
              storageReadNoFmt ? 1 : 0, storageWriteNoFmt ? 1 : 0, subgroupComputeOk ? 1 : 0,
              maxAnisotropy, rtSupported ? 1 : 0, asScratchAlign,
              astcLdrSupported ? 1 : 0, astc6x6Supported ? 1 : 0, astc8x8Supported ? 1 : 0, astcHdrExt ? 1 : 0, astcDecodeModeExt ? 1 : 0,
              bcSupported ? 1 : 0, etc2Supported ? 1 : 0,
              umaZeroCopy ? 1 : 0, lazyTransientSupported ? 1 : 0,
              vrsSupported ? 1 : 0, vrsAttachmentSupported ? 1 : 0, vrsTexelSize.width, vrsTexelSize.height,
              displayTimingSupported ? 1 : 0);

    float qPrio = 1.0f;
    VkDeviceQueueCreateInfo qci{};
    qci.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    qci.queueFamilyIndex = queueFamily;
    qci.queueCount = 1;
    qci.pQueuePriorities = &qPrio;

    std::vector<const char*> devExts;
    if (needSurface) devExts.push_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
    if (astcDecodeModeExt) devExts.push_back(VK_EXT_ASTC_DECODE_MODE_EXTENSION_NAME);
    if (displayTimingSupported) devExts.push_back(VK_GOOGLE_DISPLAY_TIMING_EXTENSION_NAME);

    VkPhysicalDeviceBufferDeviceAddressFeatures enBda{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES};
    VkPhysicalDeviceAccelerationStructureFeaturesKHR enAs{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR};
    VkPhysicalDeviceRayQueryFeaturesKHR enRq{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR};
    VkPhysicalDeviceFragmentShadingRateFeaturesKHR enVrs{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADING_RATE_FEATURES_KHR};
    VkPhysicalDeviceFeatures2 enFeats2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
    void** pNextTail = &enFeats2.pNext;
    bool useFeats2 = false;

    VkDeviceCreateInfo dci{};
    dci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    dci.queueCreateInfoCount = 1;
    dci.pQueueCreateInfos = &qci;

    if (rtSupported) {
        devExts.push_back(VK_KHR_BUFFER_DEVICE_ADDRESS_EXTENSION_NAME);
        devExts.push_back(VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME);
        devExts.push_back(VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME);
        devExts.push_back(VK_KHR_RAY_QUERY_EXTENSION_NAME);
        if (hasExt(VK_KHR_SPIRV_1_4_EXTENSION_NAME)) devExts.push_back(VK_KHR_SPIRV_1_4_EXTENSION_NAME);
        if (hasExt(VK_KHR_SHADER_FLOAT_CONTROLS_EXTENSION_NAME)) devExts.push_back(VK_KHR_SHADER_FLOAT_CONTROLS_EXTENSION_NAME);
        enBda.bufferDeviceAddress = VK_TRUE;
        enAs.accelerationStructure = VK_TRUE;
        enRq.rayQuery = VK_TRUE;
        *pNextTail = &enBda; pNextTail = &enBda.pNext;
        *pNextTail = &enAs;  pNextTail = &enAs.pNext;
        *pNextTail = &enRq;  pNextTail = &enRq.pNext;
        useFeats2 = true;
    }
    if (vrsSupported || vrsAttachmentSupported) {
        devExts.push_back(VK_KHR_FRAGMENT_SHADING_RATE_EXTENSION_NAME);
        if (apiVersionUsed < VK_API_VERSION_1_2) {
            devExts.push_back(VK_KHR_MAINTENANCE2_EXTENSION_NAME);
            devExts.push_back(VK_KHR_MULTIVIEW_EXTENSION_NAME);
            devExts.push_back(VK_KHR_CREATE_RENDERPASS_2_EXTENSION_NAME);
        }
        enVrs.pipelineFragmentShadingRate = vrsSupported ? VK_TRUE : VK_FALSE;
        enVrs.attachmentFragmentShadingRate = vrsAttachmentSupported ? VK_TRUE : VK_FALSE;
        *pNextTail = &enVrs; pNextTail = &enVrs.pNext;
        useFeats2 = true;
    }
    if (useFeats2) {
        enFeats2.features = feats;
        dci.pNext = &enFeats2;
        dci.pEnabledFeatures = nullptr;
    } else {
        dci.pEnabledFeatures = &feats;
    }
    dci.enabledExtensionCount = (uint32_t)devExts.size();
    dci.ppEnabledExtensionNames = devExts.data();

    VkResult r = vkCreateDevice(physicalDevice, &dci, nullptr, &device);
    if (r != VK_SUCCESS) {
        APEX_LOGE("vkCreateDevice failed: %d", (int)r);
        return false;
    }
    if (rtSupported) {
        fnGetBufDevAddr = reinterpret_cast<PFN_vkGetBufferDeviceAddressKHR>(
            vkGetDeviceProcAddr(device, "vkGetBufferDeviceAddressKHR"));
        if (!fnGetBufDevAddr) {
            fnGetBufDevAddr = reinterpret_cast<PFN_vkGetBufferDeviceAddressKHR>(
                vkGetDeviceProcAddr(device, "vkGetBufferDeviceAddress"));
        }
        if (!fnGetBufDevAddr) {
            APEX_LOGW("vkGetBufferDeviceAddress missing; disabling RT");
            rtSupported = false;
        }
    }
    if (vrsSupported || vrsAttachmentSupported) {
        fnCmdSetVrs = reinterpret_cast<PFN_vkCmdSetFragmentShadingRateKHR>(
            vkGetDeviceProcAddr(device, "vkCmdSetFragmentShadingRateKHR"));
        fnCreateRenderPass2 = reinterpret_cast<PFN_vkCreateRenderPass2>(
            vkGetDeviceProcAddr(device, "vkCreateRenderPass2"));
        if (!fnCreateRenderPass2) {
            fnCreateRenderPass2 = reinterpret_cast<PFN_vkCreateRenderPass2>(
                vkGetDeviceProcAddr(device, "vkCreateRenderPass2KHR"));
        }
        if (!fnCreateRenderPass2) {
            vrsAttachmentSupported = false;
        }
        if (!fnCmdSetVrs) {
            vrsSupported = false;
        }
    }
    if (displayTimingSupported) {
        fnGetRefreshCycle = reinterpret_cast<PFN_vkGetRefreshCycleDurationGOOGLE>(
            vkGetDeviceProcAddr(device, "vkGetRefreshCycleDurationGOOGLE"));
        fnGetPastTiming = reinterpret_cast<PFN_vkGetPastPresentationTimingGOOGLE>(
            vkGetDeviceProcAddr(device, "vkGetPastPresentationTimingGOOGLE"));
        if (!fnGetRefreshCycle || !fnGetPastTiming) {
            displayTimingSupported = false;
        }
    }
    volkLoadDevice(device);
    vkGetDeviceQueue(device, queueFamily, 0, &graphicsQueue);
    return true;
}

bool VkContext::createCommonObjects() {
    VkCommandPoolCreateInfo pci{};
    pci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    pci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pci.queueFamilyIndex = queueFamily;
    if (vkCreateCommandPool(device, &pci, nullptr, &cmdPool) != VK_SUCCESS) return false;

    VkCommandBufferAllocateInfo cbai{};
    cbai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    cbai.commandPool = cmdPool;
    cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cbai.commandBufferCount = kMaxFramesInFlight;
    if (vkAllocateCommandBuffers(device, &cbai, cmds) != VK_SUCCESS) return false;

    VkSemaphoreCreateInfo sci{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    fci.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    for (int i = 0; i < kMaxFramesInFlight; ++i) {
        if (vkCreateSemaphore(device, &sci, nullptr, &imgAvailSem[i]) != VK_SUCCESS) return false;
        if (vkCreateSemaphore(device, &sci, nullptr, &renderDoneSem[i]) != VK_SUCCESS) return false;
        if (vkCreateFence(device, &fci, nullptr, &inFlightFences[i]) != VK_SUCCESS) return false;
    }

    std::vector<VkDescriptorPoolSize> sizes = {
        {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 80},
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 420},
        {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 40},
        {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 72},
    };
    if (rtSupported) {
        sizes.push_back({VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 16});
    }
    VkDescriptorPoolCreateInfo dpci{};
    dpci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    dpci.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
    dpci.maxSets = 200;
    dpci.poolSizeCount = (uint32_t)sizes.size();
    dpci.pPoolSizes = sizes.data();
    if (vkCreateDescriptorPool(device, &dpci, nullptr, &descPool) != VK_SUCCESS) return false;

    auto mkSamp = [&](VkFilter f, VkSamplerAddressMode addr, bool mips, bool useAniso) {
        VkSamplerCreateInfo smi{};
        smi.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        smi.magFilter = f;
        smi.minFilter = f;
        smi.mipmapMode = f == VK_FILTER_NEAREST ? VK_SAMPLER_MIPMAP_MODE_NEAREST : VK_SAMPLER_MIPMAP_MODE_LINEAR;
        smi.addressModeU = addr;
        smi.addressModeV = addr;
        smi.addressModeW = addr;
        smi.maxLod = mips ? 12.0f : 0.0f;
        if (useAniso && maxAnisotropy > 1.0f) {
            smi.anisotropyEnable = VK_TRUE;
            smi.maxAnisotropy = maxAnisotropy;
        }
        VkSampler s = VK_NULL_HANDLE;
        vkCreateSampler(device, &smi, nullptr, &s);
        return s;
    };
    sampLinearRepeat = mkSamp(VK_FILTER_LINEAR, VK_SAMPLER_ADDRESS_MODE_REPEAT, true, true);
    sampLinearClamp  = mkSamp(VK_FILTER_LINEAR, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, true, false);
    sampNearestClamp = mkSamp(VK_FILTER_NEAREST, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, false, false);
    return true;
}

#if defined(__ANDROID__)
bool VkContext::initAndroid(void* window, uint32_t w, uint32_t h, bool enableValidation) {
    headless = false;
    std::vector<const char*> exts = {
        VK_KHR_SURFACE_EXTENSION_NAME,
        VK_KHR_ANDROID_SURFACE_EXTENSION_NAME
    };
    if (!createInstanceCommon(exts, enableValidation)) return false;

    VkAndroidSurfaceCreateInfoKHR sci{};
    sci.sType = VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR;
    sci.window = static_cast<ANativeWindow*>(window);
    if (vkCreateAndroidSurfaceKHR(instance, &sci, nullptr, &surface) != VK_SUCCESS) {
        APEX_LOGE("vkCreateAndroidSurfaceKHR failed.");
        return false;
    }
    if (!pickDeviceAndCreate(true)) return false;
    if (!createCommonObjects()) return false;
    return createSwapchainObjects(w, h);
}

bool VkContext::recreateSwapchain(void* /*window*/, uint32_t w, uint32_t h) {
    if (!device || !surface || w == 0 || h == 0) return false;
    vkDeviceWaitIdle(device);
    destroySwapchainObjects();
    return createSwapchainObjects(w, h);
}

void VkContext::destroySurfaceAndSwapchain() {
    if (device) vkDeviceWaitIdle(device);
    destroySwapchainObjects();
    if (surface && instance) {
        vkDestroySurfaceKHR(instance, surface, nullptr);
        surface = VK_NULL_HANDLE;
    }
}

bool VkContext::recreateSurfaceAndSwapchain(void* window, uint32_t w, uint32_t h) {
    if (!instance || !device || !window || w == 0 || h == 0) return false;
    destroySurfaceAndSwapchain();
    VkAndroidSurfaceCreateInfoKHR sci{};
    sci.sType = VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR;
    sci.window = static_cast<ANativeWindow*>(window);
    VkResult sr = vkCreateAndroidSurfaceKHR(instance, &sci, nullptr, &surface);
    if (sr != VK_SUCCESS) {
        APEX_LOGE("vkCreateAndroidSurfaceKHR failed on resume: %d", (int)sr);
        return false;
    }
    VkBool32 sup = VK_FALSE;
    vkGetPhysicalDeviceSurfaceSupportKHR(physicalDevice, queueFamily, surface, &sup);
    if (!sup) {
        APEX_LOGE("Resumed Android surface not supported by queue family %u", queueFamily);
        destroySurfaceAndSwapchain();
        return false;
    }
    return createSwapchainObjects(w, h);
}
#endif

bool VkContext::initHeadless(uint32_t w, uint32_t h, bool enableValidation) {
    headless = true;
    swapExtent = {w, h};
    swapFormat = VK_FORMAT_R8G8B8A8_UNORM;
    std::vector<const char*> exts;
    if (!createInstanceCommon(exts, enableValidation)) return false;
    if (!pickDeviceAndCreate(false)) return false;
    if (!createCommonObjects()) return false;

    presentRenderPass = createRenderPass(
        swapFormat, true, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        VK_FORMAT_UNDEFINED, false, VK_IMAGE_LAYOUT_UNDEFINED, true, false);
    headlessTarget = createImage(
        w, h, swapFormat,
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
        VK_IMAGE_ASPECT_COLOR_BIT);
    VkFramebufferCreateInfo fci{};
    fci.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
    fci.renderPass = presentRenderPass;
    fci.attachmentCount = 1;
    fci.pAttachments = &headlessTarget.view;
    fci.width = w;
    fci.height = h;
    fci.layers = 1;
    VkFramebuffer fb = VK_NULL_HANDLE;
    if (vkCreateFramebuffer(device, &fci, nullptr, &fb) != VK_SUCCESS) return false;
    swapFramebuffers.push_back(fb);
    return true;
}

static bool isSrgbFormat(VkFormat f) {
    return f == VK_FORMAT_R8G8B8A8_SRGB || f == VK_FORMAT_B8G8R8A8_SRGB ||
           f == VK_FORMAT_A8B8G8R8_SRGB_PACK32;
}

bool VkContext::createSwapchainObjects(uint32_t w, uint32_t h) {
    VkSurfaceCapabilitiesKHR caps{};
    VkResult cr = vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physicalDevice, surface, &caps);
    if (cr != VK_SUCCESS) {
        APEX_LOGE("vkGetPhysicalDeviceSurfaceCapabilitiesKHR failed: %d", (int)cr);
        return false;
    }
    uint32_t fc = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(physicalDevice, surface, &fc, nullptr);
    if (fc == 0) {
        APEX_LOGE("No supported surface formats reported by device.");
        return false;
    }
    std::vector<VkSurfaceFormatKHR> fmts(fc);
    vkGetPhysicalDeviceSurfaceFormatsKHR(physicalDevice, surface, &fc, fmts.data());

    VkSurfaceFormatKHR chosen = fmts[0];
    if (isSrgbFormat(chosen.format)) {
        for (const auto& f : fmts) {
            if (!isSrgbFormat(f.format)) { chosen = f; break; }
        }
    }
    for (const auto& f : fmts) {
        if (f.format == VK_FORMAT_R8G8B8A8_UNORM && f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
            chosen = f;
            break;
        }
        if (f.format == VK_FORMAT_B8G8R8A8_UNORM && f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
            chosen = f;
        }
    }
    swapFormat = chosen.format;

    if (caps.currentExtent.width != UINT32_MAX && caps.currentExtent.width > 0 && caps.currentExtent.height > 0) {
        swapExtent = caps.currentExtent;
    } else {
        swapExtent.width  = std::clamp(w, caps.minImageExtent.width,  caps.maxImageExtent.width);
        swapExtent.height = std::clamp(h, caps.minImageExtent.height, caps.maxImageExtent.height);
    }
    if (swapExtent.width == 0 || swapExtent.height == 0) {
        APEX_LOGW("Swapchain extent is 0x0, deferring creation");
        return false;
    }

    uint32_t imgCount = caps.minImageCount + 1;
    if (caps.maxImageCount > 0 && imgCount > caps.maxImageCount) imgCount = caps.maxImageCount;

    VkCompositeAlphaFlagBitsKHR compAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    const VkCompositeAlphaFlagBitsKHR alphaOpts[] = {
        VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,
        VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR,
        VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR,
        VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR
    };
    for (auto a : alphaOpts) {
        if (caps.supportedCompositeAlpha & a) { compAlpha = a; break; }
    }

    VkSwapchainCreateInfoKHR sci{};
    sci.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    sci.surface = surface;
    sci.minImageCount = imgCount;
    sci.imageFormat = chosen.format;
    sci.imageColorSpace = chosen.colorSpace;
    sci.imageExtent = swapExtent;
    sci.imageArrayLayers = 1;
    sci.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    sci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    sci.preTransform = (caps.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR)
        ? VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR : caps.currentTransform;
    sci.compositeAlpha = compAlpha;
    // Prefer MAILBOX_KHR (triple-buffered non-blocking VSync) so 35-58 FPS NEVER snaps down to 30/20 FPS!
    VkPresentModeKHR chosenPresent = VK_PRESENT_MODE_FIFO_KHR;
    uint32_t pmCnt = 0;
    vkGetPhysicalDeviceSurfacePresentModesKHR(physicalDevice, surface, &pmCnt, nullptr);
    if (pmCnt > 0) {
        std::vector<VkPresentModeKHR> pms(pmCnt);
        vkGetPhysicalDeviceSurfacePresentModesKHR(physicalDevice, surface, &pmCnt, pms.data());
        for (auto pm : pms) {
            if (pm == VK_PRESENT_MODE_MAILBOX_KHR) { chosenPresent = pm; break; }
        }
    }
    sci.presentMode = chosenPresent;
    sci.clipped = VK_TRUE;

    VkResult r = vkCreateSwapchainKHR(device, &sci, nullptr, &swapchain);
    if (r != VK_SUCCESS) {
        APEX_LOGE("vkCreateSwapchainKHR failed: %d (extent %ux%u fmt=%d)", (int)r, swapExtent.width, swapExtent.height, (int)swapFormat);
        return false;
    }

    presentRenderPass = createRenderPass(
        swapFormat, true, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
        VK_FORMAT_UNDEFINED, false, VK_IMAGE_LAYOUT_UNDEFINED, true, false);
    if (presentRenderPass == VK_NULL_HANDLE) {
        APEX_LOGE("Failed to create presentRenderPass");
        destroySwapchainObjects();
        return false;
    }

    uint32_t sc = 0;
    vkGetSwapchainImagesKHR(device, swapchain, &sc, nullptr);
    if (sc == 0) {
        APEX_LOGE("Swapchain returned 0 images");
        destroySwapchainObjects();
        return false;
    }
    swapImages.resize(sc);
    vkGetSwapchainImagesKHR(device, swapchain, &sc, swapImages.data());
    swapViews.resize(sc, VK_NULL_HANDLE);
    swapFramebuffers.resize(sc, VK_NULL_HANDLE);

    for (uint32_t i = 0; i < sc; ++i) {
        swapViews[i] = createImageView(swapImages[i], swapFormat, VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1, false);
        VkFramebufferCreateInfo fci{};
        fci.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
        fci.renderPass = presentRenderPass;
        fci.attachmentCount = 1;
        fci.pAttachments = &swapViews[i];
        fci.width = swapExtent.width;
        fci.height = swapExtent.height;
        fci.layers = 1;
        VkResult fr = vkCreateFramebuffer(device, &fci, nullptr, &swapFramebuffers[i]);
        if (fr != VK_SUCCESS) {
            APEX_LOGE("vkCreateFramebuffer failed for swap image %u: %d", i, (int)fr);
            destroySwapchainObjects();
            return false;
        }
    }
    APEX_LOGI("Swapchain ready: %ux%u, %u images, fmt=%d", swapExtent.width, swapExtent.height, sc, (int)swapFormat);
    return true;
}

void VkContext::destroySwapchainObjects() {
    for (auto fb : swapFramebuffers) vkDestroyFramebuffer(device, fb, nullptr);
    swapFramebuffers.clear();
    for (auto v : swapViews) vkDestroyImageView(device, v, nullptr);
    swapViews.clear();
    swapImages.clear();
    if (presentRenderPass) { vkDestroyRenderPass(device, presentRenderPass, nullptr); presentRenderPass = VK_NULL_HANDLE; }
    if (swapchain) { vkDestroySwapchainKHR(device, swapchain, nullptr); swapchain = VK_NULL_HANDLE; }
}

void VkContext::shutdown() {
    if (device) vkDeviceWaitIdle(device);
    destroySwapchainObjects();
    if (headless) destroyImage(headlessTarget);
    if (sampLinearRepeat) vkDestroySampler(device, sampLinearRepeat, nullptr);
    if (sampLinearClamp) vkDestroySampler(device, sampLinearClamp, nullptr);
    if (sampNearestClamp) vkDestroySampler(device, sampNearestClamp, nullptr);
    sampLinearRepeat = sampLinearClamp = sampNearestClamp = VK_NULL_HANDLE;
    if (descPool) { vkDestroyDescriptorPool(device, descPool, nullptr); descPool = VK_NULL_HANDLE; }
    for (int i = 0; i < kMaxFramesInFlight; ++i) {
        if (imgAvailSem[i]) vkDestroySemaphore(device, imgAvailSem[i], nullptr);
        if (renderDoneSem[i]) vkDestroySemaphore(device, renderDoneSem[i], nullptr);
        if (inFlightFences[i]) vkDestroyFence(device, inFlightFences[i], nullptr);
        imgAvailSem[i] = renderDoneSem[i] = VK_NULL_HANDLE;
        inFlightFences[i] = VK_NULL_HANDLE;
    }
    if (cmdPool) { vkDestroyCommandPool(device, cmdPool, nullptr); cmdPool = VK_NULL_HANDLE; }
    if (pipelineCache) { vkDestroyPipelineCache(device, pipelineCache, nullptr); pipelineCache = VK_NULL_HANDLE; }
    if (device) { vkDestroyDevice(device, nullptr); device = VK_NULL_HANDLE; }
    if (surface) { vkDestroySurfaceKHR(instance, surface, nullptr); surface = VK_NULL_HANDLE; }
    if (debugMessenger) {
        auto fn = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(
            vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT"));
        if (fn) fn(instance, debugMessenger, nullptr);
        debugMessenger = VK_NULL_HANDLE;
    }
    if (instance) { vkDestroyInstance(instance, nullptr); instance = VK_NULL_HANDLE; }
}

uint32_t VkContext::findMemoryType(uint32_t typeFilter, VkMemoryPropertyFlags props) const {
    VkPhysicalDeviceMemoryProperties mp{};
    vkGetPhysicalDeviceMemoryProperties(physicalDevice, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; ++i) {
        if ((typeFilter & (1u << i)) && (mp.memoryTypes[i].propertyFlags & props) == props) {
            return i;
        }
    }
    for (uint32_t i = 0; i < mp.memoryTypeCount; ++i) {
        if (typeFilter & (1u << i)) return i;
    }
    return 0;
}

GpuBuffer VkContext::createBuffer(VkDeviceSize size, VkBufferUsageFlags usage, VkMemoryPropertyFlags props, bool hostMap) {
    GpuBuffer out{};
    out.size = size;
    VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bci.size = std::max<VkDeviceSize>(size, 16);
    bci.usage = usage;
    bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VkResult r = vkCreateBuffer(device, &bci, nullptr, &out.buffer);
    if (r != VK_SUCCESS) { APEX_LOGE("vkCreateBuffer failed: %d (sz=%llu)", (int)r, (unsigned long long)bci.size); return {}; }
    VkMemoryRequirements req{};
    vkGetBufferMemoryRequirements(device, out.buffer, &req);
    VkMemoryAllocateFlagsInfo afi{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO};
    VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    mai.allocationSize = req.size;
    VkMemoryPropertyFlags wantProps = props;
    // Zero-copy UMA / ReBAR optimization: for CPU-updated UBOs, instance buffers & UI verts,
    // prefer DEVICE_LOCAL | HOST_VISIBLE | HOST_COHERENT memory directly!
    if (umaZeroCopy && (props & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) &&
        !(props & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) &&
        !(usage & VK_BUFFER_USAGE_TRANSFER_SRC_BIT)) {
        VkPhysicalDeviceMemoryProperties mp{};
        vkGetPhysicalDeviceMemoryProperties(physicalDevice, &mp);
        VkMemoryPropertyFlags zc = props | VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
        for (uint32_t i = 0; i < mp.memoryTypeCount; ++i) {
            if ((req.memoryTypeBits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & zc) == zc) {
                wantProps = zc;
                break;
            }
        }
    }
    mai.memoryTypeIndex = findMemoryType(req.memoryTypeBits, wantProps);
    if (usage & VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT) {
        afi.flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT;
        mai.pNext = &afi;
    }
    r = vkAllocateMemory(device, &mai, nullptr, &out.memory);
    if (r != VK_SUCCESS) { APEX_LOGE("vkAllocateMemory(buf) failed: %d (sz=%llu)", (int)r, (unsigned long long)req.size); vkDestroyBuffer(device, out.buffer, nullptr); return {}; }
    r = vkBindBufferMemory(device, out.buffer, out.memory, 0);
    if (r != VK_SUCCESS) { APEX_LOGE("vkBindBufferMemory failed: %d", (int)r); destroyBuffer(out); return {}; }
    if ((usage & VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT) && fnGetBufDevAddr) {
        VkBufferDeviceAddressInfo dai{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO};
        dai.buffer = out.buffer;
        out.deviceAddress = fnGetBufDevAddr(device, &dai);
    }
    if (hostMap) {
        r = vkMapMemory(device, out.memory, 0, bci.size, 0, &out.mapped);
        if (r != VK_SUCCESS) { APEX_LOGE("vkMapMemory failed: %d", (int)r); }
    }
    return out;
}

void VkContext::destroyBuffer(GpuBuffer& buf) {
    if (buf.mapped && buf.memory) { vkUnmapMemory(device, buf.memory); buf.mapped = nullptr; }
    if (buf.buffer) { vkDestroyBuffer(device, buf.buffer, nullptr); buf.buffer = VK_NULL_HANDLE; }
    if (buf.memory) { vkFreeMemory(device, buf.memory, nullptr); buf.memory = VK_NULL_HANDLE; }
    buf.size = 0;
    buf.deviceAddress = 0;
}

VkImageView VkContext::createImageView(VkImage img, VkFormat fmt, VkImageAspectFlags aspect,
                                       uint32_t baseMip, uint32_t mipCount, uint32_t baseLayer, uint32_t layerCount, bool isCube) {
    VkImageViewCreateInfo vci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vci.image = img;
    vci.viewType = isCube ? VK_IMAGE_VIEW_TYPE_CUBE : VK_IMAGE_VIEW_TYPE_2D;
    vci.format = fmt;
    vci.subresourceRange.aspectMask = aspect;
    vci.subresourceRange.baseMipLevel = baseMip;
    vci.subresourceRange.levelCount = mipCount;
    vci.subresourceRange.baseArrayLayer = baseLayer;
    vci.subresourceRange.layerCount = layerCount;
    VkImageViewASTCDecodeModeEXT astcMode{VK_STRUCTURE_TYPE_IMAGE_VIEW_ASTC_DECODE_MODE_EXT};
    if (astcDecodeModeExt && (fmt == VK_FORMAT_ASTC_4x4_UNORM_BLOCK ||
                              fmt == VK_FORMAT_ASTC_6x6_UNORM_BLOCK ||
                              fmt == VK_FORMAT_ASTC_8x8_UNORM_BLOCK)) {
        // Note: only non-sRGB ASTC formats take VkImageViewASTCDecodeModeEXT (faster UNORM8 decode on Mali/Adreno)
        astcMode.decodeMode = VK_FORMAT_R8G8B8A8_UNORM;
        vci.pNext = &astcMode;
    }
    VkImageView view = VK_NULL_HANDLE;
    VkResult r = vkCreateImageView(device, &vci, nullptr, &view);
    if (r != VK_SUCCESS) APEX_LOGE("vkCreateImageView failed: %d (fmt=%d cube=%d)", (int)r, (int)fmt, isCube ? 1 : 0);
    return view;
}

GpuImage VkContext::createImage(uint32_t w, uint32_t h, VkFormat fmt, VkImageUsageFlags usage,
                                VkImageAspectFlags aspect, uint32_t mips, uint32_t layers,
                                bool isCube, bool lazyTransient) {
    GpuImage img{};
    img.width = w; img.height = h; img.format = fmt;
    img.mipLevels = mips; img.layers = layers; img.isCube = isCube;
    VkImageUsageFlags finalUsage = usage;
    const bool canLazy = lazyTransient && lazyTransientSupported && mips == 1 &&
                         !(usage & (VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT |
                                    VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT));
    if (canLazy) finalUsage |= VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT;
    VkImageCreateInfo ici{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.extent = {w, h, 1};
    ici.mipLevels = mips;
    ici.arrayLayers = layers;
    ici.format = fmt;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    ici.usage = finalUsage;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (isCube) ici.flags = VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
    VkResult r = vkCreateImage(device, &ici, nullptr, &img.image);
    if (r != VK_SUCCESS) { APEX_LOGE("vkCreateImage failed: %d (%ux%u fmt=%d cube=%d)", (int)r, w, h, (int)fmt, isCube ? 1 : 0); return {}; }

    VkMemoryRequirements req{};
    vkGetImageMemoryRequirements(device, img.image, &req);
    VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    mai.allocationSize = req.size;
    VkMemoryPropertyFlags imgMemProps = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    if (canLazy) {
        VkPhysicalDeviceMemoryProperties mp{};
        vkGetPhysicalDeviceMemoryProperties(physicalDevice, &mp);
        VkMemoryPropertyFlags lz = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT | VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT;
        for (uint32_t i = 0; i < mp.memoryTypeCount; ++i) {
            if ((req.memoryTypeBits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & lz) == lz) {
                imgMemProps = lz;
                break;
            }
        }
    }
    mai.memoryTypeIndex = findMemoryType(req.memoryTypeBits, imgMemProps);
    r = vkAllocateMemory(device, &mai, nullptr, &img.memory);
    if (r != VK_SUCCESS) { APEX_LOGE("vkAllocateMemory(img) failed: %d (%ux%u)", (int)r, w, h); vkDestroyImage(device, img.image, nullptr); return {}; }
    r = vkBindImageMemory(device, img.image, img.memory, 0);
    if (r != VK_SUCCESS) { APEX_LOGE("vkBindImageMemory failed: %d", (int)r); destroyImage(img); return {}; }
    img.view = createImageView(img.image, fmt, aspect, 0, mips, 0, layers, isCube);
    return img;
}

GpuImage VkContext::createImage3D(uint32_t w, uint32_t h, uint32_t d, VkFormat fmt, VkImageUsageFlags usage) {
    GpuImage img{};
    img.width = w; img.height = h; img.format = fmt;
    img.mipLevels = 1; img.layers = 1; img.isCube = false;
    VkImageCreateInfo ici{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ici.imageType = VK_IMAGE_TYPE_3D;
    ici.extent = {w, h, d};
    ici.mipLevels = 1;
    ici.arrayLayers = 1;
    ici.format = fmt;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    ici.usage = usage;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VkResult r = vkCreateImage(device, &ici, nullptr, &img.image);
    if (r != VK_SUCCESS) { APEX_LOGE("vkCreateImage(3D) failed: %d (%ux%ux%u fmt=%d)", (int)r, w, h, d, (int)fmt); return {}; }

    VkMemoryRequirements req{};
    vkGetImageMemoryRequirements(device, img.image, &req);
    VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    mai.allocationSize = req.size;
    mai.memoryTypeIndex = findMemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    r = vkAllocateMemory(device, &mai, nullptr, &img.memory);
    if (r != VK_SUCCESS) { APEX_LOGE("vkAllocateMemory(img3D) failed: %d", (int)r); vkDestroyImage(device, img.image, nullptr); return {}; }
    r = vkBindImageMemory(device, img.image, img.memory, 0);
    if (r != VK_SUCCESS) { APEX_LOGE("vkBindImageMemory(img3D) failed: %d", (int)r); destroyImage(img); return {}; }

    VkImageViewCreateInfo vci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vci.image = img.image;
    vci.viewType = VK_IMAGE_VIEW_TYPE_3D;
    vci.format = fmt;
    vci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    r = vkCreateImageView(device, &vci, nullptr, &img.view);
    if (r != VK_SUCCESS) { APEX_LOGE("vkCreateImageView(3D) failed: %d", (int)r); destroyImage(img); return {}; }
    return img;
}

void VkContext::destroyImage(GpuImage& img) {
    if (img.view) { vkDestroyImageView(device, img.view, nullptr); img.view = VK_NULL_HANDLE; }
    if (img.image) { vkDestroyImage(device, img.image, nullptr); img.image = VK_NULL_HANDLE; }
    if (img.memory) { vkFreeMemory(device, img.memory, nullptr); img.memory = VK_NULL_HANDLE; }
}

VkCommandBuffer VkContext::beginOneShot() {
    VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    ai.commandPool = cmdPool;
    ai.commandBufferCount = 1;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    vkAllocateCommandBuffers(device, &ai, &cmd);
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cmd, &bi);
    return cmd;
}

void VkContext::endOneShot(VkCommandBuffer cmd) {
    vkEndCommandBuffer(cmd);
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd;
    VkFence f = VK_NULL_HANDLE;
    VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    vkCreateFence(device, &fci, nullptr, &f);
    vkQueueSubmit(graphicsQueue, 1, &si, f);
    vkWaitForFences(device, 1, &f, VK_TRUE, UINT64_MAX);
    vkDestroyFence(device, f, nullptr);
    vkFreeCommandBuffers(device, cmdPool, 1, &cmd);
}

void VkContext::transitionImage(VkCommandBuffer cmd, VkImage img, VkImageAspectFlags aspect,
                                VkImageLayout oldLayout, VkImageLayout newLayout,
                                uint32_t baseMip, uint32_t mipCount, uint32_t baseLayer, uint32_t layerCount) {
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.oldLayout = oldLayout;
    b.newLayout = newLayout;
    b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = img;
    b.subresourceRange = {aspect, baseMip, mipCount, baseLayer, layerCount};

    VkPipelineStageFlags srcStage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
    VkPipelineStageFlags dstStage = VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;

    auto stageAccessFor = [](VkImageLayout layout, bool isSrc, VkPipelineStageFlags& outStage, VkAccessFlags& outAccess) {
        switch (layout) {
            case VK_IMAGE_LAYOUT_UNDEFINED:
                outStage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
                outAccess = 0;
                break;
            case VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL:
                outStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
                outAccess = VK_ACCESS_TRANSFER_READ_BIT;
                break;
            case VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL:
                outStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
                outAccess = VK_ACCESS_TRANSFER_WRITE_BIT;
                break;
            case VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL:
                outStage = isSrc ? (VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT)
                                 : (VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
                outAccess = isSrc ? 0 : VK_ACCESS_SHADER_READ_BIT;
                break;
            case VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL:
                outStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
                outAccess = isSrc ? VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT
                                  : (VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
                break;
            case VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL:
                outStage = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
                outAccess = isSrc ? VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT
                                  : (VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
                break;
            case VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL:
                outStage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
                outAccess = isSrc ? 0 : (VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT);
                break;
            case VK_IMAGE_LAYOUT_GENERAL:
                outStage = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;
                outAccess = isSrc ? VK_ACCESS_SHADER_WRITE_BIT : (VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
                break;
            case VK_IMAGE_LAYOUT_PRESENT_SRC_KHR:
                outStage = VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;
                outAccess = 0;
                break;
            default:
                outStage = VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;
                outAccess = isSrc ? (VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT)
                                  : (VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT);
                break;
        }
    };

    if (oldLayout == VK_IMAGE_LAYOUT_UNDEFINED && newLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL) {
        b.srcAccessMask = 0; b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        srcStage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT; dstStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
    } else if (oldLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL && newLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
        b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        srcStage = VK_PIPELINE_STAGE_TRANSFER_BIT; dstStage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
    } else if (newLayout == VK_IMAGE_LAYOUT_GENERAL) {
        stageAccessFor(oldLayout, true, srcStage, b.srcAccessMask);
        dstStage = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
        b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    } else if (oldLayout == VK_IMAGE_LAYOUT_GENERAL && newLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
        b.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        srcStage = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
        dstStage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
    } else {
        stageAccessFor(oldLayout, true, srcStage, b.srcAccessMask);
        stageAccessFor(newLayout, false, dstStage, b.dstAccessMask);
    }
    vkCmdPipelineBarrier(cmd, srcStage, dstStage, 0, 0, nullptr, 0, nullptr, 1, &b);
}

void VkContext::generateMipmaps(VkCommandBuffer cmd, GpuImage& img) {
    if (img.mipLevels <= 1) return;
    VkFormatProperties fp{};
    vkGetPhysicalDeviceFormatProperties(physicalDevice, img.format, &fp);
    const VkFormatFeatureFlags reqBlit = VK_FORMAT_FEATURE_BLIT_SRC_BIT |
                                         VK_FORMAT_FEATURE_BLIT_DST_BIT |
                                         VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
    bool canBlit = (fp.optimalTilingFeatures & reqBlit) == reqBlit;
    if (!canBlit) {
        transitionImage(cmd, img.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 0, img.mipLevels, 0, img.layers);
        img.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        return;
    }
    for (uint32_t layer = 0; layer < img.layers; ++layer) {
        int32_t mw = (int32_t)img.width, mh = (int32_t)img.height;
        for (uint32_t i = 1; i < img.mipLevels; ++i) {
            transitionImage(cmd, img.image, VK_IMAGE_ASPECT_COLOR_BIT,
                            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                            i - 1, 1, layer, 1);
            int32_t nw = std::max(mw / 2, 1), nh = std::max(mh / 2, 1);
            VkImageBlit blit{};
            blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, i - 1, layer, 1};
            blit.srcOffsets[1] = {mw, mh, 1};
            blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, i, layer, 1};
            blit.dstOffsets[1] = {nw, nh, 1};
            vkCmdBlitImage(cmd, img.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                           img.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);
            transitionImage(cmd, img.image, VK_IMAGE_ASPECT_COLOR_BIT,
                            VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                            i - 1, 1, layer, 1);
            mw = nw; mh = nh;
        }
        transitionImage(cmd, img.image, VK_IMAGE_ASPECT_COLOR_BIT,
                        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                        img.mipLevels - 1, 1, layer, 1);
    }
    img.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
}

GpuImage VkContext::uploadTextureRGBA8(const uint8_t* pixels, uint32_t w, uint32_t h, bool srgb, bool mipmaps) {
    uint32_t mips = mipmaps ? (uint32_t)std::floor(std::log2(std::max(w, h))) + 1 : 1;
    VkFormat fmt = srgb ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM;
    GpuImage img = createImage(w, h, fmt,
        VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        VK_IMAGE_ASPECT_COLOR_BIT, mips, 1, false);

    VkDeviceSize sz = (VkDeviceSize)w * h * 4;
    GpuBuffer stage = createBuffer(sz, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, true);
    std::memcpy(stage.mapped, pixels, sz);

    VkCommandBuffer cmd = beginOneShot();
    transitionImage(cmd, img.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                    VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, mips, 0, 1);
    VkBufferImageCopy region{};
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageExtent = {w, h, 1};
    vkCmdCopyBufferToImage(cmd, stage.buffer, img.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    if (mips > 1) {
        generateMipmaps(cmd, img);
    } else {
        transitionImage(cmd, img.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 0, 1, 0, 1);
        img.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    }
    endOneShot(cmd);
    destroyBuffer(stage);
    return img;
}

const char* VkContext::texCodecPrefLabel() const {
    static const char* kPref[] = {"AUTO", "ASTC", "BCN", "ETC2", "RGBA8"};
    return kPref[std::clamp(texCodecPref, 0, 4)];
}

const char* VkContext::texFormatLabel() const {
    if (texCodecPref == 4) return "RGBA8";
    if (texCodecPref == 1 && astcLdrSupported) return astc6x6Supported ? "ASTC 4/6" : "ASTC 4X4";
    if (texCodecPref == 2 && bcSupported) return "BC1/BC5";
    if (texCodecPref == 3 && etc2Supported) return "ETC2/EAC";
    // AUTO: Prefer full multi-footprint ASTC (4x4/6x6/8x8) on Mali, Adreno, & any ASTC-capable GPU!
    if (astcLdrSupported) return astc6x6Supported ? (astc8x8Supported ? "ASTC 4/6/8" : "ASTC 4/6") : "ASTC 4X4";
    if (bcSupported) return "BC1/BC5";
    if (etc2Supported) return "ETC2/EAC";
    return "RGBA8";
}

void VkContext::loadPipelineCache(const std::string& path) {
    if (!device || pipelineCache) return;
    std::vector<uint8_t> data;
    std::ifstream ifs(path, std::ios::binary | std::ios::ate);
    if (ifs.is_open()) {
        std::streamsize sz = ifs.tellg();
        if (sz > 16 && sz < 64 * 1024 * 1024) {
            data.resize((size_t)sz);
            ifs.seekg(0);
            ifs.read(reinterpret_cast<char*>(data.data()), sz);
        }
    }
    VkPipelineCacheCreateInfo ci{VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
    ci.initialDataSize = data.size();
    ci.pInitialData = data.empty() ? nullptr : data.data();
    if (vkCreatePipelineCache(device, &ci, nullptr, &pipelineCache) != VK_SUCCESS) {
        pipelineCache = VK_NULL_HANDLE;
    } else if (!data.empty()) {
        APEX_LOGI("Loaded VkPipelineCache (%zu bytes)", data.size());
    }
}

void VkContext::savePipelineCache(const std::string& path) const {
    if (!device || !pipelineCache) return;
    size_t sz = 0;
    if (vkGetPipelineCacheData(device, pipelineCache, &sz, nullptr) != VK_SUCCESS || sz == 0) return;
    std::vector<uint8_t> data(sz);
    if (vkGetPipelineCacheData(device, pipelineCache, &sz, data.data()) != VK_SUCCESS) return;
    std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
    if (ofs.is_open()) {
        ofs.write(reinterpret_cast<const char*>(data.data()), (std::streamsize)sz);
    }
}

GpuImage VkContext::uploadTextureAutoCompressed(const uint8_t* pixels, uint32_t w, uint32_t h, bool srgb, bool isNormalMap, bool mipmaps, int astcBlockSize) {
    // Universal hardware block-compression cascade honoring runtime texCodecPref:
    //  0=AUTO: ASTC (4x4/6x6/8x8) -> BC1/BC5 -> ETC2/EAC -> RGBA8 (ASTC preferred on Mali AND Adreno!)
    //  1=ASTC, 2=BCn, 3=ETC2, 4=RGBA8
    if (texCodecPref == 4) return uploadTextureRGBA8(pixels, w, h, srgb, mipmaps);

    auto tryAstc = [&]() -> GpuImage {
        if (!astcLdrSupported) return {};
        return uploadTextureAutoASTC(pixels, w, h, srgb, isNormalMap, mipmaps, astcBlockSize);
    };
    auto tryBcn = [&]() -> GpuImage {
        if (!bcSupported) return {};
        std::vector<BcnMipLevel> chain = isNormalMap
            ? encodeBc5MipChain(pixels, w, h, true, mipmaps)
            : encodeBc1MipChain(pixels, w, h, srgb, mipmaps);
        if (chain.empty()) return {};
        uint32_t mips = (uint32_t)chain.size();
        VkFormat fmt = isNormalMap
            ? VK_FORMAT_BC5_UNORM_BLOCK
            : (srgb ? VK_FORMAT_BC1_RGB_SRGB_BLOCK : VK_FORMAT_BC1_RGB_UNORM_BLOCK);
        GpuImage img = createImage(w, h, fmt,
            VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
            VK_IMAGE_ASPECT_COLOR_BIT, mips, 1, false);
        if (!img.image) return {};
        VkDeviceSize totalBytes = 0;
        for (const auto& lv : chain) totalBytes += lv.data.size();
        GpuBuffer stage = createBuffer(totalBytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, true);
        uint8_t* dst = static_cast<uint8_t*>(stage.mapped);
        std::vector<VkBufferImageCopy> regions;
        regions.reserve(mips);
        VkDeviceSize off = 0;
        for (uint32_t m = 0; m < mips; ++m) {
            const auto& lv = chain[m];
            std::memcpy(dst + off, lv.data.data(), lv.data.size());
            VkBufferImageCopy rg{};
            rg.bufferOffset = off;
            rg.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, m, 0, 1};
            rg.imageExtent = {lv.width, lv.height, 1};
            regions.push_back(rg);
            off += lv.data.size();
        }
        VkCommandBuffer cmd = beginOneShot();
        transitionImage(cmd, img.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, mips, 0, 1);
        vkCmdCopyBufferToImage(cmd, stage.buffer, img.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                               (uint32_t)regions.size(), regions.data());
        transitionImage(cmd, img.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 0, mips, 0, 1);
        img.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        endOneShot(cmd);
        destroyBuffer(stage);
        return img;
    };

    if (texCodecPref == 1) {
        if (auto im = tryAstc(); im.image) return im;
    } else if (texCodecPref == 2) {
        if (auto im = tryBcn(); im.image) return im;
    } else if (texCodecPref == 3) {
        if (etc2Supported) return uploadTextureAutoETC2(pixels, w, h, srgb, isNormalMap, mipmaps);
    }

    // Default AUTO cascade: ASTC -> BCn -> ETC2 -> RGBA8
    if (astcLdrSupported) return tryAstc();
    if (bcSupported) {
        if (auto im = tryBcn(); im.image) return im;
    }
    if (etc2Supported) return uploadTextureAutoETC2(pixels, w, h, srgb, isNormalMap, mipmaps);
    return uploadTextureRGBA8(pixels, w, h, srgb, mipmaps);
}

GpuImage VkContext::uploadTextureAutoETC2(const uint8_t* pixels, uint32_t w, uint32_t h, bool srgb, bool isNormalMap, bool mipmaps) {
    if (!etc2Supported) {
        return uploadTextureRGBA8(pixels, w, h, srgb, mipmaps);
    }
    std::vector<Etc2MipLevel> chain = isNormalMap
        ? encodeEacRg11MipChain(pixels, w, h, true, mipmaps)
        : encodeEtc2RgbMipChain(pixels, w, h, srgb, mipmaps);
    if (chain.empty()) return uploadTextureRGBA8(pixels, w, h, srgb, mipmaps);

    uint32_t mips = (uint32_t)chain.size();
    VkFormat fmt = isNormalMap
        ? VK_FORMAT_EAC_R11G11_UNORM_BLOCK
        : (srgb ? VK_FORMAT_ETC2_R8G8B8_SRGB_BLOCK : VK_FORMAT_ETC2_R8G8B8_UNORM_BLOCK);
    GpuImage img = createImage(w, h, fmt,
        VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        VK_IMAGE_ASPECT_COLOR_BIT, mips, 1, false);
    if (!img.image) return uploadTextureRGBA8(pixels, w, h, srgb, mipmaps);

    VkDeviceSize totalBytes = 0;
    for (const auto& lv : chain) totalBytes += lv.data.size();
    GpuBuffer stage = createBuffer(totalBytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, true);
    uint8_t* dst = static_cast<uint8_t*>(stage.mapped);
    std::vector<VkBufferImageCopy> regions;
    regions.reserve(mips);
    VkDeviceSize off = 0;
    for (uint32_t m = 0; m < mips; ++m) {
        const auto& lv = chain[m];
        std::memcpy(dst + off, lv.data.data(), lv.data.size());
        VkBufferImageCopy rg{};
        rg.bufferOffset = off;
        rg.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, m, 0, 1};
        rg.imageExtent = {lv.width, lv.height, 1};
        regions.push_back(rg);
        off += lv.data.size();
    }
    VkCommandBuffer cmd = beginOneShot();
    transitionImage(cmd, img.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                    VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, mips, 0, 1);
    vkCmdCopyBufferToImage(cmd, stage.buffer, img.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                           (uint32_t)regions.size(), regions.data());
    transitionImage(cmd, img.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 0, mips, 0, 1);
    img.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    endOneShot(cmd);
    destroyBuffer(stage);
    return img;
}

GpuImage VkContext::uploadTextureAutoASTC(const uint8_t* pixels, uint32_t w, uint32_t h, bool srgb, bool isNormalMap, bool mipmaps, int blockSize) {
    if (!astcLdrSupported) {
        if (etc2Supported) return uploadTextureAutoETC2(pixels, w, h, srgb, isNormalMap, mipmaps);
        return uploadTextureRGBA8(pixels, w, h, srgb, mipmaps);
    }
    uint32_t bs = 4u;
    VkFormat fmt = srgb ? VK_FORMAT_ASTC_4x4_SRGB_BLOCK : VK_FORMAT_ASTC_4x4_UNORM_BLOCK;
    if (blockSize >= 8 && astc8x8Supported && !isNormalMap) {
        bs = 8u;
        fmt = srgb ? VK_FORMAT_ASTC_8x8_SRGB_BLOCK : VK_FORMAT_ASTC_8x8_UNORM_BLOCK;
    } else if (blockSize >= 6 && astc6x6Supported && !isNormalMap) {
        bs = 6u;
        fmt = srgb ? VK_FORMAT_ASTC_6x6_SRGB_BLOCK : VK_FORMAT_ASTC_6x6_UNORM_BLOCK;
    }
    std::vector<AstcMipLevel> chain = encodeAstcMipChain(pixels, w, h, bs, bs, srgb, isNormalMap, mipmaps);
    if (chain.empty()) return uploadTextureRGBA8(pixels, w, h, srgb, mipmaps);

    uint32_t mips = (uint32_t)chain.size();
    GpuImage img = createImage(w, h, fmt,
        VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        VK_IMAGE_ASPECT_COLOR_BIT, mips, 1, false);
    if (!img.image) return uploadTextureRGBA8(pixels, w, h, srgb, mipmaps);

    VkDeviceSize totalBytes = 0;
    for (const auto& lv : chain) totalBytes += lv.data.size();
    GpuBuffer stage = createBuffer(totalBytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, true);
    uint8_t* dst = static_cast<uint8_t*>(stage.mapped);
    std::vector<VkBufferImageCopy> regions;
    regions.reserve(mips);
    VkDeviceSize off = 0;
    for (uint32_t m = 0; m < mips; ++m) {
        const auto& lv = chain[m];
        std::memcpy(dst + off, lv.data.data(), lv.data.size());
        VkBufferImageCopy rg{};
        rg.bufferOffset = off;
        rg.bufferRowLength = 0;   // tightly packed blocks
        rg.bufferImageHeight = 0;
        rg.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, m, 0, 1};
        rg.imageOffset = {0, 0, 0};
        rg.imageExtent = {lv.width, lv.height, 1};
        regions.push_back(rg);
        off += lv.data.size();
    }

    VkCommandBuffer cmd = beginOneShot();
    transitionImage(cmd, img.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                    VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, mips, 0, 1);
    vkCmdCopyBufferToImage(cmd, stage.buffer, img.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                           (uint32_t)regions.size(), regions.data());
    transitionImage(cmd, img.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 0, mips, 0, 1);
    img.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    endOneShot(cmd);
    destroyBuffer(stage);
    return img;
}

GpuImage VkContext::uploadTextureRGBA32F(const float* pixels, uint32_t w, uint32_t h, VkFormat fmt) {
    uint32_t channels = (fmt == VK_FORMAT_R32_SFLOAT) ? 1 : (fmt == VK_FORMAT_R32G32_SFLOAT ? 2 : 4);
    VkDeviceSize sz = (VkDeviceSize)w * h * channels * sizeof(float);
    GpuImage img = createImage(w, h, fmt,
        VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        VK_IMAGE_ASPECT_COLOR_BIT, 1, 1, false);
    GpuBuffer stage = createBuffer(sz, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, true);
    std::memcpy(stage.mapped, pixels, sz);
    VkCommandBuffer cmd = beginOneShot();
    transitionImage(cmd, img.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                    VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, 1, 0, 1);
    VkBufferImageCopy region{};
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageExtent = {w, h, 1};
    vkCmdCopyBufferToImage(cmd, stage.buffer, img.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    transitionImage(cmd, img.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 0, 1, 0, 1);
    img.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    endOneShot(cmd);
    destroyBuffer(stage);
    return img;
}

GpuMesh VkContext::uploadMesh(const MeshData& data, bool keepCpu) {
    GpuMesh m{};
    m.vertexCount = (uint32_t)data.verts.size();
    m.indexCount = (uint32_t)data.indices.size();
    m.indexed = !data.indices.empty();
    if (m.vertexCount == 0) return m;
    if (keepCpu) m.cpuData = data;

    // Quantize GPU vertex buffer: 44-byte float Vertex -> 24-byte QuantVertex (45.5% VRAM/BW savings!)
    // Keeps fp32 position at offset 0 for exact terrain precision and zero-cost RT BLAS input.
    std::vector<QuantVertex> qVerts;
    qVerts.reserve(m.vertexCount);
    for (uint32_t vi = 0; vi < m.vertexCount; ++vi) {
        qVerts.push_back(quantizeVertex(data.verts[vi]));
    }
    totalVertsUploaded += m.vertexCount;
    quantizedVertBytesSaved += (uint64_t)(sizeof(Vertex) - sizeof(QuantVertex)) * m.vertexCount;

    VkDeviceSize vbSz = sizeof(QuantVertex) * m.vertexCount;
    VkDeviceSize ibSz = sizeof(uint32_t) * m.indexCount;
    VkBufferUsageFlags rtFlags = rtSupported
        ? (VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR)
        : 0;

    // Zero-copy UMA / ReBAR direct mesh upload (skips staging buffer, vkCmdCopyBuffer & GPU fence stall!)
    if (umaZeroCopy) {
        const VkMemoryPropertyFlags zcProps = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT |
                                              VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                              VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        m.vb = createBuffer(vbSz, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | rtFlags, zcProps, true);
        if (m.vb.mapped) {
            std::memcpy(m.vb.mapped, qVerts.data(), vbSz);
            vkUnmapMemory(device, m.vb.memory);
            m.vb.mapped = nullptr;
            bool okIb = true;
            if (m.indexed) {
                m.ib = createBuffer(ibSz, VK_BUFFER_USAGE_INDEX_BUFFER_BIT | rtFlags, zcProps, true);
                if (m.ib.mapped) {
                    std::memcpy(m.ib.mapped, data.indices.data(), ibSz);
                    vkUnmapMemory(device, m.ib.memory);
                    m.ib.mapped = nullptr;
                } else {
                    okIb = false;
                }
            }
            if (okIb) return m;
            destroyBuffer(m.vb);
            destroyBuffer(m.ib);
        } else {
            destroyBuffer(m.vb);
        }
    }

    GpuBuffer vStage = createBuffer(vbSz, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, true);
    std::memcpy(vStage.mapped, qVerts.data(), vbSz);
    m.vb = createBuffer(vbSz, VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | rtFlags,
        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, false);

    GpuBuffer iStage{};
    if (m.indexed) {
        iStage = createBuffer(ibSz, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, true);
        std::memcpy(iStage.mapped, data.indices.data(), ibSz);
        m.ib = createBuffer(ibSz, VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT | rtFlags,
            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, false);
    }

    VkCommandBuffer cmd = beginOneShot();
    VkBufferCopy vc{0, 0, vbSz};
    vkCmdCopyBuffer(cmd, vStage.buffer, m.vb.buffer, 1, &vc);
    if (m.indexed) {
        VkBufferCopy ic{0, 0, ibSz};
        vkCmdCopyBuffer(cmd, iStage.buffer, m.ib.buffer, 1, &ic);
    }
    endOneShot(cmd);
    destroyBuffer(vStage);
    if (m.indexed) destroyBuffer(iStage);
    return m;
}

void VkContext::destroyMesh(GpuMesh& m) {
    destroyBuffer(m.vb);
    destroyBuffer(m.ib);
    m.releaseCpuData();
    m.indexCount = m.vertexCount = 0;
}

GpuInstancedMesh VkContext::createInstancedMesh(const MeshData& base, const std::vector<InstanceData>& initial, uint32_t maxCap, bool keepCpu) {
    GpuInstancedMesh m{};
    m.base = uploadMesh(base, keepCpu);
    m.maxInstances = maxCap > 0 ? maxCap : std::max<uint32_t>(1, (uint32_t)initial.size());
    m.activeInstances = (uint32_t)initial.size();
    VkDeviceSize sz = sizeof(InstanceData) * m.maxInstances;
    m.instBuf = createBuffer(sz, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, true);
    if (!initial.empty()) {
        std::memcpy(m.instBuf.mapped, initial.data(), sizeof(InstanceData) * initial.size());
    }
    return m;
}

void VkContext::updateInstances(GpuInstancedMesh& m, const InstanceData* data, uint32_t count) {
    uint32_t n = std::min(count, m.maxInstances);
    m.activeInstances = n;
    if (n > 0 && m.instBuf.mapped) {
        std::memcpy(m.instBuf.mapped, data, sizeof(InstanceData) * n);
    }
}

void VkContext::destroyInstancedMesh(GpuInstancedMesh& m) {
    destroyMesh(m.base);
    destroyBuffer(m.instBuf);
    m.maxInstances = m.activeInstances = 0;
}

VkShaderModule VkContext::loadShaderModule(const PlatformIO& io, const char* filename) {
    std::vector<uint8_t> bytes;
    if (!io.readBinaryAsset(filename, bytes)) {
        APEX_LOGE("loadShaderModule: failed to read %s", filename);
        return VK_NULL_HANDLE;
    }
    if (bytes.size() < 4 || (bytes.size() % 4) != 0) {
        APEX_LOGE("loadShaderModule: invalid SPIR-V size %zu for %s", bytes.size(), filename);
        return VK_NULL_HANDLE;
    }
    VkShaderModuleCreateInfo ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    ci.codeSize = bytes.size();
    ci.pCode = reinterpret_cast<const uint32_t*>(bytes.data());
    VkShaderModule mod = VK_NULL_HANDLE;
    VkResult r = vkCreateShaderModule(device, &ci, nullptr, &mod);
    if (r != VK_SUCCESS) {
        APEX_LOGE("vkCreateShaderModule failed for %s: %d", filename, (int)r);
        return VK_NULL_HANDLE;
    }
    return mod;
}

VkRenderPass VkContext::createRenderPass(VkFormat colorFmt, bool hasColor, VkImageLayout colorFinal,
                                         VkFormat depthF, bool hasDepth, VkImageLayout depthFinal,
                                         bool clearColor, bool clearDepth,
                                         VkImageLayout colorInit, VkImageLayout depthInit,
                                         bool depthDontCare) {
    std::vector<VkAttachmentDescription> atts;
    VkAttachmentReference colorRef{};
    VkAttachmentReference depthRef{};
    if (hasColor) {
        VkAttachmentDescription c{};
        c.format = colorFmt;
        c.samples = VK_SAMPLE_COUNT_1_BIT;
        c.loadOp = clearColor ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
        c.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        c.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        c.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        c.initialLayout = (colorInit != VK_IMAGE_LAYOUT_UNDEFINED) ? colorInit : (clearColor ? VK_IMAGE_LAYOUT_UNDEFINED : colorFinal);
        c.finalLayout = colorFinal;
        colorRef = {(uint32_t)atts.size(), VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        atts.push_back(c);
    }
    if (hasDepth) {
        VkAttachmentDescription d{};
        d.format = depthF;
        d.samples = VK_SAMPLE_COUNT_1_BIT;
        d.loadOp = clearDepth ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
        d.storeOp = depthDontCare ? VK_ATTACHMENT_STORE_OP_DONT_CARE : VK_ATTACHMENT_STORE_OP_STORE;
        d.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        d.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        d.initialLayout = (depthInit != VK_IMAGE_LAYOUT_UNDEFINED) ? depthInit : (clearDepth ? VK_IMAGE_LAYOUT_UNDEFINED : depthFinal);
        d.finalLayout = depthFinal;
        depthRef = {(uint32_t)atts.size(), VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
        atts.push_back(d);
    }

    VkSubpassDescription sub{};
    sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    if (hasColor) { sub.colorAttachmentCount = 1; sub.pColorAttachments = &colorRef; }
    if (hasDepth) { sub.pDepthStencilAttachment = &depthRef; }

    VkSubpassDependency deps[2]{};
    deps[0].srcSubpass = VK_SUBPASS_EXTERNAL; deps[0].dstSubpass = 0;
    deps[0].srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
    deps[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    deps[0].srcAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    deps[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;

    deps[1].srcSubpass = 0; deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
    deps[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    deps[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    deps[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT;

    VkRenderPassCreateInfo rpci{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    rpci.attachmentCount = (uint32_t)atts.size();
    rpci.pAttachments = atts.data();
    rpci.subpassCount = 1;
    rpci.pSubpasses = &sub;
    rpci.dependencyCount = 2;
    rpci.pDependencies = deps;

    VkRenderPass rp = VK_NULL_HANDLE;
    vkCreateRenderPass(device, &rpci, nullptr, &rp);
    return rp;
}

VkRenderPass VkContext::createRenderPassWithVrs(VkFormat colorFmt, VkFormat depthF, bool clearColor, bool clearDepth,
                                                VkImageLayout colorInit, VkImageLayout depthInit) {
    if (!vrsAttachmentSupported || !fnCreateRenderPass2) {
        return createRenderPass(colorFmt, true, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                depthF, true,
                                clearDepth ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
                                clearColor, clearDepth, colorInit, depthInit);
    }
    VkAttachmentDescription2 atts[3]{};
    // 0: HDR Color
    atts[0].sType = VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_2;
    atts[0].format = colorFmt;
    atts[0].samples = VK_SAMPLE_COUNT_1_BIT;
    atts[0].loadOp = clearColor ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
    atts[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    atts[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    atts[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    atts[0].initialLayout = (colorInit != VK_IMAGE_LAYOUT_UNDEFINED) ? colorInit : (clearColor ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    atts[0].finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    // 1: Depth
    atts[1].sType = VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_2;
    atts[1].format = depthF;
    atts[1].samples = VK_SAMPLE_COUNT_1_BIT;
    atts[1].loadOp = clearDepth ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
    atts[1].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    atts[1].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    atts[1].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    atts[1].initialLayout = (depthInit != VK_IMAGE_LAYOUT_UNDEFINED) ? depthInit : (clearDepth ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
    atts[1].finalLayout = clearDepth ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
    // 2: Foveated Fragment Shading Rate Attachment (R8_UINT)
    atts[2].sType = VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_2;
    atts[2].format = VK_FORMAT_R8_UINT;
    atts[2].samples = VK_SAMPLE_COUNT_1_BIT;
    atts[2].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    atts[2].storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    atts[2].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    atts[2].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    atts[2].initialLayout = VK_IMAGE_LAYOUT_FRAGMENT_SHADING_RATE_ATTACHMENT_OPTIMAL_KHR;
    atts[2].finalLayout = VK_IMAGE_LAYOUT_FRAGMENT_SHADING_RATE_ATTACHMENT_OPTIMAL_KHR;

    VkAttachmentReference2 colorRef{VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2};
    colorRef.attachment = 0; colorRef.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL; colorRef.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    VkAttachmentReference2 depthRef{VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2};
    depthRef.attachment = 1; depthRef.layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL; depthRef.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
    VkAttachmentReference2 vrsRef{VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2};
    vrsRef.attachment = 2; vrsRef.layout = VK_IMAGE_LAYOUT_FRAGMENT_SHADING_RATE_ATTACHMENT_OPTIMAL_KHR; vrsRef.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;

    VkFragmentShadingRateAttachmentInfoKHR vrsInfo{VK_STRUCTURE_TYPE_FRAGMENT_SHADING_RATE_ATTACHMENT_INFO_KHR};
    vrsInfo.pFragmentShadingRateAttachment = &vrsRef;
    vrsInfo.shadingRateAttachmentTexelSize = vrsTexelSize;

    VkSubpassDescription2 sub{VK_STRUCTURE_TYPE_SUBPASS_DESCRIPTION_2};
    sub.pNext = &vrsInfo;
    sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sub.colorAttachmentCount = 1; sub.pColorAttachments = &colorRef;
    sub.pDepthStencilAttachment = &depthRef;

    VkSubpassDependency2 deps[2]{};
    deps[0].sType = VK_STRUCTURE_TYPE_SUBPASS_DEPENDENCY_2;
    deps[0].srcSubpass = VK_SUBPASS_EXTERNAL; deps[0].dstSubpass = 0;
    deps[0].srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;
    deps[0].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADING_RATE_ATTACHMENT_BIT_KHR | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    deps[0].srcAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
    deps[0].dstAccessMask = VK_ACCESS_FRAGMENT_SHADING_RATE_ATTACHMENT_READ_BIT_KHR | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;

    deps[1].sType = VK_STRUCTURE_TYPE_SUBPASS_DEPENDENCY_2;
    deps[1].srcSubpass = 0; deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
    deps[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    deps[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    deps[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT;

    VkRenderPassCreateInfo2 rpci{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO_2};
    rpci.attachmentCount = 3; rpci.pAttachments = atts;
    rpci.subpassCount = 1; rpci.pSubpasses = &sub;
    rpci.dependencyCount = 2; rpci.pDependencies = deps;

    VkRenderPass rp = VK_NULL_HANDLE;
    VkResult r = fnCreateRenderPass2(device, &rpci, nullptr, &rp);
    if (r != VK_SUCCESS) {
        APEX_LOGW("vkCreateRenderPass2 with VRS attachment failed (%d); falling back to standard RenderPass", (int)r);
        vrsAttachmentSupported = false;
        return createRenderPass(colorFmt, true, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                depthF, true, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
                                clearColor, clearDepth, colorInit, depthInit);
    }
    return rp;
}

VkPipeline VkContext::createPipeline(const PlatformIO& io, const PipelineDesc& desc) {
    VkShaderModule vm = loadShaderModule(io, desc.vertSpv);
    VkShaderModule fm = desc.fragSpv ? loadShaderModule(io, desc.fragSpv) : VK_NULL_HANDLE;
    if (!vm) return VK_NULL_HANDLE;

    VkPipelineShaderStageCreateInfo stages[2]{};
    uint32_t stageCount = 1;
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vm;
    stages[0].pName = "main";
    if (fm) {
        stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
        stages[1].module = fm;
        stages[1].pName = "main";
        stageCount = 2;
    }

    std::vector<VkVertexInputBindingDescription> binds;
    std::vector<VkVertexInputAttributeDescription> attrs;
    if (desc.vertexLayout == VertexLayout::Mesh3D || desc.vertexLayout == VertexLayout::Instanced3D) {
        binds.push_back({0, sizeof(QuantVertex), VK_VERTEX_INPUT_RATE_VERTEX});
        attrs.push_back({0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(QuantVertex, px)});
        attrs.push_back({1, 0, VK_FORMAT_R8G8B8A8_SNORM,   offsetof(QuantVertex, nx)});
        attrs.push_back({2, 0, VK_FORMAT_R16G16_SFLOAT,    offsetof(QuantVertex, u_h)});
        attrs.push_back({3, 0, VK_FORMAT_R8G8B8A8_UNORM,   offsetof(QuantVertex, r)});
        if (desc.vertexLayout == VertexLayout::Instanced3D) {
            binds.push_back({1, sizeof(InstanceData), VK_VERTEX_INPUT_RATE_INSTANCE});
            attrs.push_back({4, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 0});
            attrs.push_back({5, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 16});
        }
    } else if (desc.vertexLayout == VertexLayout::UI2D) {
        // UIVertex: pos(2), uv(2), color(4), params(4), extra(4) = 64 bytes
        binds.push_back({0, 64, VK_VERTEX_INPUT_RATE_VERTEX});
        attrs.push_back({0, 0, VK_FORMAT_R32G32_SFLOAT,       0});
        attrs.push_back({1, 0, VK_FORMAT_R32G32_SFLOAT,       8});
        attrs.push_back({2, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 16});
        attrs.push_back({3, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 32});
        attrs.push_back({4, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 48});
    }

    VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    vi.vertexBindingDescriptionCount = (uint32_t)binds.size();
    vi.pVertexBindingDescriptions = binds.data();
    vi.vertexAttributeDescriptionCount = (uint32_t)attrs.size();
    vi.pVertexAttributeDescriptions = attrs.data();

    VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

    VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    vp.viewportCount = 1; vp.scissorCount = 1;

    VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.cullMode = desc.cullMode;
    rs.frontFace = desc.frontFace;
    rs.lineWidth = 1.0f;
    rs.depthBiasEnable = desc.depthBias ? VK_TRUE : VK_FALSE;
    rs.depthBiasConstantFactor = desc.depthBiasConstant;
    rs.depthBiasSlopeFactor = desc.depthBiasSlope;

    VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    ds.depthTestEnable = desc.depthTest ? VK_TRUE : VK_FALSE;
    ds.depthWriteEnable = desc.depthWrite ? VK_TRUE : VK_FALSE;
    ds.depthCompareOp = desc.depthOp;

    VkPipelineColorBlendAttachmentState cba{};
    cba.colorWriteMask = desc.colorWrite
        ? (VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT) : 0;
    if (desc.blend == BlendMode::Alpha) {
        cba.blendEnable = VK_TRUE;
        cba.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
        cba.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        cba.colorBlendOp = VK_BLEND_OP_ADD;
        cba.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        cba.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        cba.alphaBlendOp = VK_BLEND_OP_ADD;
    } else if (desc.blend == BlendMode::Additive) {
        cba.blendEnable = VK_TRUE;
        cba.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
        cba.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
        cba.colorBlendOp = VK_BLEND_OP_ADD;
        cba.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        cba.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        cba.alphaBlendOp = VK_BLEND_OP_ADD;
    } else if (desc.blend == BlendMode::PremultAlpha) {
        cba.blendEnable = VK_TRUE;
        cba.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
        cba.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        cba.colorBlendOp = VK_BLEND_OP_ADD;
        cba.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        cba.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        cba.alphaBlendOp = VK_BLEND_OP_ADD;
    }

    VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    cb.attachmentCount = desc.colorWrite ? 1 : 0;
    cb.pAttachments = desc.colorWrite ? &cba : nullptr;

    VkDynamicState dyns[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dy{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dy.dynamicStateCount = 2; dy.pDynamicStates = dyns;

    VkGraphicsPipelineCreateInfo pci{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    pci.stageCount = stageCount;
    pci.pStages = stages;
    pci.pVertexInputState = &vi;
    pci.pInputAssemblyState = &ia;
    pci.pViewportState = &vp;
    pci.pRasterizationState = &rs;
    pci.pMultisampleState = &ms;
    pci.pDepthStencilState = &ds;
    pci.pColorBlendState = &cb;
    pci.pDynamicState = &dy;
    pci.layout = desc.layout;
    pci.renderPass = desc.renderPass;

    VkPipeline pipe = VK_NULL_HANDLE;
    VkResult r = vkCreateGraphicsPipelines(device, pipelineCache, 1, &pci, nullptr, &pipe);
    if (r != VK_SUCCESS) APEX_LOGE("vkCreateGraphicsPipelines failed (%s): %d", desc.vertSpv, (int)r);
    vkDestroyShaderModule(device, vm, nullptr);
    if (fm) vkDestroyShaderModule(device, fm, nullptr);
    return pipe;
}

VkPipeline VkContext::createComputePipeline(const PlatformIO& io, const char* compSpv, VkPipelineLayout layout) {
    VkShaderModule cm = loadShaderModule(io, compSpv);
    if (!cm) return VK_NULL_HANDLE;
    VkPipelineShaderStageCreateInfo st{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
    st.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    st.module = cm;
    st.pName = "main";
    VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    ci.stage = st;
    ci.layout = layout;
    VkPipeline pipe = VK_NULL_HANDLE;
    VkResult r = vkCreateComputePipelines(device, pipelineCache, 1, &ci, nullptr, &pipe);
    if (r != VK_SUCCESS) APEX_LOGE("vkCreateComputePipelines failed (%s): %d", compSpv, (int)r);
    vkDestroyShaderModule(device, cm, nullptr);
    return pipe;
}

bool VkContext::beginFrame(uint32_t& outImageIdx) {
    vkWaitForFences(device, 1, &inFlightFences[frameIdx], VK_TRUE, UINT64_MAX);
    if (headless) {
        outImageIdx = 0;
    } else {
        VkResult r = vkAcquireNextImageKHR(device, swapchain, UINT64_MAX, imgAvailSem[frameIdx], VK_NULL_HANDLE, &outImageIdx);
        if (r == VK_ERROR_OUT_OF_DATE_KHR) return false;
        if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) return false;
    }
    vkResetFences(device, 1, &inFlightFences[frameIdx]);
    vkResetCommandBuffer(cmds[frameIdx], 0);
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    vkBeginCommandBuffer(cmds[frameIdx], &bi);
    return true;
}

bool VkContext::endFrame(uint32_t imageIdx, uint64_t desiredPresentTimeNs) {
    vkEndCommandBuffer(cmds[frameIdx]);
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmds[frameIdx];
    VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    if (!headless) {
        si.waitSemaphoreCount = 1;
        si.pWaitSemaphores = &imgAvailSem[frameIdx];
        si.pWaitDstStageMask = &waitStage;
        si.signalSemaphoreCount = 1;
        si.pSignalSemaphores = &renderDoneSem[frameIdx];
    }
    VkResult r = vkQueueSubmit(graphicsQueue, 1, &si, inFlightFences[frameIdx]);
    if (r != VK_SUCCESS) return false;
    if (headless) {
        vkWaitForFences(device, 1, &inFlightFences[frameIdx], VK_TRUE, UINT64_MAX);
        frameIdx = (frameIdx + 1) % kMaxFramesInFlight;
        return true;
    }
    VkPresentInfoKHR pi{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    pi.waitSemaphoreCount = 1;
    pi.pWaitSemaphores = &renderDoneSem[frameIdx];
    pi.swapchainCount = 1;
    pi.pSwapchains = &swapchain;
    pi.pImageIndices = &imageIdx;
    VkPresentTimeGOOGLE pt{};
    VkPresentTimesInfoGOOGLE pti{VK_STRUCTURE_TYPE_PRESENT_TIMES_INFO_GOOGLE};
    if (displayTimingSupported && vrrEnabled && desiredPresentTimeNs > 0) {
        pt.presentID = nextPresentId++;
        pt.desiredPresentTime = desiredPresentTimeNs;
        pti.swapchainCount = 1;
        pti.pTimes = &pt;
        pi.pNext = &pti;
    }
    r = vkQueuePresentKHR(graphicsQueue, &pi);
    frameIdx = (frameIdx + 1) % kMaxFramesInFlight;
    // On Android landscape (IDENTITY preTransform), VK_SUBOPTIMAL_KHR fires every present;
    // only rebuild swapchain on true VK_ERROR_OUT_OF_DATE_KHR or window resize!
    return r != VK_ERROR_OUT_OF_DATE_KHR;
}

bool VkContext::readbackHeadlessRGBA(std::vector<uint8_t>& outPixels) {
    if (!headless) return false;
    uint32_t w = swapExtent.width, h = swapExtent.height;
    VkDeviceSize sz = (VkDeviceSize)w * h * 4;
    GpuBuffer dst = createBuffer(sz, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, true);
    VkCommandBuffer cmd = beginOneShot();
    transitionImage(cmd, headlessTarget.image, VK_IMAGE_ASPECT_COLOR_BIT,
                    VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    VkBufferImageCopy region{};
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageExtent = {w, h, 1};
    vkCmdCopyImageToBuffer(cmd, headlessTarget.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst.buffer, 1, &region);
    transitionImage(cmd, headlessTarget.image, VK_IMAGE_ASPECT_COLOR_BIT,
                    VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    endOneShot(cmd);
    outPixels.resize(sz);
    std::memcpy(outPixels.data(), dst.mapped, sz);
    destroyBuffer(dst);
    return true;
}

// Minimal dependency-free valid PNG writer (uncompressed zlib stored blocks + CRC32 + Adler32)
static uint32_t crc32Update(uint32_t crc, const uint8_t* data, size_t len) {
    for (size_t i = 0; i < len; ++i) {
        crc ^= data[i];
        for (int k = 0; k < 8; ++k) crc = (crc >> 1) ^ (0xEDB88320u & (-(int)(crc & 1)));
    }
    return crc;
}
static void writeBE32(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back((v >> 24) & 0xFF); out.push_back((v >> 16) & 0xFF);
    out.push_back((v >> 8) & 0xFF);  out.push_back(v & 0xFF);
}
static void writeChunk(std::vector<uint8_t>& out, const char type[4], const std::vector<uint8_t>& payload) {
    writeBE32(out, (uint32_t)payload.size());
    size_t start = out.size();
    out.insert(out.end(), type, type + 4);
    out.insert(out.end(), payload.begin(), payload.end());
    uint32_t crc = ~crc32Update(0xFFFFFFFFu, out.data() + start, out.size() - start);
    writeBE32(out, crc);
}
bool VkContext::readbackImageRGBA(VkImage img, uint32_t w, uint32_t h, VkImageLayout currLayout, VkFormat fmt, std::vector<uint8_t>& outPixels) {
    if (!img || w == 0 || h == 0) return false;
    vkDeviceWaitIdle(device);
    VkDeviceSize sz = (VkDeviceSize)w * h * 4;
    GpuBuffer dst = createBuffer(sz, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, true);
    if (!dst.buffer || !dst.mapped) { destroyBuffer(dst); return false; }
    VkCommandBuffer cmd = beginOneShot();
    transitionImage(cmd, img, VK_IMAGE_ASPECT_COLOR_BIT, currLayout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    VkBufferImageCopy reg{};
    reg.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    reg.imageExtent = {w, h, 1};
    vkCmdCopyImageToBuffer(cmd, img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst.buffer, 1, &reg);
    transitionImage(cmd, img, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, currLayout);
    endOneShot(cmd);
    outPixels.resize(sz);
    std::memcpy(outPixels.data(), dst.mapped, sz);
    destroyBuffer(dst);
    // Swizzle BGRA -> RGBA if swapchain uses BGRA8
    if (fmt == VK_FORMAT_B8G8R8A8_UNORM || fmt == VK_FORMAT_B8G8R8A8_SRGB) {
        for (size_t i = 0; i < sz; i += 4) std::swap(outPixels[i + 0], outPixels[i + 2]);
    }
    return true;
}

void VkContext::encodeSimplePNG(const uint8_t* rgba, uint32_t w, uint32_t h, std::vector<uint8_t>& outPng) {
    std::vector<uint8_t> raw;
    raw.reserve((size_t)(w * 4 + 1) * h);
    for (uint32_t y = 0; y < h; ++y) {
        raw.push_back(0); // filter none
        raw.insert(raw.end(), rgba + (size_t)y * w * 4, rgba + (size_t)(y + 1) * w * 4);
    }
    std::vector<uint8_t> zdata;
    zdata.reserve(raw.size() + 64);
    zdata.push_back(0x78); zdata.push_back(0x01); // zlib header
    size_t off = 0;
    while (off < raw.size()) {
        size_t blk = std::min<size_t>(65535, raw.size() - off);
        bool last = (off + blk == raw.size());
        zdata.push_back(last ? 0x01 : 0x00);
        zdata.push_back(blk & 0xFF); zdata.push_back((blk >> 8) & 0xFF);
        uint16_t nlen = (uint16_t)(~blk);
        zdata.push_back(nlen & 0xFF); zdata.push_back((nlen >> 8) & 0xFF);
        zdata.insert(zdata.end(), raw.begin() + off, raw.begin() + off + blk);
        off += blk;
    }
    uint32_t s1 = 1, s2 = 0;
    for (uint8_t b : raw) { s1 = (s1 + b) % 65521; s2 = (s2 + s1) % 65521; }
    writeBE32(zdata, (s2 << 16) | s1);

    outPng = {0x89,'P','N','G',0x0D,0x0A,0x1A,0x0A};
    std::vector<uint8_t> ihdr;
    writeBE32(ihdr, w); writeBE32(ihdr, h);
    ihdr.push_back(8); ihdr.push_back(6); ihdr.push_back(0); ihdr.push_back(0); ihdr.push_back(0);
    writeChunk(outPng, "IHDR", ihdr);
    writeChunk(outPng, "IDAT", zdata);
    writeChunk(outPng, "IEND", {});
}

bool VkContext::writeSimplePNG(const std::string& path, const uint8_t* rgba, uint32_t w, uint32_t h) {
    std::vector<uint8_t> png;
    encodeSimplePNG(rgba, w, h, png);
    std::ofstream ofs(path, std::ios::binary);
    if (!ofs.is_open()) return false;
    ofs.write(reinterpret_cast<const char*>(png.data()), png.size());
    return ofs.good();
}

} // namespace apex
