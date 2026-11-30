// SPDX-License-Identifier: GPL-3.0-or-later

#include "player.hpp"

#include "debug.hpp"
#include "playback_policy.hpp"

#include <epoxy/gl.h>
#include <epoxy/glx.h>
#include <mpv/client.h>
#include <mpv/render_gl.h>

#include <algorithm>
#include <clocale>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <utility>

namespace {

void set_option(mpv_handle *mpv, const char *name, const char *value, bool required) {
    const int err = mpv_set_option_string(mpv, name, value);
    if (err < 0) {
        lv_log("lunduke-video: option %s=%s failed: %s\n", name, value, mpv_error_string(err));
        if (required)
            lv_log("lunduke-video: cannot continue without %s\n", name);
    }
}

// Builtin-script switches are optional: mpv 0.40 has names that older libmpv
// does not. An unknown option must not fail mpv_initialize, so each one is
// set alone and every error is ignored.
void set_option_ignored(mpv_handle *mpv, const char *name, const char *value) {
    (void)mpv_set_option_string(mpv, name, value);
}

const char *node_string(const mpv_node &node) {
    if (node.format == MPV_FORMAT_STRING && node.u.string)
        return node.u.string;
    return "";
}

std::string quote_path(const std::string &path) {
    return "\"" + path + "\"";
}

}  // namespace

std::string Player::Track::describe() const {
    std::string text = "Track " + std::to_string(id);
    if (!lang.empty())
        text += " (" + lang + ")";
    if (!title.empty())
        text += " — " + title;
    return text;
}

Player::Player() {
    wakeup_conn_ = wakeup_.connect(sigc::mem_fun(*this, &Player::on_mpv_events));
    redraw_conn_ = redraw_.connect(sigc::mem_fun(*this, &Player::on_request_frame));
    create_core();
}

Player::~Player() {
    {
        std::lock_guard<std::mutex> lock(dispatch_mu_);
        alive_ = false;
    }
    wakeup_conn_.disconnect();
    redraw_conn_.disconnect();
    // Render context first, then the handle. VideoArea::release_gl() normally
    // frees the context while GL is current. Doing it again here is a no-op
    // when that already ran. Never destroy the handle from an mpv callback.
    destroy_mpv();
}

void *Player::gl_proc(void *, const char *name) {
    return reinterpret_cast<void *>(glXGetProcAddressARB(reinterpret_cast<const GLubyte *>(name)));
}

void Player::wakeup_thunk(void *data) {
    auto *self = static_cast<Player *>(data);
    std::lock_guard<std::mutex> lock(self->dispatch_mu_);
    if (!self->alive_)
        return;
    // The core holds its lock here. Any mpv call, including mpv_wait_event,
    // can deadlock. The dispatcher only wakes the GTK thread.
    self->wakeup_.emit();
}

void Player::update_thunk(void *data) {
    auto *self = static_cast<Player *>(data);
    std::lock_guard<std::mutex> lock(self->dispatch_mu_);
    if (!self->alive_)
        return;
    // Never touch GTK or libmpv here. This runs on an mpv thread.
    self->redraw_.emit();
}

bool Player::can_control() const {
    return mpv_ != nullptr && !shutdown_seen_;
}

void Player::log_mpv(int err, const char *what) const {
    if (err >= 0)
        return;
    lv_log("lunduke-video: %s: %s\n", what, mpv_error_string(err));
}

void Player::observe(const char *name, int format) {
    if (!mpv_)
        return;
    const int err = mpv_observe_property(static_cast<mpv_handle *>(mpv_), 0, name,
                                         static_cast<mpv_format>(format));
    log_mpv(err, name);
}

std::string Player::media_label() const {
    if (media_path_.empty())
        return "\"file\"";
    return quote_path(media_path_);
}

void Player::create_core() {
    // GTK init may have called setlocale(LC_ALL, ""). mpv refuses to start
    // unless numeric parsing uses a dot as the decimal separator.
    std::setlocale(LC_NUMERIC, "C");
    mpv_handle *mpv = mpv_create();
    if (!mpv) {
        init_error_ = "mpv_create failed";
        lv_log("lunduke-video: %s\n", init_error_.c_str());
        return;
    }
    mpv_ = mpv;

    // libmpv renders only when vo is libmpv. hwdec=auto-safe is the default
    // so VA-API is used when the driver is safe and software is used otherwise.
    // LUNDUKE_VIDEO_VO / LUNDUKE_VIDEO_AO are for the headless tests (null).
    const char *test_vo = std::getenv("LUNDUKE_VIDEO_VO");
    const char *test_ao = std::getenv("LUNDUKE_VIDEO_AO");
    const bool test_output = test_vo && test_vo[0] != '\0';
    set_option(mpv, "vo", test_output ? test_vo : "libmpv", true);
    if (test_ao && test_ao[0] != '\0')
        set_option(mpv, "ao", test_ao, false);
    if (!test_output)
        set_option(mpv, "hwdec", "auto-safe", true);
    set_option(mpv, "idle", "yes", false);
    set_option(mpv, "keep-open", "yes", false);
    set_option(mpv, "osd-level", "0", false);
    set_option(mpv, "config", "no", false);
    set_option(mpv, "load-scripts", "no", false);
    for (const MpOption &option : kBuiltinScriptDisables)
        set_option_ignored(mpv, option.name, option.value);
    for (const MpOption &option : kBilinearScalers)
        set_option(mpv, option.name, option.value, false);
    set_option(mpv, "input-default-bindings", "no", false);
    set_option(mpv, "input-vo-keyboard", "no", false);
    set_option(mpv, "terminal", "no", false);
    // Hardware probes are quiet unless LUNDUKE_VIDEO_DEBUG is set. "all=v"
    // on a debug run is what brings the CUDA / VA-API lines back.
    if (lunduke_video_debug())
        set_option(mpv, "msg-level", "all=v", false);
    else
        set_option(mpv, "msg-level", "all=error", false);
    // Don't block the GTK thread inside mpv_render_context_render().
    set_option(mpv, "video-timing-offset", "0", false);
    set_option(mpv, "audio-fallback-to-null", "yes", false);
    set_option(mpv, "audio-client-name", "lunduke-video", false);
    // Plain and ASS subtitles both honor sub-margin-y while the bar is up.
    set_option(mpv, "sub-ass-force-margins", "yes", false);

    mpv_set_wakeup_callback(mpv, &Player::wakeup_thunk, this);
    const int err = mpv_initialize(mpv);
    if (err < 0) {
        init_error_ = mpv_error_string(err);
        lv_log("lunduke-video: mpv_initialize: %s\n", init_error_.c_str());
        mpv_set_wakeup_callback(mpv, nullptr, nullptr);
        mpv_terminate_destroy(mpv);
        mpv_ = nullptr;
        return;
    }

    if (lunduke_video_debug())
        log_mpv(mpv_request_log_messages(mpv, "v"), "log messages");
    else
        log_mpv(mpv_request_log_messages(mpv, "no"), "log messages");

    char *version = nullptr;
    if (mpv_get_property(mpv, "mpv-version", MPV_FORMAT_STRING, &version) >= 0 && version) {
        loadfile_has_index_ = loadfile_takes_index(version);
        mpv_free(version);
    }

    observe("time-pos", MPV_FORMAT_DOUBLE);
    observe("duration", MPV_FORMAT_DOUBLE);
    observe("pause", MPV_FORMAT_FLAG);
    observe("volume", MPV_FORMAT_DOUBLE);
    observe("mute", MPV_FORMAT_FLAG);
    observe("idle-active", MPV_FORMAT_FLAG);
    observe("eof-reached", MPV_FORMAT_FLAG);
    observe("media-title", MPV_FORMAT_STRING);
    observe("path", MPV_FORMAT_STRING);
    observe("playlist-count", MPV_FORMAT_INT64);
    observe("playlist-pos", MPV_FORMAT_INT64);
    observe("track-list", MPV_FORMAT_NODE);
}

void Player::destroy_mpv() {
    shutdown_gl();
    if (!mpv_)
        return;
    auto *mpv = static_cast<mpv_handle *>(mpv_);
    mpv_ = nullptr;
    // After MPV_EVENT_SHUTDOWN the only legal call is destroy. Clearing the
    // wakeup callback on a live core stops it from entering a half-freed player.
    if (shutdown_seen_) {
        mpv_destroy(mpv);
        return;
    }
    mpv_set_wakeup_callback(mpv, nullptr, nullptr);
    mpv_terminate_destroy(mpv);
}

bool Player::init_gl(void *x11_display) {
    if (render_)
        return true;
    if (!can_control())
        return false;
    if (!x11_display) {
        block_video("X11 display is not available");
        return false;
    }

    mpv_opengl_init_params gl_init{};
    gl_init.get_proc_address = &Player::gl_proc;
    gl_init.get_proc_address_ctx = nullptr;

    mpv_render_param params[] = {
        {MPV_RENDER_PARAM_API_TYPE, const_cast<char *>(MPV_RENDER_API_TYPE_OPENGL)},
        {MPV_RENDER_PARAM_OPENGL_INIT_PARAMS, &gl_init},
        // The X11 Display lets VA-API pick the same device XLibre is using.
        {MPV_RENDER_PARAM_X11_DISPLAY, x11_display},
        {MPV_RENDER_PARAM_INVALID, nullptr},
    };

    // Dumb mode has to be chosen before the renderer is created. The widget's
    // GL context is current here, so the renderer string is the one we draw with.
    apply_software_gl_workaround();

    mpv_render_context *ctx = nullptr;
    const int err = mpv_render_context_create(&ctx, static_cast<mpv_handle *>(mpv_), params);
    if (err < 0) {
        const std::string message = std::string("OpenGL render context: ") + mpv_error_string(err);
        init_error_ = message;
        // Audio with a black window is worse than stopping. block_video halts
        // playback and the window shows this once.
        block_video(message);
        return false;
    }
    render_ = ctx;
    mpv_render_context_set_update_callback(ctx, &Player::update_thunk, this);
    return true;
}

void Player::apply_software_gl_workaround() {
    if (!can_control())
        return;
    const GLubyte *renderer = glGetString(GL_RENDERER);
    const char *text = renderer ? reinterpret_cast<const char *>(renderer) : nullptr;
    if (!software_gl_renderer(text))
        return;
    const int err = mpv_set_property_string(static_cast<mpv_handle *>(mpv_), "gpu-dumb-mode", "yes");
    if (err < 0) {
        lv_log("lunduke-video: gpu-dumb-mode=yes failed: %s\n", mpv_error_string(err));
        return;
    }
    lv_log("lunduke-video: software GL renderer (%s); gpu-dumb-mode=yes\n", text ? text : "unknown");
}

void Player::shutdown_gl() {
    if (!render_)
        return;
    auto *ctx = static_cast<mpv_render_context *>(render_);
    render_ = nullptr;
    mpv_render_context_set_update_callback(ctx, nullptr, nullptr);
    mpv_render_context_free(ctx);
}

void Player::render(int width_px, int height_px) {
    if (!render_ || shutdown_seen_ || width_px <= 0 || height_px <= 0)
        return;

    auto *ctx = static_cast<mpv_render_context *>(render_);
    // update() re-arms the callback. The flag is the only reason to paint:
    // calling render without it redraws the same frame, which is what made
    // every frame cost two draws when the old code queued another expose.
    const uint64_t flags = mpv_render_context_update(ctx);
    const bool frame = (flags & MPV_RENDER_UPDATE_FRAME) != 0;
    const bool resized = width_px != rendered_w_ || height_px != rendered_h_;
    if (!frame && !resized)
        return;
    if (!has_file_)
        return;

    GLint fbo = 0;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &fbo);

    mpv_opengl_fbo mpfbo{};
    mpfbo.fbo = static_cast<int>(fbo);
    mpfbo.w = width_px;
    mpfbo.h = height_px;
    mpfbo.internal_format = 0;

    // This GTK builds an FBO that is displayed top-down, so the picture has
    // to be flipped or the video and the subtitles come out upside down.
    int flip_y = 1;
    int block = 0;
    mpv_render_param params[] = {
        {MPV_RENDER_PARAM_OPENGL_FBO, &mpfbo},
        {MPV_RENDER_PARAM_FLIP_Y, &flip_y},
        {MPV_RENDER_PARAM_BLOCK_FOR_TARGET_TIME, &block},
        {MPV_RENDER_PARAM_INVALID, nullptr},
    };
    const int err = mpv_render_context_render(ctx, params);
    if (err < 0 && !render_error_logged_) {
        render_error_logged_ = true;
        lv_log("lunduke-video: render: %s\n", mpv_error_string(err));
    }
    rendered_w_ = width_px;
    rendered_h_ = height_px;
    ++render_count_;
    log_frame_sample(static_cast<int>(fbo), width_px, height_px);
}

void Player::log_frame_sample(int fbo, int width, int height) {
    if (!lunduke_video_debug())
        return;
    if (!render_logged_) {
        lv_log("render fbo=%d %dx%d\n", fbo, width, height);
        render_logged_ = true;
    }
    if (frame_logged_)
        return;

    glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(fbo));
    const int xs[4] = {width / 2, width / 4, (3 * width) / 4, width / 2};
    const int ys[4] = {height / 2, height / 3, height / 3, (2 * height) / 3};
    for (int i = 0; i < 4; ++i) {
        unsigned char px[4] = {0, 0, 0, 0};
        glReadPixels(xs[i], ys[i], 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
        if ((px[0] | px[1] | px[2]) != 0) {
            lv_log("frame-pixel %u %u %u\n", px[0], px[1], px[2]);
            frame_logged_ = true;
            return;
        }
    }
}

void Player::block_video(const std::string &message) {
    video_blocked_ = true;
    video_block_reason_ = message;
    init_error_ = message;
    if (can_control()) {
        const char *cmd[] = {"stop", nullptr};
        log_mpv(mpv_command(static_cast<mpv_handle *>(mpv_), cmd), "stop");
    }
    note_error(message);
}

void Player::sync_pause_property() {
    if (!can_control())
        return;
    int flag = 0;
    log_mpv(mpv_set_property(static_cast<mpv_handle *>(mpv_), "pause", MPV_FORMAT_FLAG, &flag), "pause");
    int got = 0;
    if (mpv_get_property(static_cast<mpv_handle *>(mpv_), "pause", MPV_FORMAT_FLAG, &got) >= 0)
        paused_ = got != 0;
    else
        paused_ = false;
    user_paused_ = false;
    eof_ = false;
}

int Player::command_loadfile(const char *path, const char *flags, const char *options) {
    if (!can_control())
        return -1;
    // Prefer the shape this libmpv documents. If that was guessed wrong, the
    // other shape is tried once. A wrong shape fails before the file opens.
    LoadfileCommand primary = make_loadfile(loadfile_has_index_, path, flags, options);
    int err = mpv_command(static_cast<mpv_handle *>(mpv_), primary.args);
    if (err >= 0)
        return err;
    LoadfileCommand alternate = make_loadfile(!loadfile_has_index_, path, flags, options);
    const int retry = mpv_command(static_cast<mpv_handle *>(mpv_), alternate.args);
    if (retry >= 0) {
        loadfile_has_index_ = !loadfile_has_index_;
        return retry;
    }
    return err;
}

bool Player::load_file(const std::string &path) {
    if (!can_control())
        return false;
    if (video_blocked_) {
        note_error(video_block_reason_.empty() ? "OpenGL is not available." : video_block_reason_);
        return false;
    }
    requested_path_ = path;
    // A new load plays. This also drops a Space that belonged to a file that
    // never finished loading, so "pause, then open" does not start paused.
    load_pause_.begin();
    // A paused or finished file leaves pause=yes. loadfile keeps that, so the
    // new file sits at 0:00. pause=no is part of the load, and the UI reads
    // the pause property instead of assuming playback started.
    has_video_ = true;
    position_ = 0;
    // 0.38+: {"loadfile", path, "replace", "-1", "pause=no"}. The index has
    // to be there or libmpv parses "pause=no" as the index and opens nothing.
    const int err = command_loadfile(path.c_str(), "replace", "pause=no");
    if (err < 0) {
        load_pause_.failed();
        note_error(could_not_play(path, mpv_error_string(err)));
        return false;
    }
    sync_pause_property();
    return true;
}

void Player::load_playlist(const std::vector<std::string> &paths) {
    if (paths.empty())
        return;
    if (!load_file(paths.front()))
        return;
    for (std::size_t i = 1; i < paths.size(); ++i) {
        if (!can_control())
            return;
        const int err = command_loadfile(paths[i].c_str(), "append", nullptr);
        if (err < 0)
            note_error("Could not queue " + quote_path(paths[i]) + ": " + mpv_error_string(err) + ".");
    }
}

void Player::load_subtitle(const std::string &path) {
    if (!can_control())
        return;
    const char *cmd[] = {"sub-add", path.c_str(), "select", nullptr};
    const int err = mpv_command(static_cast<mpv_handle *>(mpv_), cmd);
    if (err < 0)
        note_error("Could not load subtitles " + quote_path(path) + ": " + mpv_error_string(err) + ".");
}

void Player::playlist_step(bool next) {
    if (!can_control() || playlist_count_ < 2 || video_blocked_)
        return;
    const char *cmd[] = {next ? "playlist-next" : "playlist-prev", "weak", nullptr};
    const int err = mpv_command(static_cast<mpv_handle *>(mpv_), cmd);
    if (err < 0)
        return;
    sync_pause_property();
}

void Player::playlist_next() {
    playlist_step(true);
}

void Player::playlist_prev() {
    playlist_step(false);
}

void Player::refresh_end_state() {
    if (!can_control())
        return;
    int flag = 0;
    if (mpv_get_property(static_cast<mpv_handle *>(mpv_), "eof-reached", MPV_FORMAT_FLAG, &flag) >= 0)
        eof_ = flag != 0;
    if (mpv_get_property(static_cast<mpv_handle *>(mpv_), "idle-active", MPV_FORMAT_FLAG, &flag) >= 0)
        idle_ = flag != 0;
    if (mpv_get_property(static_cast<mpv_handle *>(mpv_), "pause", MPV_FORMAT_FLAG, &flag) >= 0)
        paused_ = flag != 0;
    double value = 0;
    if (mpv_get_property(static_cast<mpv_handle *>(mpv_), "time-pos", MPV_FORMAT_DOUBLE, &value) >= 0)
        position_ = value;
    if (mpv_get_property(static_cast<mpv_handle *>(mpv_), "duration", MPV_FORMAT_DOUBLE, &value) >= 0)
        duration_ = value;
}

std::vector<Player::ExternalSub> Player::external_subtitles() const {
    std::vector<ExternalSub> found;
    if (!can_control())
        return found;
    mpv_node node;
    if (mpv_get_property(static_cast<mpv_handle *>(mpv_), "track-list", MPV_FORMAT_NODE, &node) < 0)
        return found;
    if (node.format == MPV_FORMAT_NODE_ARRAY && node.u.list) {
        for (int i = 0; i < node.u.list->num; ++i) {
            const mpv_node &item = node.u.list->values[i];
            if (item.format != MPV_FORMAT_NODE_MAP || !item.u.list)
                continue;
            bool subtitle = false;
            bool external = false;
            bool selected = false;
            const char *filename = nullptr;
            auto *list = item.u.list;
            for (int k = 0; k < list->num; ++k) {
                const char *key = list->keys ? list->keys[k] : nullptr;
                if (!key)
                    continue;
                const mpv_node &value = list->values[k];
                if (std::strcmp(key, "type") == 0 && value.format == MPV_FORMAT_STRING && value.u.string)
                    subtitle = std::strcmp(value.u.string, "sub") == 0;
                else if (std::strcmp(key, "external") == 0 && value.format == MPV_FORMAT_FLAG)
                    external = value.u.flag != 0;
                else if (std::strcmp(key, "selected") == 0 && value.format == MPV_FORMAT_FLAG)
                    selected = value.u.flag != 0;
                else if (std::strcmp(key, "external-filename") == 0 && value.format == MPV_FORMAT_STRING)
                    filename = value.u.string;
            }
            if (subtitle && external && filename && filename[0] != '\0')
                found.push_back(ExternalSub{filename, selected});
        }
    }
    mpv_free_node_contents(&node);
    return found;
}

void Player::restore_external_subtitles() {
    if (!can_control() || restore_subs_.empty())
        return;
    const std::vector<ExternalSub> subs = std::move(restore_subs_);
    restore_subs_.clear();
    for (const ExternalSub &sub : subs) {
        const char *mode = sub.selected ? "select" : "auto";
        const char *cmd[] = {"sub-add", sub.path.c_str(), mode, nullptr};
        log_mpv(mpv_command(static_cast<mpv_handle *>(mpv_), cmd), "sub-add");
    }
}

void Player::restart_from_start() {
    if (!can_control())
        return;
    // keep-open still has the file. A seek to 0 stays on this playlist item
    // and keeps subtitles that were added with sub-add. playlist-play-index
    // reloads the entry and those subtitles disappear.
    load_pause_.want_pause = false;
    load_pause_.loading = false;
    restore_subs_.clear();
    const char *seek[] = {"seek", "0", eof_restart_seek_mode(), nullptr};
    int err = mpv_command(static_cast<mpv_handle *>(mpv_), seek);
    if (err < 0) {
        // Same item, not playlist index 0. Put the external subtitles back
        // once the reloaded file reports FILE_LOADED.
        restore_subs_ = external_subtitles();
        int64_t pos = playlist_pos_;
        if (mpv_get_property(static_cast<mpv_handle *>(mpv_), "playlist-pos", MPV_FORMAT_INT64, &pos) >= 0)
            playlist_pos_ = static_cast<int>(pos);
        char index[32];
        const char *target = "current";
        if (playlist_pos_ >= 0) {
            std::snprintf(index, sizeof index, "%d", playlist_pos_);
            target = index;
        }
        const char *replay[] = {"playlist-play-index", target, nullptr};
        err = mpv_command(static_cast<mpv_handle *>(mpv_), replay);
        log_mpv(err, "playlist-play-index");
        if (err < 0)
            restore_subs_.clear();
    } else {
        log_mpv(err, "seek");
    }
    user_paused_ = false;
    eof_ = false;
    position_ = 0;
    if (err >= 0)
        has_file_ = true;
    sync_pause_property();
}

void Player::toggle_pause() {
    if (!can_control() || video_blocked_)
        return;
    // Space while the file is still opening is remembered and applied when
    // FILE_LOADED arrives. Dropping it left the file playing.
    if (load_pause_.toggle(has_file_))
        return;
    refresh_end_state();
    const bool at_eof = playback_at_eof(eof_, idle_, position_, duration_);
    const bool can_restart = has_file_ || (loaded_serial_ > 0 && playlist_count_ > 0);
    if (can_restart && pause_toggle_at(at_eof, paused_) == PauseToggle::RestartAtZero) {
        restart_from_start();
        return;
    }
    if (!has_file_)
        return;
    user_paused_ = !paused_;
    const char *cmd[] = {"cycle", "pause", nullptr};
    log_mpv(mpv_command(static_cast<mpv_handle *>(mpv_), cmd), "pause");
}

void Player::resume_after_eof() {
    eof_ = false;
    sync_pause_property();
}

void Player::seek_relative(double seconds) {
    if (!can_control() || !has_file_ || video_blocked_)
        return;
    const bool resume = resume_playback_after_seek(eof_, user_paused_);
    char buf[64];
    std::snprintf(buf, sizeof buf, "%g", seconds);
    const char *cmd[] = {"seek", buf, "relative+exact", nullptr};
    log_mpv(mpv_command(static_cast<mpv_handle *>(mpv_), cmd), "seek");
    if (resume)
        resume_after_eof();
}

void Player::seek_absolute(double seconds, bool keyframes) {
    if (!can_control() || !has_file_ || video_blocked_)
        return;
    const bool resume = resume_playback_after_seek(eof_, user_paused_);
    char buf[64];
    std::snprintf(buf, sizeof buf, "%g", seconds);
    const char *cmd[] = {"seek", buf, absolute_seek_mode(keyframes), nullptr};
    log_mpv(mpv_command(static_cast<mpv_handle *>(mpv_), cmd), "seek");
    if (resume)
        resume_after_eof();
}

void Player::set_volume(double volume) {
    if (!can_control())
        return;
    double value = std::clamp(volume, 0.0, 100.0);
    log_mpv(mpv_set_property(static_cast<mpv_handle *>(mpv_), "volume", MPV_FORMAT_DOUBLE, &value), "volume");
    volume_ = value;
}

void Player::set_muted(bool muted) {
    if (!can_control())
        return;
    int flag = muted ? 1 : 0;
    log_mpv(mpv_set_property(static_cast<mpv_handle *>(mpv_), "mute", MPV_FORMAT_FLAG, &flag), "mute");
    muted_ = muted;
}

void Player::toggle_mute() {
    if (!can_control())
        return;
    const char *cmd[] = {"cycle", "mute", nullptr};
    log_mpv(mpv_command(static_cast<mpv_handle *>(mpv_), cmd), "mute");
}

void Player::set_audio_track(int id) {
    if (!can_control())
        return;
    if (id <= 0) {
        log_mpv(mpv_set_property_string(static_cast<mpv_handle *>(mpv_), "aid", "no"), "aid");
        return;
    }
    int64_t value = id;
    log_mpv(mpv_set_property(static_cast<mpv_handle *>(mpv_), "aid", MPV_FORMAT_INT64, &value), "aid");
}

void Player::set_subtitle_track(int id) {
    if (!can_control())
        return;
    if (id <= 0) {
        log_mpv(mpv_set_property_string(static_cast<mpv_handle *>(mpv_), "sid", "no"), "sid");
        return;
    }
    int64_t value = id;
    log_mpv(mpv_set_property(static_cast<mpv_handle *>(mpv_), "sid", MPV_FORMAT_INT64, &value), "sid");
}

void Player::set_subtitle_margin(int scaled_px) {
    if (scaled_px < 0)
        scaled_px = 0;
    if (scaled_px == subtitle_margin_)
        return;
    subtitle_margin_ = scaled_px;
    if (!can_control())
        return;
    int64_t value = scaled_px;
    log_mpv(mpv_set_property(static_cast<mpv_handle *>(mpv_), "sub-margin-y", MPV_FORMAT_INT64, &value),
            "sub-margin-y");
    if (lunduke_video_debug()) {
        int64_t got = -1;
        if (mpv_get_property(static_cast<mpv_handle *>(mpv_), "sub-margin-y", MPV_FORMAT_INT64, &got) >= 0)
            lv_log("sub-margin-y=%lld\n", static_cast<long long>(got));
    }
}

std::string Player::take_error() {
    std::string out = std::move(pending_error_);
    pending_error_.clear();
    return out;
}

void Player::note_error(const std::string &message) {
    // One line here. The window shows the dialog and must not print it again.
    lv_log("lunduke-video: %s\n", message.c_str());
    pending_error_ = message;
    signal_state_.emit();
}

void Player::on_request_frame() {
    signal_frame_.emit();
}

void Player::on_mpv_events() {
    if (!can_control())
        return;
    bool any = false;
    while (true) {
        if (shutdown_seen_)
            break;
        mpv_event *ev = mpv_wait_event(static_cast<mpv_handle *>(mpv_), 0);
        if (!ev || ev->event_id == MPV_EVENT_NONE)
            break;
        any = true;
        handle_event(ev);
    }
    if (any)
        signal_state_.emit();
}

void Player::handle_event(void *raw) {
    auto *ev = static_cast<mpv_event *>(raw);
    switch (ev->event_id) {
    case MPV_EVENT_SHUTDOWN:
        // The core is going away. Further mpv calls deadlock or fail; destroy
        // happens later, on the GTK thread, after the render context.
        shutdown_seen_ = true;
        has_file_ = false;
        note_error("Playback stopped because mpv shut down.");
        break;
    case MPV_EVENT_PROPERTY_CHANGE: {
        auto *prop = static_cast<mpv_event_property *>(ev->data);
        if (!prop || !prop->name)
            break;
        const std::string name = prop->name;
        if (prop->format == MPV_FORMAT_NONE) {
            if (name == "time-pos")
                position_ = 0;
            else if (name == "duration")
                duration_ = 0;
            else if (name == "eof-reached")
                eof_ = false;
            else if (name == "path")
                media_path_.clear();
            else if (name == "playlist-pos")
                playlist_pos_ = -1;
            break;
        }
        if (name == "time-pos" && prop->format == MPV_FORMAT_DOUBLE && prop->data)
            position_ = *static_cast<double *>(prop->data);
        else if (name == "duration" && prop->format == MPV_FORMAT_DOUBLE && prop->data)
            duration_ = *static_cast<double *>(prop->data);
        else if (name == "pause" && prop->format == MPV_FORMAT_FLAG && prop->data)
            paused_ = *static_cast<int *>(prop->data) != 0;
        else if (name == "volume" && prop->format == MPV_FORMAT_DOUBLE && prop->data)
            volume_ = *static_cast<double *>(prop->data);
        else if (name == "mute" && prop->format == MPV_FORMAT_FLAG && prop->data)
            muted_ = *static_cast<int *>(prop->data) != 0;
        else if (name == "idle-active" && prop->format == MPV_FORMAT_FLAG && prop->data) {
            idle_ = *static_cast<int *>(prop->data) != 0;
            if (idle_) {
                has_file_ = false;
                eof_ = false;
                has_video_ = true;
            }
        } else if (name == "eof-reached" && prop->format == MPV_FORMAT_FLAG && prop->data) {
            eof_ = *static_cast<int *>(prop->data) != 0;
        } else if (name == "media-title" && prop->format == MPV_FORMAT_STRING && prop->data) {
            const char *text = *static_cast<char **>(prop->data);
            media_title_ = text ? text : "";
        } else if (name == "path" && prop->format == MPV_FORMAT_STRING && prop->data) {
            // Ignore the path of a load that has not succeeded yet.
            if (requested_path_.empty()) {
                const char *text = *static_cast<char **>(prop->data);
                media_path_ = text ? text : "";
            }
        } else if (name == "playlist-count" && prop->format == MPV_FORMAT_INT64 && prop->data) {
            playlist_count_ = static_cast<int>(*static_cast<int64_t *>(prop->data));
        } else if (name == "playlist-pos" && prop->format == MPV_FORMAT_INT64 && prop->data) {
            playlist_pos_ = static_cast<int>(*static_cast<int64_t *>(prop->data));
        } else if (name == "track-list")
            refresh_tracks();
        break;
    }
    case MPV_EVENT_FILE_LOADED:
        has_file_ = true;
        idle_ = false;
        eof_ = false;
        // pause= is whatever mpv actually applied. Forcing it false made the
        // controls say "playing" while a paused load stayed frozen at 0:00.
        if (can_control()) {
            int got = paused_ ? 1 : 0;
            if (mpv_get_property(static_cast<mpv_handle *>(mpv_), "pause", MPV_FORMAT_FLAG, &got) >= 0)
                paused_ = got != 0;
            char *path = nullptr;
            if (mpv_get_property(static_cast<mpv_handle *>(mpv_), "path", MPV_FORMAT_STRING, &path) >= 0 && path) {
                media_path_ = path;
                mpv_free(path);
            } else if (!requested_path_.empty()) {
                media_path_ = requested_path_;
            }
            requested_path_.clear();
            ++loaded_serial_;
            int64_t count = playlist_count_;
            if (mpv_get_property(static_cast<mpv_handle *>(mpv_), "playlist-count", MPV_FORMAT_INT64, &count) >= 0)
                playlist_count_ = static_cast<int>(count);
            int64_t pos = playlist_pos_;
            if (mpv_get_property(static_cast<mpv_handle *>(mpv_), "playlist-pos", MPV_FORMAT_INT64, &pos) >= 0)
                playlist_pos_ = static_cast<int>(pos);
            if (load_pause_.take_loaded_pause()) {
                int flag = 1;
                log_mpv(mpv_set_property(static_cast<mpv_handle *>(mpv_), "pause", MPV_FORMAT_FLAG, &flag),
                        "pause");
                user_paused_ = true;
                paused_ = true;
            }
            restore_external_subtitles();
        }
        refresh_tracks();
        break;
    case MPV_EVENT_START_FILE: {
        auto *start = static_cast<mpv_event_start_file *>(ev->data);
        if (start)
            remember_start(start->playlist_entry_id);
        break;
    }
    case MPV_EVENT_END_FILE: {
        auto *end = static_cast<mpv_event_end_file *>(ev->data);
        if (end && end->reason == MPV_END_FILE_REASON_ERROR) {
            has_file_ = false;
            const std::string failed = failed_path(end->playlist_entry_id);
            load_pause_.failed();
            requested_path_.clear();
            const char *reason = end->error < 0 ? mpv_error_string(end->error) : "failed";
            note_error(could_not_play(failed, reason));
        } else if (end) {
            entry_paths_.forget(end->playlist_entry_id);
        }
        break;
    }
    case MPV_EVENT_LOG_MESSAGE: {
        if (!lunduke_video_debug())
            break;
        auto *log = static_cast<mpv_event_log_message *>(ev->data);
        if (log && log->text)
            lv_log("mpv: %s", log->text);
        break;
    }
    default:
        break;
    }
}

std::string Player::playlist_filename(int64_t id) {
    if (!can_control() || id < 0)
        return {};
    mpv_node node;
    if (mpv_get_property(static_cast<mpv_handle *>(mpv_), "playlist", MPV_FORMAT_NODE, &node) < 0)
        return {};
    std::string found;
    if (node.format == MPV_FORMAT_NODE_ARRAY && node.u.list) {
        for (int i = 0; i < node.u.list->num && found.empty(); ++i) {
            const mpv_node &item = node.u.list->values[i];
            if (item.format != MPV_FORMAT_NODE_MAP || !item.u.list)
                continue;
            int64_t entry_id = -1;
            const char *filename = nullptr;
            auto *list = item.u.list;
            for (int k = 0; k < list->num; ++k) {
                const char *key = list->keys ? list->keys[k] : nullptr;
                if (!key)
                    continue;
                const mpv_node &value = list->values[k];
                if (std::strcmp(key, "id") == 0 && value.format == MPV_FORMAT_INT64)
                    entry_id = value.u.int64;
                else if (std::strcmp(key, "filename") == 0 && value.format == MPV_FORMAT_STRING)
                    filename = value.u.string;
            }
            if (entry_id == id && filename)
                found = filename;
        }
    }
    mpv_free_node_contents(&node);
    return found;
}

void Player::remember_start(int64_t id) {
    std::string path = playlist_filename(id);
    if (path.empty() && can_control()) {
        char *text = nullptr;
        if (mpv_get_property(static_cast<mpv_handle *>(mpv_), "path", MPV_FORMAT_STRING, &text) >= 0 && text) {
            path = text;
            mpv_free(text);
        }
    }
    entry_paths_.remember(id, path);
}

std::string Player::failed_path(int64_t id) {
    std::string path = entry_paths_.path_for(id);
    if (path.empty())
        path = playlist_filename(id);
    entry_paths_.forget(id);
    // requested_path_ is only the file load_file() replaced. It is the right
    // name when this is that file and START_FILE did not record an id. It is
    // the wrong name for a later queued file, so it is not used once any
    // other entry was recorded.
    if (path.empty() && entry_paths_.empty() && !requested_path_.empty())
        path = requested_path_;
    return path;
}

void Player::refresh_tracks() {
    audio_.clear();
    subs_.clear();
    if (!can_control())
        return;
    mpv_node node;
    if (mpv_get_property(static_cast<mpv_handle *>(mpv_), "track-list", MPV_FORMAT_NODE, &node) < 0)
        return;
    bool any_video = false;
    if (node.format == MPV_FORMAT_NODE_ARRAY && node.u.list) {
        for (int i = 0; i < node.u.list->num; ++i) {
            const mpv_node &item = node.u.list->values[i];
            if (item.format != MPV_FORMAT_NODE_MAP || !item.u.list)
                continue;
            Track track;
            std::string type;
            auto *list = item.u.list;
            for (int k = 0; k < list->num; ++k) {
                const char *key = list->keys ? list->keys[k] : nullptr;
                if (!key)
                    continue;
                const mpv_node &value = list->values[k];
                if (std::strcmp(key, "id") == 0 && value.format == MPV_FORMAT_INT64)
                    track.id = static_cast<int>(value.u.int64);
                else if (std::strcmp(key, "type") == 0)
                    type = node_string(value);
                else if (std::strcmp(key, "title") == 0)
                    track.title = node_string(value);
                else if (std::strcmp(key, "lang") == 0)
                    track.lang = node_string(value);
                else if (std::strcmp(key, "selected") == 0 && value.format == MPV_FORMAT_FLAG)
                    track.selected = value.u.flag != 0;
            }
            if (type == "audio")
                audio_.push_back(track);
            else if (type == "sub")
                subs_.push_back(track);
            else if (type == "video")
                any_video = true;
        }
    }
    const bool saw_tracks = node.format == MPV_FORMAT_NODE_ARRAY && node.u.list && node.u.list->num > 0;
    mpv_free_node_contents(&node);
    // An empty list is "not ready yet", not an audio file. Audio-only files
    // still have an audio track, so a non-empty list with no video is the signal.
    if (saw_tracks)
        has_video_ = any_video;
}
