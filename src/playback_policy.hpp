// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Decisions the player and window share. Kept free of GTK and libmpv so the
// playback tests can lock them without a display.

struct MpOption {
    const char *name;
    const char *value;
};

// Bilinear avoids mpv's default high-quality scaler path, which paints black
// or 1-bit noise on llvmpipe.
inline constexpr MpOption kBilinearScalers[] = {
    {"scale", "bilinear"},
    {"cscale", "bilinear"},
    {"dscale", "bilinear"},
};

// Builtin scripts still load when load-scripts=no. Names match mpv 0.40
// (Debian trixie). Older libmpv may not know every load-* switch (0.37 has
// no load-commands); each one is set on its own and a missing name is ignored.
inline constexpr MpOption kBuiltinScriptDisables[] = {
    {"ytdl", "no"},
    {"osc", "no"},
    {"load-stats-overlay", "no"},
    {"load-console", "no"},
    {"load-select", "no"},
    {"load-positioning", "no"},
    {"load-commands", "no"},
    {"load-auto-profiles", "no"},
};

inline constexpr unsigned kRenderWatchdogMs = 250;

// X11 keysyms. The unit test checks these against gdk/gdkkeysyms.h.
inline constexpr unsigned kKeySpace = 0x020;
inline constexpr unsigned kKeyReturn = 0xff0d;
inline constexpr unsigned kKeyKpEnter = 0xff8d;

enum class PauseToggle { Cycle, RestartAtZero };

enum class PlaybackKeyAction { Ignore, TogglePause, ToggleFullscreen };

struct TransportChrome {
    bool valid = false;
    bool show_play = true;
    bool tooltip_dirty = true;
    bool label_dirty = true;
};

struct TransportChromeUpdate {
    bool set_icon = false;
    bool set_tooltip = false;
    bool set_label = false;
};

inline bool ascii_contains_ci(const char *haystack, const char *needle) {
    if (!haystack || !needle || needle[0] == '\0')
        return false;
    for (const char *start = haystack; *start != '\0'; ++start) {
        const char *h = start;
        const char *n = needle;
        while (*h != '\0' && *n != '\0') {
            char hc = *h;
            char nc = *n;
            if (hc >= 'A' && hc <= 'Z')
                hc = static_cast<char>(hc - 'A' + 'a');
            if (nc >= 'A' && nc <= 'Z')
                nc = static_cast<char>(nc - 'A' + 'a');
            if (hc != nc)
                break;
            ++h;
            ++n;
        }
        if (*n == '\0')
            return true;
    }
    return false;
}

// True when glGetString(GL_RENDERER) names a software rasterizer.
inline bool software_gl_renderer(const char *renderer) {
    return ascii_contains_ci(renderer, "llvmpipe") || ascii_contains_ci(renderer, "softpipe");
}

inline const char *absolute_seek_mode(bool dragging) {
    return dragging ? "absolute+keyframes" : "absolute+exact";
}

inline const char *eof_restart_seek_mode() { return "absolute"; }

// keep-open leaves the player paused on the last frame. Play from there has
// to start at 0 or mpv only repeats the tail of the file.
inline PauseToggle pause_toggle_at(bool eof_reached, bool paused) {
    if (eof_reached && paused)
        return PauseToggle::RestartAtZero;
    return PauseToggle::Cycle;
}

// A seek away from EOF should keep going when EOF itself, not the user,
// paused playback.
inline bool resume_playback_after_seek(bool eof_reached, bool user_paused) {
    return eof_reached && !user_paused;
}

inline bool render_watchdog_active(bool have_file, bool paused, bool video_blocked) {
    return have_file && !paused && !video_blocked;
}

// space and Return are not application accelerators. They apply only when
// the video or the window itself is focused, and only as plain keys.
inline PlaybackKeyAction playback_key_action(bool video_or_window_focused, bool modified,
                                             unsigned keyval) {
    if (!video_or_window_focused || modified)
        return PlaybackKeyAction::Ignore;
    if (keyval == kKeySpace)
        return PlaybackKeyAction::TogglePause;
    if (keyval == kKeyReturn || keyval == kKeyKpEnter)
        return PlaybackKeyAction::ToggleFullscreen;
    return PlaybackKeyAction::Ignore;
}

// Icon updates when play/pause changes. The label and tooltip wait until the
// overlay is visible, including the show that follows a change made while hidden.
inline TransportChromeUpdate plan_transport_chrome(TransportChrome &state, bool show_play,
                                                   bool overlay_visible) {
    TransportChromeUpdate update;
    if (!state.valid || state.show_play != show_play) {
        state.valid = true;
        state.show_play = show_play;
        state.tooltip_dirty = true;
        state.label_dirty = true;
        update.set_icon = true;
    }
    if (state.tooltip_dirty && overlay_visible) {
        state.tooltip_dirty = false;
        update.set_tooltip = true;
    }
    if (state.label_dirty && overlay_visible) {
        state.label_dirty = false;
        update.set_label = true;
    }
    return update;
}

// Overlay time text. A change while hidden stays pending until the overlay is shown.
inline bool take_overlay_label_update(bool overlay_visible, bool &dirty, bool text_changed) {
    if (text_changed)
        dirty = true;
    if (!overlay_visible || !dirty)
        return false;
    dirty = false;
    return true;
}
