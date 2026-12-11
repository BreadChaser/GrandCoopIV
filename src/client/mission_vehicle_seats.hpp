#pragma once

#include "../shared/mission_seat_policy.hpp"
#include "../shared/sync_policies.hpp"
#include "iv_natives.hpp"
#include "net_client.hpp"
#include "script_native_hook.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <vector>
#include <unordered_map>

namespace gciv {

class MissionVehicleSeats {
public:
    static MissionVehicleSeats& Instance() {
        static MissionVehicleSeats seats;
        return seats;
    }

    void Install(std::function<void(iv::Vehicle, uint16_t)> clearRemoteSeats,
                 std::function<bool(iv::Ped)> isRemotePed) {
        clearRemoteSeats_ = std::move(clearRemoteSeats);
        isRemotePed_ = std::move(isRemotePed);
        const auto exe = IVHooks::Instance().GetExeBase();
        if (exe) currentThread_ = reinterpret_cast<const uintptr_t*>(exe + 0x17B54DCu);
        native_hook::Install(hooks_[0], 0x5BF03315u, &OnEnter<0, -1>);
        native_hook::Install(hooks_[1], 0x0A2C70AFu, &OnEnter<1, 3>);
        native_hook::Install(hooks_[2], 0x73D3504Au, &OnEnter<2, -1>);
        native_hook::Install(hooks_[3], 0x172376FEu, &OnEnter<3, 2>);
        native_hook::Install(hooks_[4], 0x6F363A21u, &OnEnter<4, -1>);
        native_hook::Install(hooks_[5], 0x06B30CBFu, &OnEnter<5, 2>);
        native_hook::Install(hooks_[6], 0x1BDA0DA5u, &OnSeatFree);
    }

    void Uninstall() {
        authority_ = false;
        for (auto& hook : hooks_) {
            if (!hook.stub) continue;
            InterlockedExchange(reinterpret_cast<volatile LONG*>(&hook.stub->detourFn), 0);
        }
    }

    void SetAuthority(bool authority) {
        authority_ = authority;
        if (!authority) claims_.clear();
        else receivedClaims_.clear();
    }

    void PollGroupBoarding(iv::Ped host, uint32_t nowMs) {
        if (!authority_ || nowMs - lastGroupPollMs_ < 250u) return;
        lastGroupPollMs_ = nowMs;
        if (!iv::GetMissionFlag() || !iv::IsCharSittingInAnyCar(host)) return;

        iv::Vehicle car = 0;
        iv::StoreCarCharIsInNoSave(host, &car);
        if (!iv::DoesVehicleExist(car) || PassengerCount(car) == 0) return;
        const auto front = Occupant(car, 0);
        if (!front || !isRemotePed_ || !isRemotePed_(front)) return;

        float speed = 0, x = 0, y = 0, z = 0;
        iv::GetCarSpeed(car, &speed);
        if (speed > 1.0f) return;
        iv::GetCarCoordinates(car, &x, &y, &z);

        int32_t group = 0;
        iv::Call<void>(0x41AB3C30u, iv::GetPlayerId(), &group);
        uint32_t leaders = 0, members = 0;
        iv::Call<void>(0x45EE4E9Au, group, &leaders, &members);
        if (members == 0) return;

        // Followers such as Roman can enter through engine group AI without a
        // TASK_ENTER_CAR_AS_PASSENGER call in the mission script.
        iv::GetAllPedHandles(groupCandidates_);
        for (const auto actor : groupCandidates_) {
            if (actor == host || isRemotePed_(actor) || iv::IsCharDead(actor) ||
                !iv::Call<bool>(0x674D6F8Eu, actor, group)) continue;
            float px = 0, py = 0, pz = 0;
            iv::GetCharCoordinates(actor, &px, &py, &pz);
            const float distance = std::hypot(std::hypot(px - x, py - y), pz - z);
            if (policy::MissionSeatPolicy::CanReserveForGroupMember(
                    !IVHooks::Instance().IsPedAmbient(actor), iv::IsCharInAnyCar(actor), distance, speed)) {
                Claim(actor, car, 0, true);
                return;
            }
        }
    }

    void RequestHostDriver(iv::Ped host, iv::Vehicle vehicle) {
        if (authority_) Claim(host, vehicle, -1, false);
    }

    void Clear() {
        claims_.clear();
        receivedClaims_.clear();
    }

    void Flush(NetClient& net, uint32_t nowMs, const std::function<uint32_t(iv::Vehicle)>& netIdForVehicle) {
        for (auto it = claims_.begin(); it != claims_.end();) {
            const uint16_t claims = Claims(it->first, nowMs);
            if (claims == 0 || !iv::DoesVehicleExist(it->first)) {
                it = claims_.erase(it);
                continue;
            }
            auto& reservation = it->second;
            if (reservation.lastSentMask != claims || nowMs - reservation.lastSentMs >= 1000u) {
                CoopCmdPayload cmd{};
                cmd.kind = static_cast<uint8_t>(CoopCmdKind::NotifyToast);
                cmd.netId = netIdForVehicle(it->first);
                cmd.flag = static_cast<uint8_t>(claims);
                cmd.reserved = static_cast<uint8_t>(claims >> 8);
                std::strcpy(cmd.text, "@SYS:SEAT:");
                if (cmd.netId != 0) {
                    net.SendReliable(MsgType::CoopCmd, cmd);
                    reservation.lastSentMask = claims;
                    reservation.lastSentMs = nowMs;
                }
            }
            ++it;
        }
    }

    bool Receive(const CoopCmdPayload& cmd, bool fromHost, uint32_t sequence, uint32_t nowMs) {
        if (cmd.kind != static_cast<uint8_t>(CoopCmdKind::NotifyToast) ||
            std::memcmp(cmd.text, "@SYS:SEAT:", 10) != 0) return false;
        if (fromHost && cmd.netId != 0) {
            for (auto it = receivedClaims_.begin(); it != receivedClaims_.end();) {
                if (ReceivedClaims(it->first, nowMs) == 0) it = receivedClaims_.erase(it);
                else ++it;
            }
            const uint16_t mask = cmd.flag | ((cmd.reserved & 1u) << 8);
            auto& entry = receivedClaims_[cmd.netId];
            if (entry.sequence.Accept(sequence)) {
                entry.mask = mask;
                entry.receivedMs = nowMs;
            }
        }
        return true;
    }

    uint16_t ReceivedClaims(uint32_t netId, uint32_t nowMs) const {
        const auto it = receivedClaims_.find(netId);
        if (it == receivedClaims_.end() || nowMs - it->second.receivedMs >= 2200u) return 0;
        return it->second.mask;
    }

    uint16_t Claims(iv::Vehicle vehicle, uint32_t nowMs) const {
        auto it = claims_.find(vehicle);
        if (it == claims_.end()) return 0;
        uint16_t result = 0;
        for (int i = 0; i < 9; ++i) {
            if (policy::MissionSeatPolicy::IsActive(it->second.requestedAt[i], nowMs)) result |= 1u << i;
        }
        return result;
    }

    static iv::Ped Occupant(iv::Vehicle vehicle, int seat) {
        iv::Ped ped = 0;
        if (seat == -1) iv::GetDriverOfCar(vehicle, &ped);
        else if (seat >= 0 && seat < 8) iv::GetCharInCarPassengerSeat(vehicle, static_cast<uint32_t>(seat), &ped);
        return ped;
    }

    static int SeatOf(iv::Vehicle vehicle, iv::Ped ped) {
        using Seat = policy::MissionSeatPolicy;
        if (Occupant(vehicle, Seat::kDriver) == ped) return Seat::kDriver;
        for (uint32_t seat = 0; seat < PassengerCount(vehicle); ++seat) {
            if (Occupant(vehicle, static_cast<int>(seat)) == ped) return static_cast<int>(seat);
        }
        return Seat::kNoSeat;
    }

    static void YieldSeat(iv::Ped ped, iv::Vehicle vehicle, uint16_t blocked) {
        using Seat = policy::MissionSeatPolicy;
        const uint32_t count = PassengerCount(vehicle);
        for (uint32_t seat = 0; seat < count; ++seat) {
            if (!iv::IsCarPassengerSeatFree(vehicle, seat)) blocked |= Seat::SeatBit(static_cast<int>(seat));
        }
        const int alternate = Seat::AlternatePassenger(count, blocked);
        iv::ClearCharTasks(ped);
        if (alternate >= 0) {
            iv::WarpCharIntoCarAsPassenger(ped, vehicle, static_cast<uint32_t>(alternate));
            if (Occupant(vehicle, alternate) == ped) return;
        }
        if (!iv::IsCharInCar(ped, vehicle)) return;
        float x = 0, y = 0, z = 0;
        iv::GetOffsetFromCarInWorldCoords(vehicle, 2.5f, 0.0f, 0.4f, &x, &y, &z);
        iv::WarpCharFromCarToCoord(ped, x, y, policy::PedVerticalSyncPolicy::CenterZToFeetZ(z));
    }

private:
    static uint32_t PassengerCount(iv::Vehicle vehicle) {
        uint32_t count = 0;
        iv::GetMaximumNumberOfPassengers(vehicle, &count);
        return std::min(count, 8u);
    }

    static void __cdecl OnSeatFree(NativeContext* ctx) {
        auto& self = Instance();
        if (self.hooks_[6].orig) self.hooks_[6].orig(ctx);
        if (!self.authority_ || !self.currentThread_ || !*self.currentThread_ ||
            !ctx || !ctx->m_pReturn || !ctx->m_pArgs || ctx->m_nArgCount < 2) return;

        // Jamaican Heat checks seats before issuing an entry task and also uses
        // seat occupancy to pick Jacob's gun handoff animation.
        const auto script = *reinterpret_cast<const uint32_t*>(*self.currentThread_ + 8u);
        if (script != iv::Joaat("roman6")) return;
        auto* result = reinterpret_cast<uint32_t*>(ctx->m_pReturn);
        if (*result != 0) return;
        const auto* args = reinterpret_cast<const int32_t*>(ctx->m_pArgs);
        if (!iv::DoesVehicleExist(args[0]) || args[1] < 0 ||
            args[1] >= static_cast<int>(PassengerCount(args[0]))) return;
        const auto ped = Occupant(args[0], args[1]);
        if (ped != 0 && self.isRemotePed_ && self.isRemotePed_(ped)) *result = 1;
    }

    template <size_t Slot, int SeatArg>
    static void __cdecl OnEnter(NativeContext* ctx) {
        auto& self = Instance();
        if (self.authority_ && ctx && ctx->m_pArgs && ctx->m_nArgCount >= 2 &&
            (SeatArg < 0 || ctx->m_nArgCount > static_cast<uint32_t>(SeatArg))) {
            const auto* args = reinterpret_cast<const int32_t*>(ctx->m_pArgs);
            int seat = -1;
            if constexpr (SeatArg >= 0) seat = args[SeatArg];
            self.Claim(args[0], args[1], seat, SeatArg >= 0);
        }
        if (self.hooks_[Slot].orig) self.hooks_[Slot].orig(ctx);
    }

    void Claim(iv::Ped actor, iv::Vehicle vehicle, int seat, bool passenger) {
        if (!iv::GetMissionFlag() || !iv::DoesCharExist(actor) || !iv::DoesVehicleExist(vehicle) ||
            IVHooks::Instance().IsPedAmbient(actor)) return;
        const uint32_t count = PassengerCount(vehicle);
        if (passenger && (count == 0 || seat >= static_cast<int>(count))) return;
        if (passenger && seat < 0) {
            seat = 0;
            for (uint32_t i = 0; i < count; ++i) {
                const int candidate = static_cast<int>(i);
                if (iv::IsCarPassengerSeatFree(vehicle, i)) {
                    seat = candidate;
                    break;
                }
                const auto occupant = Occupant(vehicle, candidate);
                if (occupant && isRemotePed_ && isRemotePed_(occupant)) seat = candidate;
            }
        }
        const uint32_t nowMs = GetTickCount();
        claims_[vehicle].requestedAt[seat < 0 ? 8u : static_cast<unsigned>(seat)] = nowMs ? nowMs : 1u;
        if (clearRemoteSeats_) clearRemoteSeats_(vehicle, Claims(vehicle, nowMs));
    }

    struct Reservation {
        std::array<uint32_t, 9> requestedAt{};
        uint16_t lastSentMask = 0;
        uint32_t lastSentMs = 0;
    };
    struct RemoteReservation {
        uint16_t mask = 0;
        uint32_t receivedMs = 0;
        policy::LatestSequence sequence;
    };

    std::function<void(iv::Vehicle, uint16_t)> clearRemoteSeats_;
    std::function<bool(iv::Ped)> isRemotePed_;
    const uintptr_t* currentThread_ = nullptr;
    std::unordered_map<iv::Vehicle, Reservation> claims_;
    std::unordered_map<uint32_t, RemoteReservation> receivedClaims_;
    std::array<native_hook::HookSlot, 7> hooks_{};
    bool authority_ = false;
    uint32_t lastGroupPollMs_ = 0;
    std::vector<iv::Ped> groupCandidates_;
};

} // namespace gciv
