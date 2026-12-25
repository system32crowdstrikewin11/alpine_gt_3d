#pragma once
#include "../math/Math.h"
#include "../vk/VkContext.h"
#include <string>
#include <vector>
#include <cstdint>

namespace apex {

struct RawPart {
    std::string name;
    MeshData mesh;
    Vec3 baseColor{0.92f, 0.64f, 0.08f};
    float metallic = 0.72f;
    float roughness = 0.22f;
    bool isGlass = false;
    bool isEmissive = false;
};

struct RawModel {
    std::string name;
    std::vector<RawPart> parts;
};

struct FitOptions {
    int yaw90Steps = 0;
    int pitch90Steps = 0;
    int roll90Steps = 0;
    float yawTrim = 0.0f;
    float pitchTrim = 0.0f;
    float rollTrim = 0.0f;
    float offsetX = 0.0f;
    float offsetY = 0.0f;
    float offsetZ = 0.0f;
    float scaleMul = 1.0f;
    bool invertWheelSpin = false;
    bool swapSteeringAxle = false;
    bool useSwatchPaint = false;
    int wheelMode = 0; // 0 auto, 1 stock, 2 model only
};

struct CustomDrawItem {
    GpuMesh mesh;
    int role = 0; // 0 body, 1 glass, 2 trim, 3 chrome, 4 brake, 5 headlight, 6 taillight
    Vec3 baseColor{1,1,1};
    float metallic = 0.5f;
    float roughness = 0.3f;
};

struct RiggedWheel {
    bool front = false;
    Vec3 pivot{0,0,0};
    float radius = 0.355f;
    std::vector<CustomDrawItem> parts;
};

struct AdaptedCar {
    std::string name;
    std::vector<CustomDrawItem> staticParts;
    std::vector<RiggedWheel> riggedWheels;
    bool usesStockWheels = false;
    float wheelRadius = 0.355f;
    float halfW = 1.08f, halfL = 2.28f;
    Vec3 dims{2.0f, 1.2f, 4.55f};
    float minY = 0.0f;
    uint32_t triCount = 0;
    Vec3 headlightLocal[2] = {{-0.64f, 0.65f, 2.0f}, {0.64f, 0.65f, 2.0f}};
    Vec3 exhaustLocal[4] = {{-0.55f, 0.25f, -2.28f}, {-0.38f, 0.25f, -2.28f}, {0.38f, 0.25f, -2.28f}, {0.55f, 0.25f, -2.28f}};

    void destroy(VkContext& vk);
};

// Native zero-dependency 3D car importer (.obj, .stl binary/ASCII, .glb binary glTF 2.0)
bool parseModelBytes(const std::string& fileName, const uint8_t* data, size_t size, RawModel& out, std::string& outErr);
AdaptedCar adaptImportedCar(VkContext& vk, const RawModel& raw, const FitOptions& opts);

} // namespace apex
