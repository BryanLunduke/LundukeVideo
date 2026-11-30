// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Video-effect choice, the on-disk state line, and the HiDPI rewrite of the
// installed mpv shaders. No GTK and no libmpv, so the launch parser and the
// unit tests can use it.

#include "playback_policy.hpp"

#include <cerrno>
#include <fstream>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

// Off, not None: X11's None macro is 0, and the window includes Xlib.
enum class VideoEffect { Off, Bw, Color, Vhs };

inline const char *video_effect_id(VideoEffect effect) {
    switch (effect) {
    case VideoEffect::Bw:
        return "bw";
    case VideoEffect::Color:
        return "color";
    case VideoEffect::Vhs:
        return "vhs";
    default:
        return "none";
    }
}

inline const char *video_effect_label(VideoEffect effect) {
    switch (effect) {
    case VideoEffect::Bw:
        return "CRT (Black and White TV)";
    case VideoEffect::Color:
        return "CRT (Color TV)";
    case VideoEffect::Vhs:
        return "CRT (Color TV VHS)";
    default:
        return "None";
    }
}

// Installed shader for an effect. None has no file.
inline const char *video_effect_shader_name(VideoEffect effect) {
    switch (effect) {
    case VideoEffect::Bw:
        return "crt-bw.glsl";
    case VideoEffect::Color:
        return "crt-color.glsl";
    case VideoEffect::Vhs:
        return "crt-vhs.glsl";
    default:
        return nullptr;
    }
}

inline std::string video_effect_ascii_lower(std::string text) {
    for (char &c : text) {
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c - 'A' + 'a');
    }
    return text;
}

inline void video_effect_trim(std::string &text) {
    while (!text.empty()) {
        const char c = text.back();
        if (c != '\r' && c != ' ' && c != '\t')
            break;
        text.pop_back();
    }
    std::size_t i = 0;
    while (i < text.size() && (text[i] == ' ' || text[i] == '\t'))
        ++i;
    if (i != 0)
        text.erase(0, i);
}

// Names on the command line. The menu labels are not accepted here; the
// short ids are the ones --effect documents.
inline bool parse_video_effect(const std::string &text, VideoEffect &effect) {
    const std::string id = video_effect_ascii_lower(text);
    if (id == "none" || id == "off")
        effect = VideoEffect::Off;
    else if (id == "bw" || id == "black-and-white" || id == "crt-bw")
        effect = VideoEffect::Bw;
    else if (id == "color" || id == "color-tv" || id == "crt-color")
        effect = VideoEffect::Color;
    else if (id == "vhs" || id == "color-vhs" || id == "crt-vhs")
        effect = VideoEffect::Vhs;
    else
        return false;
    return true;
}

// gpu-dumb-mode disables user shaders. It stays on for a software renderer
// only while no effect is selected. A real GPU never uses it. The property
// is changed on the live render context. Rebuilding that context drops the
// video track on libmpv 0.40.
inline bool software_dumb_mode(bool software_renderer, bool effect_on) {
    return software_renderer && !effect_on;
}

// Order of the live property updates. Dumb mode goes off before shaders are
// set, and shaders are cleared before dumb mode goes back on. Cheap settings,
// including the rgba8 framebuffer, are applied after dumb mode is off. None
// puts the framebuffer format back before dumb mode returns.
enum class EffectGlAction { DumbOff, CheapSettings, ShadersSet, ShadersClear, FboRestore, DumbOn };

inline void effect_gl_actions(bool software, bool effect_on, std::vector<EffectGlAction> &steps) {
    steps.clear();
    if (effect_on) {
        if (software) {
            steps.push_back(EffectGlAction::DumbOff);
            steps.push_back(EffectGlAction::CheapSettings);
        }
        steps.push_back(EffectGlAction::ShadersSet);
        return;
    }
    steps.push_back(EffectGlAction::ShadersClear);
    if (software) {
        steps.push_back(EffectGlAction::FboRestore);
        steps.push_back(EffectGlAction::DumbOn);
    }
}

// A menu choice or --effect is written only after it is known to work.
// None has no shader, so it can be written immediately. A real effect waits
// for one frame. A missing file or a failed compile is not written, and the
// previous file is left as it was.
enum class EffectPersist { Skip, WriteNow, AfterFrame };

inline EffectPersist effect_persist_plan(bool persist, bool failed, bool effect_on) {
    if (!persist || failed)
        return EffectPersist::Skip;
    if (!effect_on)
        return EffectPersist::WriteNow;
    return EffectPersist::AfterFrame;
}

// mpv prints shader compile failures as error log lines. One of those is
// enough to drop the effect for the session.
inline bool shader_log_is_failure(const char *text) {
    if (!text || text[0] == '\0')
        return false;
    const bool about_shader = ascii_contains_ci(text, "shader") || ascii_contains_ci(text, "glsl");
    if (!about_shader)
        return false;
    return ascii_contains_ci(text, "fail") || ascii_contains_ci(text, "error") ||
           ascii_contains_ci(text, "invalid");
}

inline bool video_effect_is_dir(const char *path) {
    if (!path || path[0] == '\0')
        return false;
    struct stat st {};
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

// LUNDUKE_VIDEO_SHADER_DIR wins so an uninstalled build can see data/shaders.
// Otherwise the directory compiled into the binary (the install prefix).
inline std::string video_effect_shader_dir(const char *env_dir, const char *compiled_dir) {
    if (video_effect_is_dir(env_dir))
        return env_dir;
    if (compiled_dir && compiled_dir[0] != '\0')
        return compiled_dir;
    return {};
}

inline std::string video_effect_shader_path(const std::string &dir, VideoEffect effect) {
    const char *name = video_effect_shader_name(effect);
    if (!name || dir.empty())
        return {};
    if (dir.back() == '/')
        return dir + name;
    return dir + "/" + name;
}

// The installed shader says `const float kPixelScale = 1.0;`. A HiDPI window
// rewrites that one assignment so scanlines, the mask, grain, and glow stay
// the same size in logical pixels. Scale 1 returns the source unchanged.
inline std::string shader_source_for_scale(const std::string &source, int scale) {
    if (scale <= 1)
        return source;
    const std::string marker = "const float kPixelScale = 1.0;";
    const auto pos = source.find(marker);
    if (pos == std::string::npos)
        return source;
    std::string out = source;
    out.replace(pos, marker.size(), "const float kPixelScale = " + std::to_string(scale) + ".0;");
    return out;
}

// `$XDG_DATA_HOME/lunduke-video/state`, one `effect=` line. Missing or
// unreadable means None, which is also the default.
inline VideoEffect load_video_effect(const std::string &path) {
    std::ifstream in(path);
    if (!in)
        return VideoEffect::Off;
    std::string line;
    while (std::getline(in, line)) {
        video_effect_trim(line);
        if (line.compare(0, 7, "effect=") != 0)
            continue;
        std::string value = line.substr(7);
        video_effect_trim(value);
        VideoEffect effect = VideoEffect::Off;
        if (parse_video_effect(value, effect))
            return effect;
    }
    return VideoEffect::Off;
}

inline bool video_effect_mkdirs(const std::string &dir) {
    if (dir.empty() || dir == "/")
        return false;
    struct stat st {};
    if (stat(dir.c_str(), &st) == 0)
        return S_ISDIR(st.st_mode);
    const auto slash = dir.find_last_of('/');
    if (slash != std::string::npos && slash > 0 && !video_effect_mkdirs(dir.substr(0, slash)))
        return false;
    return mkdir(dir.c_str(), 0700) == 0 || errno == EEXIST;
}

inline bool save_video_effect(const std::string &path, VideoEffect effect) {
    if (path.empty())
        return false;
    const auto slash = path.find_last_of('/');
    if (slash == std::string::npos || slash == 0)
        return false;
    const std::string dir = path.substr(0, slash);
    if (!video_effect_mkdirs(dir))
        return false;
    const std::string tmp = path + ".tmp";
    {
        std::ofstream out(tmp, std::ios::trunc);
        if (!out)
            return false;
        out << "effect=" << video_effect_id(effect) << "\n";
        if (!out.good()) {
            unlink(tmp.c_str());
            return false;
        }
    }
    if (rename(tmp.c_str(), path.c_str()) != 0) {
        unlink(tmp.c_str());
        return false;
    }
    chmod(path.c_str(), 0600);
    return true;
}
