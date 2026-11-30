// SPDX-License-Identifier: GPL-3.0-or-later

// Runs the built binary for help, version, unknown options, --display, and a
// read-only home. The display and home checks need $DISPLAY (xvfb-run).

#include "temp_dir.hpp"

#include <glib.h>

#include <sys/file.h>
#include <sys/stat.h>
#include <sys/wait.h>

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <iostream>
#include <signal.h>
#include <string>
#include <unistd.h>
#include <utility>
#include <vector>

static int failures = 0;

static void expect(bool ok, const char *label) {
    if (!ok) {
        std::cerr << label << "\n";
        ++failures;
    }
}

struct Result {
    int code = -1;
    bool timed_out = false;
    std::string out;
    std::string err;
};

static Result run_process(const std::string &bin, const std::vector<std::string> &args, const char *home,
                          const char *display, unsigned timeout_ms, bool keep_xdg, bool non_unique = true,
                          const std::vector<std::pair<std::string, std::string>> *extra_env = nullptr) {
    int out_pipe[2] = {-1, -1};
    int err_pipe[2] = {-1, -1};
    Result result;
    if (pipe(out_pipe) != 0 || pipe(err_pipe) != 0)
        return result;
    const pid_t pid = fork();
    if (pid < 0)
        return result;
    if (pid == 0) {
        dup2(out_pipe[1], STDOUT_FILENO);
        dup2(err_pipe[1], STDERR_FILENO);
        close(out_pipe[0]);
        close(out_pipe[1]);
        close(err_pipe[0]);
        close(err_pipe[1]);
        if (home) {
            setenv("HOME", home, 1);
            if (!keep_xdg) {
                unsetenv("XDG_DATA_HOME");
                unsetenv("XDG_CACHE_HOME");
                unsetenv("XDG_CONFIG_HOME");
            }
        }
        if (display)
            setenv("DISPLAY", display, 1);
        // A window that is already open on this session must not answer the
        // test, and must not have its data directory removed below.
        // The live-effect test leaves this unset so a second launch is
        // delivered to the window, which is the same path as the menu.
        if (non_unique)
            setenv("LUNDUKE_VIDEO_NON_UNIQUE", "1", 1);
        else
            unsetenv("LUNDUKE_VIDEO_NON_UNIQUE");
        if (extra_env) {
            for (const auto &item : *extra_env)
                setenv(item.first.c_str(), item.second.c_str(), 1);
        }
        std::vector<char *> argv;
        argv.push_back(const_cast<char *>(bin.c_str()));
        for (const auto &arg : args)
            argv.push_back(const_cast<char *>(arg.c_str()));
        argv.push_back(nullptr);
        execv(bin.c_str(), argv.data());
        _exit(127);
    }
    close(out_pipe[1]);
    close(err_pipe[1]);
    const unsigned step = 50;
    unsigned waited = 0;
    int status = 0;
    bool finished = false;
    while (waited < timeout_ms) {
        const pid_t got = waitpid(pid, &status, WNOHANG);
        if (got == pid) {
            finished = true;
            break;
        }
        usleep(step * 1000);
        waited += step;
    }
    if (!finished) {
        result.timed_out = true;
        kill(pid, SIGTERM);
        usleep(200000);
        if (waitpid(pid, &status, WNOHANG) == 0) {
            kill(pid, SIGKILL);
            waitpid(pid, &status, 0);
        }
    }
    char buf[4096];
    ssize_t n = 0;
    while ((n = read(out_pipe[0], buf, sizeof buf)) > 0)
        result.out.append(buf, static_cast<std::size_t>(n));
    while ((n = read(err_pipe[0], buf, sizeof buf)) > 0)
        result.err.append(buf, static_cast<std::size_t>(n));
    close(out_pipe[0]);
    close(err_pipe[0]);
    if (finished && WIFEXITED(status))
        result.code = WEXITSTATUS(status);
    else if (finished && WIFSIGNALED(status))
        result.code = 128 + WTERMSIG(status);
    return result;
}

static int count_substr(const std::string &text, const char *needle) {
    int count = 0;
    for (std::size_t at = 0; (at = text.find(needle, at)) != std::string::npos; at += std::strlen(needle))
        ++count;
    return count;
}

static bool write_text(const std::string &path, const std::string &text) {
    std::ofstream out(path, std::ios::trunc);
    if (!out)
        return false;
    out << text;
    return out.good();
}

static bool write_clip(const std::string &path) {
    std::ofstream out(path, std::ios::binary);
    if (!out)
        return false;
    out << "YUV4MPEG2 W16 H16 F25:1 Ip A1:1 C420\n";
    const std::string plane(16 * 16 + 8 * 8 * 2, static_cast<char>(0x80));
    for (int i = 0; i < 8; ++i) {
        out << "FRAME\n";
        out.write(plane.data(), static_cast<std::streamsize>(plane.size()));
    }
    return out.good();
}

static std::string read_text(const std::string &path) {
    std::ifstream in(path);
    if (!in)
        return {};
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

struct Child {
    pid_t pid = -1;
    int out_fd = -1;
    int err_fd = -1;
};

static Child spawn_process(const std::string &bin, const std::vector<std::string> &args, const char *display,
                           bool non_unique, const std::vector<std::pair<std::string, std::string>> &env) {
    int out_pipe[2] = {-1, -1};
    int err_pipe[2] = {-1, -1};
    Child child;
    if (pipe(out_pipe) != 0 || pipe(err_pipe) != 0)
        return child;
    const pid_t pid = fork();
    if (pid < 0)
        return child;
    if (pid == 0) {
        dup2(out_pipe[1], STDOUT_FILENO);
        dup2(err_pipe[1], STDERR_FILENO);
        close(out_pipe[0]);
        close(out_pipe[1]);
        close(err_pipe[0]);
        close(err_pipe[1]);
        if (display)
            setenv("DISPLAY", display, 1);
        if (non_unique)
            setenv("LUNDUKE_VIDEO_NON_UNIQUE", "1", 1);
        else
            unsetenv("LUNDUKE_VIDEO_NON_UNIQUE");
        for (const auto &item : env)
            setenv(item.first.c_str(), item.second.c_str(), 1);
        std::vector<char *> argv;
        argv.push_back(const_cast<char *>(bin.c_str()));
        for (const auto &arg : args)
            argv.push_back(const_cast<char *>(arg.c_str()));
        argv.push_back(nullptr);
        execv(bin.c_str(), argv.data());
        _exit(127);
    }
    close(out_pipe[1]);
    close(err_pipe[1]);
    child.pid = pid;
    child.out_fd = out_pipe[0];
    child.err_fd = err_pipe[0];
    return child;
}

static Result finish_process(Child &child, unsigned timeout_ms) {
    Result result;
    if (child.pid < 0)
        return result;
    const unsigned step = 50;
    unsigned waited = 0;
    int status = 0;
    bool finished = false;
    while (waited < timeout_ms) {
        const pid_t got = waitpid(child.pid, &status, WNOHANG);
        if (got == child.pid) {
            finished = true;
            break;
        }
        usleep(step * 1000);
        waited += step;
    }
    if (!finished) {
        result.timed_out = true;
        kill(child.pid, SIGTERM);
        usleep(200000);
        if (waitpid(child.pid, &status, WNOHANG) == 0) {
            kill(child.pid, SIGKILL);
            waitpid(child.pid, &status, 0);
        }
    }
    char buf[4096];
    ssize_t n = 0;
    while ((n = read(child.out_fd, buf, sizeof buf)) > 0)
        result.out.append(buf, static_cast<std::size_t>(n));
    while ((n = read(child.err_fd, buf, sizeof buf)) > 0)
        result.err.append(buf, static_cast<std::size_t>(n));
    close(child.out_fd);
    close(child.err_fd);
    child.out_fd = -1;
    child.err_fd = -1;
    child.pid = -1;
    if (finished && WIFEXITED(status))
        result.code = WEXITSTATUS(status);
    else if (finished && WIFSIGNALED(status))
        result.code = 128 + WTERMSIG(status);
    return result;
}

// A broken color shader must not replace a saved bw choice. --effect applies
// it at startup. A second launch applies it to the open window, which is the
// menu's persist path (set_video_effect_id).
static void test_broken_effect_is_not_saved(const std::string &bin, const char *display) {
    GError *error = nullptr;
    gchar *root = g_dir_make_tmp("lunduke-video-effect-XXXXXX", &error);
    if (error) {
        std::cerr << error->message << "\n";
        g_error_free(error);
    }
    expect(root != nullptr, "effect temp dir");
    if (!root)
        return;
    const std::string base(root);
    g_free(root);
    const std::string home = base + "/home";
    const std::string data = base + "/data";
    const std::string shaders = base + "/shaders";
    const std::string state_dir = data + "/lunduke-video";
    expect(g_mkdir_with_parents(home.c_str(), 0700) == 0, "effect home");
    expect(g_mkdir_with_parents(state_dir.c_str(), 0700) == 0, "effect state dir");
    expect(g_mkdir_with_parents(shaders.c_str(), 0700) == 0, "effect shader dir");
    expect(g_mkdir_with_parents((base + "/cache").c_str(), 0700) == 0, "effect cache");
    expect(g_mkdir_with_parents((base + "/config").c_str(), 0700) == 0, "effect config");
    const std::string state_path = state_dir + "/state";
    const std::string clip = base + "/clip.y4m";
    expect(write_text(state_path, "effect=bw\n"), "seed bw");
    expect(write_text(shaders + "/crt-bw.glsl",
                      "//!HOOK OUTPUT\n//!BIND HOOKED\nvec4 hook() { return HOOKED_tex(HOOKED_pos); }\n"),
           "valid bw shader");
    expect(write_text(shaders + "/crt-color.glsl",
                      "//!HOOK OUTPUT\n//!BIND HOOKED\nvec4 hook() { return nope(HOOKED_pos); }\n"),
           "broken color shader");
    expect(write_clip(clip), "clip");

    const std::vector<std::pair<std::string, std::string>> env = {
        {"HOME", home},
        {"XDG_DATA_HOME", data},
        {"XDG_CACHE_HOME", base + "/cache"},
        {"XDG_CONFIG_HOME", base + "/config"},
        {"LUNDUKE_VIDEO_SHADER_DIR", shaders},
        {"LUNDUKE_VIDEO_AO", "null"},
    };

    const Result startup = run_process(bin, {"--effect", "color", clip}, nullptr, display, 3500, true, true, &env);
    const std::string after_startup = read_text(state_path);
    std::cout << "broken --effect state '" << after_startup << "' warnings "
              << count_substr(startup.err, "video effect failed") << "\n";
    if (startup.err.find("video effect failed") == std::string::npos)
        std::cout << startup.err;
    expect(after_startup == "effect=bw\n", "--effect broken shader leaves the saved choice");
    expect(count_substr(startup.err, "video effect failed") == 1, "--effect broken shader warns once");
    expect(startup.err.find("not being called or stuck") == std::string::npos, "--effect has no stuck warning");
    expect(write_text(state_path, "effect=bw\n"), "reseed bw");

    // The open window receives --effect from the second process. That calls
    // the same save path as picking the effect in the menu.
    Child primary = spawn_process(bin, {clip}, display, false, env);
    expect(primary.pid > 0, "menu-path window starts");
    usleep(1500000);
    const Result second = run_process(bin, {"--effect", "color"}, nullptr, display, 2500, true, false, &env);
    usleep(1500000);
    const Result live = finish_process(primary, 500);
    const std::string after_menu = read_text(state_path);
    std::cout << "broken menu state '" << after_menu << "' warnings " << count_substr(live.err, "video effect failed")
              << " second code=" << second.code << " timeout=" << second.timed_out << "\n";
    if (live.err.find("video effect failed") == std::string::npos)
        std::cout << live.err;
    expect(!second.timed_out && second.code == 0, "second --effect is delivered to the open window");
    expect(after_menu == "effect=bw\n", "menu broken shader leaves the saved choice");
    expect(count_substr(live.err, "video effect failed") == 1, "menu broken shader warns once");
    expect(live.err.find("not being called or stuck") == std::string::npos, "menu path has no stuck warning");
    remove_test_tree(base);
}

int main(int argc, char **argv) {
    if (argc < 2) {
        std::cerr << "usage: test_cli /path/to/lunduke-video\n";
        return 2;
    }
    const std::string bin = argv[1];

    const Result help = run_process(bin, {"--help"}, nullptr, nullptr, 3000, true);
    expect(help.code == 0 && help.out.find("Usage:") != std::string::npos, "--help");
    expect(help.out.find("standard input") != std::string::npos, "--help mentions stdin");
    expect(help.out.find("--display") != std::string::npos, "--help mentions display");
    expect(help.out.find("Other GTK options are not applied") != std::string::npos,
           "--help does not claim every GTK option");
    expect(help.out.find("--version") != std::string::npos, "--help mentions version");
    expect(help.out.find("--effect") != std::string::npos, "--help mentions --effect");

    const Result bad_effect = run_process(bin, {"--effect", "neon"}, nullptr, nullptr, 3000, true);
    expect(bad_effect.code == 1 && bad_effect.err.find("unknown video effect") != std::string::npos, "bad --effect");
    const Result bare_effect = run_process(bin, {"--effect"}, nullptr, nullptr, 3000, true);
    expect(bare_effect.code == 1 && bare_effect.err.find("requires a value") != std::string::npos,
           "--effect needs a value");

    const Result version = run_process(bin, {"--version"}, nullptr, nullptr, 3000, true);
    expect(version.code == 0 && version.out.find("1.1.0") != std::string::npos, "--version");

    const Result unknown = run_process(bin, {"--not-an-option", "clip.mp4"}, nullptr, nullptr, 3000, true);
    expect(unknown.code == 1 && unknown.err.find("unknown option") != std::string::npos, "unknown option");

    // "--help" after "--" is a filename. Without a display the program exits
    // instead of printing help. With a display it would open a window.
    if (!std::getenv("DISPLAY")) {
        const Result dashed = run_process(bin, {"--", "--help"}, nullptr, nullptr, 3000, true);
        expect(dashed.code != 0, "double dash is not help");
    }

    if (const char *display = std::getenv("DISPLAY")) {
        const Result wrong = run_process(bin, {"--display", ":63"}, nullptr, display, 2500, true);
        expect(!wrong.timed_out && wrong.code != 0, "--display :63 is not ignored");
        std::cout << "display :63 code=" << wrong.code << " timeout=" << wrong.timed_out << "\n";
        if (!wrong.err.empty())
            std::cout << "display :63 err " << wrong.err;
        const Result right = run_process(bin, {"--display", display}, nullptr, display, 1500, true);
        expect(right.timed_out, "--display $DISPLAY opens a window");
        std::cout << "display self timeout=" << right.timed_out << " code=" << right.code << "\n";

        test_broken_effect_is_not_saved(bin, display);

        GError *error = nullptr;
        gchar *home = g_dir_make_tmp("lunduke-video-home-XXXXXX", &error);
        if (error) {
            std::cerr << error->message << "\n";
            g_error_free(error);
        }
        expect(home != nullptr, "read-only home dir");
        if (home) {
            chmod(home, 0555);
            const Result ro = run_process(bin, {}, home, display, 2000, false);
            expect(ro.err.find("recently used files") == std::string::npos, "no recent-files critical");
            if (ro.err.find("recently used files") != std::string::npos)
                std::cerr << ro.err << "\n";
            chmod(home, 0755);
            remove_test_tree(home);
            // A kill skips atexit. Remove the per-user fallback only when no
            // live process holds its lock. A running player may be using it.
            const std::string fallback = std::string("/tmp/lunduke-video-data-") + std::to_string(getuid());
            const std::string lock_path = fallback + "/.lock";
            const int lock_fd = open(lock_path.c_str(), O_RDWR);
            if (lock_fd < 0) {
                remove_test_tree(fallback);
            } else if (flock(lock_fd, LOCK_EX | LOCK_NB) == 0) {
                remove_test_tree(fallback);
                close(lock_fd);
            } else {
                std::cout << "fallback directory is in use; left in place\n";
                close(lock_fd);
            }
            g_free(home);
        }
    } else {
        std::cout << "DISPLAY unset; skipped --display and read-only home\n";
    }

    if (failures) {
        std::cerr << failures << " failure(s)\n";
        return 1;
    }
    return 0;
}
