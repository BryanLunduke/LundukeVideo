// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdlib>

// LUNDUKE_VIDEO_DEBUG=1 prints playback state and the first non-black frame.
inline bool lunduke_video_debug() {
    const char *value = std::getenv("LUNDUKE_VIDEO_DEBUG");
    return value != nullptr && value[0] != '\0' && value[0] != '0';
}
