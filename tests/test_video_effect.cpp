// SPDX-License-Identifier: GPL-3.0-or-later

// Effect ids, the state file, and the installed shader text. No display.

#include "../src/video_effect.hpp"
#include "temp_dir.hpp"

#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>

#ifndef LUNDUKE_SHADER_SRC
#define LUNDUKE_SHADER_SRC "data/shaders"
#endif

static int failures = 0;

static void expect(bool ok, const char *label) {
    if (!ok) {
        std::cerr << label << "\n";
        ++failures;
    }
}

static std::string read_file(const std::string &path) {
    std::ifstream in(path);
    if (!in)
        return {};
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

int main() {
    VideoEffect effect = VideoEffect::Bw;
    expect(parse_video_effect("none", effect) && effect == VideoEffect::Off, "none");
    expect(parse_video_effect("BW", effect) && effect == VideoEffect::Bw, "bw case");
    expect(parse_video_effect("black-and-white", effect) && effect == VideoEffect::Bw, "bw alias");
    expect(parse_video_effect("color-tv", effect) && effect == VideoEffect::Color, "color alias");
    expect(parse_video_effect("crt-vhs", effect) && effect == VideoEffect::Vhs, "vhs alias");
    expect(!parse_video_effect("neon", effect), "reject unknown");
    expect(!parse_video_effect("", effect), "reject empty");
    expect(std::string(video_effect_id(VideoEffect::Color)) == "color", "id");
    expect(std::string(video_effect_label(VideoEffect::Bw)) == "CRT (Black and White TV)", "bw label");
    expect(std::string(video_effect_label(VideoEffect::Color)) == "CRT (Color TV)", "color label");
    expect(std::string(video_effect_label(VideoEffect::Vhs)) == "CRT (Color TV VHS)", "vhs label");
    expect(std::string(video_effect_label(VideoEffect::Off)) == "None", "none label");

    std::vector<EffectGlAction> on_sw;
    effect_gl_actions(true, true, on_sw);
    expect(on_sw.size() == 3 && on_sw[0] == EffectGlAction::DumbOff && on_sw[1] == EffectGlAction::CheapSettings &&
               on_sw[2] == EffectGlAction::ShadersSet,
           "effect turns dumb mode off before the shader");
    std::vector<EffectGlAction> off_sw;
    effect_gl_actions(true, false, off_sw);
    expect(off_sw.size() == 3 && off_sw[0] == EffectGlAction::ShadersClear && off_sw[1] == EffectGlAction::FboRestore &&
               off_sw[2] == EffectGlAction::DumbOn,
           "none clears the shader and restores the framebuffer before dumb mode");
    expect(effect_persist_plan(true, false, true) == EffectPersist::AfterFrame, "an effect is saved after a frame");
    expect(effect_persist_plan(true, false, false) == EffectPersist::WriteNow, "none is saved immediately");
    expect(effect_persist_plan(true, true, true) == EffectPersist::Skip, "a failed effect is not saved");
    expect(effect_persist_plan(false, false, true) == EffectPersist::Skip, "a startup reload is not rewritten");
    std::vector<EffectGlAction> on_hw;
    effect_gl_actions(false, true, on_hw);
    expect(on_hw.size() == 1 && on_hw[0] == EffectGlAction::ShadersSet, "a GPU only sets the shader");
    expect(shader_log_is_failure("Shader compilation failed"), "compile failure");
    expect(shader_log_is_failure("glsl: invalid"), "invalid glsl");
    expect(!shader_log_is_failure("hwdec failed"), "other errors are not the shader");
    expect(!shader_log_is_failure("shader loaded"), "a plain shader line is not a failure");

    expect(software_dumb_mode(true, false), "software without an effect uses dumb mode");
    expect(!software_dumb_mode(true, true), "an effect turns dumb mode off");
    expect(!software_dumb_mode(false, false), "hardware does not use dumb mode");

    TempDir dir("lunduke-video-effect-XXXXXX");
    expect(!dir.path.empty(), "temp dir");
    const std::string path = dir.path + "/state";
    expect(load_video_effect(path) == VideoEffect::Off, "missing state is none");
    expect(save_video_effect(path, VideoEffect::Vhs), "save vhs");
    expect(load_video_effect(path) == VideoEffect::Vhs, "load vhs");
    expect(save_video_effect(path, VideoEffect::Off), "save none");
    expect(load_video_effect(path) == VideoEffect::Off, "load none");
    {
        std::ofstream out(path);
        out << "effect=color\n";
    }
    expect(load_video_effect(path) == VideoEffect::Color, "hand-written color");
    {
        std::ofstream out(path);
        out << "noise=1\neffect = bw\n";
    }
    // The writer does not put a space around '='. A spaced key is ignored,
    // and the file then means None rather than a guessed effect.
    expect(load_video_effect(path) == VideoEffect::Off, "spaced key is not an effect");
    {
        std::ofstream out(path);
        out << "  effect=bw\n";
    }
    expect(load_video_effect(path) == VideoEffect::Bw, "trimmed effect line");
    expect(!save_video_effect("", VideoEffect::Bw), "empty path does not save");
    const std::string nested = dir.path + "/a/b/state";
    expect(save_video_effect(nested, VideoEffect::Color), "save creates parents");
    expect(load_video_effect(nested) == VideoEffect::Color, "nested state loads");

    const std::string marker = "const float kPixelScale = 1.0;";
    const char *names[] = {"crt-bw.glsl", "crt-color.glsl", "crt-vhs.glsl"};
    const char *hooks[] = {"black and white", "color TV", "VHS"};
    for (int i = 0; i < 3; ++i) {
        const std::string source = read_file(std::string(LUNDUKE_SHADER_SRC) + "/" + names[i]);
        expect(!source.empty(), names[i]);
        expect(source.find("//!HOOK OUTPUT") != std::string::npos, "OUTPUT hook");
        expect(source.find("//!BIND HOOKED") != std::string::npos, "BIND HOOKED");
        expect(source.find("vec4 hook()") != std::string::npos, "hook()");
        expect(source.find("float lv_frame()") != std::string::npos, "wrapped frame counter");
        expect(source.find("float(frame)") == std::string::npos, "frame is not cast directly");
        expect(source.find("1.0 - smoothstep(-0.75, 1.25, d)") != std::string::npos, "rounded edge order");
        expect(source.find("smoothstep(1.") == std::string::npos, "no reversed smoothstep");
        expect(source.find(marker) != std::string::npos, "pixel scale marker");
        expect(source.find("GPL-3.0-or-later") != std::string::npos, "shader license");
        expect(source.find(hooks[i]) != std::string::npos, "shader description");
        const std::string scaled = shader_source_for_scale(source, 2);
        expect(scaled.find("const float kPixelScale = 2.0;") != std::string::npos, "scale rewrite");
        expect(shader_source_for_scale(source, 1) == source, "scale 1 is the installed text");
        expect(shader_source_for_scale(source, 2).find(marker) == std::string::npos, "old scale is gone");
    }
    expect(video_effect_shader_name(VideoEffect::Off) == nullptr, "none has no shader");
    expect(video_effect_shader_path("/usr/share/lunduke-video/shaders", VideoEffect::Bw) ==
               "/usr/share/lunduke-video/shaders/crt-bw.glsl",
           "installed shader path");

    if (failures) {
        std::cerr << failures << " failure(s)\n";
        return 1;
    }
    return 0;
}
