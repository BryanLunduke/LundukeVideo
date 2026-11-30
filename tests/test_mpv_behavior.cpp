// SPDX-License-Identifier: GPL-3.0-or-later

// Headless libmpv checks for the round-2 playback bugs. vo=null and ao=null,
// and every file lives under a private temp directory.

#include "../src/playback_policy.hpp"
#include "temp_dir.hpp"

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

static int count_external_subs(mpv_handle *mpv) {
    mpv_node node;
    if (mpv_get_property(mpv, "track-list", MPV_FORMAT_NODE, &node) < 0)
        return -1;
    int count = 0;
    if (node.format == MPV_FORMAT_NODE_ARRAY && node.u.list) {
        for (int i = 0; i < node.u.list->num; ++i) {
            const mpv_node &item = node.u.list->values[i];
            if (item.format != MPV_FORMAT_NODE_MAP || !item.u.list)
                continue;
            bool subtitle = false;
            bool external = false;
            auto *list = item.u.list;
            for (int k = 0; k < list->num; ++k) {
                const char *key = list->keys ? list->keys[k] : nullptr;
                if (!key)
                    continue;
                const mpv_node &value = list->values[k];
                if (std::strcmp(key, "type") == 0 && value.format == MPV_FORMAT_STRING && value.u.string)
                    subtitle = std::strcmp(value.u.string, "sub") == 0;
                else if (std::strcmp(key, "external") == 0 && value.format == MPV_FORMAT_FLAG)
                    external = value.u.flag != 0;
                else if (std::strcmp(key, "external-filename") == 0 && value.format == MPV_FORMAT_STRING &&
                         value.u.string && value.u.string[0] != '\0')
                    external = true;
            }
            if (subtitle && external)
                ++count;
        }
    }
    mpv_free_node_contents(&node);
    return count;
}

static bool write_wav(const std::string &path, uint32_t frames) {
    const uint32_t rate = 8000;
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
    std::vector<char> samples(data_bytes, 0);
    if (!samples.empty())
        samples[0] = 0x20;
    bytes(samples.data(), samples.size());
    return out.good();
}

// A couple of seconds of black 160x120 so a seek past the end is a video,
// which is the case where eof-reached stays false.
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

static mpv_handle *make_mpv() {
    std::setlocale(LC_NUMERIC, "C");
    mpv_handle *mpv = mpv_create();
    if (!mpv)
        return nullptr;
    mpv_set_option_string(mpv, "vo", "null");
    mpv_set_option_string(mpv, "ao", "null");
    mpv_set_option_string(mpv, "idle", "yes");
    mpv_set_option_string(mpv, "terminal", "no");
    mpv_set_option_string(mpv, "keep-open", "yes");
    mpv_set_option_string(mpv, "msg-level", "all=error");
    if (mpv_initialize(mpv) < 0) {
        mpv_terminate_destroy(mpv);
        return nullptr;
    }
    return mpv;
}

static bool loadfile_has_index(mpv_handle *mpv) {
    char *version = nullptr;
    if (mpv_get_property(mpv, "mpv-version", MPV_FORMAT_STRING, &version) < 0 || !version)
        return false;
    const bool has_index = loadfile_takes_index(version);
    mpv_free(version);
    return has_index;
}

static int load(mpv_handle *mpv, bool has_index, const char *path, const char *flags, const char *options) {
    LoadfileCommand command = make_loadfile(has_index, path, flags, options);
    return mpv_command(mpv, command.args);
}

static std::string playlist_filename(mpv_handle *mpv, int64_t id) {
    mpv_node node;
    if (mpv_get_property(mpv, "playlist", MPV_FORMAT_NODE, &node) < 0)
        return {};
    std::string found;
    if (node.format == MPV_FORMAT_NODE_ARRAY && node.u.list) {
        for (int i = 0; i < node.u.list->num && found.empty(); ++i) {
            const mpv_node &item = node.u.list->values[i];
            if (item.format != MPV_FORMAT_NODE_MAP || !item.u.list)
                continue;
            int64_t entry_id = -1;
            const char *filename = nullptr;
            for (int k = 0; k < item.u.list->num; ++k) {
                const char *key = item.u.list->keys ? item.u.list->keys[k] : nullptr;
                if (!key)
                    continue;
                const mpv_node &value = item.u.list->values[k];
                if (std::strcmp(key, "id") == 0 && value.format == MPV_FORMAT_INT64)
                    entry_id = value.u.int64;
                else if (std::strcmp(key, "filename") == 0 && value.format == MPV_FORMAT_STRING)
                    filename = value.u.string;
            }
            if (entry_id == id && filename)
                found = filename;
        }
    }
    mpv_free_node_contents(&node);
    return found;
}

static void read_end_state(mpv_handle *mpv, int &eof, int &idle, int &pause, double &pos, double &dur) {
    eof = idle = pause = 0;
    pos = dur = 0;
    mpv_get_property(mpv, "eof-reached", MPV_FORMAT_FLAG, &eof);
    mpv_get_property(mpv, "idle-active", MPV_FORMAT_FLAG, &idle);
    mpv_get_property(mpv, "pause", MPV_FORMAT_FLAG, &pause);
    mpv_get_property(mpv, "time-pos", MPV_FORMAT_DOUBLE, &pos);
    mpv_get_property(mpv, "duration", MPV_FORMAT_DOUBLE, &dur);
}

static bool wait_loaded(mpv_handle *mpv) {
    for (int i = 0; i < 40; ++i) {
        mpv_event *ev = mpv_wait_event(mpv, 0.1);
        if (ev && ev->event_id == MPV_EVENT_FILE_LOADED)
            return true;
    }
    return false;
}

int main() {
    TempDir temp("/tmp/lunduke-video-mpv-XXXXXX");
    const std::string dir = temp.path;
    expect(!dir.empty(), "temp dir");
    if (dir.empty())
        return 1;

    const std::string corrupt = dir + "/corrupt.mkv";
    const std::string empty = dir + "/empty.mp4";
    const std::string truncated = dir + "/truncated.mp4";
    const std::string video = dir + "/clip.y4m";
    const std::string video2 = dir + "/next.y4m";
    const std::string subtitle = dir + "/clip.srt";
    const std::string audio = dir + "/tone.wav";
    {
        std::ofstream out(corrupt, std::ios::binary);
        out << "not a matroska file";
    }
    { std::ofstream out(empty, std::ios::binary); }
    {
        std::ofstream out(truncated, std::ios::binary);
        out << "ftyp";
    }
    expect(write_y4m(video), "write y4m");
    expect(write_y4m(video2), "write second y4m");
    {
        std::ofstream out(subtitle);
        out << "1\n00:00:00,000 --> 00:00:01,000\nHello\n\n";
        expect(static_cast<bool>(out), "write srt");
    }
    expect(write_wav(audio, 8000), "write wav");

    mpv_handle *mpv = make_mpv();
    expect(mpv != nullptr, "mpv");
    if (!mpv)
        return 1;
    const bool has_index = loadfile_has_index(mpv);

    expect(load(mpv, has_index, corrupt.c_str(), "replace", "pause=no") >= 0, "queue corrupt");
    expect(load(mpv, has_index, empty.c_str(), "append", nullptr) >= 0, "queue empty");
    expect(load(mpv, has_index, truncated.c_str(), "append", nullptr) >= 0, "queue truncated");

    PlaylistPathTable table;
    std::vector<std::string> errors;
    for (int i = 0; i < 80 && errors.size() < 3; ++i) {
        mpv_event *ev = mpv_wait_event(mpv, 0.1);
        if (!ev || ev->event_id == MPV_EVENT_NONE)
            continue;
        if (ev->event_id == MPV_EVENT_START_FILE) {
            auto *start = static_cast<mpv_event_start_file *>(ev->data);
            if (start)
                table.remember(start->playlist_entry_id, playlist_filename(mpv, start->playlist_entry_id));
        } else if (ev->event_id == MPV_EVENT_END_FILE) {
            auto *end = static_cast<mpv_event_end_file *>(ev->data);
            if (!end || end->reason != MPV_END_FILE_REASON_ERROR)
                continue;
            std::string path = table.path_for(end->playlist_entry_id);
            if (path.empty())
                path = playlist_filename(mpv, end->playlist_entry_id);
            table.forget(end->playlist_entry_id);
            const char *reason = end->error < 0 ? mpv_error_string(end->error) : "failed";
            errors.push_back(could_not_play(path, reason));
        }
    }
    expect(errors.size() == 3, "three queued errors");
    if (errors.size() == 3) {
        expect(errors[0].find("corrupt.mkv") != std::string::npos, "first error names corrupt.mkv");
        expect(errors[1].find("empty.mp4") != std::string::npos, "second error names empty.mp4");
        expect(errors[2].find("truncated.mp4") != std::string::npos, "third error names truncated.mp4");
        expect(errors[2].find("empty.mp4") == std::string::npos, "third error does not name empty.mp4");
        for (const auto &line : errors)
            std::cout << "error " << line << "\n";
    }

    // H1: a paused file, then a new load with pause=no, plays.
    expect(load(mpv, has_index, audio.c_str(), "replace", "pause=no") >= 0, "load audio");
    expect(wait_loaded(mpv), "audio loaded");
    int flag = 1;
    mpv_set_property(mpv, "pause", MPV_FORMAT_FLAG, &flag);
    mpv_wait_event(mpv, 0.05);
    expect(load(mpv, has_index, audio.c_str(), "replace", "pause=no") >= 0, "reload after pause");
    expect(wait_loaded(mpv), "reloaded");
    int pause = 1;
    double pos = 0;
    for (int i = 0; i < 20; ++i) {
        mpv_wait_event(mpv, 0.05);
        mpv_get_property(mpv, "pause", MPV_FORMAT_FLAG, &pause);
        double now = 0;
        if (mpv_get_property(mpv, "time-pos", MPV_FORMAT_DOUBLE, &now) >= 0 && now > pos)
            pos = now;
        if (pause == 0 && pos > 0.02)
            break;
    }
    expect(pause == 0 && pos > 0.02, "pause then load plays");

    // Pause, seek past the end, Space restarts from 0 on the same item.
    // An external subtitle has to still be there; reloading the entry drops it.
    expect(load(mpv, has_index, video.c_str(), "replace", "pause=no") >= 0, "load video");
    expect(load(mpv, has_index, video2.c_str(), "append", nullptr) >= 0, "queue second video");
    expect(wait_loaded(mpv), "video loaded");
    const char *next[] = {"playlist-next", "force", nullptr};
    expect(mpv_command(mpv, next) >= 0, "move to the second item");
    expect(wait_loaded(mpv), "second item loaded");
    const char *sub_add[] = {"sub-add", subtitle.c_str(), "select", nullptr};
    expect(mpv_command(mpv, sub_add) >= 0, "load external subtitle");
    for (int i = 0; i < 10 && count_external_subs(mpv) < 1; ++i)
        mpv_wait_event(mpv, 0.05);
    expect(count_external_subs(mpv) == 1, "external subtitle is on the file");
    int64_t index_before = -1;
    mpv_get_property(mpv, "playlist-pos", MPV_FORMAT_INT64, &index_before);
    expect(index_before == 1, "restart starts from the second item");
    flag = 1;
    mpv_set_property(mpv, "pause", MPV_FORMAT_FLAG, &flag);
    for (int i = 0; i < 4; ++i)
        mpv_wait_event(mpv, 0.05);
    const char *seek[] = {"seek", "30", "relative+exact", nullptr};
    expect(mpv_command(mpv, seek) >= 0, "seek past end");
    for (int i = 0; i < 8; ++i)
        mpv_wait_event(mpv, 0.05);
    int eof = 0, idle = 0;
    double dur = 0;
    read_end_state(mpv, eof, idle, pause, pos, dur);
    std::cout << "seek-end eof=" << eof << " idle=" << idle << " pause=" << pause << " pos=" << pos
              << " dur=" << dur << "\n";
    const bool at_eof = playback_at_eof(eof != 0, idle != 0, pos, dur);
    expect(at_eof && pause != 0, "seek past end counts as eof while paused");
    expect(pause_toggle_at(at_eof, pause != 0) == PauseToggle::RestartAtZero, "space restarts");
    const char *restart[] = {"seek", "0", eof_restart_seek_mode(), nullptr};
    expect(mpv_command(mpv, restart) >= 0, "seek to 0 absolute");
    flag = 0;
    mpv_set_property(mpv, "pause", MPV_FORMAT_FLAG, &flag);
    double restarted = -1;
    int restarted_pause = 1;
    for (int i = 0; i < 20; ++i) {
        mpv_wait_event(mpv, 0.05);
        mpv_get_property(mpv, "pause", MPV_FORMAT_FLAG, &restarted_pause);
        double now = 0;
        if (mpv_get_property(mpv, "time-pos", MPV_FORMAT_DOUBLE, &now) >= 0)
            restarted = now;
        if (restarted_pause == 0 && restarted >= 0 && restarted + 0.2 < pos)
            break;
    }
    std::cout << "restarted pause=" << restarted_pause << " pos=" << restarted << "\n";
    expect(restarted_pause == 0 && restarted >= 0 && restarted + 0.2 < pos, "playback left the last frame");
    int64_t index_after = -1;
    mpv_get_property(mpv, "playlist-pos", MPV_FORMAT_INT64, &index_after);
    expect(index_after == index_before, "restart stayed on the current item");
    expect(count_external_subs(mpv) == 1, "external subtitle survived the restart");

    mpv_terminate_destroy(mpv);
    if (failures) {
        std::cerr << failures << " failure(s)\n";
        return 1;
    }
    return 0;
}
