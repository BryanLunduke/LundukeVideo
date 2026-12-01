// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Underlined letters in the right-click menu. One underscore marks the key.
// GTK treats that key as case-insensitive, and two items in the same menu
// that share a letter both answer to it, so only the first one opens.
// A letter only has to be unique among the items shown together. A submenu
// is its own menu. Play/Pause and Fullscreen/Leave Fullscreen are one item
// each; the two wordings are never on screen at the same time.
//
// Recent names and track titles are plain labels, not mnemonics, so a file
// name cannot take a letter.

inline constexpr const char *kMenuOpen = "_Open File";
inline constexpr const char *kMenuRecent = "Open _Recent";
inline constexpr const char *kMenuPlay = "_Play";
inline constexpr const char *kMenuPause = "_Pause";
inline constexpr const char *kMenuNext = "_Next";
inline constexpr const char *kMenuPrevious = "Pre_vious";
inline constexpr const char *kMenuFullscreen = "_Fullscreen";
inline constexpr const char *kMenuLeaveFullscreen = "Leave _Fullscreen";
inline constexpr const char *kMenuEffect = "Video _Effect";
inline constexpr const char *kMenuSubtitle = "_Subtitle Track";
inline constexpr const char *kMenuAudio = "Audio _Track";
inline constexpr const char *kMenuLoadSubtitle = "_Load Subtitle File";
// W, not T: Audio Track already uses T. Always on Top cannot use A, which
// is About, or O, which is Open.
inline constexpr const char *kMenuOnTop = "Al_ways on Top";
inline constexpr const char *kMenuAbout = "_About";
inline constexpr const char *kMenuQuit = "_Quit";

inline constexpr const char *kEffectNone = "_None";
inline constexpr const char *kEffectBw = "CRT (_Black and White TV)";
inline constexpr const char *kEffectColor = "CRT (_Color TV)";
inline constexpr const char *kEffectVhs = "CRT (Color TV _VHS)";

// The letter after the first mnemonic underscore, as a lower-case ASCII
// letter. 0 when the label has no mnemonic. "__" is a literal underscore.
inline char menu_mnemonic(const char *label) {
    if (!label)
        return 0;
    for (const char *p = label; *p != '\0'; ++p) {
        if (*p != '_')
            continue;
        if (p[1] == '_') {
            ++p;
            continue;
        }
        const char c = p[1];
        if (c >= 'A' && c <= 'Z')
            return static_cast<char>(c - 'A' + 'a');
        if (c >= 'a' && c <= 'z')
            return c;
        return 0;
    }
    return 0;
}
