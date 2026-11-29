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
#include <cstring>
#include <utility>

namespace {

void set_option(mpv_handle *mpv, const char *name, const char *value, bool required) {
    const int err = mpv_set_option_string(mpv, name, value);
    if (err < 0) {
        std::fprintf(stderr, "lunduke-video: option %s=%s failed: %s\n", name, value,
                     mpv_error_string(err));
        if (required)
            std::fprintf(stderr, "lunduke-video: cannot continue without %s\n", name);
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
    // VideoArea::release_gl() frees this while the GL context is current.
    // Reaching here with a live context means that teardown did not run.
    shutdown_gl();
    if (mpv_) {
        mpv_set_wakeup_callback(static_cast<mpv_handle *>(mpv_), nullptr, nullptr);
        mpv_terminate_destroy(static_cast<mpv_handle *>(mpv_));
        mpv_ = nullptr;
    }
}

void *Player::gl_proc(void *, const char *name) {
    return reinterpret_cast<void *>(glXGetProcAddressARB(reinterpret_cast<const GLubyte *>(name)));
}

void Player::wakeup_thunk(void *data) {
    auto *self = static_cast<Player *>(data);
    std::lock_guard<std::mutex> lock(self->dispatch_mu_);
    if (!self->alive_)
        return;
    self->wakeup_.emit();
}

void Player::update_thunk(void *data) {
    auto *self = static_cast<Player *>(data);
    std::lock_guard<std::mutex> lock(self->dispatch_mu_);
    if (!self->alive_)
        return;
    // Never touch GTK here. This runs on an mpv thread.
    self->redraw_.emit();
}

void Player::create_core() {
    // GTK init may have called setlocale(LC_ALL, ""). mpv refuses to start
    // unless numeric parsing uses a dot as the decimal separator.
    std::setlocale(LC_NUMERIC, "C");
    mpv_handle *mpv = mpv_create();
    if (!mpv) {
        init_error_ = "mpv_create failed";
        std::fprintf(stderr, "lunduke-video: %s\n", init_error_.c_str());
        return;
    }
    mpv_ = mpv;

    // libmpv renders only when vo is libmpv. hwdec=auto-safe is the default
    // so VA-API is used when the driver is safe and software is used otherwise.
    set_option(mpv, "vo", "libmpv", true);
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
    // Don't block the GTK thread inside mpv_render_context_render().
    set_option(mpv, "video-timing-offset", "0", false);
    set_option(mpv, "audio-fallback-to-null", "yes", false);
    set_option(mpv, "audio-client-name", "lunduke-video", false);

    mpv_set_wakeup_callback(mpv, &Player::wakeup_thunk, this);
    const int err = mpv_initialize(mpv);
    if (err < 0) {
        init_error_ = mpv_error_string(err);
        std::fprintf(stderr, "lunduke-video: mpv_initialize: %s\n", init_error_.c_str());
        mpv_terminate_destroy(mpv);
        mpv_ = nullptr;
        return;
    }

    mpv_request_log_messages(mpv, "error");
    mpv_observe_property(mpv, 0, "time-pos", MPV_FORMAT_DOUBLE);
    mpv_observe_property(mpv, 0, "duration", MPV_FORMAT_DOUBLE);
    mpv_observe_property(mpv, 0, "pause", MPV_FORMAT_FLAG);
    mpv_observe_property(mpv, 0, "volume", MPV_FORMAT_DOUBLE);
    mpv_observe_property(mpv, 0, "mute", MPV_FORMAT_FLAG);
    mpv_observe_property(mpv, 0, "idle-active", MPV_FORMAT_FLAG);
    mpv_observe_property(mpv, 0, "eof-reached", MPV_FORMAT_FLAG);
    mpv_observe_property(mpv, 0, "media-title", MPV_FORMAT_STRING);
    mpv_observe_property(mpv, 0, "track-list", MPV_FORMAT_NODE);
}

bool Player::init_gl(void *x11_display) {
    if (render_)
        return true;
    if (!mpv_)
        return false;
    if (!x11_display) {
        init_error_ = "X11 display is not available";
        std::fprintf(stderr, "lunduke-video: %s\n", init_error_.c_str());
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
        init_error_ = std::string("OpenGL render context: ") + mpv_error_string(err);
        std::fprintf(stderr, "lunduke-video: %s\n", init_error_.c_str());
        return false;
    }
    render_ = ctx;
    mpv_render_context_set_update_callback(ctx, &Player::update_thunk, this);
    return true;
}

void Player::apply_software_gl_workaround() {
    if (!mpv_)
        return;
    const GLubyte *renderer = glGetString(GL_RENDERER);
    const char *text = renderer ? reinterpret_cast<const char *>(renderer) : nullptr;
    if (!software_gl_renderer(text))
        return;
    const int err = mpv_set_property_string(static_cast<mpv_handle *>(mpv_), "gpu-dumb-mode", "yes");
    if (err < 0) {
        std::fprintf(stderr, "lunduke-video: gpu-dumb-mode=yes failed: %s\n", mpv_error_string(err));
        return;
    }
    std::fprintf(stderr, "lunduke-video: software GL renderer (%s); gpu-dumb-mode=yes\n", text);
}

void Player::shutdown_gl() {
    if (!render_)
        return;
    auto *ctx = static_cast<mpv_render_context *>(render_);
    mpv_render_context_set_update_callback(ctx, nullptr, nullptr);
    mpv_render_context_free(ctx);
    render_ = nullptr;
}

bool Player::render(int width_px, int height_px) {
    if (!render_ || width_px <= 0 || height_px <= 0)
        return false;

    auto *ctx = static_cast<mpv_render_context *>(render_);
    // Required. If this is skipped, libmpv never flips to the new frame and
    // the GLArea stays black. A set UPDATE flag means another redraw is due,
    // including one that arrived while this frame was being drawn.
    const uint64_t flags = mpv_render_context_update(ctx);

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
    mpv_render_context_render(ctx, params);
    log_frame_sample(static_cast<int>(fbo), width_px, height_px);
    return (flags & MPV_RENDER_UPDATE_FRAME) != 0;
}

void Player::log_frame_sample(int fbo, int width, int height) {
    if (!lunduke_video_debug())
        return;
    if (!render_logged_) {
        std::fprintf(stderr, "render fbo=%d %dx%d\n", fbo, width, height);
        std::fflush(stderr);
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
            std::fprintf(stderr, "frame-pixel %u %u %u\n", px[0], px[1], px[2]);
            std::fflush(stderr);
            frame_logged_ = true;
            return;
        }
    }
}

void Player::block_video(const std::string &message) {
    video_blocked_ = true;
    video_block_reason_ = message;
    if (mpv_) {
        const char *cmd[] = {"stop", nullptr};
        mpv_command(static_cast<mpv_handle *>(mpv_), cmd);
    }
    note_error(message);
}

void Player::load_file(const std::string &path) {
    if (!mpv_)
        return;
    if (video_blocked_) {
        note_error(video_block_reason_.empty() ? "OpenGL is not available." : video_block_reason_);
        return;
    }
    const char *cmd[] = {"loadfile", path.c_str(), "replace", nullptr};
    const int err = mpv_command(static_cast<mpv_handle *>(mpv_), cmd);
    if (err < 0)
        note_error(std::string("Could not open file. ") + mpv_error_string(err));
}

void Player::load_subtitle(const std::string &path) {
    if (!mpv_)
        return;
    const char *cmd[] = {"sub-add", path.c_str(), "select", nullptr};
    const int err = mpv_command(static_cast<mpv_handle *>(mpv_), cmd);
    if (err < 0)
        note_error(std::string("Could not load subtitles. ") + mpv_error_string(err));
}

void Player::toggle_pause() {
    if (!mpv_ || !has_file_ || video_blocked_)
        return;
    if (pause_toggle_at(eof_, paused_) == PauseToggle::RestartAtZero) {
        user_paused_ = false;
        eof_ = false;
        const char *cmd[] = {"seek", "0", eof_restart_seek_mode(), nullptr};
        mpv_command(static_cast<mpv_handle *>(mpv_), cmd);
        int flag = 0;
        mpv_set_property(static_cast<mpv_handle *>(mpv_), "pause", MPV_FORMAT_FLAG, &flag);
        paused_ = false;
        return;
    }
    user_paused_ = !paused_;
    const char *cmd[] = {"cycle", "pause", nullptr};
    mpv_command(static_cast<mpv_handle *>(mpv_), cmd);
}

void Player::resume_after_eof() {
    eof_ = false;
    int flag = 0;
    mpv_set_property(static_cast<mpv_handle *>(mpv_), "pause", MPV_FORMAT_FLAG, &flag);
    paused_ = false;
    user_paused_ = false;
}

void Player::seek_relative(double seconds) {
    if (!mpv_ || !has_file_ || video_blocked_)
        return;
    const bool resume = resume_playback_after_seek(eof_, user_paused_);
    char buf[64];
    std::snprintf(buf, sizeof buf, "%g", seconds);
    const char *cmd[] = {"seek", buf, "relative+exact", nullptr};
    mpv_command(static_cast<mpv_handle *>(mpv_), cmd);
    if (resume)
        resume_after_eof();
}

void Player::seek_absolute(double seconds, bool keyframes) {
    if (!mpv_ || !has_file_ || video_blocked_)
        return;
    const bool resume = resume_playback_after_seek(eof_, user_paused_);
    char buf[64];
    std::snprintf(buf, sizeof buf, "%g", seconds);
    const char *cmd[] = {"seek", buf, absolute_seek_mode(keyframes), nullptr};
    mpv_command(static_cast<mpv_handle *>(mpv_), cmd);
    if (resume)
        resume_after_eof();
}

void Player::set_volume(double volume) {
    if (!mpv_)
        return;
    double value = std::clamp(volume, 0.0, 100.0);
    mpv_set_property(static_cast<mpv_handle *>(mpv_), "volume", MPV_FORMAT_DOUBLE, &value);
    volume_ = value;
}

void Player::set_muted(bool muted) {
    if (!mpv_)
        return;
    int flag = muted ? 1 : 0;
    mpv_set_property(static_cast<mpv_handle *>(mpv_), "mute", MPV_FORMAT_FLAG, &flag);
    muted_ = muted;
}

void Player::toggle_mute() {
    if (!mpv_)
        return;
    const char *cmd[] = {"cycle", "mute", nullptr};
    mpv_command(static_cast<mpv_handle *>(mpv_), cmd);
}

void Player::set_audio_track(int id) {
    if (!mpv_)
        return;
    if (id <= 0) {
        mpv_set_property_string(static_cast<mpv_handle *>(mpv_), "aid", "no");
        return;
    }
    int64_t value = id;
    mpv_set_property(static_cast<mpv_handle *>(mpv_), "aid", MPV_FORMAT_INT64, &value);
}

void Player::set_subtitle_track(int id) {
    if (!mpv_)
        return;
    if (id <= 0) {
        mpv_set_property_string(static_cast<mpv_handle *>(mpv_), "sid", "no");
        return;
    }
    int64_t value = id;
    mpv_set_property(static_cast<mpv_handle *>(mpv_), "sid", MPV_FORMAT_INT64, &value);
}

std::string Player::take_error() {
    std::string out = std::move(pending_error_);
    pending_error_.clear();
    return out;
}

void Player::note_error(const std::string &message) {
    std::fprintf(stderr, "lunduke-video: %s\n", message.c_str());
    pending_error_ = message;
    signal_state_.emit();
}

void Player::on_request_frame() {
    signal_frame_.emit();
}

void Player::on_mpv_events() {
    if (!mpv_)
        return;
    bool any = false;
    while (true) {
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
            }
        } else if (name == "eof-reached" && prop->format == MPV_FORMAT_FLAG && prop->data) {
            eof_ = *static_cast<int *>(prop->data) != 0;
        } else if (name == "media-title" && prop->format == MPV_FORMAT_STRING && prop->data) {
            const char *text = *static_cast<char **>(prop->data);
            media_title_ = text ? text : "";
        } else if (name == "track-list")
            refresh_tracks();
        break;
    }
    case MPV_EVENT_FILE_LOADED:
        has_file_ = true;
        idle_ = false;
        paused_ = false;
        user_paused_ = false;
        eof_ = false;
        refresh_tracks();
        break;
    case MPV_EVENT_END_FILE: {
        auto *end = static_cast<mpv_event_end_file *>(ev->data);
        if (end && end->reason == MPV_END_FILE_REASON_ERROR) {
            has_file_ = false;
            std::string message = "Could not play that file.";
            if (end->error < 0)
                message += std::string(" ") + mpv_error_string(end->error);
            note_error(message);
        }
        break;
    }
    case MPV_EVENT_LOG_MESSAGE: {
        auto *log = static_cast<mpv_event_log_message *>(ev->data);
        if (log && log->text)
            std::fprintf(stderr, "mpv: %s", log->text);
        break;
    }
    default:
        break;
    }
}

void Player::refresh_tracks() {
    audio_.clear();
    subs_.clear();
    if (!mpv_)
        return;
    mpv_node node;
    if (mpv_get_property(static_cast<mpv_handle *>(mpv_), "track-list", MPV_FORMAT_NODE, &node) < 0)
        return;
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
        }
    }
    mpv_free_node_contents(&node);
}
