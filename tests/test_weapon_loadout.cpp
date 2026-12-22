#include "../src/shared/weapon_loadout_policy.hpp"
#include <cassert>
#include <cstring>

int main() {
    using namespace gciv::policy;
    char buf[48]{};

    { // Looking at a gun in the shop does not count; the bought one does.
        WeaponSyncPolicy::SlotSnapshot own[WeaponSyncPolicy::kSlotCount]{}, look[WeaponSyncPolicy::kSlotCount]{};
        own[3] = {13, 200};
        look[3] = {12, 50};
        HostInventoryGate g;
        assert(!g.Ready(1000, false, own));
        assert(g.Ready(1500, false, own));
        assert(!g.Ready(2000, false, look));  // the poll just before the shop view is known
        assert(!g.Ready(2500, true, look));
        assert(!g.Ready(9000, true, look));
        assert(!g.Ready(9500, false, own));   // put back
        assert(g.Ready(10000, false, own));
        assert(!g.Ready(11000, true, look));
        assert(!g.Ready(11500, false, look)); // bought
        assert(g.Ready(12000, false, look));
    }
    assert(WeaponLoadoutPolicy::Format(11, 5, buf, sizeof(buf)));
    assert(std::strcmp(buf, "WPL:11:5") == 0);
    assert(!WeaponLoadoutPolicy::Format(0, 5, buf, sizeof(buf)));
    assert(!WeaponLoadoutPolicy::Format(46, 5, buf, sizeof(buf)));
    assert(!WeaponLoadoutPolicy::Format(7, 0, buf, sizeof(buf)));

    WeaponSyncPolicy::WeaponGrantMsg m{};
    assert(WeaponLoadoutPolicy::Parse("WPL:7:450", m) && m.weaponId == 7 && m.ammo == 450 && !m.notify);
    assert(WeaponLoadoutPolicy::Parse("WPL:3:900", m) && m.ammo == 1);       // melee ammo clamps to 1
    assert(WeaponLoadoutPolicy::Parse("WPL:7:99999", m) && m.ammo == 9999);  // clamp
    assert(!WeaponLoadoutPolicy::Parse("WPN:7:450", m));
    assert(!WeaponLoadoutPolicy::Parse("WPL:7", m));
    assert(!WeaponLoadoutPolicy::Parse("WPL:7:5:1", m));
    assert(!WeaponLoadoutPolicy::Parse("WPL:99:5", m));
    assert(!WeaponLoadoutPolicy::Parse("WPL:7:0", m));
    assert(!WeaponLoadoutPolicy::Parse("WPL:x:5", m));
    assert(!WeaponLoadoutPolicy::Parse(nullptr, m));

    // Ledger: an unarmed Partner is missing everything the Host announced.
    PartnerLoadoutLedger ledger;
    WeaponSyncPolicy::WeaponGrantMsg out[WeaponSyncPolicy::kSlotCount]{};
    auto none = [](uint32_t) { return false; };
    assert(ledger.Missing(none, out) == 0);
    ledger.Record(7, 450);
    ledger.Record(11, 5);
    ledger.Record(99, 5);   // invalid: ignored
    ledger.Record(12, 0);   // no ammo: ignored
    size_t n = ledger.Missing(none, out);
    assert(n == 2 && out[0].weaponId == 7 && out[0].ammo == 450 && out[1].weaponId == 11 && out[1].ammo == 5);
    // Partner already holds the shotgun: only the pistol is re-given.
    n = ledger.Missing([](uint32_t w) { return w == 11; }, out);
    assert(n == 1 && out[0].weaponId == 7);
    // A newer weapon in the same slot replaces the older one.
    ledger.Record(10, 20);
    n = ledger.Missing(none, out);
    assert(n == 2 && out[1].weaponId == 10 && out[1].ammo == 20);
    // Wiped Partner after a cutscene: still missing, recovers on every check until it holds them.
    n = ledger.Missing([](uint32_t) { return true; }, out);
    assert(n == 0);
    ledger.Clear();
    assert(ledger.Missing(none, out) == 0);
    return 0;
}
