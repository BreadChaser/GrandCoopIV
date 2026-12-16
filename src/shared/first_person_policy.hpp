#pragma once

#include "sync_policies.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace gciv::policy {

// Pure decision and camera-pose math for the built-in first-person view.
// Kept free of Windows/game headers so host tests compile under plain Linux g++.
struct FirstPersonPolicy {
    static constexpr uint32_t kHeadBoneId            = 1205u; // GTA IV head bone
    static constexpr float    kBaseGameFov           = 45.0f;
    static constexpr float    kOnFootFov             = 68.0f;
    static constexpr float    kInVehicleFov          = 70.0f;
    static constexpr float    kMinFov                = 52.0f;
    static constexpr float    kMaxFov                = 75.0f;
    static constexpr float    kScopeFovThreshold     = 30.0f;
    static constexpr float    kFovDeltaScale         = 0.6f;

    static constexpr float    kOnFootForwardOffset   = 0.16f;
    static constexpr float    kOnFootEyeUpOffset     = 0.06f;
    static constexpr float    kOnFootNearClip        = 0.12f;

    static constexpr float    kInVehicleForwardOffset = 0.14f;
    static constexpr float    kInVehicleEyeUpOffset   = 0.05f;
    static constexpr float    kInVehicleNearClip      = 0.10f;

    static constexpr float    kFallbackStandingHeadZ  = 0.66f;
    static constexpr float    kFallbackDuckingHeadZ   = 0.36f;
    static constexpr float    kFallbackVehicleHeadZ   = 0.52f;
    static constexpr float    kMaxHeadBoneDriftMeters = 2.5f;

    static constexpr float    kMaxPitchDeg           = 85.0f;
    static constexpr float    kMaxRollDeg            = 60.0f;
    static constexpr float    kDegToRad              = 0.017453292519943295f;

    struct SuspendSignals {
        bool enabled             = false;
        bool connected           = false;
        bool loadscreen          = false;
        bool pedValid            = false;
        bool gameCamValid        = false;
        bool cutsceneActive      = false;
        bool regrouping          = false;
        bool coopScriptCamActive = false;
        bool foreignScriptCam    = false;
        bool phoneActive         = false;
        bool pauseMenuActive     = false;
        bool screenFaded         = false;
        bool deadOrArrested      = false;
        bool ragdoll             = false;
        bool charStudioOpen      = false;
        bool playerControlOff    = false;
        bool zoomedScope         = false;
    };

    enum class Action : uint8_t {
        Inactive = 0,
        Update,
        ReleaseRestoreGameCam,
        ReleasePreserveScriptCam,
    };

    struct PoseInput {
        float pedX = 0.0f, pedY = 0.0f, pedZ = 0.0f;
        float headX = 0.0f, headY = 0.0f, headZ = 0.0f;
        float rotX = 0.0f, rotY = 0.0f, rotZ = 0.0f;
        float gameFov = kBaseGameFov;
        bool  headBoneValid = false;
        bool  inVehicle     = false;
        bool  ducking       = false;
    };

    struct CameraPose {
        float posX = 0.0f, posY = 0.0f, posZ = 0.0f;
        float rotX = 0.0f, rotY = 0.0f, rotZ = 0.0f;
        float fov = kOnFootFov;
        float nearClip = kOnFootNearClip;
    };

    static bool IsZoomedScopeFov(float gameFov) {
        return WireSanitizer::IsFinite(gameFov) && gameFov > 1.0f && gameFov < kScopeFovThreshold;
    }

    static bool ShouldRun(const SuspendSignals& s) {
        return s.enabled && s.connected && !s.loadscreen && s.pedValid && s.gameCamValid &&
               !s.cutsceneActive && !s.regrouping && !s.coopScriptCamActive &&
               !s.foreignScriptCam && !s.phoneActive && !s.pauseMenuActive &&
               !s.screenFaded && !s.deadOrArrested && !s.ragdoll &&
               !s.charStudioOpen && !s.playerControlOff && !s.zoomedScope;
    }

    static bool ShouldPreserveScriptBranch(const SuspendSignals& s) {
        return s.cutsceneActive || s.coopScriptCamActive || s.foreignScriptCam || s.loadscreen;
    }

    static Action Evaluate(const SuspendSignals& s, bool currentlyActive) {
        if (ShouldRun(s)) return Action::Update;
        if (!currentlyActive) return Action::Inactive;
        return ShouldPreserveScriptBranch(s) ? Action::ReleasePreserveScriptCam
                                             : Action::ReleaseRestoreGameCam;
    }

    static float ComputeFov(bool inVehicle, float gameFov) {
        const float base = inVehicle ? kInVehicleFov : kOnFootFov;
        if (!WireSanitizer::IsFinite(gameFov) || gameFov < kScopeFovThreshold || gameFov > 90.0f) {
            return base;
        }
        const float adjusted = base + (gameFov - kBaseGameFov) * kFovDeltaScale;
        return std::clamp(adjusted, kMinFov, kMaxFov);
    }

    static bool IsHeadBoneUsable(float pedX, float pedY, float pedZ,
                                 float headX, float headY, float headZ) {
        if (!WireSanitizer::IsValidWorldPos(headX, headY, headZ)) return false;
        const float dx = headX - pedX;
        const float dy = headY - pedY;
        const float dz = headZ - pedZ;
        const float distSq = dx * dx + dy * dy + dz * dz;
        if (distSq > kMaxHeadBoneDriftMeters * kMaxHeadBoneDriftMeters) return false;
        // Reject an uninitialized (0,0,0) bone sample when the ped is away from the origin.
        const bool boneNearOrigin = (std::fabs(headX) < 1e-3f && std::fabs(headY) < 1e-3f &&
                                     std::fabs(headZ) < 1e-3f);
        const bool pedNearOrigin = (std::fabs(pedX) < 1.0f && std::fabs(pedY) < 1.0f &&
                                    std::fabs(pedZ) < 1.0f);
        return !boneNearOrigin || pedNearOrigin;
    }

    static bool ComputePose(const PoseInput& in, CameraPose& out) {
        if (!WireSanitizer::IsValidWorldPos(in.pedX, in.pedY, in.pedZ)) return false;
        if (!WireSanitizer::IsFinite(in.rotX) || !WireSanitizer::IsFinite(in.rotY) ||
            !WireSanitizer::IsFinite(in.rotZ)) {
            return false;
        }
        if (std::fabs(in.rotX) > 360.0f || std::fabs(in.rotY) > 360.0f ||
            std::fabs(in.rotZ) > 360.0f) {
            return false;
        }

        float baseX = in.pedX;
        float baseY = in.pedY;
        float baseZ = in.pedZ + (in.inVehicle ? kFallbackVehicleHeadZ
                                              : (in.ducking ? kFallbackDuckingHeadZ
                                                            : kFallbackStandingHeadZ));
        if (in.headBoneValid &&
            IsHeadBoneUsable(in.pedX, in.pedY, in.pedZ, in.headX, in.headY, in.headZ)) {
            baseX = in.headX;
            baseY = in.headY;
            baseZ = in.headZ;
        }

        // Offset horizontally along camera yaw and keep eye height fixed so
        // looking down never dips into the chin and looking up stays below car roofs.
        const float yawRad = in.rotZ * kDegToRad;
        const float fwdX = -std::sin(yawRad);
        const float fwdY =  std::cos(yawRad);
        const float fwdOffset = in.inVehicle ? kInVehicleForwardOffset : kOnFootForwardOffset;
        const float eyeUp     = in.inVehicle ? kInVehicleEyeUpOffset   : kOnFootEyeUpOffset;

        out.posX     = baseX + fwdX * fwdOffset;
        out.posY     = baseY + fwdY * fwdOffset;
        out.posZ     = baseZ + eyeUp;
        out.rotX     = std::clamp(in.rotX, -kMaxPitchDeg, kMaxPitchDeg);
        out.rotY     = std::clamp(in.rotY, -kMaxRollDeg, kMaxRollDeg);
        out.rotZ     = in.rotZ;
        out.fov      = ComputeFov(in.inVehicle, in.gameFov);
        out.nearClip = in.inVehicle ? kInVehicleNearClip : kOnFootNearClip;
        return WireSanitizer::IsValidWorldPos(out.posX, out.posY, out.posZ);
    }
};

} // namespace gciv::policy
