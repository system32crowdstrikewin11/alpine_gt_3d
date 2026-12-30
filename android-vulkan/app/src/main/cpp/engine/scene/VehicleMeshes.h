#pragma once
#include "../vk/VkContext.h"
#include <vector>

namespace apex {

struct PlatformIO;

struct WheelOffset {
    float x, y, z;
    bool front;
    float side;
};

struct CarPaint {
    const char* name;
    Vec3 base;
    Vec3 flake;
    float metal;
    float rough;
};

struct CarMeshes {
    GpuMesh body, glass, cabin, steerWheel, trim, chrome, head, tail;
    GpuMesh tire, rim, brake;
    GpuMesh tfBody, tfGlass;
    GpuMesh trafficVariants[6];
    int trafficVariantCount = 0;
    GpuMesh flameOuter, flameInner, cone;
    GpuMesh smokeQuad, fwdArrow;
    GpuMesh driverBody, driverHelmet, driverVisor, driverLimb;
    GpuMesh citlaliBody, citlaliHair, citlaliFace, citlaliFur;
    bool hasCitlali = false;
    GpuMesh railDebris;
    std::vector<WheelOffset> wheelOffsets;
    std::vector<float> exhaustXs;
    bool isBuiltInApxCar = false;
    float wheelRadius = 0.355f;

    void releaseCpuData() {
        body.releaseCpuData(); glass.releaseCpuData(); trim.releaseCpuData(); tfBody.releaseCpuData();
        driverBody.releaseCpuData(); driverHelmet.releaseCpuData(); driverVisor.releaseCpuData(); driverLimb.releaseCpuData();
        citlaliBody.releaseCpuData(); citlaliHair.releaseCpuData(); citlaliFace.releaseCpuData(); citlaliFur.releaseCpuData();
    }
    void destroy(VkContext& vk);
};

extern const CarPaint kCarPaints[6];

static constexpr int kCharCount = 10;
extern const char* kCharIds[kCharCount];
extern const char* kCharLabels[kCharCount];
bool loadToonCharacterMesh(VkContext& vk, const PlatformIO* io, const char* charId, CarMeshes& cm, bool keepCpuForRt = false);
CarMeshes buildVehicleMeshes(VkContext& vk, const PlatformIO* io = nullptr);

} // namespace apex
