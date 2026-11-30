// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <gtkmm.h>

#include "error_queue.hpp"
#include "playback_policy.hpp"
#include "player.hpp"
#include "video_area.hpp"
#include "video_effect.hpp"

#include <memory>
#include <string>
#include <vector>

struct RecentRow {
    std::string uri;
    std::string label;
};

class MainWindow : public Gtk::ApplicationWindow {
public:
    // launch_effect is a canonical id (none, bw, color, vhs) from --effect.
    // Empty uses the saved choice, which defaults to none.
    explicit MainWindow(const std::string &launch_effect = {});
    ~MainWindow() override;

    void open_path(const std::string &path);
    // --effect on a window that is already open.
    void set_video_effect_id(const std::string &id);
    // cwd is the command line's working directory. Paths, file:// URIs, and
    // http(s) URLs are accepted. The first item plays and the rest queue.
    void open_inputs(const std::vector<std::string> &inputs, const std::string &cwd);

protected:
    bool on_key_press_event(GdkEventKey *event) override;
    bool on_window_state_event(GdkEventWindowState *event) override;
    bool on_configure_event(GdkEventConfigure *event) override;

private:
    void build_ui();
    void build_menu();
    void load_css();
    void add_player_actions();
    void enable_drop(Gtk::Widget &widget);

    void on_player_state();
    void on_drag_data(const Glib::RefPtr<Gdk::DragContext> &context, int x, int y,
                      const Gtk::SelectionData &data, guint info, guint time);
    bool on_video_button(GdkEventButton *event);
    bool on_pointer_motion(GdkEventMotion *event);
    bool on_chrome_crossing(GdkEventCrossing *event, bool entering);

    void choose_file();
    void choose_subtitle();
    void toggle_fullscreen();
    void leave_fullscreen();
    void toggle_pause();
    void playlist_next();
    void playlist_prev();
    void seek_by(double seconds);
    void volume_by(double delta);
    void toggle_mute();
    void toggle_on_top();
    void show_about();
    void quit();

    void show_context_menu(const GdkEvent *event);
    void rebuild_track_menus();
    void ensure_recent_menu();
    void load_recent_rows();
    void fill_recent_menu();
    void watch_recent_manager();
    void clear_menu(Gtk::Menu &menu);
    void show_error(const std::string &message, bool already_logged = false);
    void schedule_error_dialog();
    void present_error_dialog();
    void apply_subtitle_margin();
    void remember_recent(const std::string &path);
    void sync_playlist_actions();
    void ensure_minimum_size();
    void set_dialog_folder(Gtk::FileChooser &dialog) const;

    void set_chrome_visible(bool visible);
    void schedule_hide();
    void sync_cursor();
    void update_transport();
    void sync_fullscreen_item();
    void load_video_effect_choice(const std::string &launch_effect);
    void on_before_gl(int scale);
    void apply_video_effect(VideoEffect effect, int scale, bool persist);
    void sync_effect_menu();
    // provisional is a choice that still might fail to compile. The previous
    // file is kept and put back if it does. None is final.
    void remember_effect(bool provisional);
    void rollback_uncommitted_effect();
    std::string effect_state_path() const;
    std::string shader_file_for(VideoEffect effect, int scale) const;
    void arm_render_recovery();
    void show_opening(const std::string &base);
    void show_empty_screen();
    bool playback_target_focused() const;
    void end_seek_drag();

    // Declared before video_ so the player outlives the GL widget. The render
    // context is still released in the destructor body: gtkmm does not call
    // on_unrealize while a C++ widget is being destroyed, and freeing it from
    // ~Player would run with no GL context current.
    Player player_;

    Gtk::Overlay overlay_;
    VideoArea video_;
    Gtk::EventBox empty_events_;
    Gtk::Box empty_box_{Gtk::ORIENTATION_VERTICAL, 12};
    Gtk::Label empty_label_;
    Gtk::Button open_button_;

    Gtk::EventBox audio_events_;
    Gtk::Box audio_box_{Gtk::ORIENTATION_VERTICAL, 12};
    Gtk::Image audio_icon_;
    Gtk::Label audio_title_;

    Gtk::Revealer chip_revealer_;
    Gtk::EventBox chip_events_;
    Gtk::Label chip_label_;

    Gtk::Revealer controls_revealer_;
    Gtk::EventBox controls_events_;
    Gtk::Box controls_{Gtk::ORIENTATION_HORIZONTAL, 8};
    Gtk::Button play_button_;
    Gtk::Image play_image_;
    Gtk::Scale seek_;
    Gtk::Label time_label_;
    Gtk::VolumeButton volume_;
    Gtk::Button fullscreen_button_;
    Gtk::Image fullscreen_image_;

    Gtk::Menu menu_;
    Gtk::Menu recent_menu_;
    Gtk::Menu subtitle_menu_;
    Gtk::Menu audio_menu_;
    Gtk::MenuItem open_item_{"_Open File", true};
    Gtk::MenuItem recent_item_{"Open _Recent", true};
    Gtk::SeparatorMenuItem sep_file_;
    Gtk::MenuItem play_item_{"Play", true};
    Gtk::MenuItem next_item_{"_Next", true};
    Gtk::MenuItem prev_item_{"Pre_vious", true};
    Gtk::MenuItem fullscreen_item_{"_Fullscreen", true};
    Gtk::Menu effect_menu_;
    Gtk::MenuItem effect_item_{"Video _Effect", true};
    Gtk::RadioMenuItem::Group effect_group_;
    Gtk::RadioMenuItem effect_none_{effect_group_, "_None", true};
    Gtk::RadioMenuItem effect_bw_{effect_group_, "CRT (_Black and White TV)", true};
    Gtk::RadioMenuItem effect_color_{effect_group_, "CRT (_Color TV)", true};
    Gtk::RadioMenuItem effect_vhs_{effect_group_, "CRT (Color TV _VHS)", true};
    Gtk::SeparatorMenuItem sep_playback_;
    Gtk::MenuItem subtitle_item_{"_Subtitle Track", true};
    Gtk::MenuItem audio_item_{"_Audio Track", true};
    Gtk::MenuItem load_sub_item_{"_Load Subtitle File", true};
    Gtk::SeparatorMenuItem sep_tracks_;
    Gtk::CheckMenuItem ontop_item_{"_Always on Top", true};
    Gtk::SeparatorMenuItem sep_window_;
    Gtk::MenuItem about_item_{"_About", true};
    Gtk::MenuItem quit_item_{"_Quit", true};

    Glib::RefPtr<Gdk::Cursor> blank_cursor_;
    Glib::RefPtr<Gio::SimpleAction> next_action_;
    Glib::RefPtr<Gio::SimpleAction> prev_action_;
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
    sigc::connection state_conn_;
    sigc::connection frame_conn_;
    sigc::connection hide_conn_;
    sigc::connection render_watch_conn_;
    sigc::connection recent_changed_conn_;

    std::string opened_path_;
    std::string last_local_folder_;
    std::string last_recent_path_;
    std::string recent_query_path_;
    std::vector<RecentRow> recent_rows_;
    bool recent_rows_valid_ = false;
    bool recent_menu_filled_ = false;
    bool recent_watch_ready_ = false;
    bool empty_is_opening_ = false;
    // Name last painted in the center Opening label. Not the window title.
    std::string opening_label_;
    int remembered_serial_ = 0;
    std::string shown_base_;
    bool have_file_ = false;
    bool fullscreen_ = false;
    bool chrome_visible_ = false;
    bool pointer_over_chrome_ = false;
    bool volume_open_ = false;
    bool menu_open_ = false;
    bool updating_ui_ = false;
    bool was_paused_ = true;
    bool rebuilding_menu_ = false;
    bool seek_held_ = false;
    VideoEffect effect_ = VideoEffect::Off;
    int applied_scale_ = 0;
    bool save_effect_ = false;
    bool effect_fail_logged_ = false;
    bool save_when_ready_ = false;
    bool uncommitted_save_ = false;
    bool effect_snapshot_existed_ = false;
    std::string effect_snapshot_;
    VideoEffect save_target_ = VideoEffect::Off;
    bool effect_save_logged_ = false;
    bool fullscreen_menu_valid_ = false;
    bool fullscreen_menu_state_ = false;
    bool time_overlay_dirty_ = false;
    gint64 seek_block_until_ = 0;
    TransportChrome play_chrome_{};
    std::string time_overlay_text_ = "0:00 / 0:00";
    ErrorQueue errors_;
};
