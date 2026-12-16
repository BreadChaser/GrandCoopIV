#pragma once

#include "shared/deferred_gameplay_packets.hpp"
#include "shared/scripted_camera_policy.hpp"
#include "shared/sync_policies.hpp"

namespace gciv::tests {

inline void TestScriptedCameraPolicy(void (*Check)(bool, const char*)) {
    using P = gciv::policy::ScriptedCameraPolicy;
    const MissionCameraPayload pose{1220.88f, 88.92f, 37.06f, 5.33f, 0.0f, -164.17f, 26.85f, 1, 0, 0};
    Check(P::IsValid(pose), "scriptedCamera.validStorePose");
    auto invalid = pose;
    invalid.posX = std::nanf("");
    Check(!P::IsValid(invalid), "scriptedCamera.rejectsNonfinitePosition");
    invalid = pose;
    invalid.rotY = std::nanf("");
    Check(!P::IsValid(invalid), "scriptedCamera.rejectsNonfiniteRotation");
    invalid = pose;
    invalid.fov = 200.0f;
    Check(!P::IsValid(invalid), "scriptedCamera.rejectsInvalidFov");
    invalid = pose;
    invalid.episode = 3;
    Check(!P::IsValid(invalid), "scriptedCamera.rejectsUnknownEpisode");
    Check(P::IsValid({}), "scriptedCamera.validStop");
    Check(P::ShouldBroadcast(true, false, false, true), "scriptedCamera.replicatesMissionScript");
    Check(!P::ShouldBroadcast(true, false, false, false), "scriptedCamera.ordinaryDriving");
    Check(!P::ShouldBroadcast(true, true, false, true), "scriptedCamera.leavesNamedSceneAlone");
    Check(!P::ShouldBroadcast(false, false, false, true), "scriptedCamera.ignoresFreeroamModes");
    Check(!P::ShouldBroadcast(true, false, true, true), "scriptedCamera.ignoresPause");
    const auto regroup = P::BlockDuringScene(false, true);
    Check(regroup.blocksPlayback && !regroup.preservesNativeCamera, "scriptedCamera.regroupRestoresGameplay");
    const auto namedScene = P::BlockDuringScene(true, true);
    Check(namedScene.blocksPlayback && namedScene.preservesNativeCamera, "scriptedCamera.regroupKeepsNativeCutscene");
    Check(P::CanView(pose, 20, 1221.5f, 84.1f, 37.1f, false, false), "scriptedCamera.nearStore");
    Check(!P::CanView(pose, 20, 808.9f, -265.0f, 14.9f, false, false), "scriptedCamera.awaitRegroup");
    Check(!P::CanView(pose, P::ExpiryMs, 1221.5f, 84.1f, 37.1f, false, false), "scriptedCamera.lostStopExpires");
    Check(!P::CanView(pose, 20, 1221.5f, 84.1f, 37.1f, true, false), "scriptedCamera.preservesNativeScene");
    Check(!P::CanView(pose, 20, 1221.5f, 84.1f, 37.1f, false, true), "scriptedCamera.preservesLocalCamera");
}

inline void TestDeferredGameplayPackets(void (*Check)(bool, const char*)) {
    using gciv::MsgType;
    gciv::DeferredGameplayPackets queue;
    gciv::DeferredGameplayPackets::Packet packet{};
    gciv::PacketHeader header{};
    uint8_t payload = 37u;
    header.type = static_cast<uint8_t>(MsgType::PlayerState);
    queue.Push(header, &payload, 1);
    Check(!queue.Pop(packet), "deferredGameplay.dropReplaceableSnapshot");

    header.type = static_cast<uint8_t>(MsgType::Welcome);
    header.seq = 1u;
    queue.Push(header, &payload, 1);
    header.type = static_cast<uint8_t>(MsgType::CutsceneEvent);
    header.flags = gciv::FLAG_RELIABLE;
    header.seq = 2u;
    queue.Push(header, &payload, 1);
    payload = 0u;
    Check(queue.Pop(packet) && packet.header.seq == 1u, "deferredGameplay.welcomeFirst");
    Check(queue.Pop(packet) && packet.header.seq == 2u && packet.size == 1u &&
          packet.payload[0] == 37u, "deferredGameplay.retainAcknowledgedCutscene");
    Check(!queue.Pop(packet), "deferredGameplay.consumeOnce");

    for (uint32_t seq = 0; seq < queue.Capacity; ++seq) {
        header.seq = seq;
        queue.Push(header, &payload, 1);
    }
    header.seq = queue.Capacity;
    Check(queue.Push(header, &payload, 1), "deferredGameplay.boundQueue");
    Check(queue.Pop(packet) && packet.header.seq == 1u, "deferredGameplay.discardOldest");
    queue.Clear();
    Check(!queue.Pop(packet), "deferredGameplay.disconnectDropsPriorSession");
}

inline void TestPlayerStateSequence(void (*Check)(bool, const char*)) {
    gciv::policy::LatestSequence seq;
    Check(seq.Accept(71u), "playerState.sequence.first");
    Check(!seq.Accept(71u), "playerState.sequence.rejectDuplicate");
    Check(seq.Accept(74u), "playerState.sequence.allowLoss");
    Check(!seq.Accept(72u), "playerState.sequence.rejectLateSeatChange");
    Check(seq.Accept(75u), "playerState.sequence.nextUnaffectedByLatePacket");

    gciv::policy::LatestSequence wrapped;
    Check(wrapped.Accept(UINT32_MAX), "playerState.sequence.startBeforeWrap");
    Check(wrapped.Accept(0u), "playerState.sequence.acceptZeroAtWrap");
    Check(!wrapped.Accept(UINT32_MAX), "playerState.sequence.rejectLateAfterWrap");
    Check(wrapped.Accept(1u), "playerState.sequence.acceptAfterWrap");
    gciv::policy::LatestSequence reconnected;
    Check(reconnected.Accept(1u), "playerState.sequence.newConnection");
}

inline void TestHostRoleAuthority(void (*Check)(bool, const char*)) {
    gciv::policy::HostRoleAuthority role;

    gciv::WelcomePayload welcome{};
    welcome.playerId = 3u;
    welcome.hostPlayerId = 3u;
    role.NormalizeWelcome(20u, welcome);
    Check(welcome.isHost == 1 && role.IsHost(3u), "hostRole.normalizesInitialWelcome");
    Check(role.HostSinceSequence() == 20u, "hostRole.recordsInitialEpoch");
    Check(role.AcceptRole(24u, 5u), "hostRole.acceptsNewHost");
    Check(!role.AcceptRole(22u, 3u), "hostRole.rejectsLateRoleUpdate");
    Check(!role.IsHost(3u) && role.HostPlayerId() == 5u, "hostRole.retainsNewHost");
    Check(role.AcceptRole(25u, 5u) && role.HostSinceSequence() == 24u,
          "hostRole.sameHostUpdatePreservesEpoch");

    role = {};
    Check(role.AcceptRole(24u, 5u), "hostRole.acceptsRoleBeforeWelcome");
    welcome.hostPlayerId = 3u;
    welcome.isHost = 1;
    role.NormalizeWelcome(20u, welcome);
    Check(welcome.playerId == 3u && welcome.hostPlayerId == 5u && welcome.isHost == 0,
          "hostRole.lateWelcomeKeepsIdentityAndUsesNewerRole");
    Check(role.HostSinceSequence() == 24u, "hostRole.lateWelcomeKeepsNewerEpoch");
    Check(!role.AcceptRole(23u, 3u), "hostRole.lateWelcomeDoesNotRewindSequence");

    role = {};
    Check(role.AcceptRole(UINT32_MAX, 3u), "hostRole.acceptsPreWrapRole");
    Check(role.AcceptRole(0u, 5u), "hostRole.acceptsWrappedRole");
    Check(!role.AcceptRole(UINT32_MAX, 3u) && role.HostPlayerId() == 5u,
          "hostRole.rejectsPreWrapRoleAfterWrap");
}

inline void TestRemoteAvatarStreamingPolicy(void (*Check)(bool, const char*)) {
    using Avatar = gciv::policy::RemoteAvatarStreamingPolicy;
    const uint32_t safeMemory = Avatar::kSafeHostVirtualMB;
    Check(Avatar::CanUseExactHostAvatar(true, true, safeMemory), "remoteAvatar.missionUsesResidentModel");
    Check(!Avatar::CanUseExactHostAvatar(true, false, Avatar::kMissionStreamVirtualMB - 1u), "remoteAvatar.missionKeepsFallbackForUnloadedModel");
    Check(Avatar::CanUseExactHostAvatar(true, false, Avatar::kMissionStreamVirtualMB), "remoteAvatar.missionStreamsRealCharacterWithHeadroom");
    Check(!Avatar::CanUseExactHostAvatar(true, true, safeMemory - 1u), "remoteAvatar.residentModelStillRequiresSafeMemory");
    Check(Avatar::CanUseExactHostAvatar(false, false, safeMemory), "remoteAvatar.freeRoamCanStreamModel");
    Check(!Avatar::CanUseExactHostAvatar(false, false, safeMemory - 1u), "remoteAvatar.freeRoamHonorsMemoryFloor");
}

} // namespace gciv::tests
