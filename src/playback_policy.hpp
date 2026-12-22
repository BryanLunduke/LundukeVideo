// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cmath>
#include <string>
#include <utility>
#include <vector>

// Decisions the player and window share. Kept free of GTK and libmpv so the
// playback tests can lock them without a display.

struct MpOption {
    const char *name;
    const char *value;
};

// Bilinear avoids mpv's default high-quality scaler path, which paints black
// or 1-bit noise on llvmpipe. Applied only for a software renderer.
inline constexpr MpOption kBilinearScalers[] = {
    {"scale", "bilinear"},
    {"cscale", "bilinear"},
    {"dscale", "bilinear"},
};

// gpu-dumb-mode is off while a video effect is on, because user shaders do
// not run in that mode. These stay on so leaving dumb mode does not also
// turn the expensive scaler, dither, and deband path back on. On a software
// renderer the intermediate framebuffer stays rgba8 for None and for every
// effect: 8-bit video looks the same as mpv's default rgba16f, and the
// narrower buffer is cheaper to fill. A real GPU keeps fbo-format=auto.
// Names exist on libmpv 0.37 and 0.40.
inline constexpr MpOption kSoftwareGlCheap[] = {
    {"scale", "bilinear"},
    {"cscale", "bilinear"},
    {"dscale", "bilinear"},
    {"dither-depth", "no"},
    {"deband", "no"},
    {"correct-downscaling", "no"},
    {"sigmoid-upscaling", "no"},
    {"linear-upscaling", "no"},
    {"linear-downscaling", "no"},
    {"fbo-format", "rgba8"},
};

// mpv defaults are 150 MiB ahead and 50 MiB back. Local files can re-read
// from disk, so a smaller cap is enough for playback and seeking. http(s)
// streams keep the larger cache.
inline constexpr const char *kLocalDemuxerMaxBytes = "48MiB";
inline constexpr const char *kLocalDemuxerMaxBackBytes = "16MiB";
inline constexpr const char *kNetworkDemuxerMaxBytes = "150MiB";
inline constexpr const char *kNetworkDemuxerMaxBackBytes = "50MiB";

// Enough threads for 1080p without the default (one per core) frame pool.
inline constexpr const char *kDecoderThreads = "4";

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

// One retry after a frame update that could not be drawn (unmapped, or not
// yet realized). No timer runs while frames are being drawn.
inline constexpr unsigned kRenderRecoveryMs = 250;

// mpv 0.38 made loadfile's third argument a playlist index. "pause=no" in
// that slot is rejected ("must be an integer") and the file never opens.
// 0.37 still takes options there. The index default is -1.
inline bool loadfile_takes_index(const char *version) {
    if (!version)
        return false;
    const char *p = version;
    while (*p != '\0' && (*p < '0' || *p > '9'))
        ++p;
    if (*p == '\0')
        return false;
    int major = 0;
    while (*p >= '0' && *p <= '9') {
        major = major * 10 + (*p - '0');
        ++p;
    }
    if (*p != '.')
        return false;
    ++p;
    if (*p < '0' || *p > '9')
        return false;
    int minor = 0;
    while (*p >= '0' && *p <= '9') {
        minor = minor * 10 + (*p - '0');
        ++p;
    }
    return major > 0 || minor >= 38;
}

// argv for mpv_command. options may be nullptr (append). The pointers are
// the caller's; "-1" and the flag names are literals.
struct LoadfileCommand {
    const char *args[6];
};

inline LoadfileCommand make_loadfile(bool has_index, const char *path, const char *flags,
                                     const char *options) {
    LoadfileCommand command{};
    command.args[0] = "loadfile";
    command.args[1] = path;
    command.args[2] = flags;
    if (has_index) {
        command.args[3] = "-1";
        command.args[4] = options;
        command.args[5] = nullptr;
    } else {
        command.args[3] = options;
        command.args[4] = nullptr;
        command.args[5] = nullptr;
    }
    return command;
}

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

// Bilinear scaling and gpu-dumb-mode are for software rasterizers. Real GPUs
// keep mpv's normal scalers.
inline bool use_software_scalers(const char *renderer) {
    return software_gl_renderer(renderer);
}

// True for http:// and https://, including mixed case. Other schemes and
// local paths use the smaller demuxer cache.
inline bool media_is_http_url(const std::string &path) {
    auto starts = [&](const char *prefix) {
        std::size_t i = 0;
        for (; prefix[i] != '\0'; ++i) {
            if (i >= path.size())
                return false;
            char c = path[i];
            if (c >= 'A' && c <= 'Z')
                c = static_cast<char>(c - 'A' + 'a');
            if (c != prefix[i])
                return false;
        }
        return true;
    };
    return starts("http://") || starts("https://");
}

inline const char *demuxer_max_bytes_for(const std::string &path) {
    return media_is_http_url(path) ? kNetworkDemuxerMaxBytes : kLocalDemuxerMaxBytes;
}

inline const char *demuxer_max_back_bytes_for(const std::string &path) {
    return media_is_http_url(path) ? kNetworkDemuxerMaxBackBytes : kLocalDemuxerMaxBackBytes;
}

inline const char *absolute_seek_mode(bool dragging) {
    return dragging ? "absolute+keyframes" : "absolute+exact";
}

// keep-open leaves the current file loaded, including subtitles added with
// sub-add. Seeking to 0 and unpausing restarts that item. Replaying it with
// playlist-play-index reloads the file and drops those subtitles. "absolute"
// is the same seek mode on libmpv 0.37 and 0.40, and it stays on the current
// playlist entry rather than jumping back to item 0.
inline const char *eof_restart_seek_mode() { return "absolute"; }

// The smallest window that still fits the control bar (time label, seek,
// volume, fullscreen) without the buttons drawing on top of each other.
inline constexpr int kMinWindowWidth = 480;
inline constexpr int kMinWindowHeight = 270;

// eof-reached is not set when a paused file is seeked onto its last frame.
// idle-active and a position at (or past) the duration are the same place:
// Space has to start again from 0, or mpv sits on that frame.
inline bool playback_at_eof(bool eof_reached, bool idle_active, double position, double duration) {
    if (eof_reached || idle_active)
        return true;
    return duration > 0.0 && position >= duration;
}

// at_eof comes from playback_at_eof. A paused file at the end restarts.
// Playing through the tail (not paused) still just toggles pause.
inline PauseToggle pause_toggle_at(bool at_eof, bool paused) {
    if (at_eof && paused)
        return PauseToggle::RestartAtZero;
    return PauseToggle::Cycle;
}

// Space pressed before FILE_LOADED. begin() clears any earlier request so
// "pause, then open a new file" still starts that file playing (pause=no on
// the load). A Space during the load flips want_pause, and FILE_LOADED
// applies it.
struct LoadPause {
    bool loading = false;
    bool want_pause = false;

    void begin() {
        loading = true;
        want_pause = false;
    }

    void failed() {
        loading = false;
        want_pause = false;
    }

    // True when the key was consumed because nothing is loaded yet.
    bool toggle(bool have_file) {
        if (have_file || !loading)
            return false;
        want_pause = !want_pause;
        return true;
    }

    // Called from FILE_LOADED. True means the file should be paused.
    bool take_loaded_pause() {
        loading = false;
        const bool pause = want_pause;
        want_pause = false;
        return pause;
    }
};

// Path of each playlist entry, keyed by mpv's playlist_entry_id. Filled from
// MPV_EVENT_START_FILE and read from MPV_EVENT_END_FILE. The "path" property
// has already moved on to the next item by the time the error is delivered.
struct PlaylistPathTable {
    void remember(int64_t id, const std::string &path) {
        if (id < 0 || path.empty())
            return;
        for (auto &entry : entries) {
            if (entry.first == id) {
                entry.second = path;
                return;
            }
        }
        entries.emplace_back(id, path);
    }

    std::string path_for(int64_t id) const {
        for (const auto &entry : entries) {
            if (entry.first == id)
                return entry.second;
        }
        return {};
    }

    void forget(int64_t id) {
        std::vector<std::pair<int64_t, std::string>> kept;
        for (const auto &entry : entries) {
            if (entry.first != id)
                kept.push_back(entry);
        }
        entries.swap(kept);
    }

    bool empty() const { return entries.empty(); }

    std::vector<std::pair<int64_t, std::string>> entries;
};

inline std::string quote_media_path(const std::string &path) {
    if (path.empty())
        return "\"file\"";
    return "\"" + path + "\"";
}

inline std::string could_not_play(const std::string &path, const std::string &reason) {
    return "Could not play " + quote_media_path(path) + ": " + reason + ".";
}

// mpv's sub-margin-y is in scaled pixels at a reference height of 720.
// The value N is drawn as N * (osd_height / 720) device pixels, where
// osd_height is the video area in device pixels (widget height times the
// HiDPI scale). Pass the clearance we want in device pixels and get the
// property value back. A zero video height means the widget is not allocated
// yet; the caller applies the margin again on resize.
inline int subtitle_margin_mpv(int bar_px, int extra_px, int scale_factor, int video_height_px) {
    const int scale = scale_factor > 1 ? scale_factor : 1;
    const int bar = bar_px < 8 ? 56 : bar_px;
    int desired = (bar + extra_px) * scale;
    if (desired < 0)
        desired = 0;
    const int video_px = video_height_px > 0 ? video_height_px * scale : 0;
    if (video_px <= 0 || desired == 0)
        return 0;
    const int limit = video_px / 3;
    if (limit > 0 && desired > limit)
        desired = limit;
    const double scaled = static_cast<double>(desired) * 720.0 / static_cast<double>(video_px);
    const int value = static_cast<int>(std::lround(scaled));
    return value > 0 ? value : 0;
}

// Previous is off on the first entry. Next is off on the last. Both are off
// when there is nothing to move through.
inline void playlist_step_enabled(bool have_file, int pos, int count, bool &prev, bool &next) {
    prev = have_file && pos > 0;
    next = have_file && count > 0 && pos >= 0 && (pos + 1) < count;
}

// Folder the Open dialog should start in. A URL has no directory; do not
// build one out of the URL. Fall back through the last local file, then the
// Videos directory, then home.
inline std::string choose_open_folder(bool current_is_local, const std::string &current_dir, bool current_ok,
                                      const std::string &last_local_dir, bool last_ok, const std::string &videos_dir,
                                      bool videos_ok, const std::string &home_dir) {
    if (current_is_local && current_ok && !current_dir.empty())
        return current_dir;
    if (last_ok && !last_local_dir.empty())
        return last_local_dir;
    if (videos_ok && !videos_dir.empty())
        return videos_dir;
    return home_dir;
}

// A seek away from EOF should keep going when EOF itself, not the user,
// paused playback.
inline bool resume_playback_after_seek(bool eof_reached, bool user_paused) {
    return eof_reached && !user_paused;
}

// drawable means the GL widget can paint this frame. A recovery timer is
// armed only when it cannot, so playing does not schedule redraws.
inline bool render_recovery_needed(bool have_file, bool paused, bool video_blocked, bool drawable) {
    return have_file && !paused && !video_blocked && !drawable;
}

// time-pos arrives about once per frame. The controls follow a new second, a
// seek, or the first sample. A small forward step inside the same second does
// not redraw the bar. Dragging the bar is handled by the scale itself.
inline bool playback_ui_tick(bool have_previous, double previous, double position) {
    if (!have_previous || !std::isfinite(position) || !std::isfinite(previous))
        return true;
    const double step = position - previous;
    const auto sec = static_cast<long long>(std::floor(position));
    const auto prev_sec = static_cast<long long>(std::floor(previous));
    if (sec != prev_sec)
        return true;
    return step < -0.05 || step > 0.75;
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

// A minimized window is not drawn. Hide video only when an audio track is
// selected. vid=no on a video-only file selects no streams, so mpv rejects
// that file and a playlist skips it.
inline bool suspend_video_decode(bool minimized, bool audio_selected) {
    return minimized && audio_selected;
}

enum class PlaybackSurface { Opening, Playing, Empty };

// A load that has not finished replaces the previous file on screen. The
// opening state wins even when the old file is still loaded.
inline PlaybackSurface playback_surface(bool load_in_flight, bool has_file) {
    if (load_in_flight)
        return PlaybackSurface::Opening;
    if (has_file)
        return PlaybackSurface::Playing;
    return PlaybackSurface::Empty;
}

// The center "Opening …" text remembers the name it last painted. The window
// title is updated earlier, so comparing against that name skips the label.
inline bool opening_label_needs_update(bool label_is_opening, const std::string &painted,
                                       const std::string &requested) {
    return !label_is_opening || painted != requested;
}

inline bool recent_mime_is_media(const std::string &mime) {
    return (mime.size() >= 6 && mime.compare(0, 6, "video/") == 0) ||
           (mime.size() >= 6 && mime.compare(0, 6, "audio/") == 0);
}

// Extension is a fallback for bookmarks with no real type. A known non-media
// type such as text/vnd.trolltech.linguist stays out even when the name ends
// in .ts.
inline bool recent_mime_is_generic(const std::string &mime) {
    return mime.empty() || mime == "application/octet-stream";
}

inline bool recent_extension_is_media(const std::string &uri) {
    std::string name = uri;
    const auto query = name.find_first_of("?#");
    if (query != std::string::npos)
        name.erase(query);
    const auto slash = name.find_last_of('/');
    if (slash != std::string::npos)
        name.erase(0, slash + 1);
    const auto dot = name.find_last_of('.');
    if (dot == std::string::npos || dot + 1 >= name.size())
        return false;
    std::string ext = name.substr(dot + 1);
    for (char &c : ext) {
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c - 'A' + 'a');
    }
    static const char *kExts[] = {"mp4", "m4v", "mkv",  "webm", "avi", "mov", "ogv", "ogg",
                                  "mpg", "mpeg", "wmv", "flv",  "ts",  "m2ts", "3gp", "mp3",
                                  "m4a", "aac", "flac", "wav",  "wma", "opus", "oga", "mka"};
    for (const char *known : kExts) {
        if (ext == known)
            return true;
    }
    return false;
}

inline bool recent_bookmark_is_media(const std::string &mime, const std::string &uri) {
    if (recent_mime_is_media(mime))
        return true;
    if (recent_mime_is_generic(mime))
        return recent_extension_is_media(uri);
    return false;
}
