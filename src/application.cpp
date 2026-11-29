// SPDX-License-Identifier: GPL-3.0-or-later

#include "application.hpp"

#include <gdk/gdkx.h>
#include <gdkmm/pixbuf.h>

#include <cstdio>
#include <cstdlib>
#include <vector>

namespace {

#ifndef LUNDUKE_VIDEO_ICON_SOURCE
#define LUNDUKE_VIDEO_ICON_SOURCE ""
#endif
#ifndef LUNDUKE_VIDEO_ICON_INSTALLED
#define LUNDUKE_VIDEO_ICON_INSTALLED ""
#endif

}  // namespace

Glib::RefPtr<App> App::create() {
    return Glib::RefPtr<App>(new App());
}

App::App()
    : Gtk::Application("org.lunduke.LundukeVideo",
                       Gio::APPLICATION_HANDLES_COMMAND_LINE | Gio::APPLICATION_HANDLES_OPEN) {}

void App::on_startup() {
    Gtk::Application::on_startup();
    Glib::set_application_name("Lunduke Video");
    Glib::set_prgname("lunduke-video");

    GdkDisplay *display = gdk_display_get_default();
    if (!display || !GDK_IS_X11_DISPLAY(display)) {
        std::fprintf(stderr, "lunduke-video: an X11 display is required (XLibre).\n");
        std::exit(1);
    }

    install_icon();
    ensure_window();
    install_accels();
}

void App::on_activate() {
    ensure_window();
    window_->present();
}

void App::on_open(const Gio::Application::type_vec_files &files, const Glib::ustring &) {
    ensure_window();
    window_->present();
    if (!files.empty()) {
        const std::string path = files[0]->get_path();
        if (!path.empty())
            window_->open_path(path);
    }
}

int App::on_command_line(const Glib::RefPtr<Gio::ApplicationCommandLine> &command_line) {
    ensure_window();
    activate();
    int argc = 0;
    char **argv = command_line->get_arguments(argc);
    for (int i = 1; argv && i < argc; ++i) {
        const std::string arg = argv[i] ? argv[i] : "";
        if (arg == "--")
            continue;
        if (!arg.empty() && arg[0] == '-') {
            std::fprintf(stderr, "lunduke-video: unknown option %s\n", arg.c_str());
            continue;
        }
        open_argument(arg, command_line->get_cwd());
        break;
    }
    g_strfreev(argv);
    return 0;
}

void App::ensure_window() {
    if (window_)
        return;
    window_ = new MainWindow();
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
    const char *paths[] = {LUNDUKE_VIDEO_ICON_INSTALLED, LUNDUKE_VIDEO_ICON_SOURCE, nullptr};
    for (int i = 0; paths[i] != nullptr; ++i) {
        if (paths[i][0] == '\0')
            continue;
        if (!Glib::file_test(paths[i], Glib::FILE_TEST_EXISTS))
            continue;
        try {
            auto pixbuf = Gdk::Pixbuf::create_from_file(paths[i], 128, 128, true);
            Gtk::Window::set_default_icon(pixbuf);
            return;
        } catch (const Glib::Error &error) {
            std::fprintf(stderr, "lunduke-video: icon %s: %s\n", paths[i], error.what().c_str());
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
    set_accels_for_action("win.quit", {"q", "<Primary>q"});
}

void App::open_argument(const std::string &path, const std::string &cwd) {
    if (!window_)
        return;
    if (path.compare(0, 7, "file://") == 0 || Glib::path_is_absolute(path))
        window_->open_path(path);
    else
        window_->open_path(Glib::build_filename(cwd, path));
}
