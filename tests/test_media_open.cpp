// SPDX-License-Identifier: GPL-3.0-or-later

#include "../src/media_open.hpp"
#include "../src/recent_store.hpp"
#include "temp_dir.hpp"

#include <giomm/init.h>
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

static void test_fallback_data_dir() {
    TempDir home("/tmp/lunduke-video-ro-XXXXXX");
    expect(!home.path.empty(), "read-only home");
    if (home.path.empty())
        return;
    chmod(home.path.c_str(), 0555);
    setenv("HOME", home.path.c_str(), 1);
    unsetenv("XDG_DATA_HOME");
    unsetenv("XDG_CACHE_HOME");
    unsetenv("XDG_CONFIG_HOME");

    const std::string stale = "/tmp/lunduke-video-data-AbC123";
    mkdir(stale.c_str(), 0700);
    {
        std::ofstream marker(stale + "/marker");
        marker << "x";
    }

    expect(prepare_user_data_dir(), "fallback data dir");
    const std::string keep = fallback_user_data_dir();
    const char *xdg = std::getenv("XDG_DATA_HOME");
    expect(xdg && keep == xdg, "XDG_DATA_HOME is the per-user directory");
    expect(g_file_test(keep.c_str(), G_FILE_TEST_IS_DIR), "per-user directory exists");
    expect(!g_file_test(stale.c_str(), G_FILE_TEST_EXISTS), "stale data directory was removed");

    expect(prepare_user_data_dir(), "second prepare reuses the directory");
    expect(std::getenv("XDG_DATA_HOME") && keep == std::getenv("XDG_DATA_HOME"), "same directory on the next launch");

    release_fallback_data_dir();
    expect(!g_file_test(keep.c_str(), G_FILE_TEST_EXISTS), "data directory removed on exit");
    unsetenv("XDG_DATA_HOME");

    // Same read-only home. g_get_home_dir() is already cached from the check above.
    chmod(home.path.c_str(), 0555);
    const std::string loose = fallback_user_data_dir();
    mkdir(loose.c_str(), 0777);
    expect(prepare_user_data_dir(), "loose fallback is tightened");
    expect(std::getenv("XDG_DATA_HOME") && loose == std::getenv("XDG_DATA_HOME"), "owned directory is kept");
    expect(fallback_dir_is_safe(loose), "mode is 0700 after chmod");
    release_fallback_data_dir();
    unsetenv("XDG_DATA_HOME");

    expect(symlink("/tmp", loose.c_str()) == 0, "plant a symlink");
    expect(!fallback_dir_is_safe(loose), "a symlink is not a safe directory");
    expect(prepare_user_data_dir(), "symlink fallback gets a new directory");
    const char *replaced = std::getenv("XDG_DATA_HOME");
    expect(replaced && loose != replaced, "the symlink was not used");
    expect(replaced && fallback_dir_is_safe(replaced), "replacement is mode 0700 and owned by us");
    release_fallback_data_dir();
    unsetenv("XDG_DATA_HOME");

    // The per-user path is still a symlink, so the private directory is used.
    // TMPDIR must not move it out of /tmp, or exit cleanup will miss it.
    TempDir other_tmp("/tmp/lunduke-video-tmpdir-XXXXXX");
    expect(!other_tmp.path.empty(), "private tmpdir");
    if (!other_tmp.path.empty()) {
        setenv("TMPDIR", other_tmp.path.c_str(), 1);
        expect(prepare_user_data_dir(), "fallback ignores TMPDIR");
        const char *made = std::getenv("XDG_DATA_HOME");
        const std::string made_path = made ? made : "";
        const std::string prefix = "/tmp/lunduke-video-data-";
        expect(!made_path.empty() && made_path.compare(0, prefix.size(), prefix) == 0,
               "private directory is under /tmp");
        expect(made_path.find(other_tmp.path) == std::string::npos, "private directory is not under TMPDIR");
        expect(fallback_dir_is_safe(made_path), "TMPDIR fallback is mode 0700");
        release_fallback_data_dir();
        expect(!made_path.empty() && !g_file_test(made_path.c_str(), G_FILE_TEST_EXISTS),
               "private directory removed on exit");
        unsetenv("TMPDIR");
        unsetenv("XDG_DATA_HOME");
    }
    unlink(loose.c_str());
    chmod(home.path.c_str(), 0755);
}

int main() {
    test_fallback_data_dir();
    Gio::init();

    TempDir root("/tmp/lunduke-video-open-XXXXXX");
    const std::string dir = root.path;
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

    const std::string colon_dir = dir + "/x:";
    mkdir(colon_dir.c_str(), 0700);
    const std::string colon_file = colon_dir + "/y.mp4";
    {
        std::ofstream out(colon_file, std::ios::binary);
        out << "x";
    }
    const ResolvedMedia colon = resolve_media("x://y.mp4", dir);
    expect(colon.ok && !colon.local_path.empty() && Glib::file_test(colon.target, Glib::FILE_TEST_IS_REGULAR),
           "directory named x: is a file");
    expect(colon.target.find("y.mp4") != std::string::npos, "colon path names y.mp4");
    const ResolvedMedia colon_missing = resolve_media("x://missing.mp4", dir);
    expect(colon_missing.ok && colon_missing.target == "x://missing.mp4" && colon_missing.local_path.empty(),
           "a missing scheme-like name stays a uri");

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
