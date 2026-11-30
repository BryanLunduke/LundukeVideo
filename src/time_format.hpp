// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>

// Clock time for the transport. Hours appear only past one hour.
// The total is 64-bit and clamped. A 32-bit cast of a huge or corrupt
// duration overflows and prints a negative clock such as "-14:-8".
inline std::string format_time(double seconds) {
    if (!(seconds > 0.0) || !std::isfinite(seconds))
        return "0:00";
    // 2^62 is exactly representable and stays below INT64_MAX after rounding.
    constexpr double kMaxSeconds = 4611686018427387904.0;
    if (seconds > kMaxSeconds)
        seconds = kMaxSeconds;
    const std::int64_t total = static_cast<std::int64_t>(seconds + 0.5);
    if (total <= 0)
        return "0:00";
    // 99:59:59. Longer values are corrupt durations, not a clock.
    constexpr std::int64_t kMaxClock = 99 * 3600 + 59 * 60 + 59;
    if (total > kMaxClock)
        return "--:--";
    const std::int64_t hours = total / 3600;
    const std::int64_t minutes = (total % 3600) / 60;
    const std::int64_t secs = total % 60;
    char buf[64];
    if (hours > 0) {
        std::snprintf(buf, sizeof buf, "%lld:%02lld:%02lld", static_cast<long long>(hours),
                      static_cast<long long>(minutes), static_cast<long long>(secs));
    } else {
        std::snprintf(buf, sizeof buf, "%lld:%02lld", static_cast<long long>(minutes),
                      static_cast<long long>(secs));
    }
    return buf;
}
