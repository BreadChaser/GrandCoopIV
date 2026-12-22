#include "shared/cutscene_policy.hpp"

#include <cassert>

using gciv::policy::CutscenePlayerPolicy;
using gciv::policy::WingmanRequestPolicy;

// A Partner seated in a car with player control already off (seat or regroup code)
// used to wait forever before leaving the car, then was never handed control back.
static void SeatedPartnerWithControlOffStillPrepares() {
    using P = CutscenePlayerPolicy;
    assert(P::CanPreparePed(true, true, 0));
    assert(!P::CanPreparePed(true, false, 0));
    assert(!P::CanPreparePed(true, false, P::kControlWaitMs - 1));
    assert(P::CanPreparePed(true, false, P::kControlWaitMs));
    // A screen stuck faded out gets a longer grace period, then proceeds too.
    assert(!P::CanPreparePed(false, true, P::kControlWaitMs));
    assert(!P::CanPreparePed(false, false, P::kFadeWaitMs - 1));
    assert(P::CanPreparePed(false, false, P::kFadeWaitMs));
}

// The Partner skipped early (standby) without ever owning the ped, or aborted before
// the model swap: control that was switched off must still come back.
static void ControlIsRestoredWheneverTaken() {
    using P = CutscenePlayerPolicy;
    assert(P::NeedsPlayerRestore(true, false));
    assert(P::NeedsPlayerRestore(false, true));
    assert(P::NeedsPlayerRestore(true, true));
    assert(!P::NeedsPlayerRestore(false, false));
}

static void StuckNativeSceneDoesNotHoldPartnerForever() {
    using P = CutscenePlayerPolicy;
    assert(!P::ShouldStopWaitingForNative(false, P::kNativeBusyReleaseMs - 1));
    assert(P::ShouldStopWaitingForNative(false, P::kNativeBusyReleaseMs));
    // A local script that owns the scene is always waited for.
    assert(!P::ShouldStopWaitingForNative(true, 60000u));
    assert(P::kCarExitOffsetM >= 2.0f);
}

static void FullVehicleHintShowsOncePerVehicle() {
    using W = WingmanRequestPolicy;
    assert(W::ShouldShowFullHint(0, 1104));
    assert(!W::ShouldShowFullHint(1104, 1104));
    assert(W::ShouldShowFullHint(1104, 1210));
    assert(!W::ShouldShowFullHint(0, 0));
}

static void DeliberateF8AlwaysGetsAnAnswer() {
    using W = WingmanRequestPolicy;
    assert(W::OnF8(false, 0, 100000) == W::Press::Send);
    assert(W::OnF8(true, 0, 100000) == W::Press::AlreadyOnTheWay);
    assert(W::OnF8(false, 100000, 100000 + 1000) == W::Press::AlreadyOnTheWay);
    assert(W::OnF8(false, 100000, 100000 + W::kRequestWindowMs) == W::Press::Send);
    assert(!W::RequestUnanswered(0, 100000));
    assert(!W::RequestUnanswered(100000, 100000 + W::kRequestWindowMs - 1));
    assert(W::RequestUnanswered(100000, 100000 + W::kRequestWindowMs));
}

static void RegroupGoesToWhereTheHostIsNow() {
    using R = gciv::policy::CutsceneRegroupPolicy;
    assert(R::UseLiveHost(true, false, true, 50));
    assert(!R::UseLiveHost(true, true, true, 50));    // already in the next scene
    assert(!R::UseLiveHost(false, false, true, 0));
    assert(!R::UseLiveHost(true, false, false, 50));
    assert(!R::UseLiveHost(true, false, true, 5000)); // Host is loading
    assert(R::Hold(false, 0) && !R::Hold(true, 0) && !R::Hold(false, R::kBodyWaitMs));
}

int main() {
    RegroupGoesToWhereTheHostIsNow();
    SeatedPartnerWithControlOffStillPrepares();
    ControlIsRestoredWheneverTaken();
    StuckNativeSceneDoesNotHoldPartnerForever();
    FullVehicleHintShowsOncePerVehicle();
    DeliberateF8AlwaysGetsAnAnswer();
    return 0;
}
