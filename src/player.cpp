// SPDX-License-Identifier: GPL-3.0-or-later

#include "player.hpp"

#include "debug.hpp"
#include "playback_policy.hpp"
#include "video_effect.hpp"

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
    // Cap the decoder pool. The default is one thread per core, which holds
    // a frame per thread and dominates RSS at 1080p.
    set_option(mpv, "vd-lavc-threads", kDecoderThreads, false);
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

    // Error lines are delivered even on a normal run so a shader that fails
    // to compile can be reported. Debug still asks for the verbose stream.
    if (lunduke_video_debug())
        log_mpv(mpv_request_log_messages(mpv, "v"), "log messages");
    else
        log_mpv(mpv_request_log_messages(mpv, "error"), "log messages");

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
    observe("playlist", MPV_FORMAT_NODE);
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

bool Player::init_gl(void *x11_display, int pixel_scale) {
    if (render_)
        return true;
    if (!can_control())
        return false;
    if (!x11_display) {
        block_video("X11 display is not available");
        return false;
    }
    if (pixel_scale < 1)
        pixel_scale = 1;
    // The window fills pending_shaders_ for this scale. That has to happen
    // before the workaround, which reads shaders_wanted_.
    signal_before_gl_.emit(pixel_scale);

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

    // The initial dumb-mode value is chosen before the renderer exists. Later
    // changes use the property on this live context and do not rebuild it.
    // The widget's GL context is current here, so the renderer string is the
    // one we draw with.
    apply_software_gl_workaround();
    const bool shaders_set = assign_shaders_sync();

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
    // The list is a VO property. If it was not accepted before the context
    // existed, queue it now. The reply draws the paused frame once.
    if (!shaders_set && shaders_wanted_)
        push_shaders();
    return true;
}

void Player::apply_software_gl_cheap(bool async_set, bool include_fbo) {
    if (!can_control())
        return;
    for (const MpOption &option : kSoftwareGlCheap) {
        const bool fbo = std::strcmp(option.name, "fbo-format") == 0;
        if (fbo && !include_fbo)
            continue;
        if (async_set) {
            set_string_async(option.name, option.value);
        } else {
            auto *mpv = static_cast<mpv_handle *>(mpv_);
            const int err = mpv_set_property_string(mpv, option.name, option.value);
            if (err < 0)
                lv_log("lunduke-video: %s=%s failed: %s\n", option.name, option.value, mpv_error_string(err));
        }
        if (fbo)
            fbo_rgba8_ = true;
    }
}

void Player::restore_fbo_format(bool async_set) {
    if (!software_gl_ || !fbo_rgba8_ || !can_control())
        return;
    if (async_set)
        set_string_async("fbo-format", kFboFormatDefault);
    else
        mpv_set_property_string(static_cast<mpv_handle *>(mpv_), "fbo-format", kFboFormatDefault);
    fbo_rgba8_ = false;
}

void Player::apply_software_gl_workaround() {
    if (!can_control())
        return;
    const GLubyte *renderer = glGetString(GL_RENDERER);
    const char *text = renderer ? reinterpret_cast<const char *>(renderer) : nullptr;
    if (!use_software_scalers(text))
        return;
    software_gl_ = true;
    // The render context does not exist yet, so these sets do not run on the
    // render thread. After init_gl returns, core calls go through the async API.
    // Dumb mode disables user shaders. An effect leaves it off; None puts it
    // back. The cheap scaler and post-process settings stay either way, so
    // leaving dumb mode does not also turn the expensive path back on.
    auto *mpv = static_cast<mpv_handle *>(mpv_);
    const bool dumb = software_dumb_mode(true, shaders_wanted_);
    const char *value = dumb ? "yes" : "no";
    const int err = mpv_set_property_string(mpv, "gpu-dumb-mode", value);
    if (err < 0)
        lv_log("lunduke-video: gpu-dumb-mode=%s failed: %s\n", value, mpv_error_string(err));
    else
        dumb_mode_ = dumb;
    lv_log("lunduke-video: software GL renderer (%s); gpu-dumb-mode=%s%s\n", text ? text : "unknown", value,
           dumb ? "" : " (video effect; user shaders do not run in dumb mode)");
    apply_software_gl_cheap(false, shaders_wanted_);
}

void Player::set_pending_shaders(const std::vector<std::string> &paths) {
    pending_shaders_ = paths;
    shaders_wanted_ = !paths.empty();
}

void Player::queue_dumb_mode(bool on) {
    if (!software_gl_ || !can_control() || on == dumb_mode_)
        return;
    set_string_async("gpu-dumb-mode", on ? "yes" : "no");
    dumb_mode_ = on;
}

void Player::apply_shaders() {
    if (!can_control() || !render_)
        return;
    // A new request may try again after a failure earlier in the session.
    shader_fallback_ = false;
    std::vector<EffectGlAction> steps;
    effect_gl_actions(software_gl_, shaders_wanted_, steps);
    for (const EffectGlAction step : steps) {
        switch (step) {
        case EffectGlAction::DumbOff:
            queue_dumb_mode(false);
            break;
        case EffectGlAction::DumbOn:
            queue_dumb_mode(true);
            break;
        case EffectGlAction::CheapSettings:
            apply_software_gl_cheap(true, true);
            break;
        case EffectGlAction::FboRestore:
            restore_fbo_format(true);
            break;
        case EffectGlAction::ShadersSet:
        case EffectGlAction::ShadersClear:
            push_shaders();
            break;
        }
    }
}

bool Player::take_effect_failure() {
    const bool failed = effect_failure_pending_;
    effect_failure_pending_ = false;
    return failed;
}

bool Player::take_shader_confirm() {
    const bool ready = shader_confirm_ready_;
    shader_confirm_ready_ = false;
    return ready;
}

void Player::note_shader_failure(const std::string &why) {
    if (shader_fallback_ || warming_ || suppress_shader_logs_)
        return;
    shader_fallback_ = true;
    effect_failure_pending_ = true;
    shader_confirm_armed_ = false;
    shader_confirm_ready_ = false;
    std::string text = why;
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r'))
        text.pop_back();
    lv_log("lunduke-video: video effect failed (%s); using no effect for this session\n",
           text.empty() ? "shader error" : text.c_str());
    pending_shaders_.clear();
    shaders_wanted_ = false;
    // Clear first, then restore dumb mode. The flag above stops a failed
    // clear from calling back into this function.
    if (render_) {
        push_shaders();
        restore_fbo_format(true);
        queue_dumb_mode(true);
    }
    signal_state_.emit();
}

bool Player::assign_shaders_sync() {
    if (!can_control())
        return !shaders_wanted_;
    if (pending_shaders_.empty()) {
        applied_shaders_.clear();
        return true;
    }
    auto *mpv = static_cast<mpv_handle *>(mpv_);
    const char *path = pending_shaders_.front().c_str();
    const char *cmd[] = {"change-list", "glsl-shaders", "set", path, nullptr};
    int err = mpv_command(mpv, cmd);
    if (err < 0)
        err = mpv_set_property_string(mpv, "glsl-shaders", path);
    if (err < 0) {
        lv_log("lunduke-video: glsl-shaders: %s\n", mpv_error_string(err));
        return false;
    }
    applied_shaders_ = pending_shaders_;
    shader_confirm_armed_ = true;
    return true;
}

void Player::push_shaders() {
    if (!can_control() || !render_)
        return;
    if (pending_shaders_ == applied_shaders_)
        return;
    if (pending_shaders_.empty()) {
        const char *cmd[] = {"change-list", "glsl-shaders", "clr", "", nullptr};
        AsyncReply reply;
        reply.kind = AsyncReply::Kind::Log;
        reply.what = "glsl-shaders";
        if (command_async(cmd, std::move(reply)) != 0)
            applied_shaders_.clear();
        else if (!shader_fallback_)
            note_shader_failure("could not clear glsl-shaders");
        return;
    }
    const char *cmd[] = {"change-list", "glsl-shaders", "set", pending_shaders_.front().c_str(), nullptr};
    AsyncReply reply;
    reply.kind = AsyncReply::Kind::Log;
    reply.what = "glsl-shaders";
    reply.path = pending_shaders_.front();
    if (command_async(cmd, std::move(reply)) != 0)
        applied_shaders_ = pending_shaders_;
    else if (!shader_fallback_)
        note_shader_failure("could not set glsl-shaders");
}

bool Player::shader_path_warmed(const std::string &path) const {
    for (const std::string &known : warmed_shaders_) {
        if (known == path)
            return true;
    }
    return false;
}

void Player::set_shader_sync(const std::string &path) {
    if (!can_control())
        return;
    auto *mpv = static_cast<mpv_handle *>(mpv_);
    if (path.empty()) {
        const char *cmd[] = {"change-list", "glsl-shaders", "clr", "", nullptr};
        mpv_command(mpv, cmd);
        applied_shaders_.clear();
        return;
    }
    const char *cmd[] = {"change-list", "glsl-shaders", "set", path.c_str(), nullptr};
    if (mpv_command(mpv, cmd) < 0)
        mpv_set_property_string(mpv, "glsl-shaders", path.c_str());
    applied_shaders_.assign(1, path);
}

void Player::warm_shaders(const std::vector<std::string> &paths, int width_px, int height_px) {
    if (!render_ || !has_file_ || !can_control() || warming_ || paths.empty() || width_px <= 0 || height_px <= 0)
        return;
    std::vector<std::string> todo;
    for (const std::string &path : paths) {
        if (!path.empty() && !shader_path_warmed(path))
            todo.push_back(path);
    }
    if (todo.empty())
        return;

    // libmpv compiles a user shader inside mpv_render_context_render, on this
    // thread, and the result is for this picture size. A 64x64 compile leaves
    // a full-size switch cold. Doing it once here, outside the menu handler,
    // keeps a later switch at this size off the compiler. A second GL context
    // would not share the compiled program with this one.
    const bool saved_dumb = dumb_mode_;
    const bool saved_wanted = shaders_wanted_;
    const bool saved_fbo = fbo_rgba8_;
    const std::vector<std::string> saved_applied = applied_shaders_;
    const std::vector<std::string> saved_pending = pending_shaders_;
    const bool saved_armed = shader_confirm_armed_;

    GLint previous_fbo = 0;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &previous_fbo);
    GLuint tex = 0;
    GLuint fbo = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width_px, height_px, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);

    warming_ = true;
    auto *ctx = static_cast<mpv_render_context *>(render_);
    for (const std::string &path : todo) {
        if (software_gl_) {
            mpv_set_property_string(static_cast<mpv_handle *>(mpv_), "gpu-dumb-mode", "no");
            dumb_mode_ = false;
            apply_software_gl_cheap(false, true);
        }
        set_shader_sync(path);
        mpv_opengl_fbo mpfbo{};
        mpfbo.fbo = static_cast<int>(fbo);
        mpfbo.w = width_px;
        mpfbo.h = height_px;
        int flip_y = 1;
        int block = 0;
        mpv_render_param params[] = {
            {MPV_RENDER_PARAM_OPENGL_FBO, &mpfbo},
            {MPV_RENDER_PARAM_FLIP_Y, &flip_y},
            {MPV_RENDER_PARAM_BLOCK_FOR_TARGET_TIME, &block},
            {MPV_RENDER_PARAM_INVALID, nullptr},
        };
        if (mpv_render_context_render(ctx, params) >= 0)
            warmed_shaders_.push_back(path);
    }
    warming_ = false;

    if (saved_applied.empty())
        set_shader_sync({});
    else
        set_shader_sync(saved_applied.front());
    applied_shaders_ = saved_applied;
    pending_shaders_ = saved_pending;
    shaders_wanted_ = saved_wanted;
    shader_confirm_armed_ = saved_armed;
    if (software_gl_) {
        auto *mpv = static_cast<mpv_handle *>(mpv_);
        if (saved_wanted) {
            mpv_set_property_string(mpv, "gpu-dumb-mode", "no");
            dumb_mode_ = false;
            if (saved_fbo)
                apply_software_gl_cheap(false, true);
        } else {
            if (fbo_rgba8_)
                restore_fbo_format(false);
            mpv_set_property_string(mpv, "gpu-dumb-mode", saved_dumb ? "yes" : "no");
            dumb_mode_ = saved_dumb;
        }
    }
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(previous_fbo));
    glDeleteFramebuffers(1, &fbo);
    glDeleteTextures(1, &tex);
    warmed_w_ = width_px;
    warmed_h_ = height_px;
    // The compile errors, if any, are queued until the next wakeup. Ignore
    // that one drain. A later failure of the shader the user picked is not.
    suppress_shader_logs_ = true;
}

void Player::request_redraw() {
    if (!render_ || shutdown_seen_)
        return;
    force_draw_ = true;
    signal_frame_.emit();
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
    const bool force = force_draw_;
    force_draw_ = false;
    // force is one shot after a shader change, including while paused.
    // It is not a timer, so idle stays at rest.
    if (!frame && !resized && !force)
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
    // A compile is tied to this draw size. A resize misses, so warm again.
    if (err >= 0 && (width_px != warmed_w_ || height_px != warmed_h_)) {
        warmed_shaders_.clear();
        warmed_w_ = width_px;
        warmed_h_ = height_px;
        warm_requested_ = false;
    }
    if (err >= 0 && !applied_shaders_.empty()) {
        if (!shader_path_warmed(applied_shaders_.front()))
            warmed_shaders_.push_back(applied_shaders_.front());
        if (shader_confirm_armed_ && shaders_wanted_ && !shader_fallback_) {
            shader_confirm_armed_ = false;
            shader_confirm_ready_ = true;
        }
    }
    if ((shader_confirm_ready_ || !warm_requested_) && err >= 0 && has_file_) {
        if (!warm_requested_)
            warm_requested_ = true;
        signal_effects_idle_.emit();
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

uint64_t Player::command_async(const char *const *args, AsyncReply reply) {
    if (!can_control() || !args)
        return 0;
    if (next_reply_ == 0)
        next_reply_ = 1;
    const uint64_t id = next_reply_++;
    // Stored before the call so a reply that arrives from inside it is found.
    replies_.emplace(id, std::move(reply));
    const int err = mpv_command_async(static_cast<mpv_handle *>(mpv_), id, const_cast<const char **>(args));
    if (err < 0) {
        const std::string what = replies_[id].what.empty() ? "command" : replies_[id].what;
        replies_.erase(id);
        log_mpv(err, what.c_str());
        return 0;
    }
    return id;
}

void Player::set_property_async(const char *name, int format, void *data) {
    if (!can_control() || !name)
        return;
    if (next_reply_ == 0)
        next_reply_ = 1;
    const uint64_t id = next_reply_++;
    AsyncReply reply;
    reply.kind = AsyncReply::Kind::Log;
    reply.what = name;
    replies_.emplace(id, std::move(reply));
    const int err = mpv_set_property_async(static_cast<mpv_handle *>(mpv_), id, name,
                                           static_cast<mpv_format>(format), data);
    if (err < 0) {
        replies_.erase(id);
        log_mpv(err, name);
    }
}

void Player::set_flag_async(const char *name, int flag) {
    set_property_async(name, MPV_FORMAT_FLAG, &flag);
}

void Player::set_int_async(const char *name, int64_t value) {
    set_property_async(name, MPV_FORMAT_INT64, &value);
}

void Player::set_double_async(const char *name, double value) {
    set_property_async(name, MPV_FORMAT_DOUBLE, &value);
}

void Player::set_string_async(const char *name, const char *value) {
    char *text = const_cast<char *>(value);
    set_property_async(name, MPV_FORMAT_STRING, &text);
}

int Player::queue_loadfile(const std::string &path, const char *flags, const char *options, AsyncReply::Kind kind) {
    if (!can_control())
        return -1;
    AsyncReply reply;
    reply.kind = kind;
    reply.what = "loadfile";
    reply.path = path;
    reply.flags = flags ? flags : "";
    reply.has_options = options != nullptr;
    reply.options = options ? options : "";
    reply.used_index = loadfile_has_index_;
    // The command copies these strings before it returns. They have to stay
    // alive across that call, so they come from the local reply, not the map.
    LoadfileCommand command = make_loadfile(reply.used_index, reply.path.c_str(), reply.flags.c_str(),
                                            reply.has_options ? reply.options.c_str() : nullptr);
    if (command_async(command.args, reply) == 0)
        return -1;
    return 0;
}

void Player::on_async_reply(uint64_t id, int err) {
    const auto found = replies_.find(id);
    if (found == replies_.end())
        return;
    AsyncReply reply = std::move(found->second);
    replies_.erase(found);
    if (err >= 0) {
        if ((reply.kind == AsyncReply::Kind::Loadfile || reply.kind == AsyncReply::Kind::QueueFile) &&
            reply.tried_alternate)
            loadfile_has_index_ = reply.used_index;
        // The new shader is already applied. Draw the current frame once,
        // including when playback is paused.
        if (reply.what == "glsl-shaders" && !applied_shaders_.empty())
            shader_confirm_armed_ = true;
        if (reply.what == "glsl-shaders" || reply.what == "gpu-dumb-mode")
            request_redraw();
        return;
    }
    if (reply.what == "glsl-shaders") {
        applied_shaders_.clear();
        note_shader_failure(mpv_error_string(err));
        return;
    }
    if (reply.what == "gpu-dumb-mode" && shaders_wanted_) {
        note_shader_failure(mpv_error_string(err));
        return;
    }
    const char *what = reply.what.empty() ? "mpv" : reply.what.c_str();
    log_mpv(err, what);
    if (reply.what == "pause")
        pause_hold_ = false;
    if (reply.what == "playlist-play-index")
        restore_subs_.clear();
    if (reply.kind != AsyncReply::Kind::Loadfile && reply.kind != AsyncReply::Kind::QueueFile &&
        reply.kind != AsyncReply::Kind::Subtitle && reply.kind != AsyncReply::Kind::EofSeek)
        return;
    if ((reply.kind == AsyncReply::Kind::Loadfile || reply.kind == AsyncReply::Kind::QueueFile) &&
        !reply.tried_alternate) {
        const bool flipped = !reply.used_index;
        LoadfileCommand command =
            make_loadfile(flipped, reply.path.c_str(), reply.flags.c_str(),
                          reply.has_options ? reply.options.c_str() : nullptr);
        AsyncReply again = reply;
        again.used_index = flipped;
        again.tried_alternate = true;
        if (command_async(command.args, std::move(again)) != 0)
            return;
    }
    if (reply.kind == AsyncReply::Kind::QueueFile) {
        note_error("Could not queue " + quote_media_path(reply.path) + ": " + mpv_error_string(err) + ".");
        return;
    }
    if (reply.kind == AsyncReply::Kind::Subtitle) {
        note_error("Could not load subtitles " + quote_media_path(reply.path) + ": " + mpv_error_string(err) + ".");
        return;
    }
    if (reply.kind == AsyncReply::Kind::EofSeek) {
        replay_current_item();
        return;
    }
    load_pause_.failed();
    requested_path_.clear();
    note_error(could_not_play(reply.path, mpv_error_string(err)));
}

void Player::block_video(const std::string &message) {
    video_blocked_ = true;
    video_block_reason_ = message;
    init_error_ = message;
    if (can_control()) {
        const char *cmd[] = {"stop", nullptr};
        AsyncReply reply;
        reply.kind = AsyncReply::Kind::Log;
        reply.what = "stop";
        command_async(cmd, std::move(reply));
    }
    note_error(message);
}

void Player::sync_pause_property() {
    if (!can_control())
        return;
    pause_hold_ = false;
    int flag = 0;
    set_flag_async("pause", flag);
    paused_ = false;
    user_paused_ = false;
    eof_ = false;
}

bool Player::load_file(const std::string &path) {
    if (!can_control())
        return false;
    if (video_blocked_) {
        note_error(video_block_reason_.empty() ? "OpenGL is not available." : video_block_reason_);
        return false;
    }
    requested_path_ = path;
    queued_paths_.clear();
    queued_paths_.push_back(path);
    // A new load plays. This also drops a Space that belonged to a file that
    // never finished loading, so "pause, then open" does not start paused.
    load_pause_.begin();
    // A paused or finished file leaves pause=yes. loadfile keeps that, so the
    // new file sits at 0:00. pause=no is part of the load, and the UI reads
    // the pause property instead of assuming playback started.
    has_video_ = true;
    position_ = 0;
    have_position_ = false;
    // vid=no would ride into this file. A video-only file then has no stream.
    begin_file_transition();
    // 0.38+: {"loadfile", path, "replace", "-1", "pause=no"}. The index has
    // to be there or libmpv parses "pause=no" as the index and opens nothing.
    const int err = queue_loadfile(path, "replace", "pause=no", AsyncReply::Kind::Loadfile);
    if (err < 0) {
        load_pause_.failed();
        requested_path_.clear();
        queued_paths_.clear();
        // The file that was already open is still current.
        audio_selection_known_ = true;
        apply_video_suspend();
        note_error(could_not_play(path, "command failed"));
        return false;
    }
    sync_pause_property();
    signal_state_.emit();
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
        queued_paths_.push_back(paths[i]);
        if (queue_loadfile(paths[i], "append", nullptr, AsyncReply::Kind::QueueFile) < 0) {
            queued_paths_.pop_back();
            note_error("Could not queue " + quote_media_path(paths[i]) + ": command failed.");
        }
    }
}

void Player::load_subtitle(const std::string &path) {
    if (!can_control())
        return;
    const char *cmd[] = {"sub-add", path.c_str(), "select", nullptr};
    AsyncReply reply;
    reply.kind = AsyncReply::Kind::Subtitle;
    reply.what = "sub-add";
    reply.path = path;
    if (command_async(cmd, reply) == 0)
        note_error("Could not load subtitles " + quote_media_path(path) + ": command failed.");
}

void Player::playlist_step(bool next) {
    if (!can_control() || playlist_count_ < 2 || video_blocked_)
        return;
    begin_file_transition();
    const char *cmd[] = {next ? "playlist-next" : "playlist-prev", "weak", nullptr};
    AsyncReply reply;
    reply.kind = AsyncReply::Kind::Log;
    reply.what = next ? "playlist-next" : "playlist-prev";
    if (command_async(cmd, std::move(reply)) == 0) {
        audio_selection_known_ = true;
        apply_video_suspend();
        return;
    }
    sync_pause_property();
}

void Player::playlist_next() {
    playlist_step(true);
}

void Player::playlist_prev() {
    playlist_step(false);
}

void Player::restore_external_subtitles() {
    if (!can_control() || restore_subs_.empty())
        return;
    const std::vector<ExternalSub> subs = std::move(restore_subs_);
    restore_subs_.clear();
    for (const ExternalSub &sub : subs) {
        const char *mode = sub.selected ? "select" : "auto";
        const char *cmd[] = {"sub-add", sub.path.c_str(), mode, nullptr};
        AsyncReply reply;
        reply.kind = AsyncReply::Kind::Log;
        reply.what = "sub-add";
        command_async(cmd, std::move(reply));
    }
}

void Player::replay_current_item() {
    if (!can_control())
        return;
    begin_file_transition();
    // Same item, not playlist index 0. Put the external subtitles back once
    // the reloaded file reports FILE_LOADED.
    restore_subs_ = cached_external_subs_;
    char index[32];
    const char *target = "current";
    if (playlist_pos_ >= 0) {
        std::snprintf(index, sizeof index, "%d", playlist_pos_);
        target = index;
    }
    const char *replay[] = {"playlist-play-index", target, nullptr};
    AsyncReply reply;
    reply.kind = AsyncReply::Kind::Log;
    reply.what = "playlist-play-index";
    if (command_async(replay, std::move(reply)) == 0) {
        restore_subs_.clear();
        audio_selection_known_ = true;
        apply_video_suspend();
    }
}

void Player::restart_from_start() {
    if (!can_control())
        return;
    // keep-open still has the file. A seek to 0 stays on this playlist item
    // and keeps subtitles that were added with sub-add. playlist-play-index
    // reloads the entry and those subtitles disappear. The seek result comes
    // back as a reply; a failure falls through to playlist-play-index.
    load_pause_.want_pause = false;
    load_pause_.loading = false;
    restore_subs_.clear();
    const char *seek[] = {"seek", "0", eof_restart_seek_mode(), nullptr};
    AsyncReply reply;
    reply.kind = AsyncReply::Kind::EofSeek;
    reply.what = "seek";
    const bool queued = command_async(seek, std::move(reply)) != 0;
    user_paused_ = false;
    eof_ = false;
    position_ = 0;
    have_position_ = false;
    if (queued)
        has_file_ = true;
    else
        replay_current_item();
    sync_pause_property();
}

void Player::toggle_pause() {
    if (!can_control() || video_blocked_)
        return;
    // Space while the file is still opening is remembered and applied when
    // FILE_LOADED arrives. Dropping it left the file playing.
    if (load_pause_.toggle(has_file_))
        return;
    // eof, idle, pause, and position are the observed values. Reading them
    // again here would block the render thread.
    const bool at_eof = playback_at_eof(eof_, idle_, position_, duration_);
    const bool can_restart = has_file_ || (loaded_serial_ > 0 && playlist_count_ > 0);
    if (can_restart && pause_toggle_at(at_eof, paused_) == PauseToggle::RestartAtZero) {
        restart_from_start();
        return;
    }
    if (!has_file_)
        return;
    user_paused_ = !paused_;
    paused_ = user_paused_;
    const char *cmd[] = {"cycle", "pause", nullptr};
    AsyncReply reply;
    reply.kind = AsyncReply::Kind::Log;
    reply.what = "pause";
    command_async(cmd, std::move(reply));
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
    AsyncReply reply;
    reply.kind = AsyncReply::Kind::Log;
    reply.what = "seek";
    command_async(cmd, std::move(reply));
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
    AsyncReply reply;
    reply.kind = AsyncReply::Kind::Log;
    reply.what = "seek";
    command_async(cmd, std::move(reply));
    if (resume)
        resume_after_eof();
}

void Player::set_volume(double volume) {
    if (!can_control())
        return;
    double value = std::clamp(volume, 0.0, 100.0);
    set_double_async("volume", value);
    volume_ = value;
}

void Player::set_muted(bool muted) {
    if (!can_control())
        return;
    set_flag_async("mute", muted ? 1 : 0);
    muted_ = muted;
}

void Player::toggle_mute() {
    if (!can_control())
        return;
    const char *cmd[] = {"cycle", "mute", nullptr};
    AsyncReply reply;
    reply.kind = AsyncReply::Kind::Log;
    reply.what = "mute";
    command_async(cmd, std::move(reply));
}

void Player::set_audio_track(int id) {
    if (!can_control())
        return;
    if (id <= 0) {
        set_string_async("aid", "no");
        return;
    }
    set_int_async("aid", id);
}

void Player::set_subtitle_track(int id) {
    if (!can_control())
        return;
    if (id <= 0) {
        set_string_async("sid", "no");
        return;
    }
    set_int_async("sid", id);
}

void Player::set_subtitle_margin(int scaled_px) {
    if (scaled_px < 0)
        scaled_px = 0;
    if (scaled_px == subtitle_margin_)
        return;
    subtitle_margin_ = scaled_px;
    if (!can_control())
        return;
    set_int_async("sub-margin-y", scaled_px);
    if (lunduke_video_debug())
        lv_log("sub-margin-y=%d\n", scaled_px);
}

bool Player::audio_selected_now() const {
    if (!audio_selection_known_)
        return false;
    for (const Track &track : audio_) {
        if (track.selected)
            return true;
    }
    return false;
}

void Player::release_hidden_video() {
    if (!video_hidden_)
        return;
    video_hidden_ = false;
    if (can_control() && !video_blocked_)
        set_string_async("vid", "auto");
}

void Player::apply_video_suspend() {
    if (!can_control() || video_blocked_)
        return;
    const bool hide = suspend_video_decode(video_suspended_, audio_selected_now());
    if (hide == video_hidden_)
        return;
    video_hidden_ = hide;
    set_string_async("vid", hide ? "no" : "auto");
}

void Player::begin_file_transition() {
    // The track list still describes the previous file until the new one
    // reports its own. vid=no must not be in force while the new file loads.
    audio_selection_known_ = false;
    release_hidden_video();
}

void Player::set_video_suspended(bool suspended) {
    if (suspended == video_suspended_)
        return;
    video_suspended_ = suspended;
    apply_video_suspend();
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

bool Player::note_position(double position) {
    const bool notify = playback_ui_tick(have_position_, position_, position);
    position_ = position;
    have_position_ = true;
    return notify;
}

void Player::on_mpv_events() {
    if (!can_control())
        return;
    bool notify = false;
    while (true) {
        if (shutdown_seen_)
            break;
        mpv_event *ev = mpv_wait_event(static_cast<mpv_handle *>(mpv_), 0);
        if (!ev || ev->event_id == MPV_EVENT_NONE)
            break;
        notify = handle_event(ev) || notify;
    }
    if (suppress_shader_logs_ && !warming_)
        suppress_shader_logs_ = false;
    if (notify)
        signal_state_.emit();
}

bool Player::handle_event(void *raw) {
    auto *ev = static_cast<mpv_event *>(raw);
    switch (ev->event_id) {
    case MPV_EVENT_SHUTDOWN:
        // The core is going away. Further mpv calls deadlock or fail; destroy
        // happens later, on the GTK thread, after the render context.
        shutdown_seen_ = true;
        has_file_ = false;
        replies_.clear();
        note_error("Playback stopped because mpv shut down.");
        return true;
    case MPV_EVENT_SET_PROPERTY_REPLY:
    case MPV_EVENT_COMMAND_REPLY:
        on_async_reply(ev->reply_userdata, ev->error);
        return false;
    case MPV_EVENT_PROPERTY_CHANGE: {
        auto *prop = static_cast<mpv_event_property *>(ev->data);
        if (!prop || !prop->name)
            return false;
        const std::string name = prop->name;
        if (prop->format == MPV_FORMAT_NONE) {
            if (name == "time-pos") {
                position_ = 0;
                have_position_ = false;
            } else if (name == "duration")
                duration_ = 0;
            else if (name == "eof-reached")
                eof_ = false;
            else if (name == "path") {
                observed_path_.clear();
                if (requested_path_.empty())
                    media_path_.clear();
            } else if (name == "playlist-pos")
                playlist_pos_ = -1;
            else if (name == "playlist")
                playlist_files_.clear();
            else if (name == "track-list") {
                audio_.clear();
                subs_.clear();
                cached_external_subs_.clear();
                audio_selection_known_ = false;
                release_hidden_video();
            }
            return true;
        }
        if (name == "time-pos" && prop->format == MPV_FORMAT_DOUBLE && prop->data)
            return note_position(*static_cast<double *>(prop->data));
        if (name == "duration" && prop->format == MPV_FORMAT_DOUBLE && prop->data)
            duration_ = *static_cast<double *>(prop->data);
        else if (name == "pause" && prop->format == MPV_FORMAT_FLAG && prop->data) {
            const bool value = *static_cast<int *>(prop->data) != 0;
            // The loadfile option can report pause=no after FILE_LOADED already
            // applied a Space that was pressed while the file was opening.
            if (pause_hold_ && !value)
                return false;
            if (value)
                pause_hold_ = false;
            paused_ = value;
        } else if (name == "volume" && prop->format == MPV_FORMAT_DOUBLE && prop->data)
            volume_ = *static_cast<double *>(prop->data);
        else if (name == "mute" && prop->format == MPV_FORMAT_FLAG && prop->data)
            muted_ = *static_cast<int *>(prop->data) != 0;
        else if (name == "idle-active" && prop->format == MPV_FORMAT_FLAG && prop->data) {
            idle_ = *static_cast<int *>(prop->data) != 0;
            if (idle_) {
                has_file_ = false;
                eof_ = false;
                has_video_ = true;
                have_position_ = false;
            }
        } else if (name == "eof-reached" && prop->format == MPV_FORMAT_FLAG && prop->data) {
            eof_ = *static_cast<int *>(prop->data) != 0;
            // The next playlist entry is about to load. vid=no must be gone
            // before that file selects streams. The last entry stays hidden.
            if (eof_ && video_hidden_ && playlist_pos_ >= 0 && (playlist_pos_ + 1) < playlist_count_)
                begin_file_transition();
        } else if (name == "media-title" && prop->format == MPV_FORMAT_STRING && prop->data) {
            const char *text = *static_cast<char **>(prop->data);
            media_title_ = text ? text : "";
        } else if (name == "path" && prop->format == MPV_FORMAT_STRING && prop->data) {
            const char *text = *static_cast<char **>(prop->data);
            observed_path_ = text ? text : "";
            // Shown as the open file only after FILE_LOADED clears the request.
            if (requested_path_.empty())
                media_path_ = observed_path_;
        } else if (name == "playlist-count" && prop->format == MPV_FORMAT_INT64 && prop->data) {
            playlist_count_ = static_cast<int>(*static_cast<int64_t *>(prop->data));
        } else if (name == "playlist-pos" && prop->format == MPV_FORMAT_INT64 && prop->data) {
            playlist_pos_ = static_cast<int>(*static_cast<int64_t *>(prop->data));
        } else if (name == "track-list" && prop->format == MPV_FORMAT_NODE && prop->data)
            apply_track_list(prop->data);
        else if (name == "playlist" && prop->format == MPV_FORMAT_NODE && prop->data)
            apply_playlist(prop->data);
        return true;
    }
    case MPV_EVENT_FILE_LOADED:
        has_file_ = true;
        idle_ = false;
        eof_ = false;
        // pause, path, and the playlist position are the observed values.
        // Reading them again would block the render thread inside FILE_LOADED.
        if (!observed_path_.empty())
            media_path_ = observed_path_;
        else if (!requested_path_.empty())
            media_path_ = requested_path_;
        requested_path_.clear();
        ++loaded_serial_;
        if (load_pause_.take_loaded_pause()) {
            if (can_control())
                set_flag_async("pause", 1);
            user_paused_ = true;
            paused_ = true;
            pause_hold_ = true;
        }
        if (audio_selection_known_)
            apply_video_suspend();
        restore_external_subtitles();
        return true;
    case MPV_EVENT_START_FILE: {
        begin_file_transition();
        auto *start = static_cast<mpv_event_start_file *>(ev->data);
        if (start)
            remember_start(start->playlist_entry_id);
        return true;
    }
    case MPV_EVENT_END_FILE: {
        begin_file_transition();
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
        return true;
    }
    case MPV_EVENT_LOG_MESSAGE: {
        auto *log = static_cast<mpv_event_log_message *>(ev->data);
        if (log && log->text) {
            if (lunduke_video_debug())
                lv_log("mpv: %s", log->text);
            if (shader_log_is_failure(log->text))
                note_shader_failure(log->text);
        }
        return false;
    }
    default:
        return false;
    }
}

std::string Player::playlist_filename(int64_t id) {
    if (id < 0)
        return {};
    for (const auto &entry : playlist_files_) {
        if (entry.first == id && !entry.second.empty())
            return entry.second;
    }
    return {};
}

void Player::remember_start(int64_t id) {
    std::string path = playlist_filename(id);
    if (!queued_paths_.empty() && (path.empty() || path == queued_paths_.front())) {
        if (path.empty())
            path = queued_paths_.front();
        queued_paths_.erase(queued_paths_.begin());
    }
    if (path.empty())
        path = observed_path_;
    entry_paths_.remember(id, path);
}

void Player::apply_playlist(const void *raw) {
    playlist_files_.clear();
    if (!raw)
        return;
    const auto &node = *static_cast<const mpv_node *>(raw);
    if (node.format != MPV_FORMAT_NODE_ARRAY || !node.u.list)
        return;
    for (int i = 0; i < node.u.list->num; ++i) {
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
        if (entry_id >= 0 && filename && filename[0] != '\0')
            playlist_files_.emplace_back(entry_id, filename);
    }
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

void Player::apply_track_list(const void *raw) {
    audio_.clear();
    subs_.clear();
    cached_external_subs_.clear();
    if (!raw)
        return;
    const auto &node = *static_cast<const mpv_node *>(raw);
    if (node.format != MPV_FORMAT_NODE_ARRAY || !node.u.list)
        return;
    bool any_video = false;
    for (int i = 0; i < node.u.list->num; ++i) {
        const mpv_node &item = node.u.list->values[i];
        if (item.format != MPV_FORMAT_NODE_MAP || !item.u.list)
            continue;
        Track track;
        std::string type;
        bool external = false;
        const char *filename = nullptr;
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
            else if (std::strcmp(key, "external") == 0 && value.format == MPV_FORMAT_FLAG)
                external = value.u.flag != 0;
            else if (std::strcmp(key, "external-filename") == 0 && value.format == MPV_FORMAT_STRING)
                filename = value.u.string;
        }
        if (type == "audio")
            audio_.push_back(track);
        else if (type == "sub") {
            subs_.push_back(track);
            if (external && filename && filename[0] != '\0')
                cached_external_subs_.push_back(ExternalSub{filename, track.selected});
        } else if (type == "video")
            any_video = true;
    }
    // An empty list is "not ready yet", not an audio file. Audio-only files
    // still have an audio track, so a non-empty list with no video is the signal.
    if (node.u.list->num > 0) {
        has_video_ = any_video;
        audio_selection_known_ = true;
        apply_video_suspend();
    }
}
