// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <glib.h>
#include <glib/gstdio.h>
#include <glibmm/fileutils.h>
#include <glibmm/miscutils.h>

#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <string>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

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

// One directory per user. A new launch reuses it, so a killed process does
// not leave another lunduke-video-data-* folder behind. Older builds used
// g_dir_make_tmp and those leftovers are removed at startup.
inline std::string fallback_user_data_dir() {
    return std::string("/tmp/lunduke-video-data-") + std::to_string(getuid());
}

inline std::string &owned_fallback_dir() {
    static std::string path;
    return path;
}

inline int &fallback_lock_fd() {
    static int fd = -1;
    return fd;
}

inline bool is_our_data_dir(const std::string &path) {
    const std::string prefix = "/tmp/lunduke-video-data-";
    if (path.compare(0, prefix.size(), prefix) != 0)
        return false;
    const std::string rest = path.substr(prefix.size());
    if (rest.empty() || rest.find('/') != std::string::npos || rest.find("..") != std::string::npos)
        return false;
    struct stat st {};
    if (lstat(path.c_str(), &st) != 0 || !S_ISDIR(st.st_mode))
        return false;
    return st.st_uid == getuid();
}

inline void remove_tree(const std::string &path) {
    struct stat st {};
    if (lstat(path.c_str(), &st) != 0)
        return;
    if (S_ISLNK(st.st_mode) || !S_ISDIR(st.st_mode)) {
        unlink(path.c_str());
        return;
    }
    DIR *dir = opendir(path.c_str());
    if (dir) {
        while (dirent *ent = readdir(dir)) {
            if (std::strcmp(ent->d_name, ".") == 0 || std::strcmp(ent->d_name, "..") == 0)
                continue;
            remove_tree(path + "/" + ent->d_name);
        }
        closedir(dir);
    }
    rmdir(path.c_str());
}

inline void remove_data_dir_if_ours(const std::string &path) {
    if (is_our_data_dir(path))
        remove_tree(path);
}

// g_dir_make_tmp("lunduke-video-data-XXXXXX") names. Not the per-user directory.
inline bool is_stale_data_dir_name(const std::string &name) {
    const std::string prefix = "lunduke-video-data-";
    if (name.compare(0, prefix.size(), prefix) != 0)
        return false;
    const std::string rest = name.substr(prefix.size());
    if (rest == std::to_string(getuid()) || rest.size() != 6)
        return false;
    for (char c : rest) {
        const bool ok = (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
        if (!ok)
            return false;
    }
    return true;
}

// True when another live process holds the fallback lock. Stale cleanup
// leaves that directory alone.
inline bool data_dir_in_use(const std::string &path) {
    const std::string lock_path = path + "/.lock";
    const int fd = open(lock_path.c_str(), O_RDWR);
    if (fd < 0)
        return false;
    const int rc = flock(fd, LOCK_EX | LOCK_NB);
    if (rc == 0)
        flock(fd, LOCK_UN);
    close(fd);
    return rc != 0;
}

inline void remove_stale_data_dirs() {
    DIR *dir = opendir("/tmp");
    if (!dir)
        return;
    while (dirent *ent = readdir(dir)) {
        if (!is_stale_data_dir_name(ent->d_name))
            continue;
        const std::string path = std::string("/tmp/") + ent->d_name;
        if (data_dir_in_use(path))
            continue;
        remove_data_dir_if_ours(path);
    }
    closedir(dir);
}

// Owner is us, it is a real directory (not a symlink), and the mode is 0700.
inline bool fallback_dir_is_safe(const std::string &path) {
    struct stat st {};
    if (lstat(path.c_str(), &st) != 0)
        return false;
    if (S_ISLNK(st.st_mode) || !S_ISDIR(st.st_mode))
        return false;
    if (st.st_uid != getuid())
        return false;
    return (st.st_mode & 0777) == 0700;
}

inline bool tighten_fallback_mode(const std::string &path) {
    if (chmod(path.c_str(), 0700) != 0)
        return false;
    return fallback_dir_is_safe(path);
}

inline std::string make_private_fallback_dir() {
    // g_dir_make_tmp follows TMPDIR, and the exit cleanup only recognizes
    // /tmp/lunduke-video-data-*. Always create the private directory there.
    char tmpl[] = "/tmp/lunduke-video-data-XXXXXX";
    if (!g_mkdtemp(tmpl))
        return {};
    const std::string path = tmpl;
    if (!fallback_dir_is_safe(path) && !tighten_fallback_mode(path))
        return {};
    return path;
}

// The predictable per-user directory is used only when we own it and it is
// mode 0700 (chmod if we own a looser directory). A symlink or another
// user's directory is left untouched and a new private directory is created.
inline std::string claim_fallback_dir() {
    const std::string preferred = fallback_user_data_dir();
    struct stat st {};
    if (lstat(preferred.c_str(), &st) != 0) {
        if (g_mkdir(preferred.c_str(), 0700) == 0 &&
            (fallback_dir_is_safe(preferred) || tighten_fallback_mode(preferred)))
            return preferred;
        if (fallback_dir_is_safe(preferred))
            return preferred;
        return make_private_fallback_dir();
    }
    if (S_ISDIR(st.st_mode) && !S_ISLNK(st.st_mode) && st.st_uid == getuid()) {
        if (fallback_dir_is_safe(preferred) || tighten_fallback_mode(preferred))
            return preferred;
    }
    return make_private_fallback_dir();
}

// Drop the fallback when this process is the last one using it. A shared
// lock is held while we run; the last exit takes an exclusive lock and
// deletes the directory. A kill releases the lock and leaves the directory
// for the next launch to reuse.
inline void release_fallback_data_dir() {
    const std::string path = owned_fallback_dir();
    owned_fallback_dir().clear();
    if (fallback_lock_fd() >= 0) {
        flock(fallback_lock_fd(), LOCK_UN);
        close(fallback_lock_fd());
        fallback_lock_fd() = -1;
    }
    if (path.empty() || !is_our_data_dir(path))
        return;
    const std::string lock_path = path + "/.lock";
    const int fd = open(lock_path.c_str(), O_RDWR);
    if (fd >= 0 && flock(fd, LOCK_EX | LOCK_NB) == 0)
        remove_tree(path);
    if (fd >= 0)
        close(fd);
}

inline void release_fallback_data_dir_atexit() {
    release_fallback_data_dir();
}

// When the home data directory cannot be created, point XDG_DATA_HOME at the
// per-user fallback so GTK can start without the recent-files CRITICAL.
// Returns false when even that directory could not be made.
inline bool prepare_user_data_dir() {
    const std::string dir = default_user_data_dir();
    if (directory_creatable(dir))
        return true;
    remove_stale_data_dirs();
    const std::string fallback = claim_fallback_dir();
    if (fallback.empty() || !fallback_dir_is_safe(fallback))
        return false;
    const std::string lock_path = fallback + "/.lock";
    if (fallback_lock_fd() < 0) {
        fallback_lock_fd() = open(lock_path.c_str(), O_CREAT | O_RDWR, 0600);
        if (fallback_lock_fd() >= 0)
            flock(fallback_lock_fd(), LOCK_SH);
    }
    g_setenv("XDG_DATA_HOME", fallback.c_str(), TRUE);
    owned_fallback_dir() = fallback;
    static bool registered = false;
    if (!registered) {
        std::atexit(release_fallback_data_dir_atexit);
        registered = true;
    }
    return directory_creatable(default_user_data_dir());
}

// Our own RecentManager calls. False when the store still cannot be written,
// including after prepare_user_data_dir() has failed.
inline bool recent_files_store_writable() {
    return directory_creatable(Glib::get_user_data_dir());
}
