#include "../src/shared/cutscene_policy.hpp"

#include <cstdio>

int main() {
    using H = gciv::policy::CutsceneHudPolicy;
    int failures = 0;
    auto check = [&](bool ok, const char* name) {
        if (!ok) { std::printf("FAIL %s\n", name); ++failures; }
    };

    check(H::HidesHud(true, false, 0), "our own scene hides the HUD");
    check(H::HidesHud(true, true, 600000), "our own scene hides the HUD however long it runs");
    check(H::HidesHud(false, true, 0), "a fresh native scene hides the HUD");
    check(H::HidesHud(false, true, H::kNativeOnlyGraceMs - 1), "native scene inside grace hides");
    check(!H::HidesHud(false, true, H::kNativeOnlyGraceMs), "lingering native scene stops hiding");
    check(!H::HidesHud(false, true, 120000), "native state after two minutes never blocks hotkeys");
    check(!H::HidesHud(false, false, 0), "no scene: HUD visible");

    check(H::ShouldNoteIgnoredKeys(false, true), "ignored key noted once the HUD is back");
    check(!H::ShouldNoteIgnoredKeys(true, true), "no note while still hidden");
    check(!H::ShouldNoteIgnoredKeys(false, false), "no note without a lost key");

    if (failures == 0) std::printf("test_hud_cutscene: ALL PASS\n");
    return failures == 0 ? 0 : 1;
}
