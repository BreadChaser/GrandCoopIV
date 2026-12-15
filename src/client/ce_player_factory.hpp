#pragma once

#include "iv_natives.hpp"
#include "../shared/remote_protagonist_policy.hpp"

namespace gciv {

// CE's script wrapper can only bootstrap the local player. Resolve the engine
// calls beneath it once per creation, keeping every allocation inside GTA IV.
class CePlayerFactory {
    using Policy = policy::RemoteProtagonistPolicy;
    using ModelIndex = int (__cdecl*)(uint32_t);
    using Create = uintptr_t (__cdecl*)(const uint8_t*, int, int, int);
    using SetCreatedBy = void (__thiscall*)(uintptr_t, int);
    using Place = bool (__cdecl*)(uintptr_t, const float*);

public:
    template<typename T>
    static bool Read(uintptr_t address, T& value) {
        return address >= 0x10000u &&
               ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(address),
                                 &value, sizeof(value), nullptr) != 0;
    }

    static bool Linked(iv::Ped ped, uintptr_t info, int index) {
        const auto obj = reinterpret_cast<uintptr_t>(IVHooks::Instance().PedAddress(ped));
        uintptr_t owner = 0, back = 0;
        uint8_t slot = 0;
        return obj && info && Read(obj + 0x228, owner) && owner == info &&
               Read(info + 0x598, back) && back == obj && Read(info + 0x4e6, slot) &&
               slot == index && iv::DoesCharExist(ped);
    }

    // The remote constructor skips CPlayerPed's group setup. Vehicle tasks
    // still call CountFollowers(GetGroup(ped) + 8) without a null check.
    bool ResolveGroups() {
        if (groups_) return true;
        const auto setup = Unique("56 8B F1 8B 86 28 02 00 00 85 C0 74 05 8D 48 70 EB 02 33 C9 "
                                  "83 B9 D4 03 00 00 00 7C 23");
        const auto index = Unique("8B 44 24 04 8B 80 28 02 00 00 0F BE 80 E6 04 00 00 C3");
        const auto lookup = Unique("8B 44 24 04 8A 80 32 0D 00 00 3C FF 75 03 33 C0 C3 0F B6 C0 6B C0 5C 05");
        if (!setup || !index || !lookup || Target(setup + 0x53) != index) return false;
        const auto base = Word(lookup + 0x18);
        if (!base || Word(setup + 0x37) != base || Word(setup + 0x7f) != base + 8 ||
            Word(setup + 0xa4) != base) return false;
        groups_ = base;
        setupGroup_ = reinterpret_cast<SetupGroup>(setup);
        return true;
    }

    bool GroupReady(uintptr_t obj, uintptr_t info, int slot, bool requireSolo = false) const {
        Policy::Group group{};
        int id = -1;
        uint8_t membership = 0xff;
        const uintptr_t address = groups_ + slot * 0x5c;
        return groups_ && Read(address + 8, group) && Read(info + 0x444, id) &&
               Read(obj + 0xd32, membership) && (!requireSolo || group.NoFollowers()) &&
               Policy::LeadsGroup(slot, id, membership, obj, group, address);
    }

    bool EnsureGroup(iv::Ped local, uintptr_t obj, uintptr_t info) const {
        const auto me = reinterpret_cast<uintptr_t>(IVHooks::Instance().PedAddress(local));
        const auto localInfo = Word(me + 0x228);
        if (!groups_ || !me || !localInfo || !GroupReady(me, localInfo, 0) ||
            iv::IsPlayerControlOn(Policy::kSlot)) return false;
        if (GroupReady(obj, info, Policy::kSlot, true)) return true;
        Policy::Group group{};
        int id = -1;
        uint8_t membership = 0xff, player = 0;
        const auto address = groups_ + Policy::kSlot * 0x5c;
        if (!Read(address + 8, group) || !Read(info + 0x444, id) || !Read(obj + 0xd32, membership) ||
            !Read(obj + 0x219, player) || player != 1 || !Word(obj + 0x224) ||
            !Policy::CanSetGroup(id, membership, group, address)) {
            GCIV_LOG("RemoteProtagonist: group rejected info=%d ped=%u type=%u index=%u flags=%u empty=%d",
                     id, membership, group.type, group.index, group.flags, group.Empty());
            return false;
        }
        setupGroup_(obj);
        return GroupReady(obj, info, Policy::kSlot, true) && GroupReady(me, localInfo, 0) &&
               iv::IsPlayerControlOn(0) && !iv::IsPlayerControlOn(Policy::kSlot);
    }

    bool Resolve(uintptr_t table) {
        const auto site = Unique("85 C0 75 1A 6A 01 56 50 8D 44 24 18 50 66 C7 44 24 1C 00 01 E8 "
                                 "? ? ? ? 83 C4 10 8B D8 6A 02 8B CB E8");
        const auto factory = Unique("55 8B EC 83 E4 F0 83 EC 48 56 8B 75 0C 57 83 3C B5 ? ? ? ? "
                                    "00 74 09 56 E8 ? ? ? ? 83 C4 04 8B 7D 08 80 3F 00 75 0E "
                                    "80 7F 01 00 74 17 89 35");
        const auto createdBy = Unique("8A 44 24 04 56 57 8B F9 88 87 60 0A 00 00 8B 47 6C 85 C0");
        const auto place = Unique("56 57 68 ? ? ? ? E8 ? ? ? ? FF 35 ? ? ? ? 8B F8 57 E8 ? ? ? ? "
                                  "83 C4 0C 84 C0 75 32");
        const auto model = Unique("8B 44 24 04 89 44 24 04 66 A1 ? ? ? ? 66 85 C0 74 2A 68 ? ? ? ? "
                                  "0F B7 C0 6A 08 50");
        // The player movement task queries a pad even when control is off.
        const auto inputTask = Unique("C7 47 74 00 00 00 00 8B CE E8 ? ? ? ? F3 0F 10 47 78 57 51");
        const auto getPad = Unique("80 B9 18 02 00 00 00 75 0D 80 B9 19 02 00 00 00 0F 85 ? ? ? ? 33 C0 C3");
        if (!inputTask || !getPad || Target(inputTask + 9) != getPad ||
            !Unique("0F B6 01 88 87 18 02 00 00 0F B6 41 01 88 87 19 02 00 00")) return false;
        if (!site || !factory || !createdBy || !place || !model ||
            Target(site + 0x14) != factory || Target(site + 0x22) != createdBy ||
            Target(site + 0x7a) != place || Target(Target(place + 7) + 0x10, 0xe9) != model ||
            Word(factory + 0x11) != table || Word(factory + 0x73) != table ||
            Word(factory + 0x1a4) != table || !CheckPedFactory(factory)) return false;
        create_ = reinterpret_cast<Create>(factory);
        setCreatedBy_ = reinterpret_cast<SetCreatedBy>(createdBy);
        place_ = reinterpret_cast<Place>(place);
        modelIndex_ = reinterpret_cast<ModelIndex>(model);
        return true;
    }

    uintptr_t Construct() const {
        const int model = modelIndex_(Policy::kPlayer);
        if (model < 0 || model >= 0xffff || !iv::HasModelLoaded(Policy::kPlayer)) return 0;
        // CE remote player flags. {0,1} switches local index, {0,0} sets
        // up a group before the task object exists. No network registration.
        const uint8_t flags[2]{1, 1};
        return create_(flags, Policy::kSlot, model, 0);
    }

    bool AddToWorld(iv::Ped local, uintptr_t obj, float x, float y, float z) const {
        alignas(16) const float pos[4]{x, y, z, 0.0f};
        uint16_t flags = 0;
        const auto me = reinterpret_cast<uintptr_t>(IVHooks::Instance().PedAddress(local));
        if (!Read(obj + 0x218, flags) ||
            !Policy::CanBindPad(me, obj, Word(me), Word(obj), flags,
                                iv::IsPlayerControlOn(0), iv::IsPlayerControlOn(Policy::kSlot))) return false;
        // Only after construction, allow the pad lookup to return a valid
        // controller. Keep +0x219 set for the player wardrobe/render path.
        *reinterpret_cast<uint8_t*>(obj + 0x218) = 0;
        setCreatedBy_(obj, 2);
        return place_(obj, pos);
    }

private:
    static uintptr_t Unique(const char* pattern) {
        const auto exe = GetModuleHandleW(nullptr);
        const auto hits = PatternScan::FindAll(exe, pattern);
        MEMORY_BASIC_INFORMATION page{};
        if (hits.size() != 1 || !VirtualQuery(reinterpret_cast<void*>(hits[0]), &page, sizeof(page)) ||
            page.AllocationBase != exe || !(page.Protect & (PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE |
                                                           PAGE_EXECUTE_WRITECOPY))) return 0;
        return hits[0];
    }

    static uintptr_t Word(uintptr_t address) {
        uintptr_t value = 0;
        return Read(address, value) ? value : 0;
    }

    static uintptr_t Target(uintptr_t call, uint8_t opcode = 0xe8) {
        uint8_t instruction = 0;
        int32_t displacement = 0;
        if (!Read(call, instruction) || instruction != opcode || !Read(call + 1, displacement)) return 0;
        return call + 5 + displacement;
    }

    static bool PoolAvailable(uintptr_t operand) {
        fwBasePool pool{};
        if (!Read(Word(Word(operand)), pool) || !pool.m_bAllocated || !pool.m_aStorage ||
            !pool.m_aFlags || pool.m_nCount <= 0 || pool.m_nCount > 4096 ||
            pool.m_nUsed < 0 || pool.m_nUsed >= pool.m_nCount) return false;
        std::array<uint8_t, 4096> flags{};
        return ReadProcessMemory(GetCurrentProcess(), pool.m_aFlags, flags.data(), pool.m_nCount, nullptr) &&
               std::any_of(flags.begin(), flags.begin() + pool.m_nCount, [](uint8_t f) { return f & 0x80; });
    }

    static bool CheckPedFactory(uintptr_t factory) {
        const auto ped = Unique("53 55 56 57 33 FF 83 3D ? ? ? ? 01 8B F1 74 72 83 3D ? ? ? ? FF "
                                "75 69 83 3D ? ? ? ? 12 74 60 FF 74 24 1C 8B 6C 24 1C 8B 5C 24 18 55 53 E8");
        const auto instance = Word(Word(factory + 0x8b));
        if (!ped || !instance || Word(Word(instance) + 0x1c) != ped) return false;
        // The alternate (replay) branch ignores our requested slot.
        int replay = 0, index = 0, mode = 0;
        if (!Read(Word(ped + 8), replay) || !Read(Word(ped + 0x13), index) ||
            !Read(Word(ped + 0x1c), mode) || !Policy::UsesRequestedSlot(replay, index, mode)) return false;
        const auto alloc = Target(ped + 0x31);
        const auto setup = Target(ped + 0x46);
        const auto drawable = Target(ped + 0x4b);
        return alloc && setup && drawable && PoolAvailable(alloc + 2) &&
               PoolAvailable(setup + 0x10) && PoolAvailable(drawable + 3);
    }

    using SetupGroup = void (__thiscall*)(uintptr_t);
    SetupGroup setupGroup_ = nullptr;
    uintptr_t groups_ = 0;
    Create create_ = nullptr;
    SetCreatedBy setCreatedBy_ = nullptr;
    Place place_ = nullptr;
    ModelIndex modelIndex_ = nullptr;
};

} // namespace gciv
