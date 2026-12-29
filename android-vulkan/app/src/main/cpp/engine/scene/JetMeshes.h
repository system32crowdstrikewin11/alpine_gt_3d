#pragma once
#include "../vk/VkContext.h"
#include <vector>

namespace apex {

struct JetMeshes {
    GpuMesh body;       // Chined stealth fuselage, DSI intakes, delta wings, tails, stabilators, drop tanks (keepCpu for RT!)
    GpuMesh trim;       // Dark radar nosecone, serrated vectoring nozzles, intake interiors, missile bodies, pitot
    GpuMesh canopy;     // Gold/iridium tinted bubble canopy glass (keepCpu for RT!)
    GpuMesh cockpit;    // Ejection seat, glareshield, pilot helmet + visor (visible through canopy!)
    GpuMesh gear;       // Retractable tricycle landing gear struts + tires + doors
    GpuMesh navRed;     // Port wingtip red strobe / beacon
    GpuMesh navGreen;   // Starboard wingtip green strobe
    GpuMesh navWhite;   // Dorsal/tail strobe + nose taxi light + HUD glow
    GpuMesh flameOuter; // Twin outer afterburner plasma sheath
    GpuMesh flameInner; // Inner Mach shock-diamond core
    GpuMesh vaporCone;  // Transonic / Mach 1+ condensation vapor cone

    void releaseCpuData() {
        body.releaseCpuData();
        canopy.releaseCpuData();
    }
    void destroy(VkContext& vk);
};

struct PlatformIO;
JetMeshes buildJetMeshes(VkContext& vk, const PlatformIO* io = nullptr);

} // namespace apex
