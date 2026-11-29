// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cmath>
#include <cstdio>
#include <string>

// Clock time for the transport. Hours appear only past one hour.
inline std::string format_time(double seconds) {
    if (!(seconds > 0.0) || !std::isfinite(seconds))
        return "0:00";
    const int total = static_cast<int>(seconds + 0.5);
    const int h = total / 3600;
    const int m = (total % 3600) / 60;
    const int s = total % 60;
    char buf[32];
    if (h > 0)
        std::snprintf(buf, sizeof buf, "%d:%02d:%02d", h, m, s);
    else
        std::snprintf(buf, sizeof buf, "%d:%02d", m, s);
    return buf;
}
