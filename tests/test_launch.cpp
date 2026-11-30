// SPDX-License-Identifier: GPL-3.0-or-later

#include "../src/launch.hpp"

#include <iostream>
#include <string>
#include <vector>

static int failures = 0;

static void expect(bool ok, const char *label) {
    if (!ok) {
        std::cerr << label << "\n";
        ++failures;
    }
}

static LaunchRequest parse(std::vector<std::string> args) {
    std::vector<char *> argv;
    argv.push_back(const_cast<char *>("lunduke-video"));
    for (std::string &arg : args)
        argv.push_back(arg.data());
    argv.push_back(nullptr);
    return parse_launch_args(static_cast<int>(argv.size()) - 1, argv.data());
}

int main() {
    LaunchRequest empty = parse({});
    expect(!empty.help && !empty.version && empty.items.empty() && empty.unknown.empty(), "no args");

    LaunchRequest one = parse({"/tmp/a.mp4"});
    expect(one.items.size() == 1 && one.items[0] == "/tmp/a.mp4", "one file");

    LaunchRequest many = parse({"/tmp/a.mp4", "b.webm", "https://example.com/c.mkv"});
    expect(many.items.size() == 3, "three items");
    expect(many.items[1] == "b.webm" && many.items[2] == "https://example.com/c.mkv", "order kept");
    expect(looks_like_uri(many.items[2]) && !looks_like_uri(many.items[0]), "uri detect");
    expect(looks_like_uri("http://example.com/a"), "http scheme");
    expect(looks_like_uri("file:///tmp/a"), "file uri");
    expect(looks_like_uri("sftp://host/dir/a.mkv"), "sftp uri");
    expect(looks_like_uri("smb://server/share/a.mp4"), "smb uri");
    expect(looks_like_uri("file:///tmp/a.mp4"), "file uri");
    expect(!looks_like_uri("/tmp/a.mp4"), "plain path");

    LaunchRequest help = parse({"--help", "/tmp/a.mp4"});
    expect(help.help && help.items.empty(), "help wins and skips files");
    expect(parse({"-h"}).help, "short help");

    LaunchRequest version = parse({"--version"});
    expect(version.version && !version.help, "version");

    LaunchRequest dashed = parse({"--", "--help", "-h", "--version"});
    expect(!dashed.help && !dashed.version && dashed.items.size() == 3, "double dash is positional");
    expect(dashed.items[0] == "--help" && dashed.items[2] == "--version", "options after dash are files");

    LaunchRequest unknown = parse({"--bogus", "clip.mp4", "-z"});
    expect(!unknown.help && unknown.unknown.size() == 2, "unknown options");
    expect(unknown.unknown[0] == "--bogus" && unknown.unknown[1] == "-z", "unknown text");
    expect(unknown.items.size() == 1 && unknown.items[0] == "clip.mp4", "file after unknown option");

    LaunchRequest display = parse({"--display", ":1", "clip.mp4"});
    expect(display.unknown.empty() && display.items.size() == 1 && display.items[0] == "clip.mp4",
           "gtk display is not a file");
    expect(launch_display_value(0, nullptr).empty(), "no argv");

    std::vector<std::string> display_args = {"--display", ":1", "clip.mp4"};
    std::vector<char *> display_argv = {const_cast<char *>("lunduke-video")};
    for (std::string &arg : display_args)
        display_argv.push_back(arg.data());
    display_argv.push_back(nullptr);
    expect(launch_display_value(static_cast<int>(display_argv.size()) - 1, display_argv.data()) == ":1",
           "display value");

    std::vector<std::string> eq_args = {"--display=:2", "clip.mp4"};
    std::vector<char *> eq_argv = {const_cast<char *>("lunduke-video")};
    for (std::string &arg : eq_args)
        eq_argv.push_back(arg.data());
    eq_argv.push_back(nullptr);
    expect(launch_display_value(static_cast<int>(eq_argv.size()) - 1, eq_argv.data()) == ":2", "display equals form");

    LaunchRequest stdin_item = parse({"-"});
    expect(stdin_item.unknown.empty() && stdin_item.items.size() == 1 && stdin_item.items[0] == "-",
           "stdin dash is not an unknown option");
    LaunchRequest after_dash = parse({"--", "-"});
    expect(after_dash.items.size() == 1 && after_dash.items[0] == "-", "dash after -- is a file");

    LaunchRequest files = parse({"a.mp4", "b.mkv", "https://example.com/c.webm", "subdir"});
    expect(files.items.size() == 4, "multiple files and a url");
    expect(looks_like_uri(files.items[2]), "url kept");
    expect(files.items[3] == "subdir", "directory is left for open to reject");

    const std::string help_text = launch_help_text();
    expect(help_text.find("--help") != std::string::npos, "help mentions --help");
    expect(help_text.find("--version") != std::string::npos, "help mentions --version");
    expect(help_text.find("http") != std::string::npos, "help mentions urls");
    expect(help_text.find("standard input") != std::string::npos, "help says stdin is unsupported");
    expect(help_text.find("--display") != std::string::npos, "help mentions display");
    expect(help_text.find("Other GTK options are not applied") != std::string::npos,
           "help does not claim every GTK option");
    expect(help_text.find("GTK options such as") == std::string::npos, "old GTK claim is gone");
    expect(help_text.find("separate window") != std::string::npos, "help says display starts another window");
    expect(help_text.find("Double-click") != std::string::npos, "help mentions double-click");
    expect(help_text.find("Right-click") != std::string::npos, "help mentions right-click");
    expect(launch_separate_instance(":1", nullptr), "display starts a separate instance");
    expect(launch_separate_instance("", "1"), "test env starts a separate instance");
    expect(!launch_separate_instance("", nullptr), "a plain launch stays single-instance");
    expect(!launch_separate_instance("", "0"), "zero does not force a separate instance");

    if (failures) {
        std::cerr << failures << " failure(s)\n";
        return 1;
    }
    return 0;
}
