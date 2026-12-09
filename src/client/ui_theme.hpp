#pragma once

// Shared episode UI theme tokens for the Grand Coop IV client HUD & menus.
// One named palette per story episode (0 = GTA IV, 1 = TLaD, 2 = TBoGT) plus
// shared dark translucent surfaces, so no drawing site keeps its own color
// literals. Pure data: no game or platform headers.

#include <cstdint>

namespace gciv {

struct ThemeColor {
    uint8_t r;
    uint8_t g;
    uint8_t b;
    uint8_t a;
};

struct EpisodeTheme {
    const char* episodeName;

    ThemeColor accent;        // episode accent: top bars, titles, highlights
    ThemeColor partner;       // secondary badge color (partner-side elements)
    ThemeColor panelBg;       // shared dark translucent panel surface
    ThemeColor headerBg;      // menu header band
    ThemeColor rowHighlight;  // selected row fill
    ThemeColor rowStripe;     // alternating row tint
    ThemeColor footerBg;      // menu footer band
    ThemeColor barTrack;      // HP/armor bar trough
    ThemeColor textPrimary;   // primary label text
    ThemeColor textMuted;     // secondary/muted text
    ThemeColor success;       // online / healthy status
    ThemeColor warn;          // busy / transitional status
    ThemeColor danger;        // error / offline status
};

// Shared surfaces (identical across episodes; only accent & partner differ).
inline constexpr ThemeColor kUiPanelBg     { 10,  14,  22, 218 };
inline constexpr ThemeColor kUiHeaderBg    { 18,  24,  38, 235 };
inline constexpr ThemeColor kUiRowHighlight{ 38,  92, 168, 225 };
inline constexpr ThemeColor kUiRowStripe   { 16,  21,  32, 110 };
inline constexpr ThemeColor kUiFooterBg    { 14,  18,  28, 240 };
inline constexpr ThemeColor kUiBarTrack    { 40,  46,  58, 220 };
inline constexpr ThemeColor kUiTextPrimary {238, 242, 248, 255 };
inline constexpr ThemeColor kUiTextMuted   {180, 195, 215, 230 };
inline constexpr ThemeColor kUiSuccess     { 74, 222, 128, 255 };
inline constexpr ThemeColor kUiWarn        {250, 204,  21, 255 };
inline constexpr ThemeColor kUiDanger      {248, 113, 113, 255 };

// Episode 0 - GTA IV: Liberty City slate & warm gold (#E2A93B).
inline constexpr EpisodeTheme kEpisode0Theme {
    "GTA IV",
    {226, 169,  59, 255},  // accent: warm gold
    { 56, 189, 248, 255},  // partner: sky blue
    kUiPanelBg, kUiHeaderBg, kUiRowHighlight, kUiRowStripe, kUiFooterBg,
    kUiBarTrack, kUiTextPrimary, kUiTextMuted, kUiSuccess, kUiWarn, kUiDanger,
};

// Episode 1 - The Lost and Damned: Lost MC charcoal & burnt rust/amber.
inline constexpr EpisodeTheme kEpisode1Theme {
    "TLaD",
    {212,  96,  42, 255},  // accent: burnt rust/amber
    {148, 163, 184, 255},  // partner: charcoal silver
    kUiPanelBg, kUiHeaderBg, kUiRowHighlight, kUiRowStripe, kUiFooterBg,
    kUiBarTrack, kUiTextPrimary, kUiTextMuted, kUiSuccess, kUiWarn, kUiDanger,
};

// Episode 2 - The Ballad of Gay Tony: nightclub obsidian & electric magenta.
inline constexpr EpisodeTheme kEpisode2Theme {
    "TBoGT",
    {218,  68, 182, 255},  // accent: electric magenta
    { 34, 211, 238, 255},  // partner: electric cyan
    kUiPanelBg, kUiHeaderBg, kUiRowHighlight, kUiRowStripe, kUiFooterBg,
    kUiBarTrack, kUiTextPrimary, kUiTextMuted, kUiSuccess, kUiWarn, kUiDanger,
};

inline const EpisodeTheme& GetEpisodeTheme(int episode) {
    switch (episode) {
        case 1:  return kEpisode1Theme;
        case 2:  return kEpisode2Theme;
        default: return kEpisode0Theme;
    }
}

} // namespace gciv