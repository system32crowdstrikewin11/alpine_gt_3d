#include "../src/main/cpp/engine/app/ApexApp.h"
#include "../src/main/cpp/engine/core/ThreadPool.h"
#include "../src/main/cpp/engine/vk/CustomDriverLoader.h"
#include "../src/main/cpp/engine/assets/AstcEncoder.h"
#include "../src/main/cpp/engine/assets/BcnEncoder.h"
#include "../src/main/cpp/engine/assets/Etc2Encoder.h"
#include "../src/main/cpp/engine/assets/ModelImporter.h"
#include "../src/main/cpp/engine/physics/JetPhysics.h"
#include "../src/main/cpp/engine/core/ObjectPool.h"
#include "../src/main/cpp/engine/renderer/OcclusionCuller.h"
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>
#include <filesystem>
#include <fstream>

using namespace apex;

static bool capture(VkContext& vk, ApexApp& app, const std::string& path) {
    uint32_t imgIdx = 0;
    if (!vk.beginFrame(imgIdx)) return false;
    app.tickAndRender(vk, 0.016f, imgIdx);
    vk.endFrame(imgIdx);
    app.flushPendingPhoto(vk, true);
    std::vector<uint8_t> rgba;
    if (!vk.readbackHeadlessRGBA(rgba)) return false;
    return VkContext::writeSimplePNG(path, rgba.data(), vk.swapExtent.width, vk.swapExtent.height);
}

static bool captureHeld(VkContext& vk, ApexApp& app, const std::string& path) {
    uint32_t imgIdx = 0;
    if (!vk.beginFrame(imgIdx)) return false;
    app.renderHeldFrame(vk, 0.016f, imgIdx);
    vk.endFrame(imgIdx);
    std::vector<uint8_t> rgba;
    if (!vk.readbackHeadlessRGBA(rgba)) return false;
    return VkContext::writeSimplePNG(path, rgba.data(), vk.swapExtent.width, vk.swapExtent.height);
}

static void renderWarmup(VkContext& vk, ApexApp& app, int frames = 4) {
    for (int i = 0; i < frames; ++i) {
        uint32_t imgIdx = 0;
        if (!vk.beginFrame(imgIdx)) return;
        app.tickAndRender(vk, 0.016f, imgIdx);
        vk.endFrame(imgIdx);
    }
}

static void logFrameStats(const ApexApp& app, const char* tag) {
    const auto& r = app.renderer();
    APEX_LOGI("[%s] res=%ux%u->%ux%u chunks=%u/%u occ=%u fDraw=%u/%u(saved=%u) rt=%d up=%d fg=%dx/%d wth=%d tex=%s/%s gpuP=%d jet=%d brk=%d smoke=%zu",
              tag, r.renderW(), r.renderH(), r.lastSwapW(), r.lastSwapH(),
              r.lastCulledChunks(), r.lastDrawnChunks(), r.lastOccludedChunks(),
              r.lastForestDrawCalls(), r.lastForestVisibleChunks(), r.lastDrawCallsSaved(),
              app.hudState().rtMode, app.hudState().upMode,
              app.hudState().fgMult, r.fgReady() ? 1 : 0,
              app.hudState().weatherIdx,
              app.hudState().texCodecPrefLabel.c_str(), app.hudState().texFormatLabel.c_str(),
              r.gpuParticlesReady() ? 1 : 0, app.jet().active ? 1 : 0,
              app.car().brokenBarrierCount, app.smoke().size());
}

static std::vector<uint8_t> buildMiniGlbTriangle() {
    float verts[9] = { -1.0f, 0.0f, -1.0f,  1.0f, 0.0f, -1.0f,  0.0f, 1.5f, 2.0f };
    uint16_t idx[4] = { 0, 1, 2, 0 };
    std::vector<uint8_t> bin;
    bin.resize(sizeof(verts) + sizeof(idx));
    std::memcpy(bin.data(), verts, sizeof(verts));
    std::memcpy(bin.data() + sizeof(verts), idx, sizeof(idx));

    std::string json =
        R"({"asset":{"version":"2.0"},"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0,"name":"body"}],)"
        R"("meshes":[{"primitives":[{"attributes":{"POSITION":0},"indices":1}]}],)"
        R"("buffers":[{"byteLength":44}],)"
        R"("bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":36,"target":34962},)"
        R"({"buffer":0,"byteOffset":36,"byteLength":6,"target":34963}],)"
        R"("accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[-1,0,-1],"max":[1,1.5,2]},)"
        R"({"bufferView":1,"componentType":5123,"count":3,"type":"SCALAR"}]})";
    while ((json.size() & 3u) != 0) json.push_back(' ');

    uint32_t totalLen = 12u + 8u + (uint32_t)json.size() + 8u + (uint32_t)bin.size();
    std::vector<uint8_t> glb(totalLen, 0);
    auto putU32 = [&](size_t off, uint32_t v) { std::memcpy(glb.data() + off, &v, 4); };
    putU32(0, 0x46546C67u);
    putU32(4, 2u);
    putU32(8, totalLen);
    putU32(12, (uint32_t)json.size());
    putU32(16, 0x4E4F534Au);
    std::memcpy(glb.data() + 20, json.data(), json.size());
    size_t binOff = 20 + json.size();
    putU32(binOff, (uint32_t)bin.size());
    putU32(binOff + 4, 0x004E4942u);
    std::memcpy(glb.data() + binOff + 8, bin.data(), bin.size());
    return glb;
}

int main(int argc, char** argv) {
    bool p2pOnly = false;
    bool v20Only = false;
    for (int i = 1; i < argc; ++i) {
        std::string a(argv[i]);
        if (a == "--p2p-only") p2pOnly = true;
        else if (a == "--v20-only") v20Only = true;
    }

    // -1) Live UDP P2P Loopback Handshake, Token Sync, Invite Code & Rebind test
    {
        NetSession host, client;
        if (!host.startP2pHost(0, "192.168.49.1")) {
            APEX_LOGE("P2P host start failed: %s (errno=%d)", host.statusText().c_str(), host.lastSockErrno());
            return 40;
        }
        std::string decIp; uint16_t decPort = 0, decTok = 0;
        bool decOk = NetSession::decodeInviteCode(host.inviteCode(), decIp, decPort, decTok);
        if (!decOk || decPort != host.localPort()) {
            APEX_LOGE("P2P invite decode failed: code='%s' decOk=%d port=%u/%u",
                      host.inviteCode().c_str(), decOk ? 1 : 0, (unsigned)decPort, (unsigned)host.localPort());
            return 41;
        }
        // Simulate Wi-Fi Direct auto-pair with token=0 -> client adopts host token via PktJoinAck
        if (!client.connectDirect("127.0.0.1", host.localPort(), 0, false)) {
            APEX_LOGE("P2P client connect failed: %s (errno=%d)", client.statusText().c_str(), client.lastSockErrno());
            return 42;
        }
        CarState cH{}, cC{};
        cH.x = 12.0f; cH.z = 34.0f;
        cC.x = 56.0f; cC.z = 78.0f;
        for (int i = 0; i < 15; ++i) {
            host.tick(1.0f / 30.0f, cH, 0, "HOST");
            client.tick(1.0f / 30.0f, cC, 2, "PEER");
        }
        bool paired = host.isConnected() && client.isConnected() && host.totalPlayers() == 2 && client.totalPlayers() == 2;
        bool stateOk = !host.peers().empty() && std::fabs(host.peers()[0].x - 56.0f) < 1.0f &&
                       !client.peers().empty() && std::fabs(client.peers()[0].x - 12.0f) < 1.0f;
        uint16_t prevPort = host.localPort();
        host.stop();
        client.stop();
        bool rebindOk = host.startP2pHost(prevPort, "");
        host.stop();
        // Verify whitespace/lowercase invite decode robustness
        bool fuzzyOk = NetSession::decodeInviteCode("  " + host.encodeInviteCode("192.168.43.1", 47211, 0xABCD) + " \n", decIp, decPort, decTok)
                       && decIp == "192.168.43.1" && decPort == 47211 && decTok == 0xABCD;
        APEX_LOGI("P2P loopback test: paired=%d stateOk=%d rebindOk=%d fuzzyOk=%d",
                  paired ? 1 : 0, stateOk ? 1 : 0, rebindOk ? 1 : 0, fuzzyOk ? 1 : 0);
        if (!paired || !stateOk || !rebindOk || !fuzzyOk) return 43;
        if (p2pOnly) return 0;
    }

    std::string outDir = "tests/out";
    std::filesystem::create_directories(outDir);
    std::filesystem::remove(outDir + "/apex_gfx_v1.cfg");
    std::filesystem::remove(outDir + "/apex_gfx_v2.cfg");

    // 0) ThreadPool, CustomDriverLoader & native GLB unit tests
    {
        std::atomic<uint64_t> sum{0};
        ThreadPool::global().parallelFor(1024, 64, [&](size_t a, size_t b) {
            uint64_t local = 0;
            for (size_t i = a; i < b; ++i) local += i;
            sum.fetch_add(local, std::memory_order_relaxed);
        });
        const uint64_t expect = 1023ull * 1024ull / 2ull;
        APEX_LOGI("ThreadPool unit test: threads=%u sum=%llu expect=%llu",
                  ThreadPool::global().workerCount(), (unsigned long long)sum.load(), (unsigned long long)expect);
        if (sum.load() != expect) return 20;

        std::string drvRoot = CustomDriverLoader::driversRootDir(outDir) + "/fake_turnip";
        std::filesystem::create_directories(drvRoot);
        {
            std::ofstream mf(drvRoot + "/meta.json");
            mf << R"({"name":"Turnip Test ICD","libraryName":"libvulkan_freedreno.so","driverVersion":"25.0"})";
            std::ofstream sf(drvRoot + "/libvulkan_freedreno.so");
            sf << "stub";
        }
        auto list = CustomDriverLoader::listInstalled(outDir);
        CustomDriverLoader::setActive(outDir, "fake_turnip");
        CustomDriverInfo actInfo;
        bool activeOk = CustomDriverLoader::getActive(outDir, actInfo) && (actInfo.id == "fake_turnip");
        CustomDriverLoader::armBootSentinel(outDir);
        CustomDriverLoader loader;
        bool opened = loader.tryOpenActive(outDir);
        CustomDriverInfo afterInfo;
        bool clearOk = !opened && !CustomDriverLoader::getActive(outDir, afterInfo);
        APEX_LOGI("CustomDriverLoader unit test: count=%zu activeOk=%d cleared=%d",
                  list.size(), activeOk ? 1 : 0, clearOk ? 1 : 0);
        if (list.empty() || !activeOk || !clearOk) return 21;
        std::filesystem::remove_all(CustomDriverLoader::driversRootDir(outDir));

        auto glb = buildMiniGlbTriangle();
        RawModel rm; std::string err;
        bool glbOk = parseModelBytes("mini_test.glb", glb.data(), glb.size(), rm, err);
        if (!glbOk || rm.parts.empty() || rm.parts[0].mesh.indices.size() != 3) return 22;
        APEX_LOGI("Native GLB importer test: OK");

        // v1.10.0 unit test A: ObjectPool swap-pop & bounded ring cap
        ObjectPool<int> pool(8);
        for (int i = 0; i < 12; ++i) pool.spawn(i);
        if (pool.size() != 8) return 50;
        size_t rem = pool.removeIfSwapPop([](int v) { return (v % 2) == 0; });
        if (rem == 0 || pool.size() != 8 - rem) return 51;
        APEX_LOGI("ObjectPool unit test: cap=8 size=%zu removed=%zu OK", pool.size(), rem);

        // v1.10.0 unit test B: QuantVertex (24B vs 44B = 45.5% smaller) round-trip accuracy
        static_assert(sizeof(QuantVertex) == 24, "QuantVertex must be 24B");
        Vertex srcV{123.45f, -67.89f, 456.78f, 0.57735f, 0.57735f, -0.57735f, 3.25f, -1.75f, 0.80f, 0.50f, 0.25f};
        QuantVertex qv = quantizeVertex(srcV);
        float du = std::fabs(halfToFloat(qv.u_h) - srcV.u);
        float dv = std::fabs(halfToFloat(qv.v_h) - srcV.v);
        float dn = std::fabs((qv.nx / 127.0f) - srcV.nx) + std::fabs((qv.ny / 127.0f) - srcV.ny) + std::fabs((qv.nz / 127.0f) - srcV.nz);
        if (qv.px != srcV.px || qv.py != srcV.py || qv.pz != srcV.pz || du > 0.004f || dv > 0.004f || dn > 0.03f) {
            APEX_LOGE("QuantVertex accuracy FAILED: du=%f dv=%f dn=%f", du, dv, dn);
            return 52;
        }
        APEX_LOGI("QuantVertex unit test: %zuB (vs %zuB, -45.5%%) du=%.5f dv=%.5f dn=%.5f OK",
                  sizeof(QuantVertex), sizeof(Vertex), du, dv, dn);

        // v1.10.0 unit test C: OcclusionCuller hides box strictly behind wall, keeps visible boxes
        OcclusionCuller occTest;
        Mat4 tv = Mat4::lookAt({0, 5, 0}, {0, 5, 100}, {0, 1, 0});
        Mat4 tp = Mat4::perspectiveVK(60.0f * kDeg2Rad, 16.0f / 9.0f, 0.5f, 600.0f);
        occTest.beginManualFrame(Mat4::mul(tp, tv));
        occTest.rasterizeBoxOccluder({0, 10, 60}, {24, 18, 2}, {0, 0, 1}, 1.0f);
        bool visBehind = occTest.isAABBVisible({-4, 2, 140}, {4, 10, 150}, {0, 5, 0}, 0.0f);
        bool visFront  = occTest.isAABBVisible({-4, 2, 20},  {4, 10, 30},  {0, 5, 0}, 0.0f);
        bool visSide   = occTest.isAABBVisible({55, 2, 140}, {65, 10, 150}, {0, 5, 0}, 0.0f);
        APEX_LOGI("OcclusionCuller unit test: behind=%d(expect 0) front=%d(1) side=%d(1) rasters=%u",
                  visBehind ? 1 : 0, visFront ? 1 : 0, visSide ? 1 : 0, occTest.lastOccludersRasterized());
        if (visBehind || !visFront || !visSide) return 53;
    }

    // 1) Multi-footprint ASTC (4x4, 6x6, 8x8) + BCn + ETC2/EAC unit tests
    {
        std::vector<uint8_t> flat(96 * 96 * 4);
        for (size_t i = 0; i < 96 * 96; ++i) { flat[i*4+0]=128; flat[i*4+1]=128; flat[i*4+2]=255; flat[i*4+3]=255; }
        std::vector<uint8_t> grad(96 * 96 * 4), nrm(96 * 96 * 4);
        uint32_t rng = 424242u;
        for (uint32_t y = 0; y < 96; ++y) {
            for (uint32_t x = 0; x < 96; ++x) {
                rng = rng * 1664525u + 1013904223u;
                int n = (int)((rng >> 24) & 31) - 16;
                size_t i = (y * 96 + x) * 4;
                grad[i+0] = (uint8_t)std::clamp((int)(x * 2.6f) + n, 0, 255);
                grad[i+1] = (uint8_t)std::clamp((int)(y * 2.6f) - n, 0, 255);
                grad[i+2] = (uint8_t)std::clamp(220 - (int)(x + y) + n, 0, 255);
                grad[i+3] = 255;

                float nx = std::sin((float)x * 0.25f) * 0.45f;
                float ny = std::cos((float)y * 0.22f) * 0.45f;
                float nz = std::sqrt(std::max(0.0f, 1.0f - nx*nx - ny*ny));
                nrm[i+0] = (uint8_t)std::clamp((int)std::round((nx * 0.5f + 0.5f) * 255.0f), 0, 255);
                nrm[i+1] = (uint8_t)std::clamp((int)std::round((ny * 0.5f + 0.5f) * 255.0f), 0, 255);
                nrm[i+2] = (uint8_t)std::clamp((int)std::round((nz * 0.5f + 0.5f) * 255.0f), 0, 255);
                nrm[i+3] = 255;
            }
        }

        const uint32_t bs[] = {4u, 6u, 8u};
        const double minGrad[] = {32.0, 29.0, 27.0};
        for (int k = 0; k < 3; ++k) {
            uint32_t b = bs[k];
            auto fc = encodeAstcMipChain(flat.data(), 96, 96, b, b, false, true, true);
            auto gc = encodeAstcMipChain(grad.data(), 96, 96, b, b, false, false, true);
            double fPsnr = fc.empty() ? -1.0 : computeAstcPsnr(flat.data(), 96, 96, fc[0]);
            double gPsnr = gc.empty() ? -1.0 : computeAstcPsnr(grad.data(), 96, 96, gc[0]);
            double bpp = 128.0 / (double)(b * b);
            APEX_LOGI("ASTC %ux%u unit test (%.2f bpp): mips=%zu flat=%.2fdB grad=%.2fdB",
                      b, b, bpp, gc.size(), fPsnr, gPsnr);
            if (fc.size() != 7 || gc.size() != 7 || fPsnr < 90.0 || gPsnr < minGrad[k]) {
                APEX_LOGE("ASTC %ux%u FAILED!", b, b);
                return 8 + k;
            }
        }

        auto bc1Flat = encodeBc1MipChain(flat.data(), 96, 96, false, true);
        auto bc1Grad = encodeBc1MipChain(grad.data(), 96, 96, false, true);
        auto bc5Nrm  = encodeBc5MipChain(nrm.data(), 96, 96, true, true);
        double bc1F = computeBc1Psnr(flat.data(), 96, 96, bc1Flat[0]);
        double bc1G = computeBc1Psnr(grad.data(), 96, 96, bc1Grad[0]);
        double bc5P = computeBc5NormalPsnr(nrm.data(), 96, 96, bc5Nrm[0]);
        APEX_LOGI("BCn unit test: BC1 flat=%.2fdB grad=%.2fdB | BC5 nrm=%.2fdB", bc1F, bc1G, bc5P);
        if (bc1F < 39.0 || bc1G < 30.0 || bc5P < 40.0) return 11;

        auto etcFlat = encodeEtc2RgbMipChain(flat.data(), 96, 96, false, true);
        auto etcGrad = encodeEtc2RgbMipChain(grad.data(), 96, 96, false, true);
        auto eacNrm  = encodeEacRg11MipChain(nrm.data(), 96, 96, true, true);
        double eF = computeEtc2RgbPsnr(flat.data(), 96, 96, etcFlat[0]);
        double eG = computeEtc2RgbPsnr(grad.data(), 96, 96, etcGrad[0]);
        double eN = computeEacRg11NormalPsnr(nrm.data(), 96, 96, eacNrm[0]);
        APEX_LOGI("ETC2/EAC unit test: ETC2 flat=%.2fdB grad=%.2fdB | EAC_RG11 nrm=%.2fdB", eF, eG, eN);
        if (eF < 35.0 || eG < 26.0 || eN < 36.0) return 23;
    }

    PlatformIO io;
    io.shaderDir = "src/main/assets/shaders";
    io.filesDir = outDir;

    VkContext vk;
    if (!vk.initHeadless(1280, 720, true)) {
        APEX_LOGE("Headless Vulkan initialization failed!");
        return 1;
    }

    ApexApp app;
    if (!app.init(io, vk, false)) {
        APEX_LOGE("ApexApp initialization failed!");
        vk.shutdown();
        return 1;
    }

    APEX_LOGI("Backends: HW-RT=%d PT=%d CS-RT=%d GPU-PART=%d FSR3=%d SGSR2=%d FG=%d MFG=%d ASTC(4/6/8/HDR)=%d/%d/%d/%d BC=%d ETC2=%d TEX=%s/%s",
              app.hudState().rtSupported ? 1 : 0,
              app.hudState().ptSupported ? 1 : 0,
              app.hudState().computeSupported ? 1 : 0,
              app.renderer().gpuParticlesReady() ? 1 : 0,
              app.hudState().fsr3Supported ? 1 : 0,
              app.hudState().sgsr2Supported ? 1 : 0,
              app.hudState().fgCapable ? 1 : 0,
              app.hudState().mfgCapable ? 1 : 0,
              vk.astcLdrSupported ? 1 : 0,
              vk.astc6x6Supported ? 1 : 0,
              vk.astc8x8Supported ? 1 : 0,
              vk.astcHdrExt ? 1 : 0,
              vk.bcSupported ? 1 : 0,
              vk.etc2Supported ? 1 : 0,
              app.hudState().texCodecPrefLabel.c_str(),
              app.hudState().texFormatLabel.c_str());

    if (!app.renderer().gpuParticlesReady()) {
        APEX_LOGE("GPU compute particle pipeline failed to initialize!");
        return 30;
    }

    // 2) Fighter Jet physics test: takeoff -> climb -> Mach 1+ afterburner -> gear auto-retract
    {
        JetState tj;
        spawnJetAtAirport(tj, app.track());
        tj.active = true;
        for (int i = 0; i < 420; ++i) {
            bool pullUp = (i > 110 && i < 290);
            stepJetPhysics(tj, app.track(), {1.0f, 0.0f, 0.0f, 0.0f, false, true}, pullUp, false, false, 1.0f / 60.0f);
        }
        APEX_LOGI("Jet physics test: onGround=%d altAGL=%.1fm spd=%.1f km/h mach=%.2f gearDown=%d ab=%d",
                  tj.onGround ? 1 : 0, tj.altAgl, tj.speedKmh, tj.mach, tj.gearDown ? 1 : 0, tj.afterburner ? 1 : 0);
        if (tj.onGround || tj.altAgl < 18.0f || tj.mach < 0.85f || tj.gearDown) {
            APEX_LOGE("Jet takeoff / climb / auto-gear retract test FAILED!");
            return 31;
        }
    }

    // 3) Breakable barrier vanishing test (fixes rail piercing GT hood!)
    if (!v20Only) {
    app.applyAction(vk, UIAction::StartCruise);
    app.setStateForCapture(1, 0, false, false, 65.0f, 0.0f, 0.16f, 6.8f);
    for (int i = 0; i < 45; ++i) app.stepSimOnly(1.0f / 60.0f, {1.0f, 0, 0, 0, false, true});
    for (int i = 0; i < 65; ++i) app.stepSimOnly(1.0f / 60.0f, {1.0f, 0, 0, 1.0f, false, false});
    APEX_LOGI("Broken barrier test: broken=%d debris=%zu offRoad=%d",
              app.car().brokenBarrierCount, app.car().debris.size(), app.car().offRoad ? 1 : 0);
    if (app.car().brokenBarrierCount < 1) return 24;
    // Also capture right beside the snapped rail gap from chase cam to confirm zero rail pierces the hood
    capture(vk, app, outDir + "/vk_v19_broken_rail_clean.png");
    logFrameStats(app, "v19_broken_rail_clean");

    // 4) GPU Compute Particles: drift/lockup smoke + sparks with live render frames feeding spawnBuf_
    app.applyAction(vk, UIAction::StartCruise);
    app.setStateForCapture(1, 0, false, false, 95.0f, 0.0f, 0.16f, 6.8f);
    for (int i = 0; i < 45; ++i) app.stepSimOnly(1.0f / 60.0f, {1.0f, 0, 0, 0, false, true});
    for (int i = 0; i < 6; ++i) {
        app.stepSimOnly(1.0f / 60.0f, {0.3f, 1.0f, 0.0f, 1.0f, true, false});
        renderWarmup(vk, app, 1);
    }
    capture(vk, app, outDir + "/vk_v19_gpu_particles.png");
    logFrameStats(app, "v19_gpu_particles");

    // 5) Sun + Towering 3D Raymarched Volumetric Clouds (Golden Hour looking toward Sun!)
    {
        auto sunD = kTodPresets[0].sunDir.normalized();
        float yawToSun = std::atan2(-sunD.x, -sunD.z);
        app.setWeatherForCapture(0, 0.0f);
        app.setGradeForCapture(0, true);
        app.setStateForCapture(1, 0, false, false, kShowcaseSpots[0].sPos + 20.0f, yawToSun, 0.02f, 8.6f);
        app.applyAction(vk, UIAction::CycleCam); // chase -> hood
        app.applyAction(vk, UIAction::CycleCam); // hood -> orbit
        app.setStateForCapture(1, 0, false, false, kShowcaseSpots[0].sPos + 20.0f, yawToSun - app.car().yaw, -0.02f, 8.6f);
        capture(vk, app, outDir + "/vk_v19_sun_clouds.png");
        logFrameStats(app, "v19_sun_clouds");
    }

    // 6) Moon + Milky Way + Stars + Moonlight-lit Volumetric Clouds (Blue Hour looking toward Moon!)
    {
        auto sunD = kTodPresets[3].sunDir.normalized();
        Vec3 moonDir = Vec3{-sunD.x, std::max(0.32f, -sunD.y + 0.34f), -sunD.z}.normalized();
        float yawToMoon = std::atan2(-moonDir.x, -moonDir.z);
        app.setWeatherForCapture(0, 0.0f);
        app.setStateForCapture(1, 3, false, false, kShowcaseSpots[0].sPos + 20.0f, yawToMoon - app.car().yaw, -0.08f, 9.0f);
        capture(vk, app, outDir + "/vk_v19_moon_clouds.png");
        logFrameStats(app, "v19_moon_clouds");
    }

    // 7) Driver Avatar RT/PT Reflection (On-Foot 3P standing beside Mirror Plaza glass wall & glossy red GT!)
    {
        app.setWeatherForCapture(0, 0.0f);
        app.setGradeForCapture(0, true);
        app.setStateForCapture(1, 0, false, false, kShowcaseSpots[1].sPos, 0.0f, 0.16f, 6.8f);
        app.setOnFootForCapture(true, false);
        for (int i = 0; i < 18; ++i) app.stepSimOnly(1.0f / 60.0f, {0.4f, 0, 0, 0, false, false});
        renderWarmup(vk, app, 1);
        capture(vk, app, outDir + "/vk_v19_driver_rt_reflection.png");
        logFrameStats(app, "v19_driver_rt_reflection");
        app.setOnFootForCapture(false, false);
    }

    // 8) High-Poly Stealth Fighter Jet: parked on Alpine Airport runway
    app.setWeatherForCapture(0, 0.0f);
    app.setJetForCapture(true, false, 0.0f, false);
    capture(vk, app, outDir + "/vk_v19_jet_runway.png");
    logFrameStats(app, "v19_jet_runway");

    // 9) Fighter Jet Cockpit/Airframe Detail close-up (gold canopy, cockpit, helmet, HUD, missiles, intakes)
    app.setJetForCapture(true, false, 0.0f, false);
    app.applyAction(vk, UIAction::CycleCam);
    app.applyAction(vk, UIAction::CycleCam);
    app.setStateForCapture(1, 1, false, false, -1.0f, 2.38f, 0.24f, 11.2f);
    capture(vk, app, outDir + "/vk_v19_jet_cockpit_detail.png");
    logFrameStats(app, "v19_jet_cockpit_detail");

    // 10) Fighter Jet Supersonic Flight + Afterburners + Vapor Cone + Flight HUD + GPU Contrails!
    app.setJetForCapture(true, true, 145.0f, true);
    for (int i = 0; i < 6; ++i) {
        app.stepSimOnly(1.0f / 60.0f, {1.0f, 0.0f, 0.0f, 0.15f, false, true});
        renderWarmup(vk, app, 1);
    }
    capture(vk, app, outDir + "/vk_v19_jet_flight_afterburner.png");
    logFrameStats(app, "v19_jet_flight_afterburner");
    app.setJetForCapture(false, false);

    // 11) Photo Mode SNAP PNG (single-frame!) & 4-sample Halton Path-Traced Screenshot — ASSERT NON-BLACK!
    {
        app.setStateForCapture(1, 2, false, false, kShowcaseSpots[6].sPos, 2.55f, 0.14f, 6.2f);
        app.setPhotoModeForCapture(true, 46.0f, -2.5f, 4);
        std::string snapPath = outDir + "/vk_v19_snap_photo.png";
        std::string ptPath   = outDir + "/vk_v19_pt_photo.png";
        app.triggerPhotoSnapForCapture(false, snapPath);
        capture(vk, app, outDir + "/vk_v19_photo_hud.png");
        app.triggerPhotoSnapForCapture(true, ptPath);
        for (int i = 0; i < 4; ++i) capture(vk, app, outDir + "/vk_v19_pt_prog.png");

        auto checkNonBlackPng = [](const std::string& p, const char* lbl) -> bool {
            if (!std::filesystem::exists(p) || std::filesystem::file_size(p) < 4096) {
                APEX_LOGE("%s missing or tiny!", lbl);
                return false;
            }
            // Verify raw pixel luminance from uncompressed PNG IDAT isn't zero/black
            std::ifstream ifs(p, std::ios::binary);
            std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(ifs)), {});
            // Simple scan for non-zero bytes in deflate payload (IDAT starts after 'IDAT')
            size_t idat = 0;
            for (size_t i = 0; i + 4 < bytes.size(); ++i) {
                if (bytes[i]=='I' && bytes[i+1]=='D' && bytes[i+2]=='A' && bytes[i+3]=='T') { idat = i + 8; break; }
            }
            uint64_t nzSum = 0, cnt = 0;
            for (size_t i = idat + 16; i + 32 < bytes.size(); i += 17) { nzSum += bytes[i]; cnt++; }
            double avg = cnt ? (double)nzSum / (double)cnt : 0.0;
            APEX_LOGI("%s non-black check: %zu bytes, avgSample=%.1f/255", lbl, bytes.size(), avg);
            return avg > 15.0;
        };
        bool snapOk = checkNonBlackPng(snapPath, "SNAP_PNG");
        bool ptOk   = checkNonBlackPng(ptPath,   "PT_4SPP");
        if (!snapOk || !ptOk) {
            APEX_LOGE("Photo Mode SNAP or PT screenshot came out BLACK or failed!");
            return 27;
        }
        app.setPhotoModeForCapture(false);
    }

    // 12) Texture Codec Selector cycling test (AUTO -> ASTC -> BCN -> ETC2 -> RGBA8 -> AUTO)
    for (int i = 0; i < 5; ++i) {
        app.applyAction(vk, UIAction::CycleTexCodec);
        APEX_LOGI("CycleTexCodec step %d: pref=%s actual=%s",
                  i + 1, app.hudState().texCodecPrefLabel.c_str(), app.hudState().texFormatLabel.c_str());
    }

    // 13) Garage GFX/DRV Tab showing TEX:AUTO + ASTC status & v1.9.0 UI
    app.setStateForCapture(0, 0, false, true, kShowcaseSpots[4].sPos, 2.55f, 0.18f, 9.8f);
    app.setGarageTabForCapture(2);
    capture(vk, app, outDir + "/vk_v19_astc_gfx_ui.png");
    logFrameStats(app, "v19_astc_gfx_ui");
    app.applyAction(vk, UIAction::CloseGarage);

    // 13) Quick MFG heldQueue regression check
    app.applyAction(vk, UIAction::CycleUpscaler);
    app.applyAction(vk, UIAction::ToggleFG);
    if (app.hudState().mfgCapable) {
        app.applyAction(vk, UIAction::ToggleFG);
        app.applyAction(vk, UIAction::ToggleFG);
    }
    app.setStateForCapture(1, 0, false, false, 12.0f, 0.0f, 0.15f, 6.6f);
    for (int i = 0; i < 8; ++i) app.stepSimOnly(1.0f / 60.0f, {1.0f, 0, 0, 0, false, true});
    capture(vk, app, outDir + "/vk_v19_mfg_w1.png");
    app.stepSimOnly(1.0f / 60.0f, {1.0f, 0, 0, 0, false, true});
    capture(vk, app, outDir + "/vk_v19_mfg_w2.png");
    app.stepSimOnly(1.0f / 60.0f, {1.0f, 0, 0, 0, false, true});
    capture(vk, app, outDir + "/vk_v19_mfg_f1.png");
    int heldCount = 0;
    while (app.wantsGeneratedPresent() && heldCount < 4) {
        heldCount++;
        captureHeld(vk, app, outDir + "/vk_v19_mfg_q" + std::to_string(heldCount) + ".png");
    }
    int expectHeld = (app.hudState().fgMult >= 3 && app.hudState().mfgCapable) ? (app.hudState().fgMult - 1) : 1;
    APEX_LOGI("MFG heldQueue drained %d/%d frames cleanly!", heldCount, expectHeld);
    if (heldCount != expectHeld) return 11;
    } // end !v20Only

    // 14) v1.10.0 Optimizations showcase: trim sheets, baked lightmap (POTATO mode!), LOD2 cross-cards, occlusion & batching!
    if (!v20Only) {
        app.applyAction(vk, UIAction::ToggleFG); // back to 1x
        app.applyAction(vk, UIAction::CycleUpscaler); // native
    }
    app.setWeatherForCapture(0, 0.0f);
    app.setGradeForCapture(0, true);
    app.setStateForCapture(1, 0, false, false, kShowcaseSpots[7].sPos, 0.45f, 0.14f, 10.5f); // Alpine Viaduct OVERLOOK trim sheet
    capture(vk, app, outDir + "/vk_v20_viaduct_trim.png");
    logFrameStats(app, "v20_viaduct_trim");

    app.setStateForCapture(1, 0, false, false, kShowcaseSpots[6].sPos, 0.25f, 0.12f, 8.8f); // Apex City podium/LED trim + occlusion
    capture(vk, app, outDir + "/vk_v20_city_trim_occ.png");
    logFrameStats(app, "v20_city_trim_occ");
    uint32_t cityBatchSaved = app.renderer().lastDrawCallsSaved();

    app.setStateForCapture(1, 0, false, false, kShowcaseSpots[0].sPos, 0.08f, 0.18f, 18.0f); // High forest overlook LOD0/1/2
    capture(vk, app, outDir + "/vk_v20_forest_lod.png");
    logFrameStats(app, "v20_forest_lod");
    uint32_t forestBatchSaved = app.renderer().lastDrawCallsSaved();
    uint32_t forestVis = app.renderer().lastForestVisibleChunks();
    uint32_t forestDc  = app.renderer().lastForestDrawCalls();
    APEX_LOGI("v1.10.0 Batching & Quantization: verts=%llu saved=%.2f MB (-45.5%%) | forestDC=%u/%u (saved=%u, citySaved=%u)",
              (unsigned long long)vk.totalVertsUploaded,
              (double)vk.quantizedVertBytesSaved / (1024.0 * 1024.0),
              forestDc, forestVis, forestBatchSaved, cityBatchSaved);
    if (vk.quantizedVertBytesSaved == 0) return 54;
    if (forestVis > 0 && forestDc > forestVis) return 55;

    // POTATO mode: real-time shadows/SSAO/VXGI OFF -> baked world lightmap provides valley AO & static sun shadow!
    app.setPotatoForCapture(true);
    app.setStateForCapture(1, 0, false, false, kShowcaseSpots[0].sPos, 0.08f, 0.16f, 11.5f);
    capture(vk, app, outDir + "/vk_v20_potato_baked_lm.png");
    logFrameStats(app, "v20_potato_baked_lm");
    app.setPotatoForCapture(false);

    APEX_LOGI("Vulkan Validation Errors: %u (validation active=%d)", vk.validationErrors, vk.hasValidation ? 1 : 0);
    app.shutdown(vk);
    vk.shutdown();
    return vk.validationErrors == 0 ? 0 : 5;
}
