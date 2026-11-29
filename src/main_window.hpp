// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <gtkmm.h>

#include "playback_policy.hpp"
#include "player.hpp"
#include "video_area.hpp"

class MainWindow : public Gtk::ApplicationWindow {
public:
    MainWindow();
    ~MainWindow() override;

    void open_path(const std::string &path);

protected:
    bool on_key_press_event(GdkEventKey *event) override;
    bool on_window_state_event(GdkEventWindowState *event) override;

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
    void seek_by(double seconds);
    void volume_by(double delta);
    void toggle_mute();
    void toggle_on_top();
    void show_about();
    void quit();

    void show_context_menu(const GdkEvent *event);
    void rebuild_dynamic_menus();
    void clear_menu(Gtk::Menu &menu);
    void show_error(const std::string &message);

    void set_chrome_visible(bool visible);
    void schedule_hide();
    void sync_cursor();
    void update_transport();
    void sync_fullscreen_item();
    void ensure_render_watchdog();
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
    Gtk::MenuItem fullscreen_item_{"_Fullscreen", true};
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
    sigc::connection state_conn_;
    sigc::connection frame_conn_;
    sigc::connection hide_conn_;
    sigc::connection render_watch_conn_;

    std::string opened_path_;
    bool have_file_ = false;
    bool fullscreen_ = false;
    bool chrome_visible_ = false;
    bool pointer_over_chrome_ = false;
    bool volume_open_ = false;
    bool menu_open_ = false;
    bool updating_ui_ = false;
    bool error_queued_ = false;
    bool was_paused_ = true;
    bool rebuilding_menu_ = false;
    bool seek_held_ = false;
    bool fullscreen_menu_valid_ = false;
    bool fullscreen_menu_state_ = false;
    bool time_overlay_dirty_ = false;
    gint64 seek_block_until_ = 0;
    TransportChrome play_chrome_{};
    std::string time_overlay_text_ = "0:00 / 0:00";
    std::string queued_error_;
};
