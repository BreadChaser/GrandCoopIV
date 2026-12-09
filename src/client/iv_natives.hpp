#pragma once

#include "iv_hooks.hpp"
#include <cctype>
#include <cmath>
#include <cstdint>
#include <vector>

namespace gciv {
namespace iv {

using Ped     = int32_t;
using Vehicle = int32_t;
using Player  = int32_t;
using Blip    = int32_t;
using Camera  = int32_t;

// Jenkins One-at-a-Time hash (matches GTA IV GET_HASH_KEY for ASCII model/weapon names)
inline uint32_t Joaat(const char* str) {
    uint32_t hash = 0;
    if (!str) return 0;
    while (*str) {
        char c = *str++;
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
        hash += static_cast<uint8_t>(c);
        hash += (hash << 10);
        hash ^= (hash >> 6);
    }
    hash += (hash << 3);
    hash ^= (hash >> 11);
    hash += (hash << 15);
    return hash;
}

// Well-known GTA IV / EFLC model hashes
namespace Models {
    constexpr uint32_t PLAYER_NIKO     = 0x6F0783F5u; // "player" (verified via GET_HASH_KEY / joaat)
    constexpr uint32_t M_Y_MULTIPLAYER = 0x26C3D079u; // Joaat("m_y_multiplayer") - verified at runtime too
    constexpr uint32_t F_Y_MULTIPLAYER = 0xA4F90E3Bu; // Joaat("f_y_multiplayer")

    inline uint32_t StoryProtagonistForEpisode(int32_t ep) {
        // In GTA IV & EFLC, "player" is always the active episode's protagonist (Niko / Johnny / Luis)
        (void)ep;
        return Joaat("player");
    }
    inline uint32_t MultiplayerMale()   { return Joaat("m_y_multiplayer"); }
    inline uint32_t MultiplayerFemale() { return Joaat("f_y_multiplayer"); }
    inline uint32_t DefaultFallbackCar(){ return Joaat("sultan"); }
} // namespace Models

// ---------------------------------------------------------------------------
// Core Native Wrappers (100% verified hashes & signatures for GTA IV 1.2.0.59)
// ---------------------------------------------------------------------------

template <typename R, typename... Args>
inline R Call(uint32_t hash, Args... args) {
    return IVHooks::Instance().InvokeNative<R>(hash, args...);
}

// --- Player & Episode ---
inline Player GetPlayerId() {
    return static_cast<Player>(Call<uint32_t>(0x62E319C6u));
}
inline void GetPlayerChar(Player player, Ped* outPed) {
    Call<void>(0x511454A9u, player, outPed);
}
inline Ped GetLocalPlayerPed() {
    Ped p = 0;
    GetPlayerChar(GetPlayerId(), &p);
    return p;
}
inline uint32_t GetCurrentEpisode() {
    return Call<uint32_t>(0x7D7619D2u);
}
inline bool IsPlayerPlaying(Player player) {
    return Call<bool>(0x08274BA4u, player);
}
inline bool IsPlayerDead(Player player) {
    return Call<bool>(0x12AE0E27u, player);
}
inline void SetPlayerControl(Player player, bool enable) {
    Call<void>(0x1A6203EAu, player, enable);
}
inline void SetCameraControlsDisabledWithPlayerControls(bool disabled) {
    Call<void>(0x3C714F12u, disabled);
}
inline void SetPlayerInvincible(Player player, bool enable) {
    Call<void>(0x7E9E02E1u, player, enable);
}
inline void ChangePlayerModel(Player player, uint32_t model) {
    Call<void>(0x232F1A85u, player, model);
}
inline bool IsPlayerTargettingAnything(Player player) {
    return Call<bool>(0x665F6BB7u, player);
}
inline void StoreWantedLevel(Player player, uint32_t* outLevel) {
    Call<void>(0x12AA6D71u, player, outLevel);
}
inline void AlterWantedLevel(Player player, uint32_t level) {
    Call<void>(0x60C80EC9u, player, level);
}
inline void AlterWantedLevelNoDrop(Player player, uint32_t level) {
    Call<void>(0x5F3B6079u, player, level);
}
inline void ApplyWantedLevelChangeNow(Player player) {
    Call<void>(0x705A6ED9u, player);
}
inline void ClearWantedLevel(Player player) {
    Call<void>(0x205622ACu, player);
}
inline uint32_t GetPlayerRadioStationIndex() {
    return Call<uint32_t>(0x4E493AAFu);
}
inline void RetuneRadioToStationIndex(uint32_t stationIndex) {
    Call<void>(0x48ED6432u, stationIndex);
}
inline void GetPlayersLastCarNoSave(Vehicle* outVeh) {
    Call<void>(0x12067E8Du, outVeh);
}

// --- Character / Ped ---
inline bool DoesCharExist(Ped ped) {
    return ped != 0 && Call<bool>(0x46531797u, ped);
}
inline bool IsCharDead(Ped ped) {
    return Call<bool>(0x6A6B4F18u, ped);
}
inline void GetCharCoordinates(Ped ped, float* x, float* y, float* z) {
    Call<void>(0x2B5C06E6u, ped, x, y, z);
}
inline void SetCharCoordinates(Ped ped, float x, float y, float z) {
    Call<void>(0x689D0F5Fu, ped, x, y, z);
}
inline void SetCharCoordinatesNoOffset(Ped ped, float x, float y, float z) {
    Call<void>(0x57C758F0u, ped, x, y, z);
}
inline void GetCharHeading(Ped ped, float* heading) {
    Call<void>(0x057A3AC7u, ped, heading);
}
inline void SetCharHeading(Ped ped, float heading) {
    Call<void>(0x46B5523Bu, ped, heading);
}
inline void GetCharVelocity(Ped ped, float* vx, float* vy, float* vz) {
    Call<void>(0x3B977FD4u, ped, vx, vy, vz);
}
inline void SetCharVelocity(Ped ped, float vx, float vy, float vz) {
    Call<void>(0x07C76803u, ped, vx, vy, vz);
}
inline void GetCharSpeed(Ped ped, float* speed) {
    Call<void>(0x3E156AFCu, ped, speed);
}
inline void GetCharHealth(Ped ped, uint32_t* health) {
    Call<void>(0x4B6C2256u, ped, health);
}
inline void SetCharHealth(Ped ped, uint32_t health) {
    Call<void>(0x575E2880u, ped, health);
}
inline void SetCharMaxHealth(Ped ped, uint32_t health) {
    Call<void>(0x08A453C9u, ped, health);
}
inline void GetCharArmour(Ped ped, uint32_t* armour) {
    Call<void>(0x3C756E54u, ped, armour);
}
inline void AddArmourToChar(Ped ped, uint32_t amount) {
    Call<void>(0x1C623537u, ped, amount);
}
inline void DamageChar(Ped ped, uint32_t hitPoints, bool unknownFalse = false) {
    Call<void>(0x6045426Eu, ped, hitPoints, unknownFalse);
}
inline void GetCharModel(Ped ped, uint32_t* model) {
    Call<void>(0x0A3D60CEu, ped, model);
}
inline void CreateChar(int32_t pedType, uint32_t model, float x, float y, float z, Ped* outPed, bool unknownTrue = true) {
    Call<void>(0x4A673763u, pedType, model, x, y, z, outPed, unknownTrue);
}
inline void DeleteChar(Ped* pPed) {
    Call<void>(0x0E3B49BFu, pPed);
}
inline void MarkCharAsNoLongerNeeded(Ped* pPed) {
    Call<void>(0x0B774604u, pPed);
}
inline void SetCharAsMissionChar(Ped ped) {
    Call<void>(0x60EC0540u, ped);
}
inline void SetCharInvincible(Ped ped, bool enable) {
    Call<void>(0x2A58578Bu, ped, enable);
}
inline void SetCharProofs(Ped ped, bool bullet, bool fire, bool explosion, bool collision, bool melee) {
    Call<void>(0x76F25B4Bu, ped, bullet, fire, explosion, collision, melee);
}
inline void FreezeCharPosition(Ped ped, bool frozen) {
    Call<void>(0x20266A86u, ped, frozen);
}
inline void SetCharCollision(Ped ped, bool set) {
    Call<void>(0x2A7413EBu, ped, set);
}
inline void SetCharVisible(Ped ped, bool visible) {
    Call<void>(0x04CF0105u, ped, visible);
}
inline void SetCharRelationshipGroup(Ped ped, uint32_t group) {
    Call<void>(0x61822A3Cu, ped, group);
}
inline void SetCharRelationship(Ped ped, uint32_t level, uint32_t group) {
    Call<void>(0x6D9538E1u, ped, level, group);
}
inline void SetBlockingOfNonTemporaryEvents(Ped ped, bool block) {
    Call<void>(0x76247429u, ped, block);
}
inline void SetCharKeepTask(Ped ped, bool keep) {
    Call<void>(0x264009D3u, ped, keep);
}
inline void SetCharNeverTargetted(Ped ped, bool set) {
    Call<void>(0x5EA84115u, ped, set);
}
inline void SetCharSuffersCriticalHits(Ped ped, bool set) {
    Call<void>(0x154E450Eu, ped, set);
}
inline void SetCharWillFlyThroughWindscreen(Ped ped, bool set) {
    Call<void>(0x6FC75ABDu, ped, set);
}
inline void SetCharDropsWeaponsWhenDead(Ped ped, bool set) {
    Call<void>(0x2D43113Au, ped, set);
}
inline void SetCharCantBeDraggedOut(Ped ped, bool set) {
    Call<void>(0x2E5C36C0u, ped, set);
}
inline void SetCharStayInCarWhenJacked(Ped ped, bool set) {
    Call<void>(0x1A02748Fu, ped, set);
}
inline void ClearCharTasks(Ped ped) {
    Call<void>(0x4AB470F3u, ped);
}
inline void ClearCharTasksImmediately(Ped ped) {
    Call<void>(0x3C116620u, ped);
}
inline bool IsCharDucking(Ped ped) {
    return Call<bool>(0x495D6021u, ped);
}
inline void SetCharDucking(Ped ped, bool duck) {
    Call<int32_t>(0x64302F16u, ped, duck);
}
inline bool IsCharInAnyCar(Ped ped) {
    return Call<bool>(0x71184DA3u, ped);
}
inline bool IsCharInCar(Ped ped, Vehicle veh) {
    return Call<bool>(0x7D037B40u, ped, veh);
}
inline bool IsCharSittingInCar(Ped ped, Vehicle veh) {
    return Call<bool>(0x309C265Bu, ped, veh);
}
inline bool IsCharSittingInAnyCar(Ped ped) {
    return Call<bool>(0x1DBD7385u, ped);
}
inline bool IsCharOnFoot(Ped ped) {
    return Call<bool>(0x10A86CF4u, ped);
}
inline bool IsCharInAir(Ped ped) {
    return Call<bool>(0x23C15141u, ped);
}
inline bool IsCharShooting(Ped ped) {
    return Call<bool>(0x324D1594u, ped);
}
inline bool IsCharInMeleeCombat(Ped ped) {
    return Call<bool>(0x68855BE7u, ped);
}
inline bool IsPedInCombat(Ped ped) {
    return Call<bool>(0x020106D6u, ped);
}
inline bool IsCharStopped(Ped ped) {
    return Call<bool>(0x0CA614E6u, ped);
}
inline bool IsCharOnScreen(Ped ped) {
    return Call<bool>(0x59471B11u, ped);
}
inline void GetCarCharIsUsing(Ped ped, Vehicle* outVeh) {
    Call<void>(0x1B067237u, ped, outVeh);
}
inline void StoreCarCharIsInNoSave(Ped ped, Vehicle* outVeh) {
    Call<void>(0x21CC647Fu, ped, outVeh);
}
inline void WarpCharIntoCar(Ped ped, Vehicle veh) {
    Call<void>(0x73D3504Au, ped, veh);
}
inline void WarpCharIntoCarAsPassenger(Ped ped, Vehicle veh, uint32_t seatIdx) {
    Call<void>(0x172376FEu, ped, veh, seatIdx);
}
inline void WarpCharFromCarToCoord(Ped ped, float x, float y, float z) {
    Call<void>(0x6A77506Au, ped, x, y, z);
}
inline void TaskLeaveCar(Ped ped, Vehicle veh) {
    Call<void>(0x6B85214Eu, ped, veh);
}
inline void TaskLeaveAnyCar(Ped ped) {
    Call<void>(0x1114089Du, ped);
}
inline void TaskGoStraightToCoord(Ped ped, float x, float y, float z, uint32_t moveSpeed, uint32_t timeoutMs) {
    Call<void>(0x19591255u, ped, x, y, z, moveSpeed, timeoutMs);
}
inline void TaskAimGunAtCoord(Ped ped, float x, float y, float z, uint32_t durationMs) {
    Call<void>(0x0AA202B0u, ped, x, y, z, durationMs);
}
inline void TaskShootAtCoord(Ped ped, float x, float y, float z, uint32_t durationMs, uint32_t shootMode = 3) {
    Call<void>(0x705231A9u, ped, x, y, z, durationMs, shootMode);
}
inline void TaskStandStill(Ped ped, int32_t durationMs) {
    Call<void>(0x524C4CB5u, ped, durationMs);
}
inline void TaskTurnCharToFaceCoord(Ped ped, float x, float y, float z) {
    Call<void>(0x51517B11u, ped, x, y, z);
}
inline bool GetCurrentCharWeapon(Ped ped, uint32_t* outWeapon) {
    return Call<bool>(0x5AB8289Fu, ped, outWeapon);
}
inline bool HasCharGotWeapon(Ped ped, uint32_t weapon) {
    return Call<bool>(0x11F759DEu, ped, weapon);
}
inline void GiveWeaponToChar(Ped ped, uint32_t weapon, uint32_t ammo, bool showNow = false) {
    Call<void>(0x03E90416u, ped, weapon, ammo, showNow);
}
inline void SetCurrentCharWeapon(Ped ped, uint32_t weapon, bool immediate = true) {
    Call<void>(0x6CF44DD6u, ped, weapon, immediate);
}
inline void RemoveAllCharWeapons(Ped ped) {
    Call<void>(0x6BA520F0u, ped);
}
inline bool HasCharBeenDamagedByChar(Ped ped, Ped attacker, bool unknownFalse = false) {
    return Call<bool>(0x1DD624A0u, ped, attacker, unknownFalse);
}
inline void ClearCharLastDamageEntity(Ped ped) {
    Call<void>(0x0AB9317Bu, ped);
}
inline void FireSingleBullet(float x1, float y1, float z1, float x2, float y2, float z2, uint32_t damage = 1) {
    Call<void>(0x30975326u, x1, y1, z1, x2, y2, z2, damage);
}
inline void AddExplosion(float x, float y, float z, int32_t explosionType, float sizeScale,
                         bool makeSound = true, bool noFx = false, float camShake = 1.0f) {
    Call<void>(0x32DA5E3Au, x, y, z, explosionType, sizeScale, makeSound, noFx, camShake);
}
inline bool IsExplosionInSphere(int32_t explosionType, float x, float y, float z, float radius) {
    return Call<bool>(0x47A77D2Eu, explosionType, x, y, z, radius);
}
inline void GetOffsetFromCharInWorldCoords(Ped ped, float ox, float oy, float oz, float* x, float* y, float* z) {
    Call<void>(0x737F24F9u, ped, ox, oy, oz, x, y, z);
}
inline void GetPedBonePosition(Ped ped, uint32_t bone, float ox, float oy, float oz, Vec3Native* outPos) {
    Call<void>(0x43475BB3u, ped, bone, ox, oy, oz, outPos);
}
inline void SetCharComponentVariation(Ped ped, uint32_t comp, uint32_t drawable, uint32_t texture) {
    Call<void>(0x71A52973u, ped, comp, drawable, texture);
}
inline void SetCharDefaultComponentVariation(Ped ped) {
    Call<void>(0x4FB30DB6u, ped);
}
inline uint32_t GetNumberOfCharDrawableVariations(Ped ped, uint32_t comp) {
    return Call<uint32_t>(0x3C293296u, ped, comp);
}
inline uint32_t GetNumberOfCharTextureVariations(Ped ped, uint32_t comp, uint32_t drawable) {
    return Call<uint32_t>(0x06C4113Eu, ped, comp, drawable);
}
inline uint32_t GetCharDrawableVariation(Ped ped, uint32_t comp) {
    return Call<uint32_t>(0x1A1A6D83u, ped, comp);
}
inline uint32_t GetCharTextureVariation(Ped ped, uint32_t comp) {
    return Call<uint32_t>(0x3A7B78C5u, ped, comp);
}
inline void SetCharPropIndex(Ped ped, uint32_t propType, uint32_t index) {
    Call<void>(0x5FE95249u, ped, propType, index);
}
inline void SetCharPropIndexTexture(Ped ped, uint32_t propType, uint32_t index, uint32_t tex) {
    Call<void>(0x57390041u, ped, propType, index, tex);
}
inline void ClearCharProp(Ped ped, uint32_t propType) {
    Call<void>(0x51546112u, ped, propType);
}
inline void ClearAllCharProps(Ped ped) {
    Call<void>(0x232A52FAu, ped);
}
inline void GetPedType(Ped ped, uint32_t* outType) {
    Call<void>(0x18F477E1u, ped, outType);
}

// --- Vehicles ---
inline bool DoesVehicleExist(Vehicle veh) {
    return veh != 0 && Call<bool>(0x67A42263u, veh);
}
inline void CreateCar(uint32_t modelHash, float x, float y, float z, Vehicle* outVeh, bool unknownTrue = true) {
    Call<void>(0x2F1D6843u, modelHash, x, y, z, outVeh, unknownTrue);
}
inline void DeleteCar(Vehicle* pVeh) {
    Call<void>(0x7F71342Du, pVeh);
}
inline void MarkCarAsNoLongerNeeded(Vehicle* pVeh) {
    Call<void>(0x20C76FD1u, pVeh);
}
inline void SetCarAsMissionCar(Vehicle veh) {
    Call<void>(0x210A33B2u, veh);
}
inline bool IsCarAMissionCar(Vehicle veh) {
    return Call<bool>(0x7A422E14u, veh);
}
inline bool IsCarDead(Vehicle veh) {
    return Call<bool>(0x2AAB340Au, veh);
}
inline void GetCarModel(Vehicle veh, uint32_t* model) {
    Call<void>(0x5FF84497u, veh, model);
}
inline void GetCarCoordinates(Vehicle veh, float* x, float* y, float* z) {
    Call<void>(0x2D432EABu, veh, x, y, z);
}
inline void SetCarCoordinates(Vehicle veh, float x, float y, float z) {
    Call<void>(0x567B6C56u, veh, x, y, z);
}
inline void SetCarCoordinatesNoOffset(Vehicle veh, float x, float y, float z) {
    Call<void>(0x12D64378u, veh, x, y, z);
}
inline void GetCarHeading(Vehicle veh, float* heading) {
    Call<void>(0x46803CFAu, veh, heading);
}
inline void SetCarHeading(Vehicle veh, float heading) {
    Call<void>(0x75E40528u, veh, heading);
}
inline void GetVehicleQuaternion(Vehicle veh, float* x, float* y, float* z, float* w) {
    Call<void>(0x6C5871D6u, veh, x, y, z, w);
}
inline void SetVehicleQuaternion(Vehicle veh, float x, float y, float z, float w) {
    Call<void>(0x43573596u, veh, x, y, z, w);
}
inline void GetCarSpeed(Vehicle veh, float* speed) {
    Call<void>(0x16DD2D00u, veh, speed);
}
inline void GetCarSpeedVector(Vehicle veh, Vec3Native* outVec, bool relative = false) {
    Call<void>(0x112E7FB1u, veh, outVec, relative);
}
inline void SetCarForwardSpeed(Vehicle veh, float speed) {
    Call<void>(0x65BB0060u, veh, speed);
}
inline void GetCarHealth(Vehicle veh, uint32_t* health) {
    Call<void>(0x4D417CD3u, veh, health);
}
inline void SetCarHealth(Vehicle veh, uint32_t health) {
    Call<void>(0x49B6525Cu, veh, health);
}
inline float GetEngineHealth(Vehicle veh) {
    return Call<float>(0x2B0A05E0u, veh);
}
inline void SetEngineHealth(Vehicle veh, float health) {
    Call<void>(0x3F413561u, veh, health);
}
inline void ExplodeCar(Vehicle veh, bool unknownTrue = true, bool unknownFalse = false) {
    Call<void>(0x505518A2u, veh, unknownTrue, unknownFalse);
}
inline void FixCar(Vehicle veh) {
    Call<void>(0x3D562F78u, veh);
}
inline void GetCarColours(Vehicle veh, int32_t* c1, int32_t* c2) {
    Call<void>(0x6CAC3D62u, veh, c1, c2);
}
inline void ChangeCarColour(Vehicle veh, int32_t c1, int32_t c2) {
    Call<void>(0x06441EAFu, veh, c1, c2);
}
inline void GetExtraCarColours(Vehicle veh, int32_t* c3, int32_t* c4) {
    Call<void>(0x25B87BCAu, veh, c3, c4);
}
inline void SetExtraCarColours(Vehicle veh, int32_t c3, int32_t c4) {
    Call<void>(0x6CB14354u, veh, c3, c4);
}
inline void LockCarDoors(Vehicle veh, uint32_t lockStatus) {
    Call<void>(0x6702757Cu, veh, lockStatus);
}
inline void GetCarDoorLockStatus(Vehicle veh, uint32_t* lockStatus) {
    Call<void>(0x774426C2u, veh, lockStatus);
}
inline void GetMaximumNumberOfPassengers(Vehicle veh, uint32_t* maxPass) {
    Call<void>(0x554014F1u, veh, maxPass);
}
inline void GetNumberOfPassengers(Vehicle veh, uint32_t* numPass) {
    Call<void>(0x5BE30681u, veh, numPass);
}
inline bool IsCarPassengerSeatFree(Vehicle veh, uint32_t seatIdx) {
    return Call<bool>(0x1BDA0DA5u, veh, seatIdx);
}
inline void GetCharInCarPassengerSeat(Vehicle veh, uint32_t seatIdx, Ped* outPed) {
    Call<void>(0x5E756B51u, veh, seatIdx, outPed);
}
inline void GetDriverOfCar(Vehicle veh, Ped* outPed) {
    Call<void>(0x22457083u, veh, outPed);
}
inline void ForceCarLights(Vehicle veh, int32_t mode) {
    Call<void>(0x71B81DE7u, veh, mode);
}
inline void SetCarLightsOn(Vehicle veh, bool on) {
    Call<void>(0x22888C5Au, veh, on);
}
inline void SwitchCarSiren(Vehicle veh, bool on) {
    Call<void>(0x7781290Fu, veh, on);
}
inline bool IsCarSirenOn(Vehicle veh) {
    return Call<bool>(0x129A1569u, veh);
}
inline void SetCarEngineOn(Vehicle veh, bool on, bool instant) {
    Call<void>(0x0CAA42D0u, veh, on, instant);
}
inline void SetCarOnGroundProperly(Vehicle veh) {
    Call<int32_t>(0x0E717E98u, veh);
}
inline void SetCarCollision(Vehicle veh, bool set) {
    Call<void>(0x6A9033B3u, veh, set);
}
inline void FreezeCarPosition(Vehicle veh, bool frozen) {
    Call<void>(0x295C4C52u, veh, frozen);
}
inline void SetCarProofs(Vehicle veh, bool bullet, bool fire, bool explosion, bool collision, bool melee) {
    Call<void>(0x137C35BAu, veh, bullet, fire, explosion, collision, melee);
}
inline void SetCarStrong(Vehicle veh, bool strong) {
    Call<void>(0x61F40670u, veh, strong);
}
inline void SetVehicleSteerBias(Vehicle veh, float bias) {
    Call<void>(0x091D1480u, veh, bias);
}
inline void GetOffsetFromCarInWorldCoords(Vehicle veh, float ox, float oy, float oz, float* x, float* y, float* z) {
    Call<void>(0x7F8D3DD9u, veh, ox, oy, oz, x, y, z);
}
inline bool HasCarBeenDamagedByChar(Vehicle veh, Ped ped) {
    return Call<bool>(0x61487DBFu, veh, ped);
}
inline void ClearCarLastDamageEntity(Vehicle veh) {
    Call<void>(0x4D6665F7u, veh);
}
inline bool IsCarStopped(Vehicle veh) {
    return Call<bool>(0x4A000F52u, veh);
}

// --- Model Streaming & World Position ---
inline bool IsModelInCdimage(uint32_t model) {
    return Call<bool>(0x771C2838u, model);
}
inline void RequestModel(uint32_t model) {
    Call<void>(0x502B5185u, model);
}
inline bool HasModelLoaded(uint32_t model) {
    return Call<bool>(0x4E61480Au, model);
}
inline void MarkModelAsNoLongerNeeded(uint32_t model) {
    Call<void>(0x00FA0E33u, model);
}
inline bool IsThisModelAVehicle(uint32_t model) {
    return Call<bool>(0x62BC0AEEu, model);
}
inline bool IsThisModelAPed(uint32_t model) {
    return Call<bool>(0x0E2438E5u, model);
}
inline uint32_t GetHashKey(const char* name) {
    return Call<uint32_t>(0x68FF7165u, const_cast<char*>(name));
}
inline void RequestCollisionAtPosn(float x, float y, float z) {
    Call<void>(0x12ED0BC9u, x, y, z);
}
inline bool GetGroundZFor3dCoord(float x, float y, float z, float* outZ) {
    return Call<int32_t>(0x6D902EE3u, x, y, z, outZ) != 0;
}
inline bool GetClosestCarNodeWithHeading(float x, float y, float z, float* rx, float* ry, float* rz, float* rh) {
    return Call<bool>(0x371467E0u, x, y, z, rx, ry, rz, rh);
}
inline bool GetSafePositionForChar(float x, float y, float z, bool onPavement, float* rx, float* ry, float* rz) {
    return Call<bool>(0x5D877285u, x, y, z, onPavement, rx, ry, rz);
}

// --- World, Weather, Time, Density, Mission ---
inline void GetCurrentWeather(uint32_t* weather) {
    Call<void>(0x27E421EAu, weather);
}
inline void ForceWeatherNow(uint32_t weather) {
    Call<void>(0x63737D31u, weather);
}
inline void ReleaseWeather() {
    Call<void>(0x3A115D9Du);
}
inline void GetTimeOfDay(uint32_t* hour, uint32_t* minute) {
    Call<void>(0x384B3876u, hour, minute);
}
inline void SetTimeOfDay(uint32_t hour, uint32_t minute) {
    Call<void>(0x52100540u, hour, minute);
}
inline void ForceTimeOfDay(uint32_t hour, uint32_t minute) {
    Call<void>(0x0B9B5070u, hour, minute);
}
inline void ReleaseTimeOfDay() {
    Call<void>(0x2AD2206Eu);
}
inline void SetCarDensityMultiplier(float d) {
    Call<void>(0x0AA73A12u, d);
}
inline void SetRandomCarDensityMultiplier(float d) {
    Call<void>(0x073505E0u, d);
}
inline void SetParkedCarDensityMultiplier(float d) {
    Call<void>(0x010C7044u, d);
}
inline void SetPedDensityMultiplier(float d) {
    Call<void>(0x540F2DF7u, d);
}
inline void SetScenarioPedDensityMultiplier(float d1, float d2) {
    Call<void>(0x3F0022F7u, d1, d2);
}
inline bool GetMissionFlag() {
    return Call<bool>(0x2BC64736u);
}
inline bool IsPauseMenuActive() {
    return Call<bool>(0x6C4568A7u);
}
inline float Timestep() {
    return Call<float>(0x35694DDCu);
}

// --- Cutscenes & Screen Fades ---
inline void InitCutscene(const char* name) {
    Call<void>(0x47E50BD3u, const_cast<char*>(name));
}
inline void StartCutsceneNow(const char* name) {
    Call<void>(0x53591DD7u, const_cast<char*>(name));
}
inline void StartCutscene() {
    Call<void>(0x5F752F19u);
}
inline void StopCutscene() {
    Call<void>(0x50FF1428u);
}
inline void ClearCutscene() {
    Call<void>(0x79611458u);
}
inline bool HasCutsceneLoaded() {
    return Call<bool>(0x5DE43980u);
}
inline bool HasCutsceneFinished() {
    return Call<bool>(0x4ECE1AD2u);
}
inline void MakePlayerSafeForCutscene(Player player) {
    Call<void>(0x45852A03u, player);
}
inline void DoScreenFadeOut(uint32_t ms) {
    Call<void>(0x65DE621Cu, ms);
}
inline void DoScreenFadeIn(uint32_t ms) {
    Call<void>(0x04D72200u, ms);
}
inline bool IsScreenFadedOut() {
    return Call<bool>(0x59EE3A11u);
}
inline bool IsScreenFadedIn() {
    return Call<bool>(0x5E0713B2u);
}

// --- Blips ---
inline void AddBlipForChar(Ped ped, Blip* outBlip) {
    Call<void>(0x19A64C5Du, ped, outBlip);
}
inline void AddBlipForCar(Vehicle veh, Blip* outBlip) {
    Call<void>(0x6D21564Du, veh, outBlip);
}
inline void AddBlipForCoord(float x, float y, float z, Blip* outBlip) {
    Call<void>(0x3E7D3074u, x, y, z, outBlip);
}
inline void RemoveBlip(Blip blip) {
    Call<void>(0x7BBF3625u, blip);
}
inline bool DoesBlipExist(Blip blip) {
    return blip != 0 && Call<bool>(0x590A6FF4u, blip);
}
inline void ChangeBlipColour(Blip blip, int32_t colour) {
    Call<void>(0x1D8800E3u, blip, colour);
}
inline void ChangeBlipSprite(Blip blip, uint32_t sprite) {
    Call<void>(0x6A90123Du, blip, sprite);
}
inline void ChangeBlipScale(Blip blip, float scale) {
    Call<void>(0x44D349D9u, blip, scale);
}
inline void ChangeBlipNameFromAscii(Blip blip, const char* name) {
    Call<void>(0x6C9F2330u, blip, const_cast<char*>(name));
}
inline void SetBlipAsShortRange(Blip blip, bool shortRange) {
    Call<void>(0x2ED90276u, blip, shortRange);
}
inline void SetBlipAsFriendly(Blip blip, bool friendly) {
    Call<void>(0x0580462Au, blip, friendly);
}
inline Blip GetFirstBlipInfoId(uint32_t sprite) {
    return Call<Blip>(0x3BD729E9u, sprite);
}
inline Blip GetNextBlipInfoId(uint32_t sprite) {
    return Call<Blip>(0x154932F0u, sprite);
}
inline void GetBlipCoords(Blip blip, Vec3Native* outPos) {
    Call<void>(0x4C1E75DBu, blip, outPos);
}
inline void GetBlipColour(Blip blip, int32_t* outColour) {
    Call<void>(0x59B425DAu, blip, outColour);
}
inline uint32_t GetBlipSprite(Blip blip) {
    return Call<uint32_t>(0x30B1316Bu, blip);
}
inline uint32_t GetBlipInfoIdDisplay(Blip blip) {
    return Call<uint32_t>(0x1B731C3Fu, blip);
}
inline bool IsBlipShortRange(Blip blip) {
    return Call<bool>(0x32E84B6Au, blip);
}

// --- HUD, Drawing, Text, Camera & Viewport ---
inline void DrawRect(float cx, float cy, float w, float h, uint32_t r, uint32_t g, uint32_t b, uint32_t a) {
    Call<void>(0x3B2526E3u, cx, cy, w, h, r, g, b, a);
}
inline void SetTextScale(float sx, float sy) {
    Call<void>(0x02C069E5u, sx, sy);
}
inline void SetTextColour(uint32_t r, uint32_t g, uint32_t b, uint32_t a) {
    Call<void>(0x19C967B5u, r, g, b, a);
}
inline void SetTextDropshadow(bool shadow, uint32_t r, uint32_t g, uint32_t b, uint32_t a) {
    Call<void>(0x58F5023Fu, shadow, r, g, b, a);
}
inline void SetTextEdge(bool edge, uint32_t r, uint32_t g, uint32_t b, uint32_t a) {
    Call<void>(0x2D7A725Du, edge, r, g, b, a);
}
inline void SetTextFont(uint32_t font) {
    Call<void>(0x75363BB5u, font);
}
inline void SetTextCentre(bool centre) {
    Call<void>(0x204A6AA4u, centre);
}
inline void SetTextRightJustify(bool right) {
    Call<void>(0x748B78B6u, right);
}
inline void SetTextWrap(float startX, float endX) {
    Call<void>(0x19D006EBu, startX, endX);
}
inline void SetTextProportional(bool prop) {
    Call<void>(0x15585A65u, prop);
}
inline void SetTextBackground(bool bg) {
    Call<void>(0x768F5140u, bg);
}
inline void SetTextDrawBeforeFade(bool before) {
    Call<void>(0x6CFD0610u, before);
}
inline void DisplayTextWithLiteralString(float x, float y, const char* gxtName, const char* literalStr) {
    Call<void>(0x661B239Au, x, y, const_cast<char*>(gxtName), const_cast<char*>(literalStr));
}
inline void PrintStringWithLiteralStringNow(const char* gxtName, const char* text, uint32_t timeMs, bool enable = true) {
    Call<void>(0x0CA539D6u, const_cast<char*>(gxtName), const_cast<char*>(text), timeMs, enable);
}
inline void GetScreenResolution(float* outW, float* outH) {
    Call<void>(0x0D8A1BCFu, outW, outH);
}
inline void GetGameCam(Camera* outCam) {
    Call<void>(0x0B2A2801u, outCam);
}
inline void GetCamPos(Camera cam, float* x, float* y, float* z) {
    Call<void>(0x60C22E93u, cam, x, y, z);
}
inline void GetCamRot(Camera cam, float* rx, float* ry, float* rz) {
    Call<void>(0x51A06698u, cam, rx, ry, rz);
}
inline void GetCamFov(Camera cam, float* fov) {
    Call<void>(0x7BF4652Du, cam, fov);
}
inline void GetMousePosition(int32_t* x, int32_t* y) {
    Call<void>(0x0ECB2DEEu, x, y);
}

// --- Safe Pool Enumeration Helpers ---
inline void GetAllPedHandles(std::vector<Ped>& out) {
    static std::vector<int32_t> raw;
    IVHooks::Instance().GetRawPedHandles(raw);
    out.clear();
    out.reserve(raw.size());
    for (int32_t h : raw) {
        if (DoesCharExist(h)) {
            out.push_back(h);
        }
    }
}

inline void GetAllVehicleHandles(std::vector<Vehicle>& out) {
    static std::vector<int32_t> raw;
    IVHooks::Instance().GetRawVehicleHandles(raw);
    out.clear();
    out.reserve(raw.size());
    for (int32_t h : raw) {
        if (DoesVehicleExist(h)) {
            out.push_back(h);
        }
    }
}

// World-to-screen projection using active game camera (safe, zero native-arg ambiguity)
inline bool WorldToScreen(float wx, float wy, float wz, float& outSx, float& outSy) {
    Camera cam = 0;
    GetGameCam(&cam);
    if (cam == 0) return false;

    float cx = 0, cy = 0, cz = 0;
    float rx = 0, ry = 0, rz = 0;
    float fovDeg = 45.0f;
    GetCamPos(cam, &cx, &cy, &cz);
    GetCamRot(cam, &rx, &ry, &rz);
    GetCamFov(cam, &fovDeg);
    if (fovDeg < 10.0f || fovDeg > 130.0f) fovDeg = 45.0f;

    constexpr float kDeg2Rad = 0.017453292519943295f;
    float pitch = rx * kDeg2Rad;
    float roll  = ry * kDeg2Rad;
    float yaw   = rz * kDeg2Rad;

    float cp = std::cos(pitch), sp = std::sin(pitch);
    float cr = std::cos(roll),  sr = std::sin(roll);
    float cyw = std::cos(yaw),  syw = std::sin(yaw);

    // GTA IV camera forward (+Y rotated by ZXY), right (+X), up (+Z)
    float fwdX = -syw * cp;
    float fwdY =  cyw * cp;
    float fwdZ =  sp;

    float rightX =  cyw * cr + syw * sp * sr;
    float rightY =  syw * cr - cyw * sp * sr;
    float rightZ = -cp * sr;

    float upX = -cyw * sr + syw * sp * cr;
    float upY = -syw * sr - cyw * sp * cr;
    float upZ =  cp * cr;

    float dx = wx - cx;
    float dy = wy - cy;
    float dz = wz - cz;

    float depth = dx * fwdX + dy * fwdY + dz * fwdZ;
    if (depth <= 0.25f) return false;

    float sx = dx * rightX + dy * rightY + dz * rightZ;
    float sy = dx * upX    + dy * upY    + dz * upZ;

    float screenW = 1280.0f, screenH = 720.0f;
    GetScreenResolution(&screenW, &screenH);
    float aspect = (screenH > 1.0f) ? (screenW / screenH) : (16.0f / 9.0f);

    float tanHalfV = std::tan(0.5f * fovDeg * kDeg2Rad);
    float tanHalfH = tanHalfV * aspect;
    if (tanHalfV < 0.01f || tanHalfH < 0.01f) return false;

    float ndcX = sx / (depth * tanHalfH);
    float ndcY = sy / (depth * tanHalfV);
    if (ndcX < -1.1f || ndcX > 1.1f || ndcY < -1.1f || ndcY > 1.1f) return false;

    outSx = 0.5f + 0.5f * ndcX;
    outSy = 0.5f - 0.5f * ndcY;
    return true;
}

} // namespace iv
} // namespace gciv
