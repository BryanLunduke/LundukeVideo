// SPDX-License-Identifier: GPL-3.0-or-later

#include "application.hpp"

#include <clocale>

int main(int argc, char **argv) {
    // libmpv parses numbers with the C locale. A decimal comma makes
    // mpv_create() fail.
    std::setlocale(LC_NUMERIC, "C");
    auto app = App::create();
    return app->run(argc, argv);
}
