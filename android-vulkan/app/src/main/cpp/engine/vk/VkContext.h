#pragma once
#include "../math/Math.h"
#include "../platform/Platform.h"
#include <vulkan/vulkan.h>
#include <vector>
#include <string>
#include <cstdint>

namespace apex {

struct alignas(16) GlobalUBO {
    Mat4 uViewProj;
    Mat4 uInvVP;
    Mat4 uView;
    Mat4 uProj;
    Mat4 uInvProj;
    Mat4 uLightVP;
    Mat4 uReflVP;
    Vec4 uCamPosTime;
    Vec4 uSunDirInt;
    Vec4 uSunColorExp;
    Vec4 uZenithCov;
    Vec4 uHorizonStar;
    Vec4 uGroundLamp;
    Vec4 uSkyAmbBoost;
    Vec4 uFogColorDens;
    Vec4 uCloudLitVol;
    Vec4 uCloudShadeSpd;
    Vec4 uCarPosWaterY;
    Vec4 uCarFwdClipY;
    Vec4 uCarRightHalfW;
    Vec4 uHlPos0HalfL;
    Vec4 uHlPos1Boost;
    Vec4 uHlDirSkipCum;
    Vec4 uInvScreenFlags;
    Vec4 uRenderFlags;
    Vec4 uQualityParams;
    Vec4 uScreenBlur;
    Vec4 uSsaoSamples[24];
    Vec4 uWaterWakePosStr; // xyz = wake world pos, w = wake intensity 0..1
    Vec4 uRtParams;        // x = rtActive, y = ssrActive, z = rtQuality, w = carWaterDepth
    Mat4 uPrevVP;          // un-jittered previous frame view-projection
    Vec4 uJitterParams;    // xy = curr jitter NDC, zw = prev jitter NDC
    Vec4 uFsrParams;       // x = renderW, y = renderH, z = outW, w = outH
    Vec4 uPrevCarPosWet;   // xyz = prev car pos, w = car.wetness (0..1)
    Vec4 uWakeNodes[6];    // xyz = wake world pos, w = strength (0..1)
    Vec4 uRtExtra;         // x = rtMode (0=OFF,1=HW,2=CS), y = fsrMode, z = frameIndexF, w = prevValid
    Vec4 uWeatherParams;   // x = roadWetness, y = snowCover, z = weatherIdx (0..4), w = lightningFlash
    Vec4 uVoxelOriginSz;   // xyz = snapped 3D voxel clipmap min corner world pos, w = cell size (m)
    Vec4 uGradeVxParams;   // x = gradeMode (0=CINEMA,1=VIVID,2=NOIR,3=CLEAN), y = todIdx, z = vxgiActive, w = bloomBoost
    Vec4 uMblurParams;     // x = motionBlurStrength (0..1), y = speedBlur, z = isOnFoot, w = clearcoatBoost (0..1.8)
    Vec4 uCustomGfxParams; // x = waterDetail (0..1.5), y = shadowEnabled, z = bloomEnabled, w = exposureMul
};

struct alignas(16) DrawPush {
    Mat4 uModel;
    Vec4 uBaseMetal;
    Vec4 uFlakeRough;
    Vec4 uEmissiveCC;
    int32_t uFlags[4]; // x=matMode, y=useTex, z=isGrass/fxMode, w=useAlphaTex/matKind
};
static_assert(sizeof(DrawPush) == 128, "DrawPush must be exactly 128 bytes for guaranteed Vulkan compatibility");

struct GpuBuffer {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkDeviceSize size = 0;
    VkDeviceAddress deviceAddress = 0;
    void* mapped = nullptr;
};

struct GpuImage {
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkFormat format = VK_FORMAT_UNDEFINED;
    uint32_t width = 0, height = 0, mipLevels = 1, layers = 1;
    VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
    bool isCube = false;
};

struct GpuMesh {
    GpuBuffer vb;
    GpuBuffer ib;
    uint32_t indexCount = 0;
    uint32_t vertexCount = 0;
    bool indexed = true;
    MeshData cpuData; // transiently populated when keepCpu=true for RT geometry SSBO packing
    void releaseCpuData() {
        std::vector<Vertex>().swap(cpuData.verts);
        std::vector<uint32_t>().swap(cpuData.indices);
    }
};

struct GpuInstancedMesh {
    GpuMesh base;
    GpuBuffer instBuf;
    uint32_t maxInstances = 0;
    uint32_t activeInstances = 0;
};

enum class BlendMode { Opaque, Alpha, Additive, PremultAlpha };
enum class VertexLayout { None, Mesh3D, Instanced3D, UI2D };

struct PipelineDesc {
    VkRenderPass renderPass = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    const char* vertSpv = nullptr;
    const char* fragSpv = nullptr;
    VertexLayout vertexLayout = VertexLayout::Mesh3D;
    VkCullModeFlags cullMode = VK_CULL_MODE_BACK_BIT;
    VkFrontFace frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    bool depthTest = true;
    bool depthWrite = true;
    VkCompareOp depthOp = VK_COMPARE_OP_LESS;
    bool depthBias = false;
    float depthBiasConstant = 2.5f;
    float depthBiasSlope = 4.0f;
    bool colorWrite = true;
    BlendMode blend = BlendMode::Opaque;
    uint32_t pushSize = sizeof(DrawPush);
    int fragSpecMatMode = -1; // >=0 compiles specialized pbr.frag variant (cuts Mali register pressure!)
};

class VkContext {
public:
    static constexpr int kMaxFramesInFlight = 2;

    VkInstance instance = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT debugMessenger = VK_NULL_HANDLE;
    VkPhysicalDevice physicalDevice = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue graphicsQueue = VK_NULL_HANDLE;
    uint32_t queueFamily = 0;

    VkSurfaceKHR surface = VK_NULL_HANDLE;
    VkSwapchainKHR swapchain = VK_NULL_HANDLE;
    VkFormat swapFormat = VK_FORMAT_R8G8B8A8_UNORM;
    VkExtent2D swapExtent{1280, 720};
    std::vector<VkImage> swapImages;
    std::vector<VkImageView> swapViews;
    std::vector<VkFramebuffer> swapFramebuffers;
    VkRenderPass presentRenderPass = VK_NULL_HANDLE;

    bool headless = false;
    GpuImage headlessTarget;

    VkCommandPool cmdPool = VK_NULL_HANDLE;
    VkCommandBuffer cmds[kMaxFramesInFlight]{};
    VkSemaphore imgAvailSem[kMaxFramesInFlight]{};
    VkSemaphore renderDoneSem[kMaxFramesInFlight]{};
    VkFence inFlightFences[kMaxFramesInFlight]{};
    uint32_t frameIdx = 0;

    VkDescriptorPool descPool = VK_NULL_HANDLE;
    VkSampler sampLinearRepeat = VK_NULL_HANDLE;
    VkSampler sampLinearClamp = VK_NULL_HANDLE;
    VkSampler sampNearestClamp = VK_NULL_HANDLE;
    VkFormat depthFormat = VK_FORMAT_D24_UNORM_S8_UINT;
    bool hdrSupported = false;
    bool hdrMipSupported = false;
    bool storageHdrSupported = false;
    bool storageRg16fSupported = false;
    bool storageR32uiSupported = false;
    bool imageGatherExtended = false;
    bool storageReadNoFmt = false;
    bool storageWriteNoFmt = false;
    bool subgroupComputeOk = false;
    bool rtSupported = false;
    uint32_t vendorID = 0; // 0x13B5=ARM Mali, 0x5143=Qualcomm Adreno
    bool isMali = false;
    bool isAdreno = false;
    bool astcLdrSupported = false;
    bool astc6x6Supported = false;
    bool astc8x8Supported = false;
    bool astcHdrExt = false;
    bool astcDecodeModeExt = false;
    bool bcSupported = false;
    bool etc2Supported = false;
    int texCodecPref = 0; // 0=AUTO (prefers ASTC on Mali & Adreno!), 1=ASTC, 2=BCn, 3=ETC2, 4=RGBA8
    bool umaZeroCopy = false;            // DEVICE_LOCAL | HOST_VISIBLE | HOST_COHERENT (mobile UMA / desktop ReBAR)
    bool lazyTransientSupported = false; // VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT (TBDR SRAM depth tiles)
    bool b10g11r11Supported = false;
    VkPipelineCache pipelineCache = VK_NULL_HANDLE;
    bool vrsSupported = false;           // VK_KHR_fragment_shading_rate pipeline rate
    bool vrsAttachmentSupported = false; // VK_KHR_fragment_shading_rate attachment rate (foveated)
    bool vrsNonTrivialOps = false;
    VkExtent2D vrsTexelSize{16, 16};
    bool displayTimingSupported = false; // VK_GOOGLE_display_timing (VRR & FG pacing)
    bool vrrEnabled = false;
    uint32_t nextPresentId = 1;
    uint64_t refreshCycleNs = 0;
    uint32_t asScratchAlign = 64;
    uint32_t apiVersionUsed = VK_API_VERSION_1_1;
    PFN_vkGetBufferDeviceAddressKHR fnGetBufDevAddr = nullptr;
    PFN_vkCmdSetFragmentShadingRateKHR fnCmdSetVrs = nullptr;
    PFN_vkCreateRenderPass2 fnCreateRenderPass2 = nullptr;
    PFN_vkGetRefreshCycleDurationGOOGLE fnGetRefreshCycle = nullptr;
    PFN_vkGetPastPresentationTimingGOOGLE fnGetPastTiming = nullptr;
    float maxAnisotropy = 1.0f;
    bool hasValidation = false;
    uint32_t validationErrors = 0;
    uint64_t quantizedVertBytesSaved = 0;
    uint64_t totalVertsUploaded = 0;
    std::string gpuName;
    bool customDriverActive = false;
    std::string customDriverStatus = "SYSTEM VULKAN";
    PFN_vkGetInstanceProcAddr customGipa = nullptr;

#if defined(__ANDROID__)
    bool initAndroid(void* window, uint32_t w, uint32_t h, bool enableValidation);
    bool recreateSwapchain(void* window, uint32_t w, uint32_t h);
    bool recreateSurfaceAndSwapchain(void* window, uint32_t w, uint32_t h);
    void destroySurfaceAndSwapchain();
#endif
    bool initHeadless(uint32_t w, uint32_t h, bool enableValidation);
    void shutdown();

    void loadPipelineCache(const std::string& path);
    void savePipelineCache(const std::string& path) const;
    const char* texFormatLabel() const;
    const char* texCodecPrefLabel() const;
    std::string driverCapSummary() const;
    std::string exportVulkanProfileJson() const;

    uint32_t findMemoryType(uint32_t typeFilter, VkMemoryPropertyFlags props) const;
    GpuBuffer createBuffer(VkDeviceSize size, VkBufferUsageFlags usage, VkMemoryPropertyFlags props, bool hostMap = false);
    void destroyBuffer(GpuBuffer& buf);

    GpuImage createImage(uint32_t w, uint32_t h, VkFormat fmt, VkImageUsageFlags usage,
                         VkImageAspectFlags aspect, uint32_t mips = 1, uint32_t layers = 1,
                         bool isCube = false, bool lazyTransient = false);
    GpuImage createImage3D(uint32_t w, uint32_t h, uint32_t d, VkFormat fmt, VkImageUsageFlags usage);
    VkImageView createImageView(VkImage img, VkFormat fmt, VkImageAspectFlags aspect,
                                uint32_t baseMip, uint32_t mipCount, uint32_t baseLayer, uint32_t layerCount, bool isCube = false);
    void destroyImage(GpuImage& img);

    VkCommandBuffer beginOneShot();
    void endOneShot(VkCommandBuffer cmd);

    void transitionImage(VkCommandBuffer cmd, VkImage img, VkImageAspectFlags aspect,
                         VkImageLayout oldLayout, VkImageLayout newLayout,
                         uint32_t baseMip = 0, uint32_t mipCount = 1, uint32_t baseLayer = 0, uint32_t layerCount = 1);
    void generateMipmaps(VkCommandBuffer cmd, GpuImage& img);

    GpuImage uploadTextureRGBA8(const uint8_t* pixels, uint32_t w, uint32_t h, bool srgb = false, bool mipmaps = true);
    GpuImage uploadTextureAutoCompressed(const uint8_t* pixels, uint32_t w, uint32_t h, bool srgb, bool isNormalMap, bool mipmaps = true, int astcBlockSize = 4);
    GpuImage uploadTextureAutoASTC(const uint8_t* pixels, uint32_t w, uint32_t h, bool srgb, bool isNormalMap, bool mipmaps = true, int blockSize = 4);
    GpuImage uploadTextureAutoETC2(const uint8_t* pixels, uint32_t w, uint32_t h, bool srgb, bool isNormalMap, bool mipmaps = true);
    GpuImage uploadTextureRGBA32F(const float* pixels, uint32_t w, uint32_t h, VkFormat fmt = VK_FORMAT_R32G32B32A32_SFLOAT);
    GpuMesh uploadMesh(const MeshData& data, bool keepCpu = false);
    void destroyMesh(GpuMesh& m);
    GpuInstancedMesh createInstancedMesh(const MeshData& base, const std::vector<InstanceData>& initial, uint32_t maxCap = 0, bool keepCpu = false);
    void updateInstances(GpuInstancedMesh& m, const InstanceData* data, uint32_t count);
    void destroyInstancedMesh(GpuInstancedMesh& m);

    VkShaderModule loadShaderModule(const PlatformIO& io, const char* filename);
    VkPipeline createPipeline(const PlatformIO& io, const PipelineDesc& desc);
    VkPipeline createComputePipeline(const PlatformIO& io, const char* compSpv, VkPipelineLayout layout);
    VkRenderPass createRenderPass(VkFormat colorFmt, bool hasColor, VkImageLayout colorFinal,
                                  VkFormat depthFmt, bool hasDepth, VkImageLayout depthFinal,
                                  bool clearColor = true, bool clearDepth = true,
                                  VkImageLayout colorInit = VK_IMAGE_LAYOUT_UNDEFINED,
                                  VkImageLayout depthInit = VK_IMAGE_LAYOUT_UNDEFINED,
                                  bool depthDontCare = false);
    VkRenderPass createRenderPassWithVrs(VkFormat colorFmt, VkFormat depthFmt, bool clearColor, bool clearDepth,
                                         VkImageLayout colorInit, VkImageLayout depthInit);

    bool beginFrame(uint32_t& outImageIdx);
    bool endFrame(uint32_t imageIdx, uint64_t desiredPresentTimeNs = 0);
    bool readbackHeadlessRGBA(std::vector<uint8_t>& outPixels);
    bool readbackImageRGBA(VkImage img, uint32_t w, uint32_t h, VkImageLayout currLayout, VkFormat fmt, std::vector<uint8_t>& outPixels);
    static void encodeSimplePNG(const uint8_t* rgba, uint32_t w, uint32_t h, std::vector<uint8_t>& outPng);
    static bool writeSimplePNG(const std::string& path, const uint8_t* rgba, uint32_t w, uint32_t h);

private:
    bool createInstanceCommon(const std::vector<const char*>& exts, bool enableValidation);
    bool pickDeviceAndCreate(bool needSurface);
    bool createCommonObjects();
    bool createSwapchainObjects(uint32_t w, uint32_t h);
    void destroySwapchainObjects();
    VkFormat pickDepthFormat() const;
};

} // namespace apex
