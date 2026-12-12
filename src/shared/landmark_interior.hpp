#pragma once
#include <cstdint>

namespace gciv::policy {

struct LandmarkPair {
    uint32_t interiorModel;
    float x, y, z;
    float intrX, intrY, intrZ;
    const char* intactName;
    const char* burntName;
};
inline constexpr LandmarkPair kLandmarks[] = {
    { 0x508968BBu, 808.31f, -273.73f, 18.34f, 815.5f, -256.0f, 15.5f, "rh5a_ksun",      "rh5aburnt_ksun"      }, // Roman's Cab Depot
    { 0u, 808.31f, -273.73f, 18.34f, 815.5f, -256.0f, 15.5f, "lod_rh5a2_ksun", "lod_rh5aburnt_ksun"  }, // Roman's Cab Depot LOD
    { 0xB073342Cu, 886.09f, -497.56f, 24.08f, 891.0f, -499.0f, 19.4f, "rt4_she_ksun",   "rt4_she_fire_ksun"   }, // Roman's Hove Beach Apt
};
// A streamed exterior can already be intact while its interior is still unavailable.
// Recheck the local handle on proximity ticks, without repeatedly activating the same room.
template<class Lookup, class Activate>
void RestoreLandmarkInterior(uint32_t model, uint32_t& lastHandle, Lookup lookup, Activate activate) {
    if (!model) return;
    for (const auto& lm : kLandmarks) {
        if (lm.interiorModel != model) continue;
        uint32_t handle = 0;
        lookup(lm.intrX, lm.intrY, lm.intrZ, &handle);
        if (handle && handle != lastHandle) activate(handle, true);
        lastHandle = handle;
        return;
    }
}

} // namespace gciv::policy
