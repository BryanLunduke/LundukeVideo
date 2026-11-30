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
#include <iostream>
#include <signal.h>
#include <string>
#include <unistd.h>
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
                          const char *display, unsigned timeout_ms, bool keep_xdg) {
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
        setenv("LUNDUKE_VIDEO_NON_UNIQUE", "1", 1);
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
