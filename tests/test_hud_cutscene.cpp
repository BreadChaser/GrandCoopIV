#include "../src/shared/cutscene_policy.hpp"

#include <cstdio>

int main() {
    using H = gciv::policy::CutsceneHudPolicy;
    int failures = 0;
    auto check = [&](bool ok, const char* name) {
        if (!ok) { std::printf("FAIL %s\n", name); ++failures; }
    };


    check(H::ShouldNoteIgnoredKeys(false, true), "ignored key noted once the HUD is back");
    check(!H::ShouldNoteIgnoredKeys(true, true), "no note while still hidden");
    check(!H::ShouldNoteIgnoredKeys(false, false), "no note without a lost key");

    if (failures == 0) std::printf("test_hud_cutscene: ALL PASS\n");
    return failures == 0 ? 0 : 1;
}
