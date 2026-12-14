#pragma once
// Grand Coop IV - Partner weapon loadout persistence: model, text codec and ini section
// (portable, no game headers; used by the client, the relay server and host tests).
//
// A loadout is one weapon per inventory slot (slots 1..8) with its ammo. It travels over the
// existing CoopCmd text channel (64-byte text field), split across up to two messages:
//
//   @SYS:LDO:<set>:<part>/<parts>:<weapon>:<ammo>[,<weapon>:<ammo>...]   client -> server (report)
//   @SYS:LDS:<set>:<part>/<parts>:<weapon>:<ammo>[,<weapon>:<ammo>...]   server -> client (saved)
//
// <set> ties the parts of one loadout together; an empty pair list means "no weapons". The server
// consumes LDO (never relays it) and the saved set is stored in profiles/<user>.ini as
//
//   [Weapons]
//   weapons=7:450,11:5

#include "sync_policies.hpp"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

namespace gciv::policy {

struct Loadout {
    static constexpr size_t kSlots = WeaponSyncPolicy::kSlotCount;
    WeaponSyncPolicy::SlotSnapshot slots[kSlots]{};

    // Stores the weapon in its slot, replacing whatever was there. False when it is not a
    // giveable weapon or has no ammo.
    bool Set(uint32_t weaponId, uint32_t ammo) {
        const uint32_t slot = WeaponSyncPolicy::SlotForWeapon(weaponId);
        if (slot < WeaponSyncPolicy::kMinSlot || slot > WeaponSyncPolicy::kMaxSlot) return false;
        const uint32_t clamped = WeaponSyncPolicy::ClampAmmo(weaponId, ammo);
        if (clamped == 0u) return false;
        slots[slot - WeaponSyncPolicy::kMinSlot] = {weaponId, clamped};
        return true;
    }

    size_t Count() const {
        size_t n = 0;
        for (const auto& s : slots) if (s.weaponId != 0u) ++n;
        return n;
    }
    bool Empty() const { return Count() == 0; }

    bool Has(uint32_t weaponId) const {
        for (const auto& s : slots) if (s.weaponId != 0u && s.weaponId == weaponId) return true;
        return false;
    }

    // True when every weapon of `other` is still present here (ammo may differ).
    bool CoversAll(const Loadout& other) const {
        for (const auto& s : other.slots) if (s.weaponId != 0u && !Has(s.weaponId)) return false;
        return true;
    }

    uint32_t Hash() const {
        uint32_t h = 2166136261u;
        for (const auto& s : slots) {
            const uint32_t v[2] = {s.weaponId, s.ammo};
            for (uint32_t x : v) {
                for (int b = 0; b < 4; ++b) { h ^= (x >> (8 * b)) & 0xFFu; h *= 16777619u; }
            }
        }
        return h;
    }

    bool operator==(const Loadout& o) const {
        for (size_t i = 0; i < kSlots; ++i)
            if (slots[i].weaponId != o.slots[i].weaponId || slots[i].ammo != o.slots[i].ammo) return false;
        return true;
    }
};

struct LoadoutCodec {
    static constexpr size_t kPairsPerMsg = 4;
    static constexpr size_t kMaxMsgs     = Loadout::kSlots / kPairsPerMsg;
    static constexpr size_t kBodyMax     = 56; // text after "@SYS:" (the text field is 64 bytes)

    struct Pair { uint32_t weaponId = 0; uint32_t ammo = 0; };
    struct Fragment {
        uint32_t set   = 0;
        uint32_t part  = 0; // 1-based
        uint32_t parts = 0;
        size_t   count = 0;
        Pair     pairs[kPairsPerMsg]{};
    };

    // Writes the loadout as 1..kMaxMsgs bodies ("LDO:..."), returns how many. An empty loadout is
    // one message with an empty pair list. `tag` is exactly 3 characters.
    static size_t Encode(const char* tag, uint32_t setId, const Loadout& l, char out[kMaxMsgs][kBodyMax]) {
        Pair pairs[Loadout::kSlots];
        size_t n = 0;
        for (const auto& s : l.slots) if (s.weaponId != 0u && s.ammo != 0u) pairs[n++] = {s.weaponId, s.ammo};
        const size_t msgs = n == 0 ? 1 : (n + kPairsPerMsg - 1) / kPairsPerMsg;
        for (size_t m = 0; m < msgs; ++m) {
            int len = std::snprintf(out[m], kBodyMax, "%s:%u:%u/%u:", tag, setId % 10000u,
                                    static_cast<unsigned>(m + 1), static_cast<unsigned>(msgs));
            for (size_t i = m * kPairsPerMsg; i < n && i < (m + 1) * kPairsPerMsg; ++i) {
                len += std::snprintf(out[m] + len, kBodyMax - static_cast<size_t>(len), "%s%u:%u",
                                     i == m * kPairsPerMsg ? "" : ",", pairs[i].weaponId, pairs[i].ammo);
            }
        }
        return msgs;
    }

    // sysPayload is the text after "@SYS:", e.g. "LDS:12:1/2:7:450,11:5". Strict: any malformed
    // field rejects the whole fragment.
    static bool Parse(const char* sysPayload, const char* tag, Fragment& out) {
        out = Fragment{};
        if (!sysPayload || !tag) return false;
        const size_t tl = std::strlen(tag);
        if (std::strncmp(sysPayload, tag, tl) != 0 || sysPayload[tl] != ':') return false;
        const char* p = sysPayload + tl + 1;
        uint32_t set = 0, part = 0, parts = 0;
        if (!Num(p, set) || *p++ != ':' || !Num(p, part) || *p++ != '/' || !Num(p, parts) || *p++ != ':') return false;
        if (parts == 0 || parts > kMaxMsgs || part == 0 || part > parts) return false;
        out.set = set; out.part = part; out.parts = parts;
        while (*p != '\0') {
            Pair pr;
            if (out.count >= kPairsPerMsg || !ParsePair(p, pr)) return false;
            out.pairs[out.count++] = pr;
            if (*p == ',') { ++p; if (*p == '\0') return false; }
            else if (*p != '\0') return false;
        }
        return true;
    }

    // Reads "<weapon>:<ammo>" and leaves p after it. Does not validate the weapon.
    static bool ParsePair(const char*& p, Pair& out) {
        uint32_t w = 0, a = 0;
        if (!Num(p, w) || *p++ != ':' || !Num(p, a)) return false;
        out = {w, a};
        return true;
    }

private:
    static bool Num(const char*& p, uint32_t& out) {
        if (*p < '0' || *p > '9') return false;
        uint64_t v = 0;
        while (*p >= '0' && *p <= '9') {
            v = v * 10u + static_cast<uint64_t>(*p++ - '0');
            if (v > 0xFFFFFFFFull) return false;
        }
        out = static_cast<uint32_t>(v);
        return true;
    }
};

// Collects the parts of one loadout (any arrival order). A part from a different set restarts it.
class LoadoutAssembler {
public:
    void Reset() { active_ = false; mask_ = 0; acc_ = Loadout{}; }

    // True once every part of the set has arrived; `out` then holds the whole loadout.
    bool Add(const LoadoutCodec::Fragment& f, Loadout& out) {
        if (f.parts == 0 || f.parts > LoadoutCodec::kMaxMsgs || f.part == 0 || f.part > f.parts) return false;
        if (!active_ || f.set != set_ || f.parts != parts_) {
            active_ = true; set_ = f.set; parts_ = f.parts; mask_ = 0; acc_ = Loadout{};
        }
        for (size_t i = 0; i < f.count; ++i) acc_.Set(f.pairs[i].weaponId, f.pairs[i].ammo);
        mask_ |= 1u << (f.part - 1u);
        if (mask_ != (1u << parts_) - 1u) return false;
        out = acc_;
        Reset();
        return true;
    }

private:
    bool     active_ = false;
    uint32_t set_    = 0;
    uint32_t parts_  = 0;
    uint32_t mask_   = 0;
    Loadout  acc_{};
};

// Server side: a CoopCmd text that belongs to the server is consumed here and never relayed.
// Returns true when `text` is a loadout message ("@SYS:LDO:" report, or a forged "@SYS:LDS:").
// `complete` is set when a report finished a whole loadout, which is then in `out`.
inline bool ConsumeClientLoadoutMsg(const char* text, LoadoutAssembler& assembler, Loadout& out, bool& complete) {
    complete = false;
    if (!text) return false;
    if (std::strncmp(text, "@SYS:LDS:", 9) == 0) return true; // only the server may send these
    if (std::strncmp(text, "@SYS:LDO:", 9) != 0) return false;
    LoadoutCodec::Fragment f;
    if (LoadoutCodec::Parse(text + 5, "LDO", f)) complete = assembler.Add(f, out);
    return true;
}

// The [Weapons] section of profiles/<user>.ini.
struct LoadoutIni {
    static std::string Serialize(const Loadout& l) {
        std::string s = "[Weapons]\nweapons=";
        bool first = true;
        for (const auto& w : l.slots) {
            if (w.weaponId == 0u || w.ammo == 0u) continue;
            char buf[32];
            std::snprintf(buf, sizeof(buf), "%s%u:%u", first ? "" : ",", w.weaponId, w.ammo);
            s += buf;
            first = false;
        }
        return s + "\n";
    }

    // Finds the [Weapons] section in a whole ini file. True when the section exists; bad entries
    // are skipped.
    static bool Parse(const std::string& text, Loadout& out) {
        out = Loadout{};
        bool inSection = false, found = false;
        size_t pos = 0;
        while (pos <= text.size()) {
            size_t end = text.find('\n', pos);
            if (end == std::string::npos) end = text.size();
            std::string line = Trim(text.substr(pos, end - pos));
            pos = end + 1;
            if (line.empty() || line[0] == ';' || line[0] == '#') continue;
            if (line[0] == '[') { inSection = Lower(line) == "[weapons]"; found = found || inSection; continue; }
            const size_t eq = line.find('=');
            if (!inSection || eq == std::string::npos || Lower(Trim(line.substr(0, eq))) != "weapons") continue;
            const std::string v = Trim(line.substr(eq + 1));
            const char* p = v.c_str();
            while (*p != '\0') {
                LoadoutCodec::Pair pr;
                if (!LoadoutCodec::ParsePair(p, pr)) break;
                out.Set(pr.weaponId, pr.ammo);
                if (*p != ',') break;
                ++p;
            }
        }
        return found;
    }

private:
    static std::string Trim(const std::string& s) {
        size_t a = 0, b = s.size();
        while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r')) ++a;
        while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r')) --b;
        return s.substr(a, b - a);
    }
    static std::string Lower(std::string s) {
        for (char& c : s) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        return s;
    }
};

} // namespace gciv::policy
