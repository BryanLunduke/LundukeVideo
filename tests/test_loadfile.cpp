// SPDX-License-Identifier: GPL-3.0-or-later

// Loads a generated file with the same loadfile argv the player uses.
// On libmpv >= 0.38 the index argument is required; "pause=no" in that slot
// is rejected and the file never opens.

#include "../src/playback_policy.hpp"

#include <mpv/client.h>

#include <clocale>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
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

static bool write_wav(const std::string &path) {
    const uint32_t rate = 8000;
    const uint32_t frames = 8000;
    const uint16_t channels = 1;
    const uint16_t bits = 16;
    const uint32_t data_bytes = frames * channels * (bits / 8);
    const uint32_t riff_size = 36 + data_bytes;
    std::ofstream out(path, std::ios::binary);
    if (!out)
        return false;
    auto bytes = [&out](const char *data, std::size_t n) { out.write(data, static_cast<std::streamsize>(n)); };
    auto u16 = [&bytes](uint16_t value) {
        const char data[2] = {static_cast<char>(value & 0xff), static_cast<char>((value >> 8) & 0xff)};
        bytes(data, 2);
    };
    auto u32 = [&bytes](uint32_t value) {
        const char data[4] = {static_cast<char>(value & 0xff), static_cast<char>((value >> 8) & 0xff),
                              static_cast<char>((value >> 16) & 0xff), static_cast<char>((value >> 24) & 0xff)};
        bytes(data, 4);
    };
    bytes("RIFF", 4);
    u32(riff_size);
    bytes("WAVE", 4);
    bytes("fmt ", 4);
    u32(16);
    u16(1);
    u16(channels);
    u32(rate);
    u32(rate * channels * bits / 8);
    u16(channels * bits / 8);
    u16(bits);
    bytes("data", 4);
    u32(data_bytes);
    std::vector<char> samples(data_bytes, 0);
    samples[0] = 0x20;
    samples[1] = 0x20;
    bytes(samples.data(), samples.size());
    return out.good();
}

static int run_load(mpv_handle *mpv, LoadfileCommand command) {
    return mpv_command(mpv, command.args);
}

struct UnlinkFile {
    std::string path;
    ~UnlinkFile() {
        if (!path.empty())
            unlink(path.c_str());
    }
};

int main() {
    char templ[] = "/tmp/lunduke-video-loadfile-XXXXXX";
    const int fd = mkstemp(templ);
    expect(fd >= 0, "mkstemp");
    if (fd < 0)
        return 1;
    close(fd);
    UnlinkFile wav;
    wav.path = templ;
    const std::string wav_path = wav.path;
    expect(write_wav(wav_path), "write wav");
    const char *path = wav_path.c_str();

    std::setlocale(LC_NUMERIC, "C");
    mpv_handle *mpv = mpv_create();
    expect(mpv != nullptr, "mpv_create");
    if (!mpv)
        return 1;
    mpv_set_option_string(mpv, "vo", "null");
    mpv_set_option_string(mpv, "ao", "null");
    mpv_set_option_string(mpv, "idle", "yes");
    mpv_set_option_string(mpv, "terminal", "no");
    mpv_set_option_string(mpv, "keep-open", "yes");
    const int init = mpv_initialize(mpv);
    expect(init >= 0, "mpv_initialize");
    if (init < 0) {
        mpv_terminate_destroy(mpv);
        return 1;
    }

    char *version = nullptr;
    expect(mpv_get_property(mpv, "mpv-version", MPV_FORMAT_STRING, &version) >= 0, "mpv-version");
    const bool has_index = loadfile_takes_index(version);
    std::cout << "mpv-version " << (version ? version : "(null)") << " index=" << (has_index ? 1 : 0) << "\n";
    mpv_free(version);

    const LoadfileCommand good = make_loadfile(has_index, path, "replace", "pause=no");
    const int opened = run_load(mpv, good);
    if (opened < 0)
        std::cerr << "loadfile: " << mpv_error_string(opened) << "\n";
    expect(opened >= 0, "version-matched loadfile succeeds");

    bool loaded = false;
    double pos = 0;
    for (int i = 0; i < 50; ++i) {
        mpv_event *ev = mpv_wait_event(mpv, 0.05);
        if (ev && ev->event_id == MPV_EVENT_FILE_LOADED)
            loaded = true;
        double now = 0;
        if (mpv_get_property(mpv, "time-pos", MPV_FORMAT_DOUBLE, &now) >= 0 && now > pos)
            pos = now;
        if (loaded && pos > 0.05)
            break;
    }
    int pause = 1;
    mpv_get_property(mpv, "pause", MPV_FORMAT_FLAG, &pause);
    expect(loaded, "FILE_LOADED");
    expect(pos > 0.05, "playback advanced");
    expect(pause == 0, "pause=no took effect");

    const LoadfileCommand queued = make_loadfile(has_index, path, "append", nullptr);
    const int appended = run_load(mpv, queued);
    if (appended < 0)
        std::cerr << "append: " << mpv_error_string(appended) << "\n";
    expect(appended >= 0, "append with the same index slot");
    int64_t count = 0;
    mpv_get_property(mpv, "playlist-count", MPV_FORMAT_INT64, &count);
    expect(count >= 2, "queued file is on the playlist");

    // The other argument order must fail on this libmpv. That is the 0.40
    // break: options parsed as the playlist index.
    const LoadfileCommand wrong = make_loadfile(!has_index, path, "replace", "pause=no");
    const int rejected = run_load(mpv, wrong);
    expect(rejected < 0, "mismatched loadfile shape is rejected");

    mpv_terminate_destroy(mpv);
    if (failures) {
        std::cerr << failures << " failure(s)\n";
        return 1;
    }
    return 0;
}
