// SPDX-License-Identifier: GPL-3.0-or-later

#include "application.hpp"

#include "debug.hpp"
#include "launch.hpp"

#include <gdk/gdkx.h>
#include <gdkmm/pixbuf.h>

#include <cstdlib>
#include <string>
#include <vector>

namespace {

#ifndef LUNDUKE_VIDEO_ICON_INSTALLED
#define LUNDUKE_VIDEO_ICON_INSTALLED ""
#endif
#ifndef LUNDUKE_VIDEO_VERSION
#define LUNDUKE_VIDEO_VERSION "1.1.0"
#endif

}  // namespace

Glib::RefPtr<App> App::create() {
    return Glib::RefPtr<App>(new App());
}

App::App()
    : Gtk::Application("org.lunduke.LundukeVideo",
                       Gio::APPLICATION_HANDLES_COMMAND_LINE | Gio::APPLICATION_HANDLES_OPEN |
                           Gio::APPLICATION_SEND_ENVIRONMENT) {}

void App::on_startup() {
    Gtk::Application::on_startup();
    Glib::set_application_name("Lunduke Video Player");
    Glib::set_prgname("lunduke-video");
    // gtk_init capitalizes the program class ("Lunduke-video"). The desktop
    // file's StartupWMClass is the lowercase name, so set it again now, before
    // the window exists.
    gdk_set_program_class("lunduke-video");

    GdkDisplay *display = gdk_display_get_default();
    if (!display || !GDK_IS_X11_DISPLAY(display)) {
        lv_log("lunduke-video: an X11 display is required (XLibre).\n");
        std::exit(1);
    }

    install_icon();
    install_accels();
}

void App::on_activate() {
    ensure_window();
    window_->present();
}

void App::on_open(const Gio::Application::type_vec_files &files, const Glib::ustring &) {
    ensure_window();
    window_->present();
    std::vector<std::string> inputs;
    for (const auto &file : files) {
        if (!file)
            continue;
        const std::string path = file->get_path();
        if (!path.empty())
            inputs.push_back(path);
        else {
            const std::string uri = file->get_uri();
            if (!uri.empty())
                inputs.push_back(uri);
        }
    }
    if (!inputs.empty())
        window_->open_inputs(inputs, Glib::get_current_dir());
}

int App::on_command_line(const Glib::RefPtr<Gio::ApplicationCommandLine> &command_line) {
    int argc = 0;
    char **argv = command_line->get_arguments(argc);
    const LaunchRequest request = parse_launch_args(argc, argv);
    g_strfreev(argv);

    // Local --help/--version already exited in main(). A second instance can
    // still deliver them here, after the primary window exists.
    if (request.help) {
        command_line->print(launch_help_text());
        return 0;
    }
    if (request.version) {
        command_line->print(std::string("lunduke-video ") + LUNDUKE_VIDEO_VERSION + "\n");
        return 0;
    }
    if (!request.unknown.empty()) {
        const std::string text = "lunduke-video: unknown option " + request.unknown.front() + "\n\n" +
                                 launch_help_text();
        command_line->printerr(text);
        return 1;
    }

    // --effect is not a GApplication option (that would drop it on the way to
    // a window that is already open). main() puts the canonical id in the
    // environment, and SEND_ENVIRONMENT carries it from a second launch.
    const std::string from_env = command_line->getenv("LUNDUKE_VIDEO_EFFECT");
    if (!from_env.empty())
        startup_effect_ = from_env;
    const bool existed = window_ != nullptr;
    ensure_window();
    window_->present();
    if (existed && !from_env.empty())
        window_->set_video_effect_id(from_env);
    if (!request.items.empty())
        window_->open_inputs(request.items, command_line->get_cwd());
    return 0;
}

void App::ensure_window() {
    if (window_)
        return;
    window_ = new MainWindow(startup_effect_);
    add_window(*window_);
    window_->signal_hide().connect([this] {
        if (!window_)
            return;
        MainWindow *window = window_;
        window_ = nullptr;
        // Delete after hide() returns. Deleting inside the hide signal frees
        // the window while Gtk::Window::hide() is still on the stack.
        Glib::signal_idle().connect_once([window] { delete window; });
    });
}

void App::install_icon() {
    // The installed theme icon. The source-tree path is not compiled in, so a
    // packaged binary does not carry the build directory.
    const char *installed = LUNDUKE_VIDEO_ICON_INSTALLED;
    if (installed[0] != '\0' && Glib::file_test(installed, Glib::FILE_TEST_EXISTS)) {
        try {
            auto pixbuf = Gdk::Pixbuf::create_from_file(installed, 128, 128, true);
            Gtk::Window::set_default_icon(pixbuf);
            return;
        } catch (const Glib::Error &error) {
            lv_log("lunduke-video: icon %s: %s\n", installed, error.what().c_str());
        }
    }
    Gtk::Window::set_default_icon_name("org.lunduke.LundukeVideo");
}

void App::install_accels() {
    set_accels_for_action("win.open", {"o"});
    // space, Return, and KP_Enter are not accelerators. The window handles
    // them only when the video or the window itself has focus, so Tab then
    // Return still activates the focused Open button.
    set_accels_for_action("win.seek-back", {"Left"});
    set_accels_for_action("win.seek-forward", {"Right"});
    set_accels_for_action("win.volume-up", {"Up"});
    set_accels_for_action("win.volume-down", {"Down"});
    set_accels_for_action("win.fullscreen", {"f"});
    set_accels_for_action("win.leave-fullscreen", {"Escape"});
    set_accels_for_action("win.mute", {"m"});
    set_accels_for_action("win.playlist-next", {"Page_Down"});
    set_accels_for_action("win.playlist-prev", {"Page_Up"});
    set_accels_for_action("win.quit", {"q", "<Primary>q"});
}
