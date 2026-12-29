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
    const bool has11 = (apiMaj > 1) || (apiMin >= 1);
    const bool has12 = (apiMaj > 1) || (apiMin >= 2);
    const bool has13 = (apiMaj > 1) || (apiMin >= 3);

    std::string drvName = p.deviceName;
    std::string drvInfo;
    uint32_t driverId = 0;
#ifdef VK_VERSION_1_2
    VkPhysicalDeviceVulkan11Properties p11{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_PROPERTIES};
    VkPhysicalDeviceVulkan12Properties p12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_PROPERTIES};
#endif
#ifdef VK_VERSION_1_3
    VkPhysicalDeviceVulkan13Properties p13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_PROPERTIES};
#endif
    if (fnProps2 && has12) {
        VkPhysicalDeviceProperties2 p2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
#ifdef VK_VERSION_1_2
        p2.pNext = &p11;
        p11.pNext = &p12;
#ifdef VK_VERSION_1_3
        if (has13) p12.pNext = &p13;
#endif
#endif
        fnProps2(physicalDevice, &p2);
#ifdef VK_VERSION_1_2
        if (p12.driverName[0]) drvName = p12.driverName;
        if (p12.driverInfo[0]) drvInfo = p12.driverInfo;
        driverId = (uint32_t)p12.driverID;
#endif
    }

    VkPhysicalDeviceFeatures f{};
#ifdef VK_VERSION_1_2
    VkPhysicalDeviceVulkan11Features f11{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES};
    VkPhysicalDeviceVulkan12Features f12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
#endif
#ifdef VK_VERSION_1_3
    VkPhysicalDeviceVulkan13Features f13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
#endif
    if (fnFeats2) {
        VkPhysicalDeviceFeatures2 f2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
#ifdef VK_VERSION_1_2
        if (has12) {
            f2.pNext = &f11;
            f11.pNext = &f12;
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

    VkPhysicalDeviceMemoryProperties memP{};
    vkGetPhysicalDeviceMemoryProperties(physicalDevice, &memP);

    uint32_t extCnt = 0;
    vkEnumerateDeviceExtensionProperties(physicalDevice, nullptr, &extCnt, nullptr);
    std::vector<VkExtensionProperties> exts(extCnt);
    if (extCnt > 0) vkEnumerateDeviceExtensionProperties(physicalDevice, nullptr, &extCnt, exts.data());

    uint32_t iExtCnt = 0;
    vkEnumerateInstanceExtensionProperties(nullptr, &iExtCnt, nullptr);
    std::vector<VkExtensionProperties> iExts(iExtCnt);
    if (iExtCnt > 0) vkEnumerateInstanceExtensionProperties(nullptr, &iExtCnt, iExts.data());

    uint32_t qCnt = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(physicalDevice, &qCnt, nullptr);
    std::vector<VkQueueFamilyProperties> qps(qCnt);
    if (qCnt > 0) vkGetPhysicalDeviceQueueFamilyProperties(physicalDevice, &qCnt, qps.data());

    auto bstr = [](VkBool32 v) { return v ? "true" : "false"; };
    char apiBuf[32];
    std::snprintf(apiBuf, sizeof(apiBuf), "%u.%u.%u", apiMaj, apiMin, VK_VERSION_PATCH(p.apiVersion));
    const auto& L = p.limits;

    std::ostringstream ss;
    ss << "{\n"
       << "  \"$schema\": \"https://schema.khronos.org/vulkan/profiles-0.8-latest.json#\",\n"
       << "  \"apexExport\": {\n"
       << "    \"deviceName\": \"" << escJson(p.deviceName) << "\",\n"
       << "    \"deviceType\": " << (uint32_t)p.deviceType << ",\n"
       << "    \"apiVersion\": \"" << apiBuf << "\",\n"
       << "    \"vendorID\": " << p.vendorID << ",\n"
       << "    \"deviceID\": " << p.deviceID << ",\n"
       << "    \"driverVersionRaw\": " << p.driverVersion << ",\n"
       << "    \"driverID\": " << driverId << ",\n"
       << "    \"driverName\": \"" << escJson(drvName) << "\",\n"
       << "    \"driverInfo\": \"" << escJson(drvInfo) << "\",\n"
       << "    \"customDriverActive\": " << (customDriverActive ? "true" : "false") << ",\n"
       << "    \"activeDriverStatus\": \"" << escJson(customDriverStatus) << "\"\n"
       << "  },\n"
       << "  \"capabilities\": {\n"
       << "    \"instance\": {\n"
       << "      \"extensions\": {\n";
    for (size_t i = 0; i < iExts.size(); ++i) {
        ss << "        \"" << escJson(iExts[i].extensionName) << "\": " << iExts[i].specVersion
           << (i + 1 < iExts.size() ? ",\n" : "\n");
    }
    ss << "      }\n    },\n"
       << "    \"device\": {\n"
       << "      \"features\": {\n"
       << "        \"VkPhysicalDeviceFeatures\": {\n"
       << "          \"robustBufferAccess\": " << bstr(f.robustBufferAccess) << ",\n"
       << "          \"fullDrawIndexUint32\": " << bstr(f.fullDrawIndexUint32) << ",\n"
       << "          \"imageCubeArray\": " << bstr(f.imageCubeArray) << ",\n"
       << "          \"independentBlend\": " << bstr(f.independentBlend) << ",\n"
       << "          \"geometryShader\": " << bstr(f.geometryShader) << ",\n"
       << "          \"tessellationShader\": " << bstr(f.tessellationShader) << ",\n"
       << "          \"sampleRateShading\": " << bstr(f.sampleRateShading) << ",\n"
       << "          \"dualSrcBlend\": " << bstr(f.dualSrcBlend) << ",\n"
       << "          \"logicOp\": " << bstr(f.logicOp) << ",\n"
       << "          \"multiDrawIndirect\": " << bstr(f.multiDrawIndirect) << ",\n"
       << "          \"drawIndirectFirstInstance\": " << bstr(f.drawIndirectFirstInstance) << ",\n"
       << "          \"depthClamp\": " << bstr(f.depthClamp) << ",\n"
       << "          \"depthBiasClamp\": " << bstr(f.depthBiasClamp) << ",\n"
       << "          \"fillModeNonSolid\": " << bstr(f.fillModeNonSolid) << ",\n"
       << "          \"depthBounds\": " << bstr(f.depthBounds) << ",\n"
       << "          \"wideLines\": " << bstr(f.wideLines) << ",\n"
       << "          \"largePoints\": " << bstr(f.largePoints) << ",\n"
       << "          \"alphaToOne\": " << bstr(f.alphaToOne) << ",\n"
       << "          \"multiViewport\": " << bstr(f.multiViewport) << ",\n"
       << "          \"samplerAnisotropy\": " << bstr(f.samplerAnisotropy) << ",\n"
       << "          \"textureCompressionETC2\": " << bstr(f.textureCompressionETC2) << ",\n"
       << "          \"textureCompressionASTC_LDR\": " << bstr(f.textureCompressionASTC_LDR) << ",\n"
       << "          \"textureCompressionBC\": " << bstr(f.textureCompressionBC) << ",\n"
       << "          \"occlusionQueryPrecise\": " << bstr(f.occlusionQueryPrecise) << ",\n"
       << "          \"pipelineStatisticsQuery\": " << bstr(f.pipelineStatisticsQuery) << ",\n"
       << "          \"vertexPipelineStoresAndAtomics\": " << bstr(f.vertexPipelineStoresAndAtomics) << ",\n"
       << "          \"fragmentStoresAndAtomics\": " << bstr(f.fragmentStoresAndAtomics) << ",\n"
       << "          \"shaderTessellationAndGeometryPointSize\": " << bstr(f.shaderTessellationAndGeometryPointSize) << ",\n"
       << "          \"shaderImageGatherExtended\": " << bstr(f.shaderImageGatherExtended) << ",\n"
       << "          \"shaderStorageImageExtendedFormats\": " << bstr(f.shaderStorageImageExtendedFormats) << ",\n"
       << "          \"shaderStorageImageMultisample\": " << bstr(f.shaderStorageImageMultisample) << ",\n"
       << "          \"shaderStorageImageReadWithoutFormat\": " << bstr(f.shaderStorageImageReadWithoutFormat) << ",\n"
       << "          \"shaderStorageImageWriteWithoutFormat\": " << bstr(f.shaderStorageImageWriteWithoutFormat) << ",\n"
       << "          \"shaderUniformBufferArrayDynamicIndexing\": " << bstr(f.shaderUniformBufferArrayDynamicIndexing) << ",\n"
       << "          \"shaderSampledImageArrayDynamicIndexing\": " << bstr(f.shaderSampledImageArrayDynamicIndexing) << ",\n"
       << "          \"shaderStorageBufferArrayDynamicIndexing\": " << bstr(f.shaderStorageBufferArrayDynamicIndexing) << ",\n"
       << "          \"shaderStorageImageArrayDynamicIndexing\": " << bstr(f.shaderStorageImageArrayDynamicIndexing) << ",\n"
       << "          \"shaderClipDistance\": " << bstr(f.shaderClipDistance) << ",\n"
       << "          \"shaderCullDistance\": " << bstr(f.shaderCullDistance) << ",\n"
       << "          \"shaderFloat64\": " << bstr(f.shaderFloat64) << ",\n"
       << "          \"shaderInt64\": " << bstr(f.shaderInt64) << ",\n"
       << "          \"shaderInt16\": " << bstr(f.shaderInt16) << ",\n"
       << "          \"shaderResourceResidency\": " << bstr(f.shaderResourceResidency) << ",\n"
       << "          \"shaderResourceMinLod\": " << bstr(f.shaderResourceMinLod) << ",\n"
       << "          \"sparseBinding\": " << bstr(f.sparseBinding) << ",\n"
       << "          \"sparseResidencyBuffer\": " << bstr(f.sparseResidencyBuffer) << ",\n"
       << "          \"sparseResidencyImage2D\": " << bstr(f.sparseResidencyImage2D) << ",\n"
       << "          \"sparseResidencyImage3D\": " << bstr(f.sparseResidencyImage3D) << ",\n"
       << "          \"variableMultisampleRate\": " << bstr(f.variableMultisampleRate) << ",\n"
       << "          \"inheritedQueries\": " << bstr(f.inheritedQueries) << "\n"
       << "        }";
#ifdef VK_VERSION_1_2
    if (fnFeats2 && has12) {
        ss << ",\n        \"VkPhysicalDeviceVulkan11Features\": {\n"
           << "          \"storageBuffer16BitAccess\": " << bstr(f11.storageBuffer16BitAccess) << ",\n"
           << "          \"uniformAndStorageBuffer16BitAccess\": " << bstr(f11.uniformAndStorageBuffer16BitAccess) << ",\n"
           << "          \"storagePushConstant16\": " << bstr(f11.storagePushConstant16) << ",\n"
           << "          \"multiview\": " << bstr(f11.multiview) << ",\n"
           << "          \"variablePointersStorageBuffer\": " << bstr(f11.variablePointersStorageBuffer) << ",\n"
           << "          \"variablePointers\": " << bstr(f11.variablePointers) << ",\n"
           << "          \"samplerYcbcrConversion\": " << bstr(f11.samplerYcbcrConversion) << ",\n"
           << "          \"shaderDrawParameters\": " << bstr(f11.shaderDrawParameters) << "\n"
           << "        }"
           << ",\n        \"VkPhysicalDeviceVulkan12Features\": {\n"
           << "          \"samplerMirrorClampToEdge\": " << bstr(f12.samplerMirrorClampToEdge) << ",\n"
           << "          \"drawIndirectCount\": " << bstr(f12.drawIndirectCount) << ",\n"
           << "          \"storageBuffer8BitAccess\": " << bstr(f12.storageBuffer8BitAccess) << ",\n"
           << "          \"uniformAndStorageBuffer8BitAccess\": " << bstr(f12.uniformAndStorageBuffer8BitAccess) << ",\n"
           << "          \"shaderFloat16\": " << bstr(f12.shaderFloat16) << ",\n"
           << "          \"shaderInt8\": " << bstr(f12.shaderInt8) << ",\n"
           << "          \"descriptorIndexing\": " << bstr(f12.descriptorIndexing) << ",\n"
           << "          \"shaderSampledImageArrayNonUniformIndexing\": " << bstr(f12.shaderSampledImageArrayNonUniformIndexing) << ",\n"
           << "          \"descriptorBindingPartiallyBound\": " << bstr(f12.descriptorBindingPartiallyBound) << ",\n"
           << "          \"descriptorBindingVariableDescriptorCount\": " << bstr(f12.descriptorBindingVariableDescriptorCount) << ",\n"
           << "          \"runtimeDescriptorArray\": " << bstr(f12.runtimeDescriptorArray) << ",\n"
           << "          \"samplerFilterMinmax\": " << bstr(f12.samplerFilterMinmax) << ",\n"
           << "          \"scalarBlockLayout\": " << bstr(f12.scalarBlockLayout) << ",\n"
           << "          \"imagelessFramebuffer\": " << bstr(f12.imagelessFramebuffer) << ",\n"
           << "          \"uniformBufferStandardLayout\": " << bstr(f12.uniformBufferStandardLayout) << ",\n"
           << "          \"shaderSubgroupExtendedTypes\": " << bstr(f12.shaderSubgroupExtendedTypes) << ",\n"
           << "          \"separateDepthStencilLayouts\": " << bstr(f12.separateDepthStencilLayouts) << ",\n"
           << "          \"hostQueryReset\": " << bstr(f12.hostQueryReset) << ",\n"
           << "          \"timelineSemaphore\": " << bstr(f12.timelineSemaphore) << ",\n"
           << "          \"bufferDeviceAddress\": " << bstr(f12.bufferDeviceAddress) << ",\n"
           << "          \"vulkanMemoryModel\": " << bstr(f12.vulkanMemoryModel) << ",\n"
           << "          \"shaderOutputViewportIndex\": " << bstr(f12.shaderOutputViewportIndex) << ",\n"
           << "          \"shaderOutputLayer\": " << bstr(f12.shaderOutputLayer) << "\n"
           << "        }";
    }
#endif
#ifdef VK_VERSION_1_3
    if (fnFeats2 && has13) {
        ss << ",\n        \"VkPhysicalDeviceVulkan13Features\": {\n"
           << "          \"robustImageAccess\": " << bstr(f13.robustImageAccess) << ",\n"
           << "          \"inlineUniformBlock\": " << bstr(f13.inlineUniformBlock) << ",\n"
           << "          \"pipelineCreationCacheControl\": " << bstr(f13.pipelineCreationCacheControl) << ",\n"
           << "          \"privateData\": " << bstr(f13.privateData) << ",\n"
           << "          \"shaderDemoteToHelperInvocation\": " << bstr(f13.shaderDemoteToHelperInvocation) << ",\n"
           << "          \"shaderTerminateInvocation\": " << bstr(f13.shaderTerminateInvocation) << ",\n"
           << "          \"subgroupSizeControl\": " << bstr(f13.subgroupSizeControl) << ",\n"
           << "          \"synchronization2\": " << bstr(f13.synchronization2) << ",\n"
           << "          \"textureCompressionASTC_HDR\": " << bstr(f13.textureCompressionASTC_HDR) << ",\n"
           << "          \"shaderZeroInitializeWorkgroupMemory\": " << bstr(f13.shaderZeroInitializeWorkgroupMemory) << ",\n"
           << "          \"dynamicRendering\": " << bstr(f13.dynamicRendering) << ",\n"
           << "          \"shaderIntegerDotProduct\": " << bstr(f13.shaderIntegerDotProduct) << ",\n"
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
       << "        \"driverInfo\": \"" << escJson(drvInfo) << "\",\n";
#ifdef VK_VERSION_1_2
    if (fnProps2 && has12) {
        ss << "        \"subgroupProperties\": {\n"
           << "          \"subgroupSize\": " << p11.subgroupSize << ",\n"
           << "          \"subgroupSupportedStages\": " << p11.subgroupSupportedStages << ",\n"
           << "          \"subgroupSupportedOperations\": " << p11.subgroupSupportedOperations << ",\n"
           << "          \"subgroupQuadOperationsInAllStages\": " << bstr(p11.subgroupQuadOperationsInAllStages) << ",\n"
           << "          \"maxMultiviewViewCount\": " << p11.maxMultiviewViewCount << ",\n"
           << "          \"maxPerSetDescriptors\": " << p11.maxPerSetDescriptors << ",\n"
           << "          \"maxMemoryAllocationSize\": " << (unsigned long long)p11.maxMemoryAllocationSize << "\n"
           << "        },\n"
           << "        \"vulkan12Properties\": {\n"
           << "          \"conformanceVersion\": \"" << (int)p12.conformanceVersion.major << "." << (int)p12.conformanceVersion.minor << "." << (int)p12.conformanceVersion.subminor << "." << (int)p12.conformanceVersion.patch << "\",\n"
           << "          \"maxUpdateAfterBindDescriptorsInAllPools\": " << p12.maxUpdateAfterBindDescriptorsInAllPools << ",\n"
           << "          \"shaderSignedZeroInfNanPreserveFloat16\": " << bstr(p12.shaderSignedZeroInfNanPreserveFloat16) << ",\n"
           << "          \"shaderDenormFlushToZeroFloat16\": " << bstr(p12.shaderDenormFlushToZeroFloat16) << ",\n"
           << "          \"filterMinmaxSingleComponentFormats\": " << bstr(p12.filterMinmaxSingleComponentFormats) << "\n"
           << "        },\n";
    }
#endif
#ifdef VK_VERSION_1_3
    if (fnProps2 && has13) {
        ss << "        \"vulkan13Properties\": {\n"
           << "          \"minSubgroupSize\": " << p13.minSubgroupSize << ",\n"
           << "          \"maxSubgroupSize\": " << p13.maxSubgroupSize << ",\n"
           << "          \"maxComputeWorkgroupSubgroups\": " << p13.maxComputeWorkgroupSubgroups << ",\n"
           << "          \"maxInlineUniformBlockSize\": " << p13.maxInlineUniformBlockSize << ",\n"
           << "          \"maxBufferSize\": " << (unsigned long long)p13.maxBufferSize << "\n"
           << "        },\n";
    }
#endif
    ss << "        \"limits\": {\n"
       << "          \"maxImageDimension1D\": " << L.maxImageDimension1D << ",\n"
       << "          \"maxImageDimension2D\": " << L.maxImageDimension2D << ",\n"
       << "          \"maxImageDimension3D\": " << L.maxImageDimension3D << ",\n"
       << "          \"maxImageDimensionCube\": " << L.maxImageDimensionCube << ",\n"
       << "          \"maxImageArrayLayers\": " << L.maxImageArrayLayers << ",\n"
       << "          \"maxTexelBufferElements\": " << L.maxTexelBufferElements << ",\n"
       << "          \"maxUniformBufferRange\": " << L.maxUniformBufferRange << ",\n"
       << "          \"maxStorageBufferRange\": " << L.maxStorageBufferRange << ",\n"
       << "          \"maxPushConstantsSize\": " << L.maxPushConstantsSize << ",\n"
       << "          \"maxMemoryAllocationCount\": " << L.maxMemoryAllocationCount << ",\n"
       << "          \"maxSamplerAllocationCount\": " << L.maxSamplerAllocationCount << ",\n"
       << "          \"bufferImageGranularity\": " << (unsigned long long)L.bufferImageGranularity << ",\n"
       << "          \"maxBoundDescriptorSets\": " << L.maxBoundDescriptorSets << ",\n"
       << "          \"maxPerStageDescriptorSamplers\": " << L.maxPerStageDescriptorSamplers << ",\n"
       << "          \"maxPerStageDescriptorUniformBuffers\": " << L.maxPerStageDescriptorUniformBuffers << ",\n"
       << "          \"maxPerStageDescriptorStorageBuffers\": " << L.maxPerStageDescriptorStorageBuffers << ",\n"
       << "          \"maxPerStageDescriptorSampledImages\": " << L.maxPerStageDescriptorSampledImages << ",\n"
       << "          \"maxPerStageDescriptorStorageImages\": " << L.maxPerStageDescriptorStorageImages << ",\n"
       << "          \"maxPerStageResources\": " << L.maxPerStageResources << ",\n"
       << "          \"maxDescriptorSetSamplers\": " << L.maxDescriptorSetSamplers << ",\n"
       << "          \"maxDescriptorSetUniformBuffers\": " << L.maxDescriptorSetUniformBuffers << ",\n"
       << "          \"maxDescriptorSetStorageBuffers\": " << L.maxDescriptorSetStorageBuffers << ",\n"
       << "          \"maxDescriptorSetSampledImages\": " << L.maxDescriptorSetSampledImages << ",\n"
       << "          \"maxDescriptorSetStorageImages\": " << L.maxDescriptorSetStorageImages << ",\n"
       << "          \"maxVertexInputAttributes\": " << L.maxVertexInputAttributes << ",\n"
       << "          \"maxVertexInputBindings\": " << L.maxVertexInputBindings << ",\n"
       << "          \"maxVertexInputAttributeOffset\": " << L.maxVertexInputAttributeOffset << ",\n"
       << "          \"maxVertexInputBindingStride\": " << L.maxVertexInputBindingStride << ",\n"
       << "          \"maxVertexOutputComponents\": " << L.maxVertexOutputComponents << ",\n"
       << "          \"maxFragmentInputComponents\": " << L.maxFragmentInputComponents << ",\n"
       << "          \"maxFragmentOutputAttachments\": " << L.maxFragmentOutputAttachments << ",\n"
       << "          \"maxFragmentCombinedOutputResources\": " << L.maxFragmentCombinedOutputResources << ",\n"
       << "          \"maxComputeSharedMemorySize\": " << L.maxComputeSharedMemorySize << ",\n"
       << "          \"maxComputeWorkGroupCount\": [" << L.maxComputeWorkGroupCount[0] << ", " << L.maxComputeWorkGroupCount[1] << ", " << L.maxComputeWorkGroupCount[2] << "],\n"
       << "          \"maxComputeWorkGroupInvocations\": " << L.maxComputeWorkGroupInvocations << ",\n"
       << "          \"maxComputeWorkGroupSize\": [" << L.maxComputeWorkGroupSize[0] << ", " << L.maxComputeWorkGroupSize[1] << ", " << L.maxComputeWorkGroupSize[2] << "],\n"
       << "          \"subPixelPrecisionBits\": " << L.subPixelPrecisionBits << ",\n"
       << "          \"maxDrawIndexedIndexValue\": " << L.maxDrawIndexedIndexValue << ",\n"
       << "          \"maxDrawIndirectCount\": " << L.maxDrawIndirectCount << ",\n"
       << "          \"maxSamplerLodBias\": " << L.maxSamplerLodBias << ",\n"
       << "          \"maxSamplerAnisotropy\": " << L.maxSamplerAnisotropy << ",\n"
       << "          \"maxViewports\": " << L.maxViewports << ",\n"
       << "          \"maxViewportDimensions\": [" << L.maxViewportDimensions[0] << ", " << L.maxViewportDimensions[1] << "],\n"
       << "          \"minMemoryMapAlignment\": " << (unsigned long long)L.minMemoryMapAlignment << ",\n"
       << "          \"minUniformBufferOffsetAlignment\": " << (unsigned long long)L.minUniformBufferOffsetAlignment << ",\n"
       << "          \"minStorageBufferOffsetAlignment\": " << (unsigned long long)L.minStorageBufferOffsetAlignment << ",\n"
       << "          \"maxFramebufferWidth\": " << L.maxFramebufferWidth << ",\n"
       << "          \"maxFramebufferHeight\": " << L.maxFramebufferHeight << ",\n"
       << "          \"maxFramebufferLayers\": " << L.maxFramebufferLayers << ",\n"
       << "          \"framebufferColorSampleCounts\": " << L.framebufferColorSampleCounts << ",\n"
       << "          \"framebufferDepthSampleCounts\": " << L.framebufferDepthSampleCounts << ",\n"
       << "          \"maxColorAttachments\": " << L.maxColorAttachments << ",\n"
       << "          \"timestampComputeAndGraphics\": " << bstr(L.timestampComputeAndGraphics) << ",\n"
       << "          \"timestampPeriod\": " << L.timestampPeriod << ",\n"
       << "          \"nonCoherentAtomSize\": " << (unsigned long long)L.nonCoherentAtomSize << "\n"
       << "        }\n"
       << "      },\n"
       << "      \"memory\": {\n"
       << "        \"heaps\": [\n";
    for (uint32_t i = 0; i < memP.memoryHeapCount; ++i) {
        ss << "          { \"sizeMB\": " << (unsigned long long)(memP.memoryHeaps[i].size / (1024ULL * 1024ULL))
           << ", \"sizeBytes\": " << (unsigned long long)memP.memoryHeaps[i].size
           << ", \"flags\": " << memP.memoryHeaps[i].flags << " }"
           << (i + 1 < memP.memoryHeapCount ? ",\n" : "\n");
    }
    ss << "        ],\n        \"types\": [\n";
    for (uint32_t i = 0; i < memP.memoryTypeCount; ++i) {
        ss << "          { \"heapIndex\": " << memP.memoryTypes[i].heapIndex
           << ", \"propertyFlags\": " << memP.memoryTypes[i].propertyFlags << " }"
           << (i + 1 < memP.memoryTypeCount ? ",\n" : "\n");
    }
    ss << "        ]\n      },\n"
       << "      \"queueFamiliesProperties\": [\n";
    for (size_t i = 0; i < qps.size(); ++i) {
        ss << "        { \"queueFlags\": " << qps[i].queueFlags
           << ", \"queueCount\": " << qps[i].queueCount
           << ", \"timestampValidBits\": " << qps[i].timestampValidBits << " }"
           << (i + 1 < qps.size() ? ",\n" : "\n");
    }
    ss << "      ],\n"
       << "      \"formats\": {\n";
    struct FmtEntry { VkFormat fmt; const char* name; };
    static const FmtEntry kFmts[] = {
        {VK_FORMAT_R8_UNORM, "R8_UNORM"}, {VK_FORMAT_R8G8_UNORM, "R8G8_UNORM"},
        {VK_FORMAT_R8G8B8A8_UNORM, "R8G8B8A8_UNORM"}, {VK_FORMAT_R8G8B8A8_SRGB, "R8G8B8A8_SRGB"},
        {VK_FORMAT_B8G8R8A8_UNORM, "B8G8R8A8_UNORM"}, {VK_FORMAT_A2B10G10R10_UNORM_PACK32, "A2B10G10R10_UNORM"},
        {VK_FORMAT_R16_SFLOAT, "R16_SFLOAT"}, {VK_FORMAT_R16G16_SFLOAT, "R16G16_SFLOAT"},
        {VK_FORMAT_R16G16B16A16_SFLOAT, "R16G16B16A16_SFLOAT"}, {VK_FORMAT_B10G11R11_UFLOAT_PACK32, "B10G11R11_UFLOAT"},
        {VK_FORMAT_R32_SFLOAT, "R32_SFLOAT"}, {VK_FORMAT_R32G32B32A32_SFLOAT, "R32G32B32A32_SFLOAT"},
        {VK_FORMAT_D16_UNORM, "D16_UNORM"}, {VK_FORMAT_D24_UNORM_S8_UINT, "D24_UNORM_S8_UINT"},
        {VK_FORMAT_D32_SFLOAT, "D32_SFLOAT"}, {VK_FORMAT_D32_SFLOAT_S8_UINT, "D32_SFLOAT_S8_UINT"},
        {VK_FORMAT_ETC2_R8G8B8_UNORM_BLOCK, "ETC2_RGB8_UNORM"}, {VK_FORMAT_ETC2_R8G8B8A8_UNORM_BLOCK, "ETC2_RGBA8_UNORM"},
        {VK_FORMAT_ASTC_4x4_UNORM_BLOCK, "ASTC_4x4_UNORM"}, {VK_FORMAT_ASTC_4x4_SRGB_BLOCK, "ASTC_4x4_SRGB"},
        {VK_FORMAT_ASTC_6x6_UNORM_BLOCK, "ASTC_6x6_UNORM"}, {VK_FORMAT_ASTC_8x8_UNORM_BLOCK, "ASTC_8x8_UNORM"},
        {VK_FORMAT_BC1_RGB_UNORM_BLOCK, "BC1_RGB_UNORM"}, {VK_FORMAT_BC3_UNORM_BLOCK, "BC3_UNORM"},
        {VK_FORMAT_BC7_UNORM_BLOCK, "BC7_UNORM"}
    };
    const size_t nFmts = sizeof(kFmts) / sizeof(kFmts[0]);
    for (size_t i = 0; i < nFmts; ++i) {
        VkFormatProperties fp{};
        vkGetPhysicalDeviceFormatProperties(physicalDevice, kFmts[i].fmt, &fp);
        ss << "        \"" << kFmts[i].name << "\": { \"linear\": " << fp.linearTilingFeatures
           << ", \"optimal\": " << fp.optimalTilingFeatures
           << ", \"buffer\": " << fp.bufferFeatures << " }"
           << (i + 1 < nFmts ? ",\n" : "\n");
    }
    ss << "      },\n"
       << "      \"extensions\": {\n";
    for (size_t i = 0; i < exts.size(); ++i) {
        ss << "        \"" << escJson(exts[i].extensionName) << "\": " << exts[i].specVersion
           << (i + 1 < exts.size() ? ",\n" : "\n");
    }
    ss << "      }\n    }\n  }\n}\n";
    return ss.str();
}

} // namespace apex
