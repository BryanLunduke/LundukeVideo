// SPDX-License-Identifier: GPL-3.0-or-later

#include "application.hpp"
#include "launch.hpp"
#include "recent_store.hpp"

#include <gdk/gdk.h>

#include <clocale>
#include <cstdio>
#include <cstdlib>
#include <vector>

#ifndef LUNDUKE_VIDEO_VERSION
#define LUNDUKE_VIDEO_VERSION "1.1.0"
#endif

int main(int argc, char **argv) {
    // libmpv parses numbers with the C locale. A decimal comma makes
    // mpv_create() fail.
    std::setlocale(LC_NUMERIC, "C");

    // Help and version must not create a window or need a display.
    const LaunchRequest request = parse_launch_args(argc, argv);
    if (request.help) {
        std::fputs(launch_help_text(), stdout);
        return 0;
    }
    if (request.version) {
        std::printf("lunduke-video %s\n", LUNDUKE_VIDEO_VERSION);
        return 0;
    }
    if (!request.error.empty()) {
        std::fprintf(stderr, "lunduke-video: %s\n\n%s", request.error.c_str(), launch_help_text());
        return 1;
    }
    if (!request.unknown.empty()) {
        std::fprintf(stderr, "lunduke-video: unknown option %s\n\n%s", request.unknown.front().c_str(),
                     launch_help_text());
        return 1;
    }

    // Gtk::Application swallows --display and still opens $DISPLAY.
    // Set the variable before GDK reads it.
    const std::string display = launch_display_value(argc, argv);
    if (!display.empty())
        g_setenv("DISPLAY", display.c_str(), TRUE);

    // A read-only home makes the recent-files directory impossible to create.
    // Do this before GTK initializes the recent manager (the file chooser does).
    prepare_user_data_dir();

    // GDK snapshots the class at gtk_init, and capitalizes argv[0]. Set both
    // before the application runs so WM_CLASS is "lunduke-video".
    Glib::set_prgname("lunduke-video");
    gdk_set_program_class("lunduke-video");

    auto app = App::create();
    if (request.has_effect) {
        setenv("LUNDUKE_VIDEO_EFFECT", request.effect.c_str(), 1);
        app->set_startup_effect(request.effect);
    } else {
        unsetenv("LUNDUKE_VIDEO_EFFECT");
    }
    // Set before run() registers the application. --display, and the test
    // env var, must not be forwarded to a window that is already open.
    if (launch_separate_instance(display, std::getenv("LUNDUKE_VIDEO_NON_UNIQUE"))) {
        app->set_flags(static_cast<Gio::ApplicationFlags>(Gio::APPLICATION_HANDLES_COMMAND_LINE |
                                                          Gio::APPLICATION_HANDLES_OPEN |
                                                          Gio::APPLICATION_NON_UNIQUE |
                                                          Gio::APPLICATION_SEND_ENVIRONMENT));
    }
    // --effect is carried in the environment. Leaving it in argv makes
    // GApplication reject the launch.
    const std::vector<std::string> kept = launch_args_without_effect(argc, argv);
    std::vector<char *> filtered;
    filtered.reserve(kept.size() + 1);
    for (const std::string &arg : kept)
        filtered.push_back(const_cast<char *>(arg.c_str()));
    filtered.push_back(nullptr);
    return app->run(static_cast<int>(kept.size()), filtered.data());
}
