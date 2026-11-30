// SPDX-License-Identifier: GPL-3.0-or-later

#include "../src/playback_policy.hpp"

#include <gdk/gdkkeysyms.h>
#include <mpv/client.h>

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
    expect_str(eof_restart_seek_mode(), "absolute", "eof restart seek");

    expect(pause_toggle_at(true, true) == PauseToggle::RestartAtZero, "play at eof");
    expect(pause_toggle_at(true, false) == PauseToggle::Cycle, "pause during eof tail");
    expect(pause_toggle_at(false, true) == PauseToggle::Cycle, "play when paused");
    expect(pause_toggle_at(false, false) == PauseToggle::Cycle, "pause while playing");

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
    expect(kRenderWatchdogMs == 250, "watchdog interval");
    expect(render_watchdog_active(true, false, false), "watchdog while playing");
    expect(!render_watchdog_active(true, true, false), "no watchdog while paused");
    expect(!render_watchdog_active(false, false, false), "no watchdog without a file");
    expect(!render_watchdog_active(true, false, true), "no watchdog without GL");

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
    test_option_names();
    test_mpv_accepts_options();
    if (failures) {
        std::cerr << failures << " failure(s)\n";
        return 1;
    }
    return 0;
}
