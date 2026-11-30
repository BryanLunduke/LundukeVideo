// SPDX-License-Identifier: GPL-3.0-or-later

// Drives Player the way the window does, with vo=null and ao=null so it does
// not need a GL context. Files are created with mkdtemp.

#include "../src/player.hpp"
#include "temp_dir.hpp"

#include <glibmm/main.h>

#include <cstdint>
#include <cstdlib>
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

static bool write_y4m(const std::string &path) {
    const int width = 160;
    const int height = 120;
    const int frames = 20;
    const std::size_t frame_bytes = static_cast<std::size_t>(width * height * 3 / 2);
    std::ofstream out(path, std::ios::binary);
    if (!out)
        return false;
    out << "YUV4MPEG2 W" << width << " H" << height << " F10:1 Ip A1:1 C420\n";
    const std::string frame(frame_bytes, '\0');
    for (int i = 0; i < frames; ++i) {
        out << "FRAME\n";
        out.write(frame.data(), static_cast<std::streamsize>(frame.size()));
    }
    return out.good();
}

static bool write_wav(const std::string &path) {
    const uint32_t rate = 8000;
        const uint32_t frames = 80000;
    const uint16_t channels = 1;
    const uint16_t bits = 16;
    const uint32_t data_bytes = frames * channels * (bits / 8);
    const uint32_t riff_size = 36 + data_bytes;
    std::ofstream out(path, std::ios::binary);
    if (!out)
        return false;
    auto bytes = [&](const char *data, std::size_t n) { out.write(data, static_cast<std::streamsize>(n)); };
    auto u16 = [&](uint16_t value) {
        const char data[2] = {static_cast<char>(value & 0xff), static_cast<char>((value >> 8) & 0xff)};
        bytes(data, 2);
    };
    auto u32 = [&](uint32_t value) {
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
    std::string samples(data_bytes, '\0');
    samples[0] = '\x20';
    bytes(samples.data(), samples.size());
    return out.good();
}

class Session {
public:
    Session() : loop_(Glib::MainLoop::create()) {
        player_.signal_state().connect([this] {
            const std::string error = player_.take_error();
            if (!error.empty())
                errors_.push_back(error);
            if (stop_errors_ > 0 && static_cast<int>(errors_.size()) >= stop_errors_)
                loop_->quit();
            if (stop_on_file_ && player_.has_file())
                loop_->quit();
            if (stop_serial_ >= 0 && player_.loaded_serial() > stop_serial_)
                loop_->quit();
        });
    }

    void pump(unsigned ms) {
        auto timer = Glib::signal_timeout().connect(
            [this] {
                loop_->quit();
                return false;
            },
            ms);
        loop_->run();
        timer.disconnect();
    }

    Player player_;
    Glib::RefPtr<Glib::MainLoop> loop_;
    std::vector<std::string> errors_;
    int stop_errors_ = 0;
    int stop_serial_ = -1;
    bool stop_on_file_ = false;
};

int main() {
    setenv("LUNDUKE_VIDEO_VO", "null", 1);
    setenv("LUNDUKE_VIDEO_AO", "null", 1);

    TempDir temp("/tmp/lunduke-video-player-XXXXXX");
    const std::string dir = temp.path;
    expect(!dir.empty(), "temp dir");
    if (dir.empty())
        return 1;
    const std::string audio = dir + "/tone.wav";
    const std::string again = dir + "/again.wav";
    const std::string corrupt = dir + "/corrupt.mkv";
    const std::string empty = dir + "/empty.mp4";
    const std::string truncated = dir + "/truncated.mp4";
    expect(write_wav(audio) && write_wav(again), "wav");
    {
        std::ofstream out(corrupt, std::ios::binary);
        out << "not a matroska";
    }
    { std::ofstream out(empty, std::ios::binary); }
    {
        std::ofstream out(truncated, std::ios::binary);
        out << "ftyp";
    }

    {
        Session session;
        expect(session.player_.ok(), "player");
        session.stop_on_file_ = true;
        expect(session.player_.load_file(audio), "load");
        expect(!session.player_.has_file(), "not loaded before the event");
        session.player_.toggle_pause();
        session.pump(3000);
        expect(session.player_.has_file(), "pause-before-load reached the file");
        expect(session.player_.paused(), "space during load paused the file");
        std::cout << "pause-before-load paused=" << session.player_.paused() << "\n";
    }

    {
        Session session;
        session.stop_on_file_ = true;
        expect(session.player_.load_file(audio), "h1 first load");
        session.pump(3000);
        expect(session.player_.has_file(), "h1 loaded");
        if (!session.player_.paused())
            session.player_.toggle_pause();
        for (int i = 0; i < 20 && !session.player_.paused(); ++i)
            session.pump(100);
        expect(session.player_.paused(), "h1 paused");
        session.stop_on_file_ = false;
        const int serial = session.player_.loaded_serial();
        session.stop_serial_ = serial;
        expect(session.player_.load_file(again), "h1 second load");
        session.pump(3000);
        expect(session.player_.loaded_serial() > serial, "h1 file replaced");
        expect(!session.player_.paused(), "pause then load plays");
        std::cout << "h1 paused=" << session.player_.paused() << " pos=" << session.player_.position() << "\n";
    }

    {
        Session session;
        session.stop_on_file_ = true;
        expect(session.player_.load_file(audio), "eof load");
        session.pump(3000);
        expect(session.player_.has_file(), "eof file");
        if (!session.player_.paused())
            session.player_.toggle_pause();
        session.pump(300);
        session.player_.seek_relative(30);
        session.pump(800);
        const bool at_eof = playback_at_eof(false, session.player_.idle(), session.player_.position(),
                                            session.player_.duration()) ||
                            session.player_.position() >= session.player_.duration();
        expect(session.player_.paused(), "still paused after the seek");
        expect(at_eof || session.player_.duration() <= 0, "position reached the end");
        const double end_pos = session.player_.position();
        session.player_.toggle_pause();
        session.pump(800);
        std::cout << "player eof pause=" << session.player_.paused() << " pos=" << session.player_.position()
                  << " end=" << end_pos << " dur=" << session.player_.duration() << "\n";
        expect(!session.player_.paused(), "space at eof plays");
        expect(session.player_.position() + 0.15 < end_pos || session.player_.position() < 0.4,
               "space at eof left the last frame");
    }

    {
        Session session;
        const std::string first = dir + "/a.y4m";
        const std::string second = dir + "/b.y4m";
        const std::string srt = dir + "/b.srt";
        expect(write_y4m(first) && write_y4m(second), "y4m");
        {
            std::ofstream out(srt);
            out << "1\n00:00:00,000 --> 00:00:01,000\nHello\n\n";
        }
        session.stop_on_file_ = true;
        session.player_.load_playlist({first, second});
        session.pump(3000);
        session.stop_on_file_ = false;
        expect(session.player_.playlist_count() >= 2, "two playlist items");
        session.player_.playlist_next();
        for (int i = 0; i < 30 && session.player_.playlist_pos() != 1; ++i)
            session.pump(100);
        expect(session.player_.playlist_pos() == 1, "on the second item");
        if (!session.player_.paused())
            session.player_.toggle_pause();
        for (int i = 0; i < 20 && !session.player_.paused(); ++i)
            session.pump(100);
        session.player_.load_subtitle(srt);
        for (int i = 0; i < 30 && session.player_.subtitle_tracks().empty(); ++i)
            session.pump(100);
        expect(!session.player_.subtitle_tracks().empty(), "external subtitle loaded");
        session.player_.seek_relative(30);
        session.pump(500);
        session.player_.toggle_pause();
        for (int i = 0; i < 20 && (session.player_.paused() || session.player_.position() > 1.0); ++i)
            session.pump(100);
        expect(session.player_.playlist_pos() == 1, "restart kept the current item");
        expect(!session.player_.subtitle_tracks().empty(), "external subtitle survived restart");
        expect(!session.player_.paused(), "restarted item is playing");
        std::cout << "subs=" << session.player_.subtitle_tracks().size()
                  << " pos=" << session.player_.playlist_pos() << " pause=" << session.player_.paused() << "\n";
    }

    {
        Session session;
        session.stop_errors_ = 3;
        session.player_.load_playlist({corrupt, empty, truncated});
        session.pump(5000);
        expect(session.errors_.size() == 3, "three player errors");
        if (session.errors_.size() == 3) {
            expect(session.errors_[0].find("corrupt.mkv") != std::string::npos, "player names corrupt.mkv");
            expect(session.errors_[1].find("empty.mp4") != std::string::npos, "player names empty.mp4");
            expect(session.errors_[2].find("truncated.mp4") != std::string::npos, "player names truncated.mp4");
            expect(session.errors_[2].find("empty.mp4") == std::string::npos, "player does not blame empty.mp4");
            for (const auto &line : session.errors_)
                std::cout << "player " << line << "\n";
        } else {
            for (const auto &line : session.errors_)
                std::cerr << "player " << line << "\n";
        }
    }

    if (failures) {
        std::cerr << failures << " failure(s)\n";
        return 1;
    }
    return 0;
}
