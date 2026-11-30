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
    expect(is_http_url(many.items[2]) && !is_http_url(many.items[0]), "http detect");
    expect(is_http_url("http://example.com/a"), "http scheme");
    expect(!is_http_url("file:///tmp/a"), "file uri is not http");
    expect(!is_http_url("httpx://nope"), "not a prefix match");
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

    const std::string help_text = launch_help_text();
    expect(help_text.find("--help") != std::string::npos, "help mentions --help");
    expect(help_text.find("--version") != std::string::npos, "help mentions --version");
    expect(help_text.find("http") != std::string::npos, "help mentions urls");

    if (failures) {
        std::cerr << failures << " failure(s)\n";
        return 1;
    }
    return 0;
}
