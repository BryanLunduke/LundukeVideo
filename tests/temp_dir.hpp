// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Private temp directories for tests. The destructor removes the tree,
// including when the test returns early.

#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstring>
#include <string>

inline void remove_test_tree(const std::string &path) {
    if (path.empty())
        return;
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
            remove_test_tree(path + "/" + ent->d_name);
        }
        closedir(dir);
    }
    rmdir(path.c_str());
}

struct TempDir {
    std::string path;

    // pattern must end in XXXXXX, as mkdtemp requires.
    explicit TempDir(const char *pattern) {
        std::string buf = pattern ? pattern : "";
        if (buf.size() >= 6 && mkdtemp(buf.data()) != nullptr)
            path = buf;
    }

    ~TempDir() { remove_test_tree(path); }

    TempDir(const TempDir &) = delete;
    TempDir &operator=(const TempDir &) = delete;
};
