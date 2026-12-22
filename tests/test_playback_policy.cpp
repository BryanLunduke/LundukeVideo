// SPDX-License-Identifier: GPL-3.0-or-later

#include "../src/playback_policy.hpp"

#include <gdk/gdkkeysyms.h>
#include <mpv/client.h>

#include "../src/error_queue.hpp"

#include <clocale>
#include <cstddef>
#include <cstring>
#include <iostream>
#include <string>

static int failures = 0;

static void expect(bool ok, const char *label) {
    if (!ok) {
        std::cerr << label << "\n";
        ++failures;
    }
}

static void expect_str(const char *got, const char *want, const char *label) {
    if (!got || !want || std::strcmp(got, want) != 0) {
        std::cerr << label << ": got \"" << (got ? got : "(null)") << "\" want \"" << (want ? want : "(null)")
                  << "\"\n";
        ++failures;
    }
}

static bool has_option(const MpOption *options, std::size_t count, const char *name, const char *value) {
    int found = 0;
    for (std::size_t i = 0; i < count; ++i) {
        if (std::strcmp(options[i].name, name) == 0 && std::strcmp(options[i].value, value) == 0)
            ++found;
    }
    return found == 1;
}

static void test_software_renderer() {
    expect(!software_gl_renderer(nullptr), "null renderer");
    expect(!software_gl_renderer(""), "empty renderer");
    expect(software_gl_renderer("llvmpipe (LLVM 15.0.7, 256 bits)"), "llvmpipe");
    expect(software_gl_renderer("LLVMpipe"), "llvmpipe case");
    expect(software_gl_renderer("softpipe"), "softpipe");
    expect(software_gl_renderer("Mesa SoftPipe"), "softpipe case");
    expect(!software_gl_renderer("AMD Radeon RX 6800 (radeonsi, navi21, LLVM 15.0.7)"), "hardware llvm");
    expect(!software_gl_renderer("Mesa Intel(R) UHD Graphics (CML GT2)"), "intel");
}

static void test_seek_and_eof() {
    expect_str(absolute_seek_mode(true), "absolute+keyframes", "drag seek");
    expect_str(absolute_seek_mode(false), "absolute+exact", "release seek");
    expect_str(eof_restart_seek_mode(), "absolute", "eof restart seeks to 0");

    expect(pause_toggle_at(true, true) == PauseToggle::RestartAtZero, "play at eof");
    expect(pause_toggle_at(true, false) == PauseToggle::Cycle, "pause during eof tail");
    expect(pause_toggle_at(false, true) == PauseToggle::Cycle, "play when paused");
    expect(pause_toggle_at(false, false) == PauseToggle::Cycle, "pause while playing");

    expect(playback_at_eof(true, false, 0, 10), "eof-reached");
    expect(playback_at_eof(false, true, 0, 10), "idle-active");
    expect(playback_at_eof(false, false, 10, 10), "position at duration");
    expect(playback_at_eof(false, false, 10.5, 10), "position past duration");
    expect(!playback_at_eof(false, false, 9.9, 10), "still before the end");
    expect(!playback_at_eof(false, false, 0, 0), "unknown duration is not eof");
    expect(!playback_at_eof(false, false, 1, 0), "position without a duration");
    expect(pause_toggle_at(playback_at_eof(false, false, 12, 12), true) == PauseToggle::RestartAtZero,
           "space at a seek-to-end restarts");
    expect(pause_toggle_at(playback_at_eof(false, true, 1, 12), true) == PauseToggle::RestartAtZero,
           "space while idle restarts");
    expect(pause_toggle_at(playback_at_eof(false, false, 12, 12), false) == PauseToggle::Cycle,
           "playing at the end still toggles");
    expect(kMinWindowWidth >= 480 && kMinWindowHeight >= 270, "minimum window");

    expect(resume_playback_after_seek(true, false), "seek away from eof resumes");
    expect(!resume_playback_after_seek(true, true), "user pause stays paused");
    expect(!resume_playback_after_seek(false, false), "seek while playing");
    expect(!resume_playback_after_seek(false, true), "seek while user paused");
}

static void test_keys() {
    static_assert(kKeySpace == GDK_KEY_space, "space keysym");
    static_assert(kKeyReturn == GDK_KEY_Return, "return keysym");
    static_assert(kKeyKpEnter == GDK_KEY_KP_Enter, "keypad enter keysym");

    expect(playback_key_action(true, false, kKeySpace) == PlaybackKeyAction::TogglePause, "video space");
    expect(playback_key_action(true, false, kKeyReturn) == PlaybackKeyAction::ToggleFullscreen, "video return");
    expect(playback_key_action(true, false, kKeyKpEnter) == PlaybackKeyAction::ToggleFullscreen, "video kp enter");
    expect(playback_key_action(true, false, GDK_KEY_f) == PlaybackKeyAction::Ignore, "f stays an accelerator");
    expect(playback_key_action(false, false, kKeyReturn) == PlaybackKeyAction::Ignore, "button return");
    expect(playback_key_action(false, false, kKeySpace) == PlaybackKeyAction::Ignore, "button space");
    expect(playback_key_action(true, true, kKeySpace) == PlaybackKeyAction::Ignore, "modified space");
    expect(playback_key_action(true, true, kKeyReturn) == PlaybackKeyAction::Ignore, "modified return");
}

static void test_watchdog_and_chrome() {
    expect(kRenderRecoveryMs == 250, "recovery delay");
    expect(render_recovery_needed(true, false, false, false), "retry when a frame cannot be drawn");
    expect(!render_recovery_needed(true, false, false, true), "no timer while frames are drawn");
    expect(!render_recovery_needed(true, true, false, false), "no retry while paused");
    expect(!render_recovery_needed(false, false, false, false), "no retry without a file");
    expect(!render_recovery_needed(true, false, true, false), "no retry without GL");
    expect(!playback_ui_tick(true, 1.10, 1.20), "same second does not refresh");
    expect(playback_ui_tick(true, 1.90, 2.01), "a new second refreshes");
    expect(playback_ui_tick(true, 5.00, 9.00), "a seek refreshes");
    expect(playback_ui_tick(true, 5.00, 4.00), "a backward seek refreshes");
    expect(playback_ui_tick(false, 0, 0.03), "the first sample refreshes");
    expect(use_software_scalers("llvmpipe (LLVM 15.0.7, 256 bits)"), "bilinear on llvmpipe");
    expect(!use_software_scalers("AMD Radeon RX 6800 (radeonsi, navi21, LLVM 15.0.7)"),
           "hardware keeps the normal scalers");
    expect(std::strcmp(kDecoderThreads, "4") == 0, "decoder thread cap");
    expect(std::strcmp(kLocalDemuxerMaxBytes, "48MiB") == 0, "local forward cache");
    expect(std::strcmp(kLocalDemuxerMaxBackBytes, "16MiB") == 0, "local back cache");
    expect(std::strcmp(kNetworkDemuxerMaxBytes, "150MiB") == 0, "network forward cache");
    expect(std::strcmp(kNetworkDemuxerMaxBackBytes, "50MiB") == 0, "network back cache");
    expect(!media_is_http_url("/videos/clip.mp4"), "local path is not http");
    expect(!media_is_http_url("file:///videos/clip.mp4"), "file URI is not http");
    expect(media_is_http_url("https://example.com/a.mp4"), "https");
    expect(media_is_http_url("HTTP://example.com/a.mp4"), "http case");
    expect(std::strcmp(demuxer_max_bytes_for("/tmp/a.mp4"), kLocalDemuxerMaxBytes) == 0, "local uses small cache");
    expect(std::strcmp(demuxer_max_bytes_for("https://example.com/a.webm"), kNetworkDemuxerMaxBytes) == 0,
           "https keeps the larger cache");
    expect(suspend_video_decode(true, true), "minimize hides video when audio is selected");
    expect(!suspend_video_decode(true, false), "a video-only file keeps decoding while minimized");
    expect(!suspend_video_decode(false, true), "a visible window keeps video");
    expect(playback_surface(true, true) == PlaybackSurface::Opening, "a new open replaces the current file");
    expect(playback_surface(true, false) == PlaybackSurface::Opening, "opening from an empty window");
    expect(playback_surface(false, true) == PlaybackSurface::Playing, "a loaded file is shown");
    expect(playback_surface(false, false) == PlaybackSurface::Empty, "nothing open");
    expect(opening_label_needs_update(false, "", "long.mp4"), "first open paints the label");
    expect(!opening_label_needs_update(true, "long.mp4", "long.mp4"), "the same opening name stays");
    expect(opening_label_needs_update(true, "long.mp4", "http://127.0.0.1/y.mp4"),
           "a new open repaints the opening label");
    expect(opening_label_needs_update(false, "long.mp4", "http://127.0.0.1/y.mp4"),
           "after playback the next open repaints the label");
    expect(recent_bookmark_is_media("video/mp4", "clip.mp4"), "video mime");
    expect(recent_bookmark_is_media("audio/mpeg", "tone.mp3"), "audio mime");
    expect(recent_bookmark_is_media("", "clip.mp4"), "missing mime uses the extension");
    expect(recent_bookmark_is_media("application/octet-stream", "movie.mkv"), "generic mime uses the extension");
    expect(!recent_bookmark_is_media("text/vnd.trolltech.linguist", "app.ts"), "a known text type is not media");
    expect(!recent_bookmark_is_media("text/plain", "notes.txt"), "plain text is not media");
    expect(recent_bookmark_is_media("application/octet-stream", "clip.ts"), "generic .ts can be a media file");

    TransportChrome state;
    TransportChromeUpdate update = plan_transport_chrome(state, true, false);
    expect(update.set_icon && !update.set_tooltip && !update.set_label, "hidden change sets icon only");
    expect(state.tooltip_dirty && state.label_dirty, "label and tooltip stay pending");

    update = plan_transport_chrome(state, true, true);
    expect(!update.set_icon && update.set_tooltip && update.set_label, "show refreshes label and tooltip");
    expect(!state.tooltip_dirty && !state.label_dirty, "pending cleared");

    update = plan_transport_chrome(state, true, true);
    expect(!update.set_icon && !update.set_tooltip && !update.set_label, "unchanged overlay is quiet");

    update = plan_transport_chrome(state, false, false);
    expect(update.set_icon && !update.set_tooltip && !update.set_label, "pause while hidden");
    update = plan_transport_chrome(state, false, true);
    expect(!update.set_icon && update.set_tooltip && update.set_label, "show after pause");

    bool dirty = false;
    expect(!take_overlay_label_update(false, dirty, true) && dirty, "time change while hidden");
    expect(take_overlay_label_update(true, dirty, false) && !dirty, "time label on show");
    expect(take_overlay_label_update(true, dirty, true) && !dirty, "time label while shown");
    expect(!take_overlay_label_update(true, dirty, false), "same time is not rewritten");
}

static void test_loadfile_shape() {
    expect(!loadfile_takes_index(nullptr), "null version");
    expect(!loadfile_takes_index("mpv 0.37.0"), "0.37 has no index");
    expect(loadfile_takes_index("mpv 0.38.0"), "0.38 gained the index");
    expect(loadfile_takes_index("mpv 0.40.0"), "0.40 uses the index");

    const LoadfileCommand modern = make_loadfile(true, "clip.mp4", "replace", "pause=no");
    expect(std::strcmp(modern.args[0], "loadfile") == 0, "command name");
    expect(std::strcmp(modern.args[2], "replace") == 0, "replace flag");
    expect(std::strcmp(modern.args[3], "-1") == 0, "index before options");
    expect(std::strcmp(modern.args[4], "pause=no") == 0, "pause option after index");
    expect(modern.args[5] == nullptr, "modern terminator");

    const LoadfileCommand legacy = make_loadfile(false, "clip.mp4", "replace", "pause=no");
    expect(std::strcmp(legacy.args[3], "pause=no") == 0, "0.37 options slot");
    expect(legacy.args[4] == nullptr, "legacy terminator");

    const LoadfileCommand queued = make_loadfile(true, "next.mp4", "append", nullptr);
    expect(std::strcmp(queued.args[2], "append") == 0, "append flag");
    expect(std::strcmp(queued.args[3], "-1") == 0, "append index");
    expect(queued.args[4] == nullptr, "append terminator");
}

static void expect_int(int got, int want, const char *label) {
    if (got != want) {
        std::cerr << label << ": got " << got << " want " << want << "\n";
        ++failures;
    }
}

static void test_subtitle_margin() {
    // bar 48 + extra 20 = 68 logical pixels. mpv draws
    // value * (device_height / 720), so the property is value = pixels * 720 / height.
    expect_int(subtitle_margin_mpv(48, 20, 1, 720), 68, "1280x720");
    expect_int(subtitle_margin_mpv(48, 20, 1, 1080), 45, "1920x1080");
    expect_int(subtitle_margin_mpv(48, 20, 1, 540), 91, "960x540");
    expect_int(subtitle_margin_mpv(48, 20, 1, 320), 153, "560x320");
    // HiDPI: both the bar and the video height are in device pixels, so the
    // property matches the same logical height at scale 1. A raw device-pixel
    // margin at scale 2 and 540 px would be 136, which sits under the bar.
    expect_int(subtitle_margin_mpv(48, 20, 2, 540), 91, "960x540 scale 2");
    expect_int(subtitle_margin_mpv(48, 20, 2, 320), 153, "560x320 scale 2");
    expect_int(subtitle_margin_mpv(48, 20, 2, 720), 68, "1280x720 scale 2");
    expect_int(subtitle_margin_mpv(48, 20, 2, 1080), 45, "1920x1080 scale 2");
    expect_int(subtitle_margin_mpv(0, 20, 1, 0), 0, "no allocation yet");
    // Unallocated bar uses the 56 px stand-in. 76 * 720 / 720 = 76.
    expect_int(subtitle_margin_mpv(0, 20, 1, 720), 76, "default bar at 720");
    // Cap at one third of the device height before the 720 scaling.
    expect_int(subtitle_margin_mpv(10000, 0, 1, 720), 240, "cap at one third");
}

static void test_load_pause_and_playlist() {
    LoadPause pause;
    pause.begin();
    expect(pause.toggle(false), "space during load is remembered");
    expect(pause.take_loaded_pause(), "file loads paused");
    expect(!pause.loading && !pause.want_pause, "request is consumed");

    pause.begin();
    expect(pause.toggle(false) && pause.toggle(false), "second space cancels the pause");
    expect(!pause.take_loaded_pause(), "two spaces load playing");

    pause.want_pause = true;
    pause.begin();
    expect(!pause.want_pause, "a new load clears a stale pause");
    expect(!pause.toggle(true), "space on a loaded file is not the load request");
    expect(!pause.take_loaded_pause(), "pause then load plays");

    pause.begin();
    pause.toggle(false);
    pause.failed();
    expect(!pause.loading && !pause.want_pause, "a failed load drops the request");

    PlaylistPathTable table;
    table.remember(3, "/tmp/corrupt.mkv");
    table.remember(4, "/tmp/empty.mp4");
    table.remember(5, "/tmp/truncated.mp4");
    expect(table.path_for(5) == "/tmp/truncated.mp4", "third entry keeps its path");
    expect(table.path_for(4) == "/tmp/empty.mp4", "second entry is not the third");
    table.forget(4);
    expect(table.path_for(4).empty(), "forgotten entry");
    expect(table.path_for(5) == "/tmp/truncated.mp4", "other entries stay");
    expect(could_not_play("/tmp/truncated.mp4", "failed") ==
               "Could not play \"/tmp/truncated.mp4\": failed.",
           "error names the failed file");
    expect(could_not_play("", "failed") == "Could not play \"file\": failed.", "missing path");

    bool prev = true;
    bool next = true;
    playlist_step_enabled(true, 0, 3, prev, next);
    expect(!prev && next, "first entry");
    playlist_step_enabled(true, 2, 3, prev, next);
    expect(prev && !next, "last entry");
    playlist_step_enabled(true, 1, 3, prev, next);
    expect(prev && next, "middle entry");
    playlist_step_enabled(true, 0, 1, prev, next);
    expect(!prev && !next, "single file");
    playlist_step_enabled(false, 1, 3, prev, next);
    expect(!prev && !next, "no file");

    expect(choose_open_folder(true, "/videos/clips", true, "/old", true, "/home/me/Videos", true, "/home/me") ==
               "/videos/clips",
           "local file folder");
    expect(choose_open_folder(false, "https://example.com", true, "/old", true, "/home/me/Videos", true, "/home/me") ==
               "/old",
           "url uses the last local folder");
    expect(choose_open_folder(false, "", false, "", false, "/home/me/Videos", true, "/home/me") == "/home/me/Videos",
           "videos directory");
    expect(choose_open_folder(false, "", false, "", false, "", false, "/home/me") == "/home/me", "home directory");

    ErrorQueue errors;
    expect(errors.push("one"), "first error schedules a dialog");
    expect(!errors.push("two"), "second error waits in the same dialog");
    expect(!errors.push("three"), "third error waits too");
    expect(errors.take_for_dialog() == "one\ntwo\nthree", "one dialog lists every file");
    expect(errors.showing, "dialog is open");
    expect(!errors.push("four"), "a message during the dialog does not stack");
    expect(errors.dialog_closed(), "the next dialog is scheduled after close");
    expect(errors.take_for_dialog() == "four", "the queued message is shown next");
    expect(!errors.dialog_closed(), "nothing follows the last dialog");
}

static void test_option_names() {
    constexpr std::size_t scaler_count = sizeof kBilinearScalers / sizeof kBilinearScalers[0];
    constexpr std::size_t script_count = sizeof kBuiltinScriptDisables / sizeof kBuiltinScriptDisables[0];
    expect(scaler_count == 3, "three scalers");
    expect(has_option(kBilinearScalers, scaler_count, "scale", "bilinear"), "scale");
    expect(has_option(kBilinearScalers, scaler_count, "cscale", "bilinear"), "cscale");
    expect(has_option(kBilinearScalers, scaler_count, "dscale", "bilinear"), "dscale");
    expect(script_count == 8, "eight script switches");
    expect(has_option(kBuiltinScriptDisables, script_count, "ytdl", "no"), "ytdl");
    expect(has_option(kBuiltinScriptDisables, script_count, "osc", "no"), "osc");
    expect(has_option(kBuiltinScriptDisables, script_count, "load-stats-overlay", "no"), "stats");
    expect(has_option(kBuiltinScriptDisables, script_count, "load-console", "no"), "console");
    expect(has_option(kBuiltinScriptDisables, script_count, "load-select", "no"), "select");
    expect(has_option(kBuiltinScriptDisables, script_count, "load-positioning", "no"), "positioning");
    expect(has_option(kBuiltinScriptDisables, script_count, "load-commands", "no"), "commands");
    expect(has_option(kBuiltinScriptDisables, script_count, "load-auto-profiles", "no"), "auto-profiles");
}

static void test_mpv_accepts_options() {
    std::setlocale(LC_NUMERIC, "C");
    mpv_handle *mpv = mpv_create();
    expect(mpv != nullptr, "mpv_create");
    if (!mpv)
        return;

    for (const MpOption &option : kBilinearScalers) {
        const int err = mpv_set_option_string(mpv, option.name, option.value);
        expect(err >= 0, option.name);
    }
    for (const MpOption &option : kSoftwareGlCheap) {
        const int err = mpv_set_option_string(mpv, option.name, option.value);
        expect(err >= 0, option.name);
    }
    for (const MpOption &option : kBuiltinScriptDisables) {
        const int err = mpv_set_option_string(mpv, option.name, option.value);
        expect(err >= 0 || err == MPV_ERROR_OPTION_NOT_FOUND, option.name);
    }

    const int missing = mpv_set_option_string(mpv, "lunduke-video-no-such-option", "no");
    expect(missing == MPV_ERROR_OPTION_NOT_FOUND, "unknown option is reported and not fatal");

    expect(mpv_set_option_string(mpv, "vo", "libmpv") >= 0, "vo");
    expect(mpv_set_option_string(mpv, "idle", "yes") >= 0, "idle");
    expect(mpv_set_option_string(mpv, "terminal", "no") >= 0, "terminal");
    expect(mpv_set_option_string(mpv, "audio-fallback-to-null", "yes") >= 0, "audio fallback");
    expect(mpv_set_option_string(mpv, "vd-lavc-threads", kDecoderThreads) >= 0, "decoder threads");
    expect(mpv_set_option_string(mpv, "demuxer-max-bytes", kLocalDemuxerMaxBytes) >= 0, "local demuxer bytes");
    expect(mpv_set_option_string(mpv, "demuxer-max-back-bytes", kLocalDemuxerMaxBackBytes) >= 0, "local demuxer back");
    expect(mpv_set_option_string(mpv, "demuxer-max-bytes", kNetworkDemuxerMaxBytes) >= 0, "network demuxer bytes");
    expect(mpv_set_option_string(mpv, "demuxer-max-back-bytes", kNetworkDemuxerMaxBackBytes) >= 0,
           "network demuxer back");

    const int init = mpv_initialize(mpv);
    if (init < 0)
        std::cerr << "mpv_initialize: " << mpv_error_string(init) << "\n";
    expect(init >= 0, "unknown script options do not fail init");
    if (init >= 0) {
        char *scale = nullptr;
        expect(mpv_get_property(mpv, "scale", MPV_FORMAT_STRING, &scale) >= 0, "read scale");
        expect_str(scale, "bilinear", "scale stayed bilinear");
        mpv_free(scale);

        const int dumb = mpv_set_property_string(mpv, "gpu-dumb-mode", "yes");
        expect(dumb >= 0, "gpu-dumb-mode property");
        char *mode = nullptr;
        if (mpv_get_property(mpv, "gpu-dumb-mode", MPV_FORMAT_STRING, &mode) >= 0)
            expect_str(mode, "yes", "gpu-dumb-mode stuck");
        else
            expect(false, "read gpu-dumb-mode");
        mpv_free(mode);
    }
    mpv_terminate_destroy(mpv);
}

int main() {
    test_software_renderer();
    test_seek_and_eof();
    test_keys();
    test_watchdog_and_chrome();
    test_loadfile_shape();
    test_subtitle_margin();
    test_load_pause_and_playlist();
    test_option_names();
    test_mpv_accepts_options();
    if (failures) {
        std::cerr << failures << " failure(s)\n";
        return 1;
    }
    return 0;
}
