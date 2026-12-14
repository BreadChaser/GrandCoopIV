// Partner weapon/outfit persistence: loadout codec, server-side consumption, ini round trip,
// debounce and "safe to report" rules.
#include "../src/shared/persist_policy.hpp"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>

using namespace gciv::policy;

static Loadout MakeLoadout() {
    Loadout l;
    l.Set(7, 450);   // handgun
    l.Set(11, 5);    // shotgun
    l.Set(13, 240);  // smg
    l.Set(14, 90);   // rifle
    l.Set(16, 12);   // sniper
    l.Set(4, 3);     // thrown
    return l;
}

static void TestLoadoutBasics() {
    Loadout l;
    assert(l.Empty() && l.Count() == 0);
    assert(!l.Set(0, 5) && !l.Set(99, 5) && !l.Set(7, 0));
    assert(l.Set(3, 900) && l.slots[0].ammo == 1);         // melee ammo clamps to 1
    assert(l.Set(7, 99999) && l.slots[1].ammo == 9999);
    assert(l.Set(9, 20) && l.slots[1].weaponId == 9);      // same slot: newer weapon replaces
    assert(l.Count() == 2 && l.Has(9) && !l.Has(7));
    Loadout a = MakeLoadout(), b = MakeLoadout();
    assert(a == b && a.Hash() == b.Hash());
    b.Set(7, 451);
    assert(!(a == b) && a.Hash() != b.Hash() && a.CoversAll(b) && b.CoversAll(a));
    Loadout c;
    c.Set(7, 450);
    assert(c.CoversAll(Loadout{}) && !c.CoversAll(a) && a.CoversAll(c));
}

static void TestCodecRoundTrip() {
    char body[LoadoutCodec::kMaxMsgs][LoadoutCodec::kBodyMax]{};
    const Loadout l = MakeLoadout();
    const size_t n = LoadoutCodec::Encode("LDO", 42, l, body);
    assert(n == 2);
    assert(std::strcmp(body[0], "LDO:42:1/2:7:450,11:5,13:240,14:90") == 0);
    assert(std::strcmp(body[1], "LDO:42:2/2:16:12,4:3") == 0);
    // Every message plus "@SYS:" fits the 64-byte text field.
    for (size_t i = 0; i < n; ++i) assert(std::strlen(body[i]) + 5 < 64);

    // Worst case: 8 weapons with 4-digit ammo and a 4-digit set id.
    Loadout big;
    const uint32_t ids[8] = {3, 9, 11, 13, 15, 17, 18, 5};
    for (uint32_t id : ids) big.Set(id, 9999);
    const size_t bn = LoadoutCodec::Encode("LDS", 123456789u, big, body);
    assert(bn == 2);
    for (size_t i = 0; i < bn; ++i) assert(std::strlen(body[i]) + 5 < 64);

    // Reassemble in reverse order.
    LoadoutCodec::Fragment f0, f1;
    assert(LoadoutCodec::Parse(body[0], "LDS", f0) && LoadoutCodec::Parse(body[1], "LDS", f1));
    LoadoutAssembler as;
    Loadout out;
    assert(!as.Add(f1, out));
    assert(as.Add(f0, out) && out == big);

    // Empty loadout is one message and round-trips as empty.
    assert(LoadoutCodec::Encode("LDS", 1, Loadout{}, body) == 1);
    assert(std::strcmp(body[0], "LDS:1:1/1:") == 0);
    LoadoutCodec::Fragment fe;
    assert(LoadoutCodec::Parse(body[0], "LDS", fe) && fe.count == 0);
    assert(as.Add(fe, out) && out.Empty());
}

static void TestParseRejectsMalformed() {
    LoadoutCodec::Fragment f;
    assert(LoadoutCodec::Parse("LDO:1:1/1:7:450", "LDO", f) && f.count == 1 && f.pairs[0].weaponId == 7);
    assert(!LoadoutCodec::Parse("LDS:1:1/1:7:450", "LDO", f));    // wrong tag
    assert(!LoadoutCodec::Parse("LDO:1:1/1", "LDO", f));          // no pair-list colon
    assert(!LoadoutCodec::Parse("LDO:1:0/1:7:450", "LDO", f));    // part 0
    assert(!LoadoutCodec::Parse("LDO:1:3/2:7:450", "LDO", f));    // part > parts
    assert(!LoadoutCodec::Parse("LDO:1:1/9:7:450", "LDO", f));    // too many parts
    assert(!LoadoutCodec::Parse("LDO:1:1/1:7", "LDO", f));        // pair without ammo
    assert(!LoadoutCodec::Parse("LDO:1:1/1:7:450,", "LDO", f));   // trailing comma
    assert(!LoadoutCodec::Parse("LDO:1:1/1:7:4x", "LDO", f));
    assert(!LoadoutCodec::Parse("LDO:1:1/1:1:1,2:1,3:1,4:1,5:1", "LDO", f)); // 5 pairs
    assert(!LoadoutCodec::Parse("LDO:99999999999:1/1:", "LDO", f));
    assert(!LoadoutCodec::Parse(nullptr, "LDO", f));
    // Unknown weapons parse but never enter a loadout.
    LoadoutAssembler as;
    Loadout out;
    assert(LoadoutCodec::Parse("LDO:1:1/1:99:5,7:0,7:10", "LDO", f));
    assert(as.Add(f, out) && out.Count() == 1 && out.Has(7));
    // A part of a new set restarts a half-built one.
    LoadoutCodec::Fragment a, b;
    assert(LoadoutCodec::Parse("LDO:1:1/2:7:5", "LDO", a));
    assert(LoadoutCodec::Parse("LDO:2:2/2:11:5", "LDO", b));
    assert(!as.Add(a, out) && !as.Add(b, out));
}

// What the server does with a CoopCmd text.
static void TestServerConsumption() {
    LoadoutAssembler as;
    Loadout out;
    bool complete = true;
    assert(!ConsumeClientLoadoutMsg("@SYS:WPN:7:50:1", as, out, complete) && !complete); // not ours: relayed
    assert(!ConsumeClientLoadoutMsg("Hello", as, out, complete));
    assert(!ConsumeClientLoadoutMsg(nullptr, as, out, complete));
    assert(ConsumeClientLoadoutMsg("@SYS:LDS:1:1/1:7:5", as, out, complete) && !complete); // forged: dropped
    assert(ConsumeClientLoadoutMsg("@SYS:LDO:garbage", as, out, complete) && !complete);   // consumed, ignored
    assert(ConsumeClientLoadoutMsg("@SYS:LDO:5:1/2:7:450,11:5,13:240,14:90", as, out, complete) && !complete);
    assert(ConsumeClientLoadoutMsg("@SYS:LDO:5:2/2:16:12,4:3", as, out, complete) && complete);
    assert(out == MakeLoadout());
}

static void TestIniRoundTrip() {
    const Loadout l = MakeLoadout();
    const std::string sec = LoadoutIni::Serialize(l);
    assert(sec == "[Weapons]\nweapons=7:450,11:5,13:240,14:90,16:12,4:3\n");
    Loadout back;
    assert(LoadoutIni::Parse(sec, back) && back == l);

    // Shares the file with the outfit; either order, CRLF, odd spacing, junk entries.
    const std::string file = "[Weapons]\r\nWeapons = 7:450, 11:5\r\n[CharProfile]\r\nenabled=1\r\ncompDraw=1,2\r\n";
    assert(LoadoutIni::Parse(file, back));
    assert(back.Has(7) && !back.Has(11)); // " 11:5" (space after the comma) is malformed: parsing stops there
    const std::string file2 = "[CharProfile]\nenabled=1\nweapons=9:9\n[Weapons]\nweapons=7:450,99:5,11:5\n";
    assert(LoadoutIni::Parse(file2, back) && back.Count() == 2 && back.Has(7) && back.Has(11) && !back.Has(9));

    // No [Weapons] section: not found, empty.
    assert(!LoadoutIni::Parse("[CharProfile]\nenabled=1\n", back) && back.Empty());
    // An empty section is still a section.
    assert(LoadoutIni::Parse("[Weapons]\nweapons=\n", back) && back.Empty());
    // The file the server writes today (outfit only) is untouched by the parser.
    assert(!LoadoutIni::Parse("[CharProfile]\nenabled=1\ngender=0\n", back));
}

static void TestDebouncer() {
    ChangeDebouncer d;
    const uint32_t base = 100, v1 = 200, v2 = 300;
    // Unchanged value never reports.
    for (uint32_t t = 0; t < 20000; t += 500) assert(!d.Update(t, true, base, base));
    // A change must hold still for kStableMs.
    assert(!d.Update(1000, true, v1, base));
    assert(!d.Update(2000, true, v1, base));
    assert(d.Update(3600, true, v1, base));
    // The same value is not reported twice by itself (caller moves the baseline).
    assert(!d.Update(3700, true, v1, v1));
    // A value that keeps changing (firing) never reports.
    ChangeDebouncer f;
    for (uint32_t t = 0, v = 1; t < 30000; t += 500, ++v) assert(!f.Update(t, true, 1000 + v, base));
    // At most one report per kMinGapMs, even for a stable new value.
    assert(!d.Update(4000, true, v2, v1));
    assert(!d.Update(7000, true, v2, v1));          // stable 3 s but only 3.4 s since last send
    assert(d.Update(8700, true, v2, v1));           // gap satisfied (>= 5 s since 3600)
    // Unsafe moments reset the hold: a change seen only while unsafe does not count.
    ChangeDebouncer u;
    assert(!u.Update(0, true, v1, base));
    assert(!u.Update(2000, false, v1, base));       // a cutscene started: restart
    assert(!u.Update(2500, true, v1, base));
    assert(!u.Update(4000, true, v1, base));
    assert(u.Update(5100, true, v1, base));
    // Shrinking needs the long hold.
    ChangeDebouncer s;
    assert(!s.Update(0, true, v1, base, ChangeDebouncer::kShrinkStableMs));
    assert(!s.Update(10000, true, v1, base, ChangeDebouncer::kShrinkStableMs));
    assert(s.Update(20500, true, v1, base, ChangeDebouncer::kShrinkStableMs));
}

static void TestSafety() {
    PersistSafety::Inputs in;
    in.connected = true; in.pedExists = true; in.screenFadedIn = true; in.controlOn = true;
    in.msSinceDisturbance = PersistSafety::kQuietMs;
    assert(PersistSafety::SafeToReport(in));
    { auto x = in; x.isHost = true;            assert(!PersistSafety::SafeToReport(x)); }
    { auto x = in; x.connected = false;        assert(!PersistSafety::SafeToReport(x)); }
    { auto x = in; x.pedExists = false;        assert(!PersistSafety::SafeToReport(x)); }
    { auto x = in; x.dead = true;              assert(!PersistSafety::SafeToReport(x)); }
    { auto x = in; x.cutsceneActive = true;    assert(!PersistSafety::SafeToReport(x)); }
    { auto x = in; x.modelSwapPending = true;  assert(!PersistSafety::SafeToReport(x)); }
    { auto x = in; x.loadscreen = true;        assert(!PersistSafety::SafeToReport(x)); }
    { auto x = in; x.screenFadedIn = false;    assert(!PersistSafety::SafeToReport(x)); }
    { auto x = in; x.controlOn = false;        assert(!PersistSafety::SafeToReport(x)); }
    { auto x = in; x.msSinceDisturbance = PersistSafety::kQuietMs - 1; assert(!PersistSafety::SafeToReport(x)); }

    // An empty loadout is never reported; losing a saved weapon needs the long hold.
    assert(!LoadoutReportPolicy::CanReport(Loadout{}));
    const Loadout saved = MakeLoadout();
    Loadout fewer;
    fewer.Set(7, 450);
    assert(LoadoutReportPolicy::CanReport(fewer));
    assert(LoadoutReportPolicy::StableMs(fewer, saved) == ChangeDebouncer::kShrinkStableMs);
    Loadout more = saved;
    more.Set(18, 2);
    assert(LoadoutReportPolicy::StableMs(more, saved) == ChangeDebouncer::kStableMs);
    assert(LoadoutReportPolicy::StableMs(saved, saved) == ChangeDebouncer::kStableMs);
}

static void TestOutfitPolicy() {
    uint8_t d[11] = {3, 2, 2, 1, 1, 0, 1, 0, 0, 0, 0}, t[11] = {0, 2, 0, 0, 0, 0, 5, 0, 0, 0, 0};
    uint8_t d2[11], t2[11];
    std::memcpy(d2, d, 11); std::memcpy(t2, t, 11);
    assert(OutfitPolicy::Hash(d, t) == OutfitPolicy::Hash(d2, t2));
    d2[6] = 2;
    assert(OutfitPolicy::Hash(d, t) != OutfitPolicy::Hash(d2, t2));
    d2[6] = 1; t2[1] = 3;
    assert(OutfitPolicy::Hash(d, t) != OutfitPolicy::Hash(d2, t2));
    // A stored value above the model's range wraps like ApplyProfileToPed does.
    assert(OutfitPolicy::Wrap(7, 5) == 2 && OutfitPolicy::Wrap(3, 5) == 3 && OutfitPolicy::Wrap(9, 0) == 0);
}

int main() {
    TestLoadoutBasics();
    TestCodecRoundTrip();
    TestParseRejectsMalformed();
    TestServerConsumption();
    TestIniRoundTrip();
    TestDebouncer();
    TestSafety();
    TestOutfitPolicy();
    std::puts("test_loadout_persist: ALL PASS");
    return 0;
}
