// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <string>
#include <unistd.h>

// LUNDUKE_VIDEO_DEBUG=1 prints playback state, overlay changes, and mpv's
// own log, including hardware-decoder probes. A normal run keeps that noise
// off the terminal.

inline bool lunduke_video_debug() {
    const char *value = std::getenv("LUNDUKE_VIDEO_DEBUG");
    return value != nullptr && value[0] != '\0' && value[0] != '0';
}

// Library probes (libvdpau, CUDA, ALSA) write straight to fd 2 and ignore
// mpv's msg-level. After silence_library_stderr(), fd 2 is /dev/null and
// lv_log() writes to the original terminal. Debug runs leave fd 2 alone.
inline int &lv_log_fd_slot() {
    static int fd = STDERR_FILENO;
    return fd;
}

inline void silence_library_stderr() {
    if (lunduke_video_debug())
        return;
    if (lv_log_fd_slot() != STDERR_FILENO)
        return;
    const int saved = dup(STDERR_FILENO);
    if (saved < 0)
        return;
    const int devnull = open("/dev/null", O_WRONLY);
    if (devnull < 0) {
        close(saved);
        return;
    }
    std::fflush(stderr);
    if (dup2(devnull, STDERR_FILENO) < 0) {
        close(saved);
        close(devnull);
        return;
    }
    close(devnull);
    lv_log_fd_slot() = saved;
}

inline void lv_log(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    char stack[4096];
    int n = std::vsnprintf(stack, sizeof stack, fmt, ap);
    va_end(ap);
    if (n < 0)
        return;
    const int fd = lv_log_fd_slot();
    if (n < static_cast<int>(sizeof stack)) {
        if (write(fd, stack, static_cast<size_t>(n)) < 0)
            return;
        return;
    }
    std::string buf(static_cast<size_t>(n) + 1, '\0');
    va_start(ap, fmt);
    std::vsnprintf(buf.data(), buf.size(), fmt, ap);
    va_end(ap);
    if (write(fd, buf.data(), static_cast<size_t>(n)) < 0)
        return;
}
