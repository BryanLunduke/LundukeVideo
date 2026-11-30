// SPDX-License-Identifier: GPL-3.0-or-later

#include "main_window.hpp"

#include "debug.hpp"
#include "error_queue.hpp"
#include "launch.hpp"
#include "media_open.hpp"
#include "recent_store.hpp"
#include "time_format.hpp"
#include "video_effect.hpp"

#include <gdk/gdkx.h>
#include <giomm/simpleaction.h>

#include <X11/Xutil.h>

#include <glibmm/markup.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <sys/stat.h>
#include <vector>

#ifndef LUNDUKE_VIDEO_SHADER_DIR
#define LUNDUKE_VIDEO_SHADER_DIR "/usr/share/lunduke-video/shaders"
#endif

#ifndef LUNDUKE_VIDEO_VERSION
#define LUNDUKE_VIDEO_VERSION "1.1.0"
#endif

namespace {

// Only the floating chrome is styled. Everything else stays on the GTK theme
// (Clearlooks-Phenix on LCOS).
const char *kOverlayCss = R"CSS(
.lv-overlay {
  background-color: rgba(20, 20, 20, 0.72);
  border-radius: 8px;
  padding: 4px 8px;
}
.lv-chip {
  background-color: rgba(20, 20, 20, 0.72);
  border-radius: 6px;
  padding: 4px 10px;
}
.lv-overlay label,
.lv-chip label {
  color: #f5f5f5;
}
.lv-overlay button {
  color: #f5f5f5;
  background-image: none;
  background-color: transparent;
  border-color: transparent;
  box-shadow: none;
}
.lv-overlay button:hover {
  background-color: rgba(255, 255, 255, 0.16);
}
.lv-overlay scale trough {
  background-color: rgba(255, 255, 255, 0.28);
  border-radius: 3px;
  min-height: 6px;
}
.lv-overlay scale highlight {
  background-color: #ffffff;
  border-radius: 3px;
}
.lv-overlay scale slider {
  background-color: #ffffff;
  min-width: 14px;
  min-height: 14px;
}
.lv-time {
  font-family: monospace;
}
)CSS";

const gint64 kSeekBlockUs = 400000;

void force_wm_class();

}  // namespace

MainWindow::MainWindow(const std::string &launch_effect) : video_(player_) {
    set_title("Lunduke Video");
    set_default_size(960, 540);
    set_size_request(kMinWindowWidth, kMinWindowHeight);
    set_icon_name("org.lunduke.LundukeVideo");
    blank_cursor_ = Gdk::Cursor::create(Gdk::BLANK_CURSOR);
    add_events(Gdk::POINTER_MOTION_MASK | Gdk::BUTTON_PRESS_MASK | Gdk::KEY_PRESS_MASK |
               Gdk::STRUCTURE_MASK);

    build_ui();
    build_menu();
    load_css();
    add_player_actions();

    load_video_effect_choice(launch_effect);
    player_.signal_before_gl().connect(sigc::mem_fun(*this, &MainWindow::on_before_gl));

    state_conn_ = player_.signal_state().connect(sigc::mem_fun(*this, &MainWindow::on_player_state));
    player_.signal_effects_idle().connect(sigc::mem_fun(*this, &MainWindow::on_effects_idle));
    frame_conn_ = player_.signal_frame().connect([this] {
        // Unmapped or unrealized draws are dropped, and mpv will not ask
        // again until this one is acknowledged. A one-shot retry covers that.
        // While frames are drawn, no timer runs.
        const bool drawable = video_.get_realized() && video_.get_mapped() && !video_.has_error();
        if (drawable) {
            if (render_watch_conn_.connected())
                render_watch_conn_.disconnect();
            video_.queue_render();
            return;
        }
        arm_render_recovery();
    });

    show_all();
    ensure_minimum_size();
    controls_revealer_.set_reveal_child(false);
    chip_revealer_.set_reveal_child(false);

    if (auto *popup = volume_.get_popup()) {
        popup->signal_map().connect([this] {
            volume_open_ = true;
            set_chrome_visible(true);
        });
        popup->signal_unmap().connect([this] {
            volume_open_ = false;
            schedule_hide();
        });
    }

    // create_core logs its own failure before this signal is connected.
    // A later GL failure is reported from init_gl through the signal above.
    if (!player_.ok()) {
        show_error(player_.init_error().empty() ? "Could not start mpv." : player_.init_error(), true);
    }

    on_player_state();
    force_wm_class();
    video_.grab_focus();
    signal_map().connect([this] {
        if (lunduke_video_debug())
            lv_log("ui ready\n");
    });
}

MainWindow::~MainWindow() {
    if (alive_)
        *alive_ = false;
    state_conn_.disconnect();
    frame_conn_.disconnect();
    hide_conn_.disconnect();
    render_watch_conn_.disconnect();
    recent_changed_conn_.disconnect();
    // Members are still alive and the GLArea is still realized. mpv's render
    // context has to be freed with that GL context current.
    video_.release_gl();
}

void MainWindow::build_ui() {
    empty_label_.set_markup("<span size='large'>Open a video</span>");
    empty_label_.set_halign(Gtk::ALIGN_CENTER);
    empty_label_.get_style_context()->add_class("dim-label");
    open_button_.set_label("Open");
    open_button_.set_halign(Gtk::ALIGN_CENTER);
    open_button_.signal_clicked().connect(sigc::mem_fun(*this, &MainWindow::choose_file));
    empty_box_.set_halign(Gtk::ALIGN_CENTER);
    empty_box_.set_valign(Gtk::ALIGN_CENTER);
    empty_box_.pack_start(empty_label_, Gtk::PACK_SHRINK);
    empty_box_.pack_start(open_button_, Gtk::PACK_SHRINK);
    empty_events_.add(empty_box_);
    // The theme background, not a custom color. Without it the event box is
    // transparent and the black GL view shows through the empty state.
    empty_events_.get_style_context()->add_class("background");
    {
        Gdk::RGBA bg;
        if (get_style_context()->lookup_color("theme_bg_color", bg))
            empty_events_.override_background_color(bg);
    }
    empty_events_.set_halign(Gtk::ALIGN_FILL);
    empty_events_.set_valign(Gtk::ALIGN_FILL);
    empty_events_.set_hexpand(true);
    empty_events_.set_vexpand(true);

    audio_icon_.set_from_icon_name("audio-x-generic-symbolic", Gtk::ICON_SIZE_DIALOG);
    audio_icon_.set_pixel_size(128);
    audio_title_.set_halign(Gtk::ALIGN_CENTER);
    audio_title_.set_ellipsize(Pango::ELLIPSIZE_END);
    audio_title_.set_max_width_chars(48);
    audio_title_.get_style_context()->add_class("dim-label");
    audio_box_.set_halign(Gtk::ALIGN_CENTER);
    audio_box_.set_valign(Gtk::ALIGN_CENTER);
    audio_box_.pack_start(audio_icon_, Gtk::PACK_SHRINK);
    audio_box_.pack_start(audio_title_, Gtk::PACK_SHRINK);
    audio_events_.add(audio_box_);
    audio_events_.get_style_context()->add_class("background");
    {
        Gdk::RGBA bg;
        if (get_style_context()->lookup_color("theme_bg_color", bg))
            audio_events_.override_background_color(bg);
    }
    audio_events_.set_halign(Gtk::ALIGN_FILL);
    audio_events_.set_valign(Gtk::ALIGN_FILL);
    audio_events_.set_hexpand(true);
    audio_events_.set_vexpand(true);
    audio_events_.hide();

    chip_label_.set_ellipsize(Pango::ELLIPSIZE_END);
    chip_label_.set_max_width_chars(48);
    chip_events_.add(chip_label_);
    chip_events_.get_style_context()->add_class("lv-chip");
    chip_events_.add_events(Gdk::ENTER_NOTIFY_MASK | Gdk::LEAVE_NOTIFY_MASK | Gdk::POINTER_MOTION_MASK);
    chip_revealer_.add(chip_events_);
    chip_revealer_.set_transition_type(Gtk::REVEALER_TRANSITION_TYPE_CROSSFADE);
    chip_revealer_.set_transition_duration(200);
    chip_revealer_.set_halign(Gtk::ALIGN_START);
    chip_revealer_.set_valign(Gtk::ALIGN_START);
    chip_revealer_.set_margin_start(12);
    chip_revealer_.set_margin_top(12);

    play_image_.set_from_icon_name("media-playback-start-symbolic", Gtk::ICON_SIZE_BUTTON);
    play_button_.set_image(play_image_);
    play_button_.set_always_show_image(true);
    play_button_.set_relief(Gtk::RELIEF_NONE);
    play_button_.set_can_focus(false);
    play_button_.set_tooltip_text("Play");
    play_button_.signal_clicked().connect(sigc::mem_fun(*this, &MainWindow::toggle_pause));

    seek_.set_range(0, 1);
    seek_.set_increments(1, 5);
    seek_.set_draw_value(false);
    seek_.set_hexpand(true);
    seek_.set_can_focus(false);
    seek_.set_sensitive(false);
    seek_.set_tooltip_text("Seek");
    seek_.add_events(Gdk::BUTTON_PRESS_MASK | Gdk::BUTTON_RELEASE_MASK);
    // GtkRange's own press handler consumes the event, so a handler connected
    // after it never runs and the drag stays on exact seeks. Run first.
    seek_.signal_button_press_event().connect(
        [this](GdkEventButton *event) {
            if (event && event->button == GDK_BUTTON_PRIMARY)
                seek_held_ = true;
            return false;
        },
        false);
    seek_.signal_button_release_event().connect(
        [this](GdkEventButton *event) {
            if (event && event->button == GDK_BUTTON_PRIMARY)
                end_seek_drag();
            return false;
        },
        false);
    seek_.signal_grab_broken_event().connect([this](GdkEventGrabBroken *) {
        end_seek_drag();
        return false;
    });
    seek_.signal_value_changed().connect([this] {
        if (updating_ui_ || !have_file_)
            return;
        // Keyframes while the thumb is held. Anything else (release is separate,
        // and a scroll that is not a drag) uses an exact seek.
        player_.seek_absolute(seek_.get_value(), seek_held_);
        // Playback updates the label about once a second. The thumb still
        // follows the pointer, and the clock follows the thumb.
        if (seek_held_) {
            const std::string text =
                format_time(seek_.get_value()) + " / " + format_time(player_.duration());
            if (text != time_overlay_text_) {
                time_overlay_text_ = text;
                time_label_.set_text(time_overlay_text_);
            }
        }
    });

    time_label_.set_text("0:00 / 0:00");
    // "00:00:00 / 00:00:00" is 17 characters. 14 clips the hour field.
    time_label_.set_width_chars(17);
    time_label_.set_xalign(1.f);
    time_label_.get_style_context()->add_class("lv-time");

    volume_.set_can_focus(false);
    volume_.set_tooltip_text("Volume");
    volume_.set_value(100);
    volume_.signal_value_changed().connect([this](double value) {
        if (updating_ui_)
            return;
        player_.set_volume(value);
        if (player_.muted())
            player_.set_muted(false);
    });

    fullscreen_image_.set_from_icon_name("view-fullscreen-symbolic", Gtk::ICON_SIZE_BUTTON);
    fullscreen_button_.set_image(fullscreen_image_);
    fullscreen_button_.set_always_show_image(true);
    fullscreen_button_.set_relief(Gtk::RELIEF_NONE);
    fullscreen_button_.set_can_focus(false);
    fullscreen_button_.set_tooltip_text("Fullscreen");
    fullscreen_button_.signal_clicked().connect(sigc::mem_fun(*this, &MainWindow::toggle_fullscreen));

    controls_.pack_start(play_button_, Gtk::PACK_SHRINK);
    controls_.pack_start(seek_, Gtk::PACK_EXPAND_WIDGET);
    controls_.pack_start(time_label_, Gtk::PACK_SHRINK);
    controls_.pack_start(volume_, Gtk::PACK_SHRINK);
    controls_.pack_start(fullscreen_button_, Gtk::PACK_SHRINK);
    controls_events_.add(controls_);
    controls_events_.get_style_context()->add_class("lv-overlay");
    controls_events_.add_events(Gdk::ENTER_NOTIFY_MASK | Gdk::LEAVE_NOTIFY_MASK |
                                Gdk::POINTER_MOTION_MASK);
    controls_revealer_.add(controls_events_);
    controls_revealer_.set_transition_type(Gtk::REVEALER_TRANSITION_TYPE_CROSSFADE);
    controls_revealer_.set_transition_duration(200);
    controls_revealer_.set_halign(Gtk::ALIGN_FILL);
    controls_revealer_.set_valign(Gtk::ALIGN_END);
    controls_revealer_.set_margin_start(12);
    controls_revealer_.set_margin_end(12);
    controls_revealer_.set_margin_bottom(12);

    controls_revealer_.property_child_revealed().signal_changed().connect(
        sigc::mem_fun(*this, &MainWindow::sync_cursor));
    controls_events_.signal_size_allocate().connect([this](Gtk::Allocation &) { apply_subtitle_margin(); });
    video_.signal_size_allocate().connect([this](Gtk::Allocation &) { apply_subtitle_margin(); });
    video_.property_scale_factor().signal_changed().connect(sigc::mem_fun(*this, &MainWindow::apply_subtitle_margin));

    overlay_.add(video_);
    overlay_.add_overlay(empty_events_);
    overlay_.add_overlay(audio_events_);
    overlay_.add_overlay(chip_revealer_);
    overlay_.add_overlay(controls_revealer_);
    add(overlay_);

    video_.signal_button_press_event().connect(sigc::mem_fun(*this, &MainWindow::on_video_button));
    empty_events_.signal_button_press_event().connect(sigc::mem_fun(*this, &MainWindow::on_video_button));
    audio_events_.signal_button_press_event().connect(sigc::mem_fun(*this, &MainWindow::on_video_button));
    signal_motion_notify_event().connect(sigc::mem_fun(*this, &MainWindow::on_pointer_motion));
    video_.signal_motion_notify_event().connect(sigc::mem_fun(*this, &MainWindow::on_pointer_motion));
    empty_events_.signal_motion_notify_event().connect(sigc::mem_fun(*this, &MainWindow::on_pointer_motion));
    audio_events_.signal_motion_notify_event().connect(sigc::mem_fun(*this, &MainWindow::on_pointer_motion));
    controls_events_.signal_motion_notify_event().connect(sigc::mem_fun(*this, &MainWindow::on_pointer_motion));
    chip_events_.signal_motion_notify_event().connect(sigc::mem_fun(*this, &MainWindow::on_pointer_motion));
    controls_events_.signal_enter_notify_event().connect(
        sigc::bind(sigc::mem_fun(*this, &MainWindow::on_chrome_crossing), true));
    controls_events_.signal_leave_notify_event().connect(
        sigc::bind(sigc::mem_fun(*this, &MainWindow::on_chrome_crossing), false));
    chip_events_.signal_enter_notify_event().connect(
        sigc::bind(sigc::mem_fun(*this, &MainWindow::on_chrome_crossing), true));
    chip_events_.signal_leave_notify_event().connect(
        sigc::bind(sigc::mem_fun(*this, &MainWindow::on_chrome_crossing), false));

    enable_drop(*this);
    enable_drop(video_);
    enable_drop(empty_events_);
    enable_drop(audio_events_);
}

void MainWindow::build_menu() {
    open_item_.signal_activate().connect(sigc::mem_fun(*this, &MainWindow::choose_file));
    play_item_.signal_activate().connect(sigc::mem_fun(*this, &MainWindow::toggle_pause));
    next_item_.signal_activate().connect(sigc::mem_fun(*this, &MainWindow::playlist_next));
    prev_item_.signal_activate().connect(sigc::mem_fun(*this, &MainWindow::playlist_prev));
    fullscreen_item_.signal_activate().connect(sigc::mem_fun(*this, &MainWindow::toggle_fullscreen));
    auto bind_effect = [this](Gtk::RadioMenuItem &item, VideoEffect effect) {
        item.signal_toggled().connect([this, &item, effect] {
            // Toggled fires for the item turning off and the one turning on.
            if (rebuilding_menu_ || !item.get_active() || effect == effect_)
                return;
            apply_video_effect(effect, std::max(1, video_.get_scale_factor()), true);
        });
    };
    bind_effect(effect_none_, VideoEffect::Off);
    bind_effect(effect_bw_, VideoEffect::Bw);
    bind_effect(effect_color_, VideoEffect::Color);
    bind_effect(effect_vhs_, VideoEffect::Vhs);
    effect_menu_.append(effect_none_);
    effect_menu_.append(effect_bw_);
    effect_menu_.append(effect_color_);
    effect_menu_.append(effect_vhs_);
    effect_item_.set_submenu(effect_menu_);
    load_sub_item_.signal_activate().connect(sigc::mem_fun(*this, &MainWindow::choose_subtitle));
    ontop_item_.signal_toggled().connect(sigc::mem_fun(*this, &MainWindow::toggle_on_top));
    about_item_.signal_activate().connect(sigc::mem_fun(*this, &MainWindow::show_about));
    quit_item_.signal_activate().connect(sigc::mem_fun(*this, &MainWindow::quit));

    recent_item_.set_submenu(recent_menu_);
    subtitle_item_.set_submenu(subtitle_menu_);
    audio_item_.set_submenu(audio_menu_);

    menu_.append(open_item_);
    menu_.append(recent_item_);
    menu_.append(sep_file_);
    menu_.append(play_item_);
    menu_.append(next_item_);
    menu_.append(prev_item_);
    menu_.append(fullscreen_item_);
    menu_.append(effect_item_);
    menu_.append(sep_playback_);
    menu_.append(subtitle_item_);
    menu_.append(audio_item_);
    menu_.append(load_sub_item_);
    menu_.append(sep_tracks_);
    menu_.append(ontop_item_);
    menu_.append(sep_window_);
    menu_.append(about_item_);
    menu_.append(quit_item_);
    menu_.attach_to_widget(*this);
    menu_.signal_hide().connect([this] {
        menu_open_ = false;
        schedule_hide();
    });
    // The recent list is built the first time the submenu opens, then kept
    // until the recent manager reports a change.
    recent_item_.signal_select().connect(sigc::mem_fun(*this, &MainWindow::ensure_recent_menu));
}

void MainWindow::load_css() {
    auto provider = Gtk::CssProvider::create();
    try {
        provider->load_from_data(kOverlayCss);
    } catch (const Glib::Error &error) {
        lv_log("lunduke-video: css: %s\n", error.what().c_str());
        return;
    }
    auto screen = Gdk::Screen::get_default();
    if (!screen)
        return;
    Gtk::StyleContext::add_provider_for_screen(screen, provider,
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
}

void MainWindow::add_player_actions() {
    auto add = [this](const char *name, void (MainWindow::*method)()) {
        auto action = Gio::SimpleAction::create(name);
        action->signal_activate().connect([this, method](const Glib::VariantBase &) { (this->*method)(); });
        add_action(action);
    };
    add("open", &MainWindow::choose_file);
    add("play-pause", &MainWindow::toggle_pause);
    add("mute", &MainWindow::toggle_mute);
    add("fullscreen", &MainWindow::toggle_fullscreen);
    add("leave-fullscreen", &MainWindow::leave_fullscreen);
    add("quit", &MainWindow::quit);

    next_action_ = Gio::SimpleAction::create("playlist-next");
    next_action_->signal_activate().connect([this](const Glib::VariantBase &) { playlist_next(); });
    add_action(next_action_);
    prev_action_ = Gio::SimpleAction::create("playlist-prev");
    prev_action_->signal_activate().connect([this](const Glib::VariantBase &) { playlist_prev(); });
    add_action(prev_action_);

    auto back = Gio::SimpleAction::create("seek-back");
    back->signal_activate().connect([this](const Glib::VariantBase &) { seek_by(-5); });
    add_action(back);
    auto forward = Gio::SimpleAction::create("seek-forward");
    forward->signal_activate().connect([this](const Glib::VariantBase &) { seek_by(5); });
    add_action(forward);
    auto up = Gio::SimpleAction::create("volume-up");
    up->signal_activate().connect([this](const Glib::VariantBase &) { volume_by(5); });
    add_action(up);
    auto down = Gio::SimpleAction::create("volume-down");
    down->signal_activate().connect([this](const Glib::VariantBase &) { volume_by(-5); });
    add_action(down);
}

void MainWindow::enable_drop(Gtk::Widget &widget) {
    std::vector<Gtk::TargetEntry> targets;
    targets.emplace_back("text/uri-list", Gtk::TargetFlags(0), 0);
    widget.drag_dest_set(targets, Gtk::DEST_DEFAULT_ALL, Gdk::ACTION_COPY);
    widget.signal_drag_data_received().connect(sigc::mem_fun(*this, &MainWindow::on_drag_data));
}

namespace {

// GTK builds a 10x10 group-leader window during init, before the program
// class can be forced to lowercase. Point every one of our top-level windows
// at lunduke-video so StartupWMClass matches.
void force_wm_class() {
    GdkDisplay *gdisplay = gdk_display_get_default();
    if (!gdisplay || !GDK_IS_X11_DISPLAY(gdisplay))
        return;
    Display *display = gdk_x11_display_get_xdisplay(gdisplay);
    Window root = DefaultRootWindow(display);
    Window parent = 0;
    Window *children = nullptr;
    unsigned count = 0;
    if (!XQueryTree(display, root, &root, &parent, &children, &count))
        return;
    char name[] = "lunduke-video";
    XClassHint hint;
    hint.res_name = name;
    hint.res_class = name;
    for (unsigned i = 0; i < count; ++i) {
        XClassHint current{};
        if (!XGetClassHint(display, children[i], &current))
            continue;
        const bool ours =
            (current.res_name && std::strcmp(current.res_name, "lunduke-video") == 0) ||
            (current.res_class && std::strcmp(current.res_class, "Lunduke-video") == 0) ||
            (current.res_class && std::strcmp(current.res_class, "lunduke-video") == 0);
        if (ours)
            XSetClassHint(display, children[i], &hint);
        if (current.res_name)
            XFree(current.res_name);
        if (current.res_class)
            XFree(current.res_class);
    }
    if (children)
        XFree(children);
}

}  // namespace

void MainWindow::open_path(const std::string &input) {
    open_inputs({input}, Glib::get_current_dir());
}

void MainWindow::open_inputs(const std::vector<std::string> &inputs, const std::string &cwd) {
    if (!player_.ok()) {
        show_error(player_.init_error().empty() ? "Could not start mpv." : player_.init_error(), true);
        return;
    }
    if (player_.video_blocked()) {
        show_error(player_.video_block_reason().empty() ? "OpenGL is not available."
                                                        : player_.video_block_reason(),
                   true);
        return;
    }

    std::vector<std::string> targets;
    for (const std::string &input : inputs) {
        const ResolvedMedia media = resolve_media(input, cwd);
        if (!media.ok) {
            if (!media.error.empty())
                show_error(media.error);
            continue;
        }
        targets.push_back(media.target);
        if (!media.local_path.empty())
            last_local_folder_ = Glib::path_get_dirname(media.local_path);
    }
    if (targets.empty())
        return;

    opened_path_ = targets.front();
    const bool remote = looks_like_uri(opened_path_);
    const auto base = media_display_name(opened_path_, remote);
    set_title(base + " — Lunduke Video");
    chip_label_.set_text(base);
    audio_title_.set_text(base);
    shown_base_ = base;
    // Recent is updated from the file-loaded event, not from the request.
    // A corrupt or missing file must not be listed.
    player_.load_playlist(targets);
    present();
}

void MainWindow::on_player_state() {
    if (player_.take_effect_failure()) {
        // The shader did not load. This session plays with no effect. A choice
        // that has not been confirmed is dropped, so a broken effect is not
        // saved over the previous one.
        save_when_ready_ = false;
        effect_ = VideoEffect::Off;
        sync_effect_menu();
    }
    const bool had = have_file_;
    const bool was_paused = was_paused_;
    const PlaybackSurface surface = playback_surface(player_.opening(), player_.has_file());
    // Opening wins over a file that is still on screen, so a slow URL replaces
    // the old title and the frozen frame instead of sitting at 0:00.
    have_file_ = surface == PlaybackSurface::Playing;
    was_paused_ = player_.paused();

    if (surface == PlaybackSurface::Opening) {
        empty_events_.show();
        audio_events_.hide();
        std::string path = player_.requested_path();
        if (path.empty())
            path = opened_path_;
        const bool remote = looks_like_uri(path);
        const auto base = path.empty() ? std::string("…") : media_display_name(path, remote);
        show_opening(base);
        if (base != shown_base_) {
            shown_base_ = base;
            set_title(base + " — Lunduke Video");
            chip_label_.set_text(base);
            audio_title_.set_text(base);
        }
        set_chrome_visible(false);
        if (hide_conn_.connected())
            hide_conn_.disconnect();
    } else if (have_file_) {
        // The opening label must be painted again on the next open. Leaving
        // the flag set made a later open look unchanged.
        empty_is_opening_ = false;
        opening_label_.clear();
        empty_events_.hide();
        std::string path = player_.media_path();
        if (path.empty())
            path = opened_path_;
        if (!path.empty()) {
            opened_path_ = path;
            const bool remote = looks_like_uri(path);
            const auto base = media_display_name(path, remote);
            if (!remote)
                last_local_folder_ = Glib::path_get_dirname(path);
            if (base != shown_base_) {
                shown_base_ = base;
                set_title(base + " — Lunduke Video");
                chip_label_.set_text(base);
                audio_title_.set_text(base);
            }
            if (!remote && player_.loaded_serial() != remembered_serial_) {
                remembered_serial_ = player_.loaded_serial();
                remember_recent(path);
            }
        } else if (!player_.media_title().empty()) {
            std::string title = player_.media_title();
            if (!g_utf8_validate(title.c_str(), static_cast<gssize>(title.size()), nullptr)) {
                gchar *fixed = g_utf8_make_valid(title.c_str(), static_cast<gssize>(title.size()));
                if (fixed) {
                    title = fixed;
                    g_free(fixed);
                }
            }
            if (title != shown_base_) {
                shown_base_ = title;
                set_title(title + " — Lunduke Video");
                chip_label_.set_text(title);
                audio_title_.set_text(title);
            }
        }
        if (player_.has_video())
            audio_events_.hide();
        else
            audio_events_.show();
        if (!had || (!player_.paused() && was_paused)) {
            set_chrome_visible(true);
            schedule_hide();
        }
    } else {
        empty_events_.show();
        audio_events_.hide();
        show_empty_screen();
        set_title("Lunduke Video");
        shown_base_.clear();
        set_chrome_visible(false);
        if (hide_conn_.connected())
            hide_conn_.disconnect();
    }

    if (have_file_ && player_.paused()) {
        set_chrome_visible(true);
        if (hide_conn_.connected())
            hide_conn_.disconnect();
    } else if (have_file_ && was_paused && !player_.paused()) {
        schedule_hide();
    }

    update_transport();
    sync_playlist_actions();
    apply_subtitle_margin();

    if (lunduke_video_debug()) {
        lv_log("state has=%d pause=%d pos=%.3f dur=%.3f vol=%.1f mute=%d video=%d playlist=%d draws=%d\n",
               have_file_ ? 1 : 0, player_.paused() ? 1 : 0, player_.position(), player_.duration(),
               player_.volume(), player_.muted() ? 1 : 0, player_.has_video() ? 1 : 0, player_.playlist_count(),
               player_.render_count());
    }

    const std::string error = player_.take_error();
    if (!error.empty())
        show_error(error, true);
}

void MainWindow::sync_fullscreen_item() {
    if (fullscreen_menu_valid_ && fullscreen_menu_state_ == fullscreen_)
        return;
    fullscreen_menu_valid_ = true;
    fullscreen_menu_state_ = fullscreen_;
    fullscreen_item_.set_label(fullscreen_ ? "Leave _Fullscreen" : "_Fullscreen");
    fullscreen_item_.set_use_underline(true);
}

std::vector<std::string> MainWindow::shader_warm_paths() const {
    const int scale = std::max(1, video_.get_scale_factor());
    std::vector<std::string> paths;
    for (const VideoEffect effect : {VideoEffect::Bw, VideoEffect::Color, VideoEffect::Vhs}) {
        const std::string path = shader_file_for(effect, scale);
        if (!path.empty())
            paths.push_back(path);
    }
    return paths;
}

void MainWindow::on_effects_idle() {
    if (effects_idle_scheduled_)
        return;
    effects_idle_scheduled_ = true;
    auto alive = alive_;
    Glib::signal_idle().connect_once([this, alive] {
        effects_idle_scheduled_ = false;
        if (!alive || !*alive)
            return;
        if (player_.take_shader_confirm() && save_when_ready_ && effect_ == save_target_) {
            save_when_ready_ = false;
            remember_effect();
        }
        if (!video_.get_realized() || video_.has_error() || !player_.has_file())
            return;
        // The compiler runs on this thread, at the size of this picture.
        // A compile at another size does not make a switch at this size cheap.
        video_.make_current();
        const int scale = std::max(1, video_.get_scale_factor());
        const int width = std::max(0, video_.get_allocated_width()) * scale;
        const int height = std::max(0, video_.get_allocated_height()) * scale;
        player_.warm_shaders(shader_warm_paths(), width, height);
    });
}

std::string MainWindow::effect_state_path() const {
    return Glib::build_filename(Glib::get_user_data_dir(), "lunduke-video", "state");
}

void MainWindow::load_video_effect_choice(const std::string &launch_effect) {
    const VideoEffect saved = load_video_effect(effect_state_path());
    effect_ = saved;
    if (launch_effect.empty())
        return;
    VideoEffect parsed = VideoEffect::Off;
    if (!parse_video_effect(launch_effect, parsed))
        return;
    save_effect_ = parsed != saved;
    effect_ = parsed;
}

void MainWindow::set_video_effect_id(const std::string &id) {
    VideoEffect effect = VideoEffect::Off;
    if (!parse_video_effect(id, effect))
        return;
    apply_video_effect(effect, std::max(1, video_.get_scale_factor()), true);
}

void MainWindow::on_before_gl(int scale) {
    const bool save = save_effect_;
    save_effect_ = false;
    // Runs inside init_gl, before the render context exists. apply sees
    // gl_ready() false and only records the shader path.
    apply_video_effect(effect_, scale, save);
}

std::string MainWindow::shader_file_for(VideoEffect effect, int scale) const {
    const std::string dir = video_effect_shader_dir(std::getenv("LUNDUKE_VIDEO_SHADER_DIR"), LUNDUKE_VIDEO_SHADER_DIR);
    const std::string installed = video_effect_shader_path(dir, effect);
    if (installed.empty())
        return {};
    struct stat st {};
    if (stat(installed.c_str(), &st) != 0 || !S_ISREG(st.st_mode))
        return {};
    if (scale <= 1)
        return installed;
    std::ifstream in(installed);
    if (!in)
        return installed;
    std::string source((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const std::string scaled = shader_source_for_scale(source, scale);
    if (scaled == source)
        return installed;
    const std::string cache = Glib::build_filename(Glib::get_user_cache_dir(), "lunduke-video");
    if (g_mkdir_with_parents(cache.c_str(), 0700) != 0)
        return installed;
    const std::string out_path =
        Glib::build_filename(cache, std::string(video_effect_id(effect)) + "-x" + std::to_string(scale) + ".glsl");
    const std::string tmp = out_path + ".tmp";
    {
        std::ofstream out(tmp, std::ios::trunc);
        if (!out)
            return installed;
        out << scaled;
        if (!out.good())
            return installed;
    }
    if (rename(tmp.c_str(), out_path.c_str()) != 0)
        return installed;
    return out_path;
}

void MainWindow::sync_effect_menu() {
    rebuilding_menu_ = true;
    effect_none_.set_active(effect_ == VideoEffect::Off);
    effect_bw_.set_active(effect_ == VideoEffect::Bw);
    effect_color_.set_active(effect_ == VideoEffect::Color);
    effect_vhs_.set_active(effect_ == VideoEffect::Vhs);
    rebuilding_menu_ = false;
}

void MainWindow::remember_effect() {
    if (save_video_effect(effect_state_path(), effect_))
        return;
    if (effect_save_logged_)
        return;
    effect_save_logged_ = true;
    lv_log("lunduke-video: could not save the video effect\n");
}

void MainWindow::apply_video_effect(VideoEffect effect, int scale, bool persist) {
    if (scale < 1)
        scale = 1;
    const bool changed = effect != effect_ || scale != applied_scale_;
    effect_ = effect;
    applied_scale_ = scale;
    if (changed)
        sync_effect_menu();

    std::vector<std::string> paths;
    bool failed = false;
    if (effect != VideoEffect::Off) {
        std::string path = shader_file_for(effect, scale);
        if (path.empty()) {
            if (!effect_fail_logged_) {
                effect_fail_logged_ = true;
                lv_log("lunduke-video: video effect shader for %s is missing; using no effect for this session\n",
                       video_effect_id(effect));
            }
            effect_ = VideoEffect::Off;
            sync_effect_menu();
            failed = true;
        } else {
            effect_fail_logged_ = false;
            paths.push_back(std::move(path));
        }
    }
    player_.set_pending_shaders(paths);
    // gpu-dumb-mode changes on the live context. Rebuilding it drops the
    // video track on libmpv 0.40 and blacks the picture out.
    if (player_.gl_ready() && (changed || failed))
        player_.apply_shaders();
    if (failed)
        save_when_ready_ = false;
    else if (persist && effect_ == VideoEffect::Off) {
        save_when_ready_ = false;
        remember_effect();
    } else if (persist) {
        // The compile happens later, inside the render. Write the file only
        // after a frame has been drawn with this shader.
        save_when_ready_ = true;
        save_target_ = effect_;
    }
}

bool MainWindow::on_configure_event(GdkEventConfigure *event) {
    const int scale = std::max(1, video_.get_scale_factor());
    if (player_.gl_ready() && scale != applied_scale_)
        apply_video_effect(effect_, scale, false);
    return Gtk::ApplicationWindow::on_configure_event(event);
}

void MainWindow::show_opening(const std::string &base) {
    if (!opening_label_needs_update(empty_is_opening_, opening_label_, base))
        return;
    empty_is_opening_ = true;
    opening_label_ = base;
    empty_label_.set_markup("<span size='large'>" + Glib::Markup::escape_text("Opening " + base + "…") +
                            "</span>");
}

void MainWindow::show_empty_screen() {
    if (!empty_is_opening_ && opening_label_.empty() && empty_label_.get_text() == "Open a video")
        return;
    empty_is_opening_ = false;
    opening_label_.clear();
    empty_label_.set_markup("<span size='large'>Open a video</span>");
}

void MainWindow::arm_render_recovery() {
    if (render_watch_conn_.connected())
        return;
    const bool drawable = video_.get_realized() && video_.get_mapped() && !video_.has_error();
    if (!render_recovery_needed(have_file_, player_.paused(), player_.video_blocked(), drawable))
        return;
    render_watch_conn_ = Glib::signal_timeout().connect(
        [this] {
            const bool can_draw = video_.get_realized() && video_.get_mapped() && !video_.has_error();
            if (can_draw && have_file_ && !player_.paused() && !player_.video_blocked())
                video_.queue_render();
            return false;
        },
        kRenderRecoveryMs);
}

bool MainWindow::playback_target_focused() const {
    const Gtk::Widget *focus = get_focus();
    return focus == nullptr || focus == this || focus == &video_;
}

void MainWindow::end_seek_drag() {
    const bool held = seek_held_;
    seek_held_ = false;
    if (held && !updating_ui_ && have_file_)
        player_.seek_absolute(seek_.get_value(), false);
}

void MainWindow::update_transport() {
    const bool show_play = !have_file_ || player_.paused();
    const TransportChromeUpdate chrome = plan_transport_chrome(play_chrome_, show_play, chrome_visible_);
    if (chrome.set_icon) {
        play_image_.set_from_icon_name(show_play ? "media-playback-start-symbolic"
                                                 : "media-playback-pause-symbolic",
                                       Gtk::ICON_SIZE_BUTTON);
    }
    if (chrome.set_label) {
        play_item_.set_label(show_play ? "_Play" : "_Pause");
        play_item_.set_use_underline(true);
    }
    if (chrome.set_tooltip)
        play_button_.set_tooltip_text(show_play ? "Play" : "Pause");
    sync_fullscreen_item();

    const double duration = player_.duration();
    const double position = std::clamp(player_.position(), 0.0, duration > 0 ? duration : 0.0);
    const double shown = seek_held_ ? seek_.get_value() : position;
    const std::string time_text = format_time(shown) + " / " + format_time(duration);
    const bool time_changed = time_text != time_overlay_text_;
    if (time_changed)
        time_overlay_text_ = time_text;
    if (take_overlay_label_update(chrome_visible_, time_overlay_dirty_, time_changed))
        time_label_.set_text(time_overlay_text_);

    updating_ui_ = true;
    const double upper = duration > 0 ? duration : 1;
    if (std::abs(seek_.get_adjustment()->get_upper() - upper) > 0.05)
        seek_.set_range(0, upper);
    // Held means the pointer button is down, not a timer. Keyboard seeks still
    // use the short block so a time-pos event cannot snap the thumb back.
    if (!seek_held_ && g_get_monotonic_time() >= seek_block_until_)
        seek_.set_value(duration > 0 ? position : 0);
    seek_.set_sensitive(have_file_ && duration > 0);

    const double shown_volume = player_.muted() ? 0 : player_.volume();
    if (std::abs(volume_.get_value() - shown_volume) > 0.5)
        volume_.set_value(std::clamp(shown_volume, 0.0, 100.0));
    updating_ui_ = false;
}

void MainWindow::on_drag_data(const Glib::RefPtr<Gdk::DragContext> &, int, int,
                              const Gtk::SelectionData &data, guint, guint) {
    const auto uris = data.get_uris();
    if (uris.empty())
        return;
    std::vector<std::string> inputs;
    inputs.reserve(uris.size());
    for (const auto &uri : uris) {
        if (!uri.empty())
            inputs.emplace_back(uri);
    }
    if (!inputs.empty())
        open_inputs(inputs, Glib::get_current_dir());
}

bool MainWindow::on_video_button(GdkEventButton *event) {
    if (!event)
        return false;
    if (event->type == GDK_BUTTON_PRESS && event->button == 3) {
        show_context_menu(reinterpret_cast<GdkEvent *>(event));
        return true;
    }
    if (event->type == GDK_2BUTTON_PRESS && event->button == 1) {
        toggle_fullscreen();
        return true;
    }
    return false;
}

bool MainWindow::on_pointer_motion(GdkEventMotion *) {
    if (!have_file_)
        return false;
    set_chrome_visible(true);
    schedule_hide();
    return false;
}

bool MainWindow::on_chrome_crossing(GdkEventCrossing *event, bool entering) {
    if (event && event->detail == GDK_NOTIFY_INFERIOR)
        return false;
    pointer_over_chrome_ = entering;
    if (entering && have_file_)
        set_chrome_visible(true);
    else
        schedule_hide();
    return false;
}

void MainWindow::choose_file() {
    Gtk::FileChooserDialog dialog(*this, "Open Media File", Gtk::FILE_CHOOSER_ACTION_OPEN);
    dialog.add_button("_Cancel", Gtk::RESPONSE_CANCEL);
    dialog.add_button("_Open", Gtk::RESPONSE_ACCEPT);
    dialog.set_default_response(Gtk::RESPONSE_ACCEPT);

    auto videos = Gtk::FileFilter::create();
    videos->set_name("Media files");
    const char *mimes[] = {"video/mp4",       "video/webm",      "video/x-matroska", "video/ogg",
                           "video/x-msvideo", "video/quicktime", "video/mpeg",       "video/x-flv",
                           "video/x-ms-wmv",  "video/3gpp",      "video/3gpp2",      "video/mp2t",
                           "video/x-m4v",     "video/x-ogm+ogg", "audio/mpeg",       "audio/mp4",
                           "audio/x-m4a",     "audio/aac",       "audio/flac",       "audio/x-flac",
                           "audio/ogg",       "audio/vorbis",    "audio/x-vorbis+ogg", "audio/opus",
                           "audio/x-opus+ogg", "audio/wav",      "audio/x-wav",      "audio/webm",
                           "audio/x-ms-wma",  "audio/x-matroska"};
    for (const char *mime : mimes)
        videos->add_mime_type(mime);
    const char *patterns[] = {"*.mp4", "*.m4v", "*.mkv",  "*.webm", "*.avi", "*.mov",
                              "*.ogv", "*.ogg", "*.mpg", "*.mpeg", "*.wmv", "*.flv",
                              "*.ts",  "*.m2ts", "*.3gp", "*.mp3", "*.m4a", "*.aac",
                              "*.flac", "*.wav", "*.wma", "*.opus", "*.oga", "*.mka"};
    for (const char *pattern : patterns)
        videos->add_pattern(pattern);
    dialog.add_filter(videos);

    auto all = Gtk::FileFilter::create();
    all->set_name("All files");
    all->add_pattern("*");
    dialog.add_filter(all);

    set_dialog_folder(dialog);
    if (dialog.run() == Gtk::RESPONSE_ACCEPT)
        open_path(dialog.get_filename());
}

void MainWindow::choose_subtitle() {
    if (!have_file_)
        return;
    Gtk::FileChooserDialog dialog(*this, "Load Subtitle File", Gtk::FILE_CHOOSER_ACTION_OPEN);
    dialog.add_button("_Cancel", Gtk::RESPONSE_CANCEL);
    dialog.add_button("_Open", Gtk::RESPONSE_ACCEPT);
    dialog.set_default_response(Gtk::RESPONSE_ACCEPT);
    auto filter = Gtk::FileFilter::create();
    filter->set_name("Subtitle files");
    const char *patterns[] = {"*.srt", "*.ass", "*.ssa", "*.vtt", "*.sub"};
    for (const char *pattern : patterns)
        filter->add_pattern(pattern);
    dialog.add_filter(filter);
    auto all = Gtk::FileFilter::create();
    all->set_name("All files");
    all->add_pattern("*");
    dialog.add_filter(all);
    set_dialog_folder(dialog);
    if (dialog.run() == Gtk::RESPONSE_ACCEPT)
        player_.load_subtitle(dialog.get_filename());
}

void MainWindow::toggle_fullscreen() {
    if (fullscreen_)
        unfullscreen();
    else
        fullscreen();
}

void MainWindow::leave_fullscreen() {
    if (fullscreen_)
        unfullscreen();
}

void MainWindow::toggle_pause() {
    player_.toggle_pause();
}

void MainWindow::playlist_next() {
    player_.playlist_next();
}

void MainWindow::playlist_prev() {
    player_.playlist_prev();
}

void MainWindow::seek_by(double seconds) {
    if (!have_file_)
        return;
    seek_block_until_ = g_get_monotonic_time() + kSeekBlockUs;
    player_.seek_relative(seconds);
    set_chrome_visible(true);
    schedule_hide();
}

void MainWindow::volume_by(double delta) {
    const double next = std::clamp(player_.volume() + delta, 0.0, 100.0);
    player_.set_volume(next);
    if (player_.muted())
        player_.set_muted(false);
    if (have_file_) {
        set_chrome_visible(true);
        schedule_hide();
    }
}

void MainWindow::toggle_mute() {
    player_.toggle_mute();
    if (have_file_) {
        set_chrome_visible(true);
        schedule_hide();
    }
}

void MainWindow::toggle_on_top() {
    set_keep_above(ontop_item_.get_active());
}

void MainWindow::show_about() {
    Gtk::AboutDialog dialog;
    dialog.set_transient_for(*this);
    dialog.set_modal(true);
    dialog.set_program_name("Lunduke Video");
    dialog.set_version(LUNDUKE_VIDEO_VERSION);
    dialog.set_comments("A simple, light, fast video player for LCOS.");
    dialog.set_copyright("Copyright 2026 Bryan Lunduke");
    dialog.set_license_type(Gtk::LICENSE_GPL_3_0);
    dialog.set_website("https://lunduke.com");
    dialog.set_logo_icon_name("org.lunduke.LundukeVideo");
    dialog.run();
}

void MainWindow::quit() {
    close();
}

void MainWindow::show_context_menu(const GdkEvent *event) {
    rebuild_track_menus();
    menu_.show_all();
    menu_open_ = true;
    menu_.popup_at_pointer(event);
}

void MainWindow::clear_menu(Gtk::Menu &menu) {
    const auto children = menu.get_children();
    for (auto *child : children)
        menu.remove(*child);
}

void MainWindow::watch_recent_manager() {
    if (recent_watch_ready_ || !recent_files_store_writable())
        return;
    try {
        recent_changed_conn_ = Gtk::RecentManager::get_default()->signal_changed().connect([this] {
            recent_rows_valid_ = false;
            recent_menu_filled_ = false;
        });
        recent_watch_ready_ = true;
    } catch (const Glib::Error &) {
    }
}

void MainWindow::load_recent_rows() {
    recent_rows_.clear();
    // get_default() creates the recent-files directory and CRITICALS when it cannot.
    if (!recent_files_store_writable()) {
        recent_rows_valid_ = true;
        return;
    }
    std::vector<Glib::RefPtr<Gtk::RecentInfo>> recent;
    try {
        recent = Gtk::RecentManager::get_default()->get_items();
    } catch (const Glib::Error &) {
    }
    std::sort(recent.begin(), recent.end(), [](const auto &a, const auto &b) {
        return a->get_modified() > b->get_modified();
    });
    int shown = 0;
    for (const auto &info : recent) {
        if (shown >= 10)
            break;
        // A known type decides. The extension is used only when the bookmark
        // has no type or application/octet-stream. exists() stats the file,
        // so non-media entries are skipped before that.
        const bool media = recent_bookmark_is_media(info->get_mime_type(), info->get_uri());
        if (!media || !info->exists())
            continue;
        recent_rows_.push_back(RecentRow{info->get_uri(), info->get_display_name()});
        ++shown;
    }
    recent_rows_valid_ = true;
}

void MainWindow::fill_recent_menu() {
    clear_menu(recent_menu_);
    if (recent_rows_.empty()) {
        auto *none = Gtk::manage(new Gtk::MenuItem("No recent files"));
        none->set_sensitive(false);
        recent_menu_.append(*none);
        return;
    }
    for (const RecentRow &row : recent_rows_) {
        const std::string uri = row.uri;
        auto *item = Gtk::manage(new Gtk::MenuItem());
        auto *label = Gtk::manage(new Gtk::Label(row.label));
        label->set_halign(Gtk::ALIGN_START);
        label->set_xalign(0.f);
        label->set_ellipsize(Pango::ELLIPSIZE_MIDDLE);
        label->set_max_width_chars(48);
        item->add(*label);
        item->signal_activate().connect([this, uri] {
            if (rebuilding_menu_)
                return;
            try {
                auto file = Gio::File::create_for_uri(uri);
                const auto path = file->get_path();
                if (!path.empty())
                    open_path(path);
            } catch (const Glib::Error &) {
            }
        });
        recent_menu_.append(*item);
    }
}

void MainWindow::ensure_recent_menu() {
    watch_recent_manager();
    if (recent_rows_valid_ && recent_menu_filled_)
        return;
    if (!recent_rows_valid_)
        load_recent_rows();
    fill_recent_menu();
    recent_menu_.show_all();
    recent_menu_filled_ = true;
}

void MainWindow::rebuild_track_menus() {
    rebuilding_menu_ = true;

    auto fill_tracks = [this](Gtk::Menu &menu, const std::vector<Player::Track> &tracks, bool subtitles) {
        clear_menu(menu);
        if (tracks.empty()) {
            auto *none = Gtk::manage(new Gtk::MenuItem(subtitles ? "No subtitle tracks" : "No audio tracks"));
            none->set_sensitive(false);
            menu.append(*none);
            return;
        }
        Gtk::RadioMenuItem::Group group;
        if (subtitles) {
            bool any = false;
            for (const auto &track : tracks)
                any = any || track.selected;
            auto *off = Gtk::manage(new Gtk::RadioMenuItem(group, "None"));
            // Toggled fires for the item that is turning off as well as the
            // one that is turning on. Only the active item changes the track.
            off->signal_toggled().connect([this, off] {
                if (rebuilding_menu_ || !off->get_active())
                    return;
                player_.set_subtitle_track(0);
            });
            off->set_active(!any);
            menu.append(*off);
        }
        for (const auto &track : tracks) {
            auto *item = Gtk::manage(new Gtk::RadioMenuItem(group, track.describe()));
            const int id = track.id;
            item->signal_toggled().connect([this, item, id, subtitles] {
                if (rebuilding_menu_ || !item->get_active())
                    return;
                if (subtitles)
                    player_.set_subtitle_track(id);
                else
                    player_.set_audio_track(id);
            });
            item->set_active(track.selected);
            menu.append(*item);
        }
    };
    fill_tracks(subtitle_menu_, player_.subtitle_tracks(), true);
    fill_tracks(audio_menu_, player_.audio_tracks(), false);

    play_item_.set_sensitive(have_file_);
    load_sub_item_.set_sensitive(have_file_);
    rebuilding_menu_ = false;
}

void MainWindow::show_error(const std::string &message, bool already_logged) {
    if (message.empty())
        return;
    // Player errors are already on stderr. Logging them here printed each one twice.
    if (!already_logged)
        lv_log("lunduke-video: %s\n", message.c_str());
    if (!errors_.push(message))
        return;
    schedule_error_dialog();
}

void MainWindow::schedule_error_dialog() {
    auto alive = alive_;
    Glib::signal_idle().connect_once([this, alive] {
        if (!alive || !*alive)
            return;
        present_error_dialog();
    });
}

void MainWindow::present_error_dialog() {
    const std::string text = errors_.take_for_dialog();
    if (text.empty())
        return;
    Gtk::MessageDialog dialog(*this, text, false, Gtk::MESSAGE_ERROR, Gtk::BUTTONS_OK, true);
    dialog.run();
    if (errors_.dialog_closed())
        schedule_error_dialog();
}

void MainWindow::remember_recent(const std::string &path) {
    // Only a real local path. Called after mpv reports the file loaded.
    // Skip the recent manager entirely when its directory cannot be written.
    // Opening it is what prints the Gtk-CRITICAL about the recent-files dir.
    // The type check is asynchronous so a slow mount cannot stall the UI.
    if (path.empty() || path == last_recent_path_ || path == recent_query_path_ || looks_like_uri(path))
        return;
    if (!recent_files_store_writable())
        return;
    recent_query_path_ = path;
    auto file = Gio::File::create_for_path(path);
    auto alive = alive_;
    file->query_info_async(
        [this, alive, path, file](Glib::RefPtr<Gio::AsyncResult> &result) {
            if (!alive || !*alive)
                return;
            if (recent_query_path_ == path)
                recent_query_path_.clear();
            try {
                auto info = file->query_info_finish(result);
                if (!info || info->get_file_type() != Gio::FILE_TYPE_REGULAR)
                    return;
                if (path == last_recent_path_)
                    return;
                const auto uri = Glib::filename_to_uri(path);
                Gtk::RecentManager::Data data;
                data.app_name = "lunduke-video";
                data.app_exec = "lunduke-video %u";
                data.is_private = false;
                data.mime_type = info->get_content_type();
                auto manager = Gtk::RecentManager::get_default();
                if (data.mime_type.empty())
                    manager->add_item(uri);
                else
                    manager->add_item(uri, data);
                last_recent_path_ = path;
                recent_rows_valid_ = false;
                recent_menu_filled_ = false;
            } catch (const Glib::Error &) {
            }
        },
        std::string(G_FILE_ATTRIBUTE_STANDARD_TYPE) + "," + G_FILE_ATTRIBUTE_STANDARD_CONTENT_TYPE,
        Gio::FILE_QUERY_INFO_NONE);
}

void MainWindow::apply_subtitle_margin() {
    int margin = 0;
    if (have_file_ && chrome_visible_) {
        const int scale = std::max(1, video_.get_scale_factor());
        const int extra = controls_revealer_.get_margin_bottom() + 8;
        // sub-margin-y is scaled against a 720 px reference, not device pixels.
        // Recomputed from the video area's device height so a resize (and a
        // scale-factor change) keeps the line above the bar.
        margin = subtitle_margin_mpv(controls_events_.get_allocated_height(), extra, scale,
                                     video_.get_allocated_height());
    }
    player_.set_subtitle_margin(margin);
}

void MainWindow::sync_playlist_actions() {
    bool prev = false;
    bool next = false;
    playlist_step_enabled(have_file_, player_.playlist_pos(), player_.playlist_count(), prev, next);
    next_item_.set_sensitive(next);
    prev_item_.set_sensitive(prev);
    if (next_action_)
        next_action_->set_enabled(next);
    if (prev_action_)
        prev_action_->set_enabled(prev);
}

void MainWindow::ensure_minimum_size() {
    Gtk::Requisition min_size;
    Gtk::Requisition natural;
    controls_.get_preferred_size(min_size, natural);
    const int chrome = natural.width + controls_revealer_.get_margin_start() +
                       controls_revealer_.get_margin_end();
    const int width = std::max(kMinWindowWidth, chrome);
    const int height = std::max(kMinWindowHeight, natural.height + controls_revealer_.get_margin_bottom() + 24);
    set_size_request(width, height);
}

void MainWindow::set_dialog_folder(Gtk::FileChooser &dialog) const {
    const bool local = !opened_path_.empty() && !looks_like_uri(opened_path_);
    const std::string current = local ? Glib::path_get_dirname(opened_path_) : std::string();
    const bool current_ok = local && Glib::file_test(current, Glib::FILE_TEST_IS_DIR);
    const bool last_ok =
        !last_local_folder_.empty() && Glib::file_test(last_local_folder_, Glib::FILE_TEST_IS_DIR);
    std::string videos;
    try {
        videos = Glib::get_user_special_dir(Glib::USER_DIRECTORY_VIDEOS);
    } catch (const Glib::Error &) {
        videos.clear();
    }
    const bool videos_ok = !videos.empty() && Glib::file_test(videos, Glib::FILE_TEST_IS_DIR);
    const std::string home = Glib::get_home_dir();
    const std::string folder =
        choose_open_folder(local, current, current_ok, last_local_folder_, last_ok, videos, videos_ok, home);
    if (!folder.empty())
        dialog.set_current_folder(folder);
}

void MainWindow::set_chrome_visible(bool visible) {
    if (!have_file_)
        visible = false;
    if (visible == chrome_visible_ && controls_revealer_.get_reveal_child() == visible)
        return;
    const bool was_visible = chrome_visible_;
    chrome_visible_ = visible;
    controls_revealer_.set_reveal_child(visible);
    chip_revealer_.set_reveal_child(visible);
    if (visible && !was_visible) {
        play_chrome_.tooltip_dirty = true;
        play_chrome_.label_dirty = true;
        time_overlay_dirty_ = true;
        update_transport();
    }
    if (lunduke_video_debug())
        lv_log("ui overlay=%d\n", visible ? 1 : 0);
    apply_subtitle_margin();
    sync_cursor();
}

void MainWindow::schedule_hide() {
    if (hide_conn_.connected())
        hide_conn_.disconnect();
    if (!have_file_ || player_.paused() || pointer_over_chrome_ || volume_open_ || menu_open_)
        return;
    hide_conn_ = Glib::signal_timeout().connect(
        [this] {
            if (!have_file_ || player_.paused() || pointer_over_chrome_ || volume_open_ || menu_open_)
                return false;
            set_chrome_visible(false);
            return false;
        },
        2000);
}

void MainWindow::sync_cursor() {
    const bool show_pointer = !have_file_ || chrome_visible_ || controls_revealer_.get_child_revealed();
    Glib::RefPtr<Gdk::Cursor> cursor = show_pointer ? Glib::RefPtr<Gdk::Cursor>() : blank_cursor_;
    if (get_window())
        get_window()->set_cursor(cursor);
    if (video_.get_realized() && video_.get_window())
        video_.get_window()->set_cursor(cursor);
}

bool MainWindow::on_key_press_event(GdkEventKey *event) {
    // space and Return are not application accelerators. Handle them only
    // when the video or the window itself is focused, before the window's
    // default key handler. A focused button, such as Open, gets the key
    // through that default handler and can activate.
    if (event && playback_target_focused()) {
        const bool modified =
            (event->state & (GDK_SHIFT_MASK | GDK_CONTROL_MASK | GDK_MOD1_MASK | GDK_SUPER_MASK | GDK_META_MASK)) !=
            0;
        switch (playback_key_action(true, modified, event->keyval)) {
        case PlaybackKeyAction::TogglePause:
            toggle_pause();
            return true;
        case PlaybackKeyAction::ToggleFullscreen:
            toggle_fullscreen();
            return true;
        case PlaybackKeyAction::Ignore:
            break;
        }
    }
    return Gtk::ApplicationWindow::on_key_press_event(event);
}

bool MainWindow::on_window_state_event(GdkEventWindowState *event) {
    if (event && (event->changed_mask & GDK_WINDOW_STATE_ICONIFIED)) {
        const bool iconified = (event->new_window_state & GDK_WINDOW_STATE_ICONIFIED) != 0;
        player_.set_video_suspended(iconified);
    }
    if (event && (event->changed_mask & GDK_WINDOW_STATE_FULLSCREEN)) {
        fullscreen_ = (event->new_window_state & GDK_WINDOW_STATE_FULLSCREEN) != 0;
        fullscreen_image_.set_from_icon_name(fullscreen_ ? "view-restore-symbolic" : "view-fullscreen-symbolic",
                                             Gtk::ICON_SIZE_BUTTON);
        fullscreen_button_.set_tooltip_text(fullscreen_ ? "Leave fullscreen" : "Fullscreen");
        sync_fullscreen_item();
        if (lunduke_video_debug())
            lv_log("ui fullscreen=%d\n", fullscreen_ ? 1 : 0);
    }
    return Gtk::ApplicationWindow::on_window_state_event(event);
}
