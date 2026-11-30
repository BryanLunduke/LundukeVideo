// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "video_effect.hpp"

#include <cstring>
#include <string>
#include <vector>

// Command line, kept free of GTK so it can be checked without a display.
// `--` ends options. `--help` and `--version` are handled before any window.

struct LaunchRequest {
    bool help = false;
    bool version = false;
    // --effect was present. "none" is a real choice, distinct from leaving
    // the saved effect alone.
    bool has_effect = false;
    std::string effect;
    // A broken --effect. Printed instead of treating it as an unknown flag.
    std::string error;
    std::vector<std::string> items;
    std::vector<std::string> unknown;
};

// scheme:// including file, http, sftp, and smb.
inline bool looks_like_uri(const std::string &text) {
    const auto scheme = text.find("://");
    if (scheme == std::string::npos || scheme == 0)
        return false;
    for (std::size_t i = 0; i < scheme; ++i) {
        const unsigned char c = static_cast<unsigned char>(text[i]);
        const bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                        c == '+' || c == '-' || c == '.';
        if (!ok)
            return false;
    }
    return true;
}

// GTK and GApplication options. They are not files and not errors.
inline bool launcher_passthrough_option(const char *arg, bool &takes_value) {
    takes_value = false;
    if (!arg)
        return false;
    const char *with_value[] = {"--display", "--gdk-debug", "--gtk-debug", "--gtk-module", "--name", "--class"};
    for (const char *known : with_value) {
        if (std::strcmp(arg, known) == 0) {
            takes_value = true;
            return true;
        }
        const std::string prefix = std::string(known) + "=";
        if (std::strncmp(arg, prefix.c_str(), prefix.size()) == 0)
            return true;
    }
    const char *flags[] = {"--sync", "--g-fatal-warnings", "--gapplication-service"};
    for (const char *known : flags) {
        if (std::strcmp(arg, known) == 0)
            return true;
    }
    return false;
}

inline LaunchRequest parse_launch_args(int argc, char **argv) {
    LaunchRequest request;
    bool positional = false;
    if (!argv)
        return request;
    for (int i = 1; i < argc; ++i) {
        const char *arg = argv[i] ? argv[i] : "";
        if (!positional && std::strcmp(arg, "--") == 0) {
            positional = true;
            continue;
        }
        if (!positional && (std::strcmp(arg, "--help") == 0 || std::strcmp(arg, "-h") == 0)) {
            request.help = true;
            return request;
        }
        if (!positional && std::strcmp(arg, "--version") == 0) {
            request.version = true;
            return request;
        }
        if (!positional && (std::strcmp(arg, "--effect") == 0 || std::strncmp(arg, "--effect=", 9) == 0)) {
            const bool attached = std::strncmp(arg, "--effect=", 9) == 0;
            const char *value = nullptr;
            if (attached) {
                value = arg + 9;
            } else if (i + 1 < argc && argv[i + 1] && argv[i + 1][0] != '\0' && argv[i + 1][0] != '-') {
                value = argv[++i];
            }
            if (!value || value[0] == '\0') {
                request.error = "option --effect requires a value (none, bw, color, or vhs)";
                return request;
            }
            VideoEffect effect = VideoEffect::Off;
            if (!parse_video_effect(value, effect)) {
                request.error = std::string("unknown video effect \"") + value + "\"";
                return request;
            }
            request.has_effect = true;
            request.effect = video_effect_id(effect);
            continue;
        }
        if (!positional && std::strcmp(arg, "-") == 0) {
            // Stdin is not a file mpv is given. Resolved later with a clear error.
            request.items.emplace_back(arg);
            continue;
        }
        if (!positional && arg[0] == '-') {
            bool takes_value = false;
            if (launcher_passthrough_option(arg, takes_value)) {
                if (takes_value && i + 1 < argc && argv[i + 1] && argv[i + 1][0] != '-')
                    ++i;
                continue;
            }
            request.unknown.emplace_back(arg);
            continue;
        }
        request.items.emplace_back(arg);
    }
    return request;
}

// GTK reads DISPLAY when the toolkit starts, and Gtk::Application consumes
// --display without applying it. The value is applied to the environment
// before that happens. Empty when the option is absent.
inline std::string launch_display_value(int argc, char **argv) {
    if (!argv)
        return {};
    bool positional = false;
    for (int i = 1; i < argc; ++i) {
        const char *arg = argv[i] ? argv[i] : "";
        if (!positional && std::strcmp(arg, "--") == 0) {
            positional = true;
            continue;
        }
        if (positional)
            continue;
        if (std::strcmp(arg, "--display") == 0) {
            if (i + 1 < argc && argv[i + 1] && argv[i + 1][0] != '\0')
                return argv[i + 1];
            return {};
        }
        const std::string text(arg);
        const std::string prefix = "--display=";
        if (text.compare(0, prefix.size(), prefix) == 0)
            return text.substr(prefix.size());
    }
    return {};
}

// argv for Gtk::Application, with --effect removed. GApplication rejects
// options it does not know, and a registered option would be stripped
// before a second launch is delivered to the window that is already open.
inline std::vector<std::string> launch_args_without_effect(int argc, char **argv) {
    std::vector<std::string> out;
    if (!argv || argc <= 0)
        return out;
    bool positional = false;
    for (int i = 0; i < argc; ++i) {
        const char *arg = argv[i] ? argv[i] : "";
        if (i > 0 && !positional && std::strcmp(arg, "--") == 0) {
            positional = true;
            out.emplace_back(arg);
            continue;
        }
        if (i > 0 && !positional && std::strcmp(arg, "--effect") == 0) {
            if (i + 1 < argc && argv[i + 1] && argv[i + 1][0] != '\0' && argv[i + 1][0] != '-')
                ++i;
            continue;
        }
        if (i > 0 && !positional && std::strncmp(arg, "--effect=", 9) == 0)
            continue;
        out.emplace_back(arg);
    }
    return out;
}

// --display has to start its own process. A second launch is otherwise handed
// to the instance that is already open, and that instance keeps its display.
inline bool launch_separate_instance(const std::string &display, const char *non_unique) {
    if (!display.empty())
        return true;
    return non_unique != nullptr && non_unique[0] != '\0' && non_unique[0] != '0';
}

inline const char *launch_help_text() {
    return
        "Usage: lunduke-video [OPTION]... [FILE|URL]...\n"
        "\n"
        "Play video and audio. With more than one FILE, the first plays and\n"
        "the rest are queued. Next and Previous move through that playlist.\n"
        "\n"
        "FILE may be a path or a URI (file, http, https, sftp, smb).\n"
        "Reading from standard input (-) is not supported.\n"
        "An unknown option prints this help and exits.\n"
        "--display DISPLAY selects the X display. When a window is already\n"
        "open, --display starts a separate window on that display.\n"
        "Other GTK options are not applied.\n"
        "\n"
        "Options:\n"
        "  -h, --help     Show this help and exit\n"
        "  --version      Show the version and exit\n"
        "  --display DISPLAY\n"
        "                 X display to use. Starts a separate window when one\n"
        "                 is already open, so the display is the one requested.\n"
        "  --effect EFFECT\n"
        "                 Video effect, remembered for the next launch.\n"
        "                 none     no effect (the default)\n"
        "                 bw       CRT (Black and White TV)\n"
        "                 color    CRT (Color TV)\n"
        "                 vhs      CRT (Color TV VHS)\n"
        "                 The effect is drawn on the picture only.\n"
        "  --             Treat the remaining arguments as files\n"
        "\n"
        "Mouse:\n"
        "  Double-click the video for fullscreen. Right-click for the menu.\n"
        "  Video Effect in that menu chooses the same effects as --effect.\n";
}
