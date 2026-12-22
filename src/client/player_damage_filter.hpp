#pragma once

#include "../shared/exe_sites.hpp"
#include "../shared/player_damage_policy.hpp"
#include "iv_natives.hpp"
#include "script_native_hook.hpp"

#include <array>
#include <cstdint>
#include <cstring>

namespace gciv {

// The game simulates remote animations and vehicles locally. Filter just their
// native damage to the real player so the observed hit can be applied once.
class PlayerDamageFilter {
public:
    static PlayerDamageFilter& Instance() {
        static PlayerDamageFilter filter;
        return filter;
    }

    void Install() {
        const auto base = IVHooks::Instance().GetExeBase();
        if (!base) return;
        // CPhysical damage eligibility, called by the ped damage response
        // calculator and by the other physics damage paths.
        static constexpr uint8_t damageSignature[] = {0x56, 0x8B, 0xF1, 0x8B, 0x46, 0x6C, 0x85, 0xC0, 0x74, 0x13};
        exe_sites::FirstAccepted([&](const exe_sites::Build& build) {
            stub_ = InstallEntry(reinterpret_cast<uint8_t*>(base + build.damageCheck), damageSignature);
            return stub_ != nullptr;
        });
        if (stub_) {
            original_ = reinterpret_cast<CanDamage>(stub_->origHandler);
            InterlockedExchange(reinterpret_cast<volatile LONG*>(&stub_->detourFn),
                                reinterpret_cast<LONG>(&Detour));
        }

        // CExplosion::AddExplosion, the function called by ADD_EXPLOSION
        // (0xBD1D08) and by native projectile and vehicle explosions.
        static constexpr uint8_t blastSignature[] = {0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF0, 0x81, 0xEC, 0x98};
        exe_sites::FirstAccepted([&](const exe_sites::Build& build) {
            blastStub_ = InstallEntry(reinterpret_cast<uint8_t*>(base + build.addExplosion), blastSignature);
            return blastStub_ != nullptr;
        });
        if (blastStub_) {
            originalBlast_ = reinterpret_cast<AddExplosion>(blastStub_->origHandler);
            InterlockedExchange(reinterpret_cast<volatile LONG*>(&blastStub_->detourFn),
                                reinterpret_cast<LONG>(&DetourExplosion));
        }
        GCIV_LOG("Friendly fire: native damage filter %s, explosion capture %s",
                 stub_ ? "installed" : "unavailable", blastStub_ ? "installed" : "unavailable");
    }

    void Uninstall() {
        if (stub_) InterlockedExchange(reinterpret_cast<volatile LONG*>(&stub_->detourFn), 0);
        stub_ = nullptr;
        if (blastStub_) InterlockedExchange(reinterpret_cast<volatile LONG*>(&blastStub_->detourFn), 0);
        blastStub_ = nullptr;
        Clear();
    }

    bool Available() const { return stub_ != nullptr; }

    struct Actor {
        const void* ped = nullptr;
        const void* car = nullptr;
        bool acceptsDamage = false;
    };

    void SetActors(Actor local, const std::array<Actor, 32>& others) {
        if (local.ped != local_.ped) lastReplicaImpactMs_ = 0;
        local_ = local;
        others_ = others;
    }

    // Whoever hit a teammate's copy since the last call (peds or cars).
    template<typename Visitor>
    void DrainAttackers(Visitor visit) {
        for (size_t i = 0; i < attackerCount_; ++i) visit(attackers_[i]);
        attackerCount_ = 0;
    }

    void Clear() {
        SetActors({}, {});
        attackerCount_ = 0;
        blastCount_ = 0;
    }

    struct Blast {
        float x, y, z;
        uint32_t stamp;
        uint8_t type;
    };

    template<typename Visitor>
    void DrainBlasts(Visitor visit) {
        for (size_t i = 0; i < blastCount_; ++i) visit(blasts_[i]);
        blastCount_ = 0;
    }

    bool ReplayExplosion(const uint8_t* owner, float x, float y, float z, uint8_t type) const {
        if (!stub_ || !originalBlast_ || !owner || type > 8) return false;
        // Same call as ADD_EXPLOSION (0xBD1D08), with the second entity
        // argument set to the replica that owns the relayed blast.
        alignas(16) const float pos[] = {x, y, z, 0.0f};
        originalBlast_(
            nullptr, owner, type, 1.0f, pos, 1, 1.0f, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1);
        return true;
    }

private:
    using CanDamage = bool(__thiscall*)(const void*, const void*, uint32_t, bool);
    using AddExplosion = bool(__cdecl*)(const void*, const void*, int, float, const float*,
        int, float, int, int, int, int, int, int, int, int, int, int, int, int);
    static constexpr size_t kCopiedBytes = 6;

    template<size_t N>
    static native_hook::PersistentHookStub* InstallEntry(uint8_t* entry, const uint8_t (&signature)[N]) {
        static_assert(N >= kCopiedBytes, "signature must cover the relocated instructions");
        if (entry[0] == 0xE9) {
            uint32_t displacement = 0;
            std::memcpy(&displacement, entry + 1, sizeof(displacement));
            auto* stub = native_hook::TryReuseExistingStub(reinterpret_cast<uint32_t>(entry + 5) + displacement);
            return stub && std::memcmp(reinterpret_cast<const void*>(stub->origHandler),
                                       signature, kCopiedBytes) == 0 ? stub : nullptr;
        }
        if (std::memcmp(entry, signature, N) != 0) return nullptr;
        auto* original = static_cast<uint8_t*>(
            VirtualAlloc(nullptr, kCopiedBytes + 5, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
        if (!original) return nullptr;
        std::memcpy(original, entry, kCopiedBytes);
        WriteJump(original + kCopiedBytes, entry + kCopiedBytes);
        FlushInstructionCache(GetCurrentProcess(), original, kCopiedBytes + 5);

        auto* stub = native_hook::AllocPersistentStub(reinterpret_cast<uint32_t>(original), 0);
        DWORD oldProtection = 0;
        if (!stub || !VirtualProtect(entry, kCopiedBytes, PAGE_EXECUTE_READWRITE, &oldProtection)) {
            if (stub) VirtualFree(stub, 0, MEM_RELEASE);
            VirtualFree(original, 0, MEM_RELEASE);
            return nullptr;
        }
        WriteJump(entry, stub->code);
        entry[5] = 0x90;
        FlushInstructionCache(GetCurrentProcess(), entry, kCopiedBytes);
        VirtualProtect(entry, kCopiedBytes, oldProtection, &oldProtection);
        return stub;
    }

    static void WriteJump(uint8_t* from, const uint8_t* to) {
        from[0] = 0xE9;
        const uint32_t displacement = reinterpret_cast<uint32_t>(to) - reinterpret_cast<uint32_t>(from + 5);
        std::memcpy(from + 1, &displacement, sizeof(displacement));
    }

    static bool __fastcall Detour(const void* victim, void*, const void* source,
                                  uint32_t weapon, bool testProofs) {
        using Policy = policy::PlayerDamagePolicy;
        auto& self = Instance();
        if (self.local_.ped) {
            // Vehicle and blast playback can still throw a ped into the ground
            // after the corresponding incoming damage has been filtered.
            if (victim == self.local_.ped && weapon == 54 &&
                Policy::IsSecondaryFall(weapon, self.lastReplicaImpactMs_, GetTickCount())) return false;
            for (const Actor& other : self.others_) {
                if (!other.ped && !other.car) break;
                if (victim == self.local_.ped && source &&
                    (source == other.ped || (source == other.car && source != self.local_.car))) {
                    const auto kind = Policy::HitKind(weapon);
                    if (kind == PlayerHitKind::Vehicle || kind == PlayerHitKind::Explosion) {
                        self.lastReplicaImpactMs_ = GetTickCount();
                    }
                    return false;
                }
                if (victim == other.ped && source && source != self.local_.ped &&
                    self.attackerCount_ < self.attackers_.size()) self.attackers_[self.attackerCount_++] = source;
                if (victim == other.ped && (!other.acceptsDamage || (source &&
                    source != self.local_.ped && source != self.local_.car))) return false;
            }
        }
        return self.original_(victim, source, weapon, testProofs);
    }

    static bool __cdecl DetourExplosion(const void* entity, const void* owner, int type,
            float scale, const float* position, int sound, float shake, int unknown, int hideFx,
            int a10, int a11, int a12, int a13, int a14, int a15, int a16, int a17, int a18, int a19) {
        auto& self = Instance();
        const bool created = self.originalBlast_(entity, owner, type, scale, position, sound, shake,
            unknown, hideFx, a10, a11, a12, a13, a14, a15, a16, a17, a18, a19);
        if (!created || !position || type < 0 || type > 8 || !self.local_.ped ||
            self.blastCount_ == self.blasts_.size()) return created;
        for (const auto& other : self.others_) {
            if (!other.ped && !other.car) break;
            if (owner && (owner == other.ped || (owner == other.car && owner != self.local_.car))) return created;
        }
        self.blasts_[self.blastCount_++] = {position[0], position[1], position[2], GetTickCount(),
                                           static_cast<uint8_t>(type)};
        return created;
    }

    native_hook::PersistentHookStub* stub_ = nullptr;
    native_hook::PersistentHookStub* blastStub_ = nullptr;
    CanDamage original_ = nullptr;
    AddExplosion originalBlast_ = nullptr;
    Actor local_{};
    uint32_t lastReplicaImpactMs_ = 0;
    std::array<Actor, 32> others_{};
    std::array<Blast, 16> blasts_{};
    size_t blastCount_ = 0;
    std::array<const void*, 16> attackers_{};
    size_t attackerCount_ = 0;
};

} // namespace gciv
