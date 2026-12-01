// SPDX-License-Identifier: GPL-3.0-or-later

// The context menu and each submenu must not give two visible items the
// same mnemonic. No display.

#include "../src/menu_mnemonics.hpp"

#include <iostream>

static int failures = 0;

static void expect(bool ok, const char *label) {
    if (!ok) {
        std::cerr << label << "\n";
        ++failures;
    }
}

static void expect_unique(const char *title, const char *const *labels, int count) {
    bool seen[26] = {};
    for (int i = 0; i < count; ++i) {
        const char key = menu_mnemonic(labels[i]);
        expect(key != 0, title);
        if (key == 0) {
            std::cerr << "  no mnemonic: " << labels[i] << "\n";
            continue;
        }
        const int index = key - 'a';
        if (seen[index]) {
            std::cerr << title << " reuses '" << key << "' in " << labels[i] << "\n";
            ++failures;
        }
        seen[index] = true;
    }
}

int main() {
    expect(menu_mnemonic("_About") == 'a', "about");
    expect(menu_mnemonic("Audio _Track") == 't', "audio track");
    expect(menu_mnemonic("Al_ways on Top") == 'w', "always on top");
    expect(menu_mnemonic("Open __Recent") == 0, "escaped underscore is not a mnemonic");
    expect(menu_mnemonic("Pre_vious") == 'v', "previous");
    expect(menu_mnemonic("No mnemonic") == 0, "plain label");

    const char *paused[] = {
        kMenuOpen,    kMenuRecent,   kMenuPlay,     kMenuNext,     kMenuPrevious, kMenuFullscreen, kMenuEffect,
        kMenuSubtitle, kMenuAudio,   kMenuLoadSubtitle, kMenuOnTop, kMenuAbout,    kMenuQuit,
    };
    expect_unique("paused menu", paused, 13);

    const char *playing[] = {
        kMenuOpen,    kMenuRecent,   kMenuPause,    kMenuNext,     kMenuPrevious, kMenuFullscreen, kMenuEffect,
        kMenuSubtitle, kMenuAudio,   kMenuLoadSubtitle, kMenuOnTop, kMenuAbout,    kMenuQuit,
    };
    expect_unique("playing menu", playing, 13);

    const char *fullscreen[] = {
        kMenuOpen,     kMenuRecent, kMenuPause,        kMenuNext,     kMenuPrevious, kMenuLeaveFullscreen,
        kMenuEffect,   kMenuSubtitle, kMenuAudio,      kMenuLoadSubtitle, kMenuOnTop, kMenuAbout, kMenuQuit,
    };
    expect_unique("fullscreen menu", fullscreen, 13);

    const char *effects[] = {kEffectNone, kEffectBw, kEffectColor, kEffectVhs};
    expect_unique("video effect menu", effects, 4);

    // The three items that used to share A.
    expect(menu_mnemonic(kMenuAudio) == 't', "audio is T");
    expect(menu_mnemonic(kMenuOnTop) == 'w', "always on top is W");
    expect(menu_mnemonic(kMenuAbout) == 'a', "about is A");
    expect(menu_mnemonic(kMenuPlay) == menu_mnemonic(kMenuPause), "play and pause share one letter");
    expect(menu_mnemonic(kMenuFullscreen) == menu_mnemonic(kMenuLeaveFullscreen),
           "fullscreen wordings share one letter");

    if (failures) {
        std::cerr << failures << " failure(s)\n";
        return 1;
    }
    return 0;
}
