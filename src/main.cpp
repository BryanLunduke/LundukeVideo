// SPDX-License-Identifier: GPL-3.0-or-later

#include "application.hpp"
#include "launch.hpp"

#include <gdk/gdk.h>

#include <clocale>
#include <cstdio>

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
    if (!request.unknown.empty()) {
        std::fprintf(stderr, "lunduke-video: unknown option %s\n\n%s", request.unknown.front().c_str(),
                     launch_help_text());
        return 1;
    }

    // GDK snapshots the class at gtk_init, and capitalizes argv[0]. Set both
    // before the application runs so WM_CLASS is "lunduke-video".
    Glib::set_prgname("lunduke-video");
    gdk_set_program_class("lunduke-video");

    auto app = App::create();
    return app->run(argc, argv);
}
