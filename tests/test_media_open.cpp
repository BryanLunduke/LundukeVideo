// SPDX-License-Identifier: GPL-3.0-or-later

#include "../src/media_open.hpp"
#include "../src/recent_store.hpp"

#include <glib.h>

#include <cerrno>
#include <cstring>
#include <fstream>
#include <iostream>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

static int failures = 0;

static void expect(bool ok, const char *label) {
    if (!ok) {
        std::cerr << label << "\n";
        ++failures;
    }
}

static std::string make_temp_dir() {
    GError *error = nullptr;
    gchar *dir = g_dir_make_tmp("lunduke-video-open-XXXXXX", &error);
    if (error) {
        std::cerr << "g_dir_make_tmp: " << error->message << "\n";
        g_error_free(error);
    }
    std::string out = dir ? dir : "";
    g_free(dir);
    return out;
}

int main() {
    const std::string dir = make_temp_dir();
    expect(!dir.empty(), "temp dir");
    if (dir.empty())
        return 1;

    const std::string file = dir + "/clip.mp4";
    {
        std::ofstream out(file, std::ios::binary);
        out << "not really a movie";
    }
    const std::string child = dir + "/subdir";
    mkdir(child.c_str(), 0700);

    const ResolvedMedia opened = resolve_media(file, dir);
    expect(opened.ok && opened.target == file && opened.local_path == file, "local file");

    const ResolvedMedia relative = resolve_media("clip.mp4", dir);
    expect(relative.ok && relative.target == file, "relative file");

    const ResolvedMedia missing = resolve_media(dir + "/no-such.mp4", dir);
    expect(!missing.ok && missing.error.find("does not exist") != std::string::npos, "missing file");

    const ResolvedMedia directory = resolve_media(child, dir);
    expect(!directory.ok && directory.error.find("not a file") != std::string::npos, "directory");

    const ResolvedMedia url = resolve_media("https://example.com/watch/clip.mp4", dir);
    expect(url.ok && url.local_path.empty() && url.target == "https://example.com/watch/clip.mp4", "https url");

    const ResolvedMedia http = resolve_media("http://example.com/a.mp4", dir);
    expect(http.ok && http.target == "http://example.com/a.mp4", "http url");

    const std::vector<std::string> many = {file, "https://example.com/b.mkv", child};
    int ok_count = 0;
    int bad_count = 0;
    for (const auto &item : many) {
        const ResolvedMedia media = resolve_media(item, dir);
        if (media.ok)
            ++ok_count;
        else
            ++bad_count;
    }
    expect(ok_count == 2 && bad_count == 1, "multiple files, a url, and a directory");

    const ResolvedMedia stdin_media = resolve_media("-", dir);
    expect(!stdin_media.ok && stdin_media.error.find("standard input") != std::string::npos, "stdin");

    const std::string weird = dir + "/caf\xff.mp4";
    {
        std::ofstream out(weird, std::ios::binary);
        out << "x";
    }
    const std::string shown = media_display_name(weird, false);
    expect(g_utf8_validate(shown.c_str(), static_cast<gssize>(shown.size()), nullptr), "display basename is utf-8");
    expect(shown.find("caf") != std::string::npos, "display basename keeps the readable part");
    const std::string remote = media_display_name("https://example.com/caf\xff.mp4", true);
    expect(g_utf8_validate(remote.c_str(), static_cast<gssize>(remote.size()), nullptr), "remote name is utf-8");

    const std::string writable = dir + "/data";
    mkdir(writable.c_str(), 0700);
    expect(directory_creatable(writable), "writable data dir");
    expect(directory_creatable(writable + "/missing/recent"), "missing dir under a writable parent");

    const std::string locked = dir + "/locked";
    mkdir(locked.c_str(), 0700);
    chmod(locked.c_str(), 0555);
    expect(!directory_creatable(locked), "read-only directory");
    expect(!directory_creatable(locked + "/share"), "cannot create under a read-only directory");
    chmod(locked.c_str(), 0755);

    if (failures) {
        std::cerr << failures << " failure(s)\n";
        return 1;
    }
    return 0;
}
