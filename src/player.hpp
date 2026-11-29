// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <glibmm/dispatcher.h>
#include <sigc++/sigc++.h>

#include <mutex>
#include <string>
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

    bool ok() const { return mpv_ != nullptr; }
    bool gl_ready() const { return render_ != nullptr; }
    const std::string &init_error() const { return init_error_; }

    // Called on the GTK thread with the GL context current.
    // x11_display is the X11 Display* (XLibre). It is not used as a window.
    bool init_gl(void *x11_display);
    // Frees the render context. The GL context must be current, except when
    // no context was created.
    void shutdown_gl();
    // Draws one frame. Returns true when libmpv still wants another redraw.
    bool render(int width_px, int height_px);

    // GL is unusable. Later opens are skipped and current playback is stopped.
    void block_video(const std::string &message);
    bool video_blocked() const { return video_blocked_; }
    const std::string &video_block_reason() const { return video_block_reason_; }

    void load_file(const std::string &path);
    void load_subtitle(const std::string &path);
    void toggle_pause();
    void seek_relative(double seconds);
    // keyframes is the fast seek used while a slider thumb is held.
    void seek_absolute(double seconds, bool keyframes = false);
    void set_volume(double volume);
    void set_muted(bool muted);
    void toggle_mute();
    void set_audio_track(int id);
    void set_subtitle_track(int id);

    bool has_file() const { return has_file_; }
    bool paused() const { return paused_; }
    bool idle() const { return idle_; }
    bool muted() const { return muted_; }
    double position() const { return position_; }
    double duration() const { return duration_; }
    double volume() const { return volume_; }
    const std::string &media_title() const { return media_title_; }
    const std::vector<Track> &audio_tracks() const { return audio_; }
    const std::vector<Track> &subtitle_tracks() const { return subs_; }

    // Error text produced since the last call, or empty.
    std::string take_error();

    sigc::signal<void> signal_state() { return signal_state_; }
    sigc::signal<void> signal_frame() { return signal_frame_; }

private:
    void create_core();
    void apply_software_gl_workaround();
    void on_mpv_events();
    void on_request_frame();
    void handle_event(void *event);
    void refresh_tracks();
    void note_error(const std::string &message);
    void log_frame_sample(int fbo, int width, int height);
    void resume_after_eof();

    static void wakeup_thunk(void *data);
    static void update_thunk(void *data);
    static void *gl_proc(void *ctx, const char *name);

    void *mpv_ = nullptr;
    void *render_ = nullptr;
    std::string init_error_;
    std::string pending_error_;

    bool has_file_ = false;
    bool paused_ = true;
    // True only when the user paused. EOF with keep-open also sets paused_.
    bool user_paused_ = true;
    bool eof_ = false;
    bool idle_ = true;
    bool muted_ = false;
    bool video_blocked_ = false;
    std::string video_block_reason_;
    double position_ = 0;
    double duration_ = 0;
    double volume_ = 100;
    std::string media_title_;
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
};
