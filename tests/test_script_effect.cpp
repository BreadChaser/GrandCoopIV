#include "../src/shared/script_effect_policy.hpp"
#include <cassert>

int main() {
    using E = gciv::policy::ScriptEffect;
    const E smoke{0x1F, 1.5f, 0, 0, -90, "fire_garage_smoke"};
    E back;
    assert(E::Decode(smoke.Encode().c_str(), back) && back.id == 0x1F && back.scale == 1.5f && back.rz == -90 && back.name == smoke.name);
    const E longest{0xFFFF, 20, -359, -359, -359, std::string(E::kMaxName, 'x')};
    assert(("@SYS:" + longest.Encode()).size() <= 63 && E::Decode(longest.Encode().c_str(), back) && back.name.size() == E::kMaxName);
    assert(!E::Decode("FX+:1:0:0:0:0:a", back) && !E::Decode("FX+:1:100:0:0:0:a/b", back) && !E::Decode("FX+:1:100", back));
    assert(!E::ValidName("") && !E::ValidName(std::string(E::kMaxName + 1, 'x')));
}
