// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "playback_policy.hpp"

#include <glibmm/dispatcher.h>
#include <sigc++/sigc++.h>

#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

// Playback backend. The window talks only to this class so libmpv can be
// replaced later without touching the GTK widgets.
class Player {
public:
    struct Track {
        int id = 0;
        std::string title;
        std::string lang;
        bool selected = false;

        std::string describe() const;
    };

    Player();
    ~Player();

    Player(const Player &) = delete;
    Player &operator=(const Player &) = delete;

    bool ok() const { return mpv_ != nullptr && !shutdown_seen_; }
    bool gl_ready() const { return render_ != nullptr; }
    const std::string &init_error() const { return init_error_; }

    // Called on the GTK thread with the GL context current.
    // x11_display is the X11 Display* (XLibre). It is not used as a window.
    // pixel_scale is the GTK scale factor. The window stages shader paths
    // before the render context exists. gpu-dumb-mode can change later on
    // that live context; rebuilding it drops the video track.
    bool init_gl(void *x11_display, int pixel_scale = 1);
    sigc::signal<void, int> signal_before_gl() { return signal_before_gl_; }
    // Frees the render context. The GL context must be current, except when
    // no context was created. The handle is destroyed later, never here.
    void shutdown_gl();
    // Draws the current frame when mpv reports one, or when the drawable
    // size changed. Does not ask GTK for another draw.
    void render(int width_px, int height_px);

    // GL is unusable. Later opens are skipped and current playback is stopped.
    void block_video(const std::string &message);
    bool video_blocked() const { return video_blocked_; }
    const std::string &video_block_reason() const { return video_block_reason_; }

    // Replace the current file and start playing, even if the previous file
    // was paused or held open at EOF.
    bool load_file(const std::string &path);
    // First entry replaces and plays. The rest are appended.
    void load_playlist(const std::vector<std::string> &paths);
    void load_subtitle(const std::string &path);
    void playlist_next();
    void playlist_prev();
    void toggle_pause();
    void seek_relative(double seconds);
    // keyframes is the fast seek used while a slider thumb is held.
    void seek_absolute(double seconds, bool keyframes = false);
    void set_volume(double volume);
    void set_muted(bool muted);
    void toggle_mute();
    void set_audio_track(int id);
    void set_subtitle_track(int id);
    // Extra bottom margin, in render pixels, so subtitles clear the bar.
    void set_subtitle_margin(int scaled_px);
    // Iconified windows are not drawn. Stop video decode so mpv does not
    // time out waiting for a render. Audio keeps going.
    void set_video_suspended(bool suspended);

    // Shader paths for the live context. Empty means no effect. Safe before
    // init_gl; call apply_shaders() once the context exists.
    void set_pending_shaders(const std::vector<std::string> &paths);
    // Push the pending list. On a software renderer this also toggles
    // gpu-dumb-mode without rebuilding the render context.
    void apply_shaders();
    // True once, after a shader failed to load or compile. The picture has
    // already been put back to no effect for this session.
    bool take_effect_failure();
    // True once, after a frame was drawn with the shader that was just set
    // and no compile error has arrived. The window saves the choice then.
    bool take_shader_confirm();
    // Compile every shader once on this GL context, at the size the picture
    // is being drawn. libmpv compiles inside the render call, on this thread,
    // and a compile at another size does not make this size cheap. GL is current.
    void warm_shaders(const std::vector<std::string> &paths, int width_px, int height_px);
    sigc::signal<void> signal_effects_idle() { return signal_effects_idle_; }

    bool has_file() const { return has_file_; }
    // True from the load request until FILE_LOADED or a failed open.
    bool opening() const { return !requested_path_.empty(); }
    const std::string &requested_path() const { return requested_path_; }
    bool has_video() const { return has_video_; }
    bool paused() const { return paused_; }
    bool idle() const { return idle_; }
    bool muted() const { return muted_; }
    int playlist_count() const { return playlist_count_; }
    // 0-based. -1 when nothing is current.
    int playlist_pos() const { return playlist_pos_; }
    int subtitle_margin() const { return subtitle_margin_; }
    int render_count() const { return render_count_; }
    double position() const { return position_; }
    double duration() const { return duration_; }
    double volume() const { return volume_; }
    const std::string &media_title() const { return media_title_; }
    const std::string &media_path() const { return media_path_; }
    // Increases once per successful FILE_LOADED. Open Recent uses this so a
    // failed open cannot be recorded.
    int loaded_serial() const { return loaded_serial_; }
    const std::vector<Track> &audio_tracks() const { return audio_; }
    const std::vector<Track> &subtitle_tracks() const { return subs_; }

    // Error text produced since the last call, or empty.
    std::string take_error();

    sigc::signal<void> signal_state() { return signal_state_; }
    sigc::signal<void> signal_frame() { return signal_frame_; }

private:
    void create_core();
    void destroy_mpv();
    void apply_software_gl_workaround();
    void apply_software_gl_cheap(bool async_set, bool include_fbo);
    bool assign_shaders_sync();
    void push_shaders();
    void queue_dumb_mode(bool on);
    void restore_fbo_format(bool async_set);
    void request_redraw();
    void note_shader_failure(const std::string &why);
    void set_shader_sync(const std::string &path);
    bool shader_path_warmed(const std::string &path) const;
    void on_mpv_events();
    void on_request_frame();
    // True when the window should refresh. A time-pos tick inside the same
    // second returns false so the controls are not rebuilt every frame.
    bool handle_event(void *event);
    void apply_track_list(const void *node);
    void apply_playlist(const void *node);
    void note_error(const std::string &message);
    void log_mpv(int err, const char *what) const;
    void log_frame_sample(int fbo, int width, int height);
    void resume_after_eof();
    void restart_from_start();
    void replay_current_item();
    void sync_pause_property();
    void observe(const char *name, int format);
    bool note_position(double position);
    std::string playlist_filename(int64_t id);
    void remember_start(int64_t id);
    std::string failed_path(int64_t id);
    struct ExternalSub {
        std::string path;
        bool selected = false;
    };
    void restore_external_subtitles();
    bool can_control() const;
    void playlist_step(bool next);
    // vid=no persists into the next file. Drop it before that file loads, and
    // put it back only when the new file has a selected audio track.
    void begin_file_transition();
    void release_hidden_video();
    void apply_video_suspend();
    bool audio_selected_now() const;

    // Queued core calls. The GTK thread is the render thread, so a blocking
    // get, set, or command can deadlock libmpv during a VO reconfig.
    struct AsyncReply {
        enum class Kind { Log, Loadfile, QueueFile, Subtitle, EofSeek } kind = Kind::Log;
        std::string what;
        std::string path;
        std::string flags;
        std::string options;
        bool has_options = false;
        bool used_index = false;
        bool tried_alternate = false;
    };
    uint64_t command_async(const char *const *args, AsyncReply reply);
    void set_property_async(const char *name, int format, void *data);
    void set_flag_async(const char *name, int flag);
    void set_int_async(const char *name, int64_t value);
    void set_double_async(const char *name, double value);
    void set_string_async(const char *name, const char *value);
    int queue_loadfile(const std::string &path, const char *flags, const char *options, AsyncReply::Kind kind);
    void on_async_reply(uint64_t id, int err);

    static void wakeup_thunk(void *data);
    static void update_thunk(void *data);
    static void *gl_proc(void *ctx, const char *name);

    void *mpv_ = nullptr;
    void *render_ = nullptr;
    std::string init_error_;
    std::string pending_error_;

    bool has_file_ = false;
    bool has_video_ = true;
    bool paused_ = true;
    // True only when the user paused. EOF with keep-open also sets paused_.
    bool user_paused_ = true;
    bool eof_ = false;
    bool idle_ = true;
    bool muted_ = false;
    bool video_blocked_ = false;
    bool video_suspended_ = false;
    // True while vid=no is the value we last sent.
    bool video_hidden_ = false;
    // False from START_FILE until the new file's track-list arrives. The
    // previous file's audio selection must not hide video on the next file.
    bool audio_selection_known_ = false;
    bool shutdown_seen_ = false;
    bool have_position_ = false;
    // FILE_LOADED asked for pause. Ignore a stale pause=no that arrives after.
    bool pause_hold_ = false;
    // True on libmpv >= 0.38, where loadfile's index argument sits before options.
    bool loadfile_has_index_ = false;
    std::string video_block_reason_;
    double position_ = 0;
    double duration_ = 0;
    double volume_ = 100;
    int playlist_count_ = 0;
    int playlist_pos_ = -1;
    int subtitle_margin_ = 0;
    int rendered_w_ = 0;
    int rendered_h_ = 0;
    int render_count_ = 0;
    std::string media_title_;
    std::string media_path_;
    // Latest observed path, including a load that has not reached FILE_LOADED.
    std::string observed_path_;
    // Path passed to the in-flight loadfile. Not shown as the open file, and
    // not eligible for Open Recent, until FILE_LOADED.
    std::string requested_path_;
    // Paths passed to loadfile, in order, for END_FILE when the playlist
    // property has not caught up yet.
    std::vector<std::string> queued_paths_;
    std::vector<std::pair<int64_t, std::string>> playlist_files_;
    // Space during a load that has not reached FILE_LOADED yet.
    LoadPause load_pause_;
    // playlist_entry_id -> path, captured at START_FILE.
    PlaylistPathTable entry_paths_;
    // External subtitles to put back if a restart had to reload the file.
    std::vector<ExternalSub> restore_subs_;
    std::vector<ExternalSub> cached_external_subs_;
    int loaded_serial_ = 0;
    std::vector<Track> audio_;
    std::vector<Track> subs_;

    bool alive_ = true;
    std::mutex dispatch_mu_;
    Glib::Dispatcher wakeup_;
    Glib::Dispatcher redraw_;
    sigc::connection wakeup_conn_;
    sigc::connection redraw_conn_;
    sigc::signal<void> signal_state_;
    sigc::signal<void> signal_frame_;

    bool render_logged_ = false;
    bool frame_logged_ = false;
    bool render_error_logged_ = false;
    bool software_gl_ = false;
    bool dumb_mode_ = false;
    bool shaders_wanted_ = false;
    bool force_draw_ = false;
    bool shader_fallback_ = false;
    bool effect_failure_pending_ = false;
    bool shader_confirm_armed_ = false;
    bool shader_confirm_ready_ = false;
    bool warm_requested_ = false;
    bool warming_ = false;
    // Logs from the idle precompile are drained on the next wakeup. They are
    // not a failure of the effect the user is watching.
    bool suppress_shader_logs_ = false;
    bool fbo_rgba8_ = false;
    int warmed_w_ = 0;
    int warmed_h_ = 0;
    std::vector<std::string> pending_shaders_;
    std::vector<std::string> applied_shaders_;
    std::vector<std::string> warmed_shaders_;
    sigc::signal<void, int> signal_before_gl_;
    sigc::signal<void> signal_effects_idle_;

    uint64_t next_reply_ = 1;
    std::unordered_map<uint64_t, AsyncReply> replies_;
};
