// SPDX-License-Identifier: GPL-3.0-or-later

#include "application.hpp"

#include <clocale>
#include <cstdio>
#include <cstring>

#ifndef LUNDUKE_VIDEO_VERSION
#define LUNDUKE_VIDEO_VERSION "1.1.0"
#endif

namespace {

bool version_requested(int argc, char **argv) {
    for (int i = 1; i < argc; ++i) {
        if (argv[i] != nullptr && std::strcmp(argv[i], "--version") == 0)
            return true;
    }
    return false;
}

}  // namespace

int main(int argc, char **argv) {
    // Before GTK, so --version works without an X11 display.
    if (version_requested(argc, argv)) {
        std::printf("lunduke-video %s\n", LUNDUKE_VIDEO_VERSION);
        return 0;
    }

    // libmpv parses numbers with the C locale. A decimal comma makes
    // mpv_create() fail.
    std::setlocale(LC_NUMERIC, "C");
    auto app = App::create();
    return app->run(argc, argv);
}
