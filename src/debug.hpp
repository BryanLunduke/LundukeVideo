// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdarg>
#include <cstdio>
#include <cstdlib>

// LUNDUKE_VIDEO_DEBUG=1 prints playback state, overlay changes, and mpv's
// own log, including hardware-decoder probes. A normal run asks mpv for
// errors only (msg-level=all=error) and leaves the process stderr alone.
// libcuda, VDPAU, ALSA, and JACK can still write their own lines.

// Read once. This is called on every rendered frame and on every state change.
inline bool lunduke_video_debug() {
    static const bool enabled = [] {
        const char *value = std::getenv("LUNDUKE_VIDEO_DEBUG");
        return value != nullptr && value[0] != '\0' && value[0] != '0';
    }();
    return enabled;
}

inline void lv_log(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    std::vfprintf(stderr, fmt, ap);
    va_end(ap);
}
