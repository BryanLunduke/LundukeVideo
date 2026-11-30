// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "launch.hpp"

#include <giomm/file.h>
#include <glibmm/convert.h>
#include <glibmm/fileutils.h>
#include <glibmm/miscutils.h>

#include <string>

// Turning a command-line or dialog path into something mpv can open.
// Kept out of the window so it can be checked without a display.

struct ResolvedMedia {
    bool ok = false;
    std::string target;
    std::string local_path;
    std::string error;
};

inline std::string play_failure(const std::string &name, const std::string &reason) {
    return "Could not play \"" + name + "\": " + reason + ".";
}

// file://, sftp://, and smb:// often have a local gvfs FUSE path. http(s)
// and unmounted network URIs are handed to mpv as-is.
inline bool local_path_for_uri(const std::string &uri, std::string &path) {
    path.clear();
    try {
        auto file = Gio::File::create_for_uri(uri);
        path = file->get_path();
    } catch (const Glib::Error &) {
        path.clear();
    }
    return !path.empty() && Glib::file_test(path, Glib::FILE_TEST_IS_REGULAR);
}

// A relative path can contain "://", for example a file y.mp4 inside a
// directory named "x:". That names a real file. A scheme URI does not exist
// as a relative path, so this stays false for http and file URIs.
inline bool existing_relative_file(const std::string &input, const std::string &cwd, std::string &path) {
    path.clear();
    if (input.empty() || Glib::path_is_absolute(input))
        return false;
    const std::string base = cwd.empty() ? Glib::get_current_dir() : cwd;
    path = Glib::build_filename(base, input);
    return Glib::file_test(path, Glib::FILE_TEST_EXISTS);
}

inline ResolvedMedia resolve_media(const std::string &input, const std::string &cwd) {
    ResolvedMedia out;
    if (input.empty()) {
        out.error = play_failure("file", "empty location");
        return out;
    }
    if (input == "-") {
        out.error = play_failure("-", "reading from standard input is not supported");
        return out;
    }
    std::string relative_path;
    const bool as_file = existing_relative_file(input, cwd, relative_path);
    if (looks_like_uri(input) && !as_file) {
        std::string path;
        if (local_path_for_uri(input, path)) {
            out.ok = true;
            out.target = path;
            out.local_path = path;
            return out;
        }
        if (input.compare(0, 7, "file://") == 0) {
            const std::string name = path.empty() ? input : path;
            const std::string reason =
                path.empty() || !Glib::file_test(path, Glib::FILE_TEST_EXISTS) ? "file does not exist"
                                                                               : "not a file";
            out.error = play_failure(name, reason);
            return out;
        }
        out.ok = true;
        out.target = input;
        return out;
    }
    std::string path = as_file ? relative_path : input;
    if (!as_file && !Glib::path_is_absolute(path))
        path = Glib::build_filename(cwd.empty() ? Glib::get_current_dir() : cwd, path);
    if (!Glib::file_test(path, Glib::FILE_TEST_EXISTS)) {
        out.error = play_failure(path, "file does not exist");
        return out;
    }
    if (!Glib::file_test(path, Glib::FILE_TEST_IS_REGULAR)) {
        out.error = play_failure(path, "not a file");
        return out;
    }
    out.ok = true;
    out.target = path;
    out.local_path = path;
    return out;
}

// Title and on-video label. Filesystem names are not necessarily UTF-8;
// g_filename_display_* returns text GTK can draw.
inline std::string media_display_name(const std::string &path, bool remote) {
    if (path.empty())
        return {};
    if (remote) {
        if (g_utf8_validate(path.c_str(), static_cast<gssize>(path.size()), nullptr))
            return path;
        return Glib::filename_display_name(path);
    }
    return Glib::filename_display_basename(path);
}
