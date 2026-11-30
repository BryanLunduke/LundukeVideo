// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <glib.h>
#include <glibmm/fileutils.h>
#include <glibmm/miscutils.h>

#include <string>
#include <sys/stat.h>
#include <unistd.h>

// True when `dir` exists and is writable, or when its nearest existing
// parent is a writable directory (so the missing directories can be created).
inline bool directory_creatable(const std::string &dir) {
    if (dir.empty() || dir == "/")
        return false;
    std::string probe = dir;
    while (!probe.empty() && probe != "/") {
        struct stat st {};
        if (stat(probe.c_str(), &st) == 0)
            return S_ISDIR(st.st_mode) && access(probe.c_str(), W_OK | X_OK) == 0;
        const auto slash = probe.find_last_of('/');
        if (slash == std::string::npos)
            return false;
        if (slash == 0) {
            probe = "/";
            continue;
        }
        probe.erase(slash);
    }
    return false;
}

// GTK's recent manager emits a CRITICAL when it cannot create
// ~/.local/share ("Unable to create user data directory ... recently used
// files"). The file chooser initializes that manager, so the check has to
// happen before any GTK call, not only around our own add_item.
inline std::string default_user_data_dir() {
    const char *env = g_getenv("XDG_DATA_HOME");
    if (env && env[0] != '\0')
        return env;
    const char *home = g_get_home_dir();
    if (!home || home[0] == '\0')
        return {};
    return Glib::build_filename(home, ".local/share");
}

// When the home data directory cannot be created, point XDG_DATA_HOME at a
// private temp directory so GTK can start without the CRITICAL. Recent items
// then live only for this process, which is all a read-only home allows.
// Returns false when even that fallback could not be made.
inline bool prepare_user_data_dir() {
    const std::string dir = default_user_data_dir();
    if (directory_creatable(dir))
        return true;
    GError *error = nullptr;
    gchar *tmp = g_dir_make_tmp("lunduke-video-data-XXXXXX", &error);
    if (error)
        g_error_free(error);
    if (!tmp)
        return false;
    g_setenv("XDG_DATA_HOME", tmp, TRUE);
    g_free(tmp);
    return directory_creatable(default_user_data_dir());
}

// Our own RecentManager calls. False when the store still cannot be written,
// including after prepare_user_data_dir() has failed.
inline bool recent_files_store_writable() {
    return directory_creatable(Glib::get_user_data_dir());
}
