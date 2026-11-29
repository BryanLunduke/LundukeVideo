// SPDX-License-Identifier: GPL-3.0-or-later

#include "../src/time_format.hpp"

#include <cmath>
#include <cstdlib>
#include <iostream>
#include <string>

static int failures = 0;

static void expect(const std::string &got, const std::string &want, const char *label) {
    if (got != want) {
        std::cerr << label << ": got \"" << got << "\" want \"" << want << "\"\n";
        ++failures;
    }
}

int main() {
    expect(format_time(0), "0:00", "zero");
    expect(format_time(-3), "0:00", "negative");
    expect(format_time(std::nan("")), "0:00", "nan");
    expect(format_time(5), "0:05", "five");
    expect(format_time(65), "1:05", "minute");
    expect(format_time(3599), "59:59", "under an hour");
    expect(format_time(3600), "1:00:00", "hour");
    expect(format_time(3661), "1:01:01", "hour minute second");
    expect(format_time(59.6), "1:00", "round up");
    if (failures) {
        std::cerr << failures << " failure(s)\n";
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}
