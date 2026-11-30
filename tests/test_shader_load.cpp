// SPDX-License-Identifier: GPL-3.0-or-later

// Loads each CRT shader through libmpv's OpenGL render API and checks that
// mpv accepts it. A red/blue frame has to come back gray for the monochrome
// preset and still colored for the others. Needs $DISPLAY (xvfb-run).

#include "../src/video_effect.hpp"

#include <mpv/client.h>
#include <mpv/render_gl.h>

#include <epoxy/gl.h>
#include <epoxy/glx.h>

#include <X11/Xlib.h>

#include <atomic>
#include <chrono>
#include <clocale>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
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

static int x_error(Display *, XErrorEvent *) {
    return 0;
}

struct Gl {
    Display *dpy = nullptr;
    GLXContext ctx = nullptr;
    GLXPbuffer pbuf = None;
    GLXDrawable window = None;
};

static void gl_free(Gl &gl) {
    if (gl.dpy && gl.ctx) {
        glXMakeCurrent(gl.dpy, None, nullptr);
        glXDestroyContext(gl.dpy, gl.ctx);
    }
    if (gl.dpy && gl.pbuf)
        glXDestroyPbuffer(gl.dpy, gl.pbuf);
    if (gl.dpy && gl.window)
        XDestroyWindow(gl.dpy, gl.window);
    if (gl.dpy)
        XCloseDisplay(gl.dpy);
    gl = {};
}

static bool gl_init(Gl &gl) {
    gl.dpy = XOpenDisplay(nullptr);
    if (!gl.dpy)
        return false;
    const int screen = DefaultScreen(gl.dpy);
    int fb_attribs[] = {GLX_X_RENDERABLE,    True,
                        GLX_DRAWABLE_TYPE,   GLX_PBUFFER_BIT | GLX_WINDOW_BIT,
                        GLX_RENDER_TYPE,     GLX_RGBA_BIT,
                        GLX_RED_SIZE,        8,
                        GLX_GREEN_SIZE,      8,
                        GLX_BLUE_SIZE,       8,
                        GLX_ALPHA_SIZE,      8,
                        None};
    int count = 0;
    GLXFBConfig *configs = glXChooseFBConfig(gl.dpy, screen, fb_attribs, &count);
    if (!configs || count < 1) {
        XFree(configs);
        return false;
    }
    GLXFBConfig config = configs[0];
    XFree(configs);
    XSetErrorHandler(x_error);

    auto create = reinterpret_cast<PFNGLXCREATECONTEXTATTRIBSARBPROC>(
        glXGetProcAddressARB(reinterpret_cast<const GLubyte *>("glXCreateContextAttribsARB")));
    const int profiles[] = {GLX_CONTEXT_COMPATIBILITY_PROFILE_BIT_ARB, GLX_CONTEXT_CORE_PROFILE_BIT_ARB};
    if (create) {
        for (int profile : profiles) {
            int attribs[] = {GLX_CONTEXT_MAJOR_VERSION_ARB, 3, GLX_CONTEXT_MINOR_VERSION_ARB, 2,
                             GLX_CONTEXT_PROFILE_MASK_ARB, profile, None};
            gl.ctx = create(gl.dpy, config, nullptr, True, attribs);
            if (gl.ctx)
                break;
        }
    }
    if (!gl.ctx)
        gl.ctx = glXCreateNewContext(gl.dpy, config, GLX_RGBA_TYPE, nullptr, True);
    if (!gl.ctx)
        return false;

    int pbuf_attribs[] = {GLX_PBUFFER_WIDTH, 64, GLX_PBUFFER_HEIGHT, 64, None};
    gl.pbuf = glXCreatePbuffer(gl.dpy, config, pbuf_attribs);
    if (gl.pbuf && glXMakeContextCurrent(gl.dpy, gl.pbuf, gl.pbuf, gl.ctx))
        return true;

    XVisualInfo *visual = glXGetVisualFromFBConfig(gl.dpy, config);
    if (!visual)
        return false;
    XSetWindowAttributes attr{};
    attr.colormap = XCreateColormap(gl.dpy, RootWindow(gl.dpy, screen), visual->visual, AllocNone);
    gl.window = XCreateWindow(gl.dpy, RootWindow(gl.dpy, screen), 0, 0, 64, 64, 0, visual->depth, InputOutput,
                              visual->visual, CWColormap, &attr);
    XFree(visual);
    XMapWindow(gl.dpy, gl.window);
    XFlush(gl.dpy);
    return glXMakeContextCurrent(gl.dpy, gl.window, gl.window, gl.ctx);
}

static void *gl_proc(void *, const char *name) {
    return reinterpret_cast<void *>(glXGetProcAddressARB(reinterpret_cast<const GLubyte *>(name)));
}

// 320x180, left half red and right half blue, in BT.601 limited-range 4:2:0.
static bool write_y4m(const std::string &path) {
    const int width = 320;
    const int height = 180;
    const int frames = 8;
    std::ofstream out(path, std::ios::binary);
    if (!out)
        return false;
    out << "YUV4MPEG2 W" << width << " H" << height << " F25:1 Ip A16:9 C420mpeg2\n";
    std::string y(static_cast<std::size_t>(width * height), '\0');
    std::string u(static_cast<std::size_t>(width * height / 4), '\0');
    std::string v(u.size(), '\0');
    for (int row = 0; row < height; ++row) {
        for (int col = 0; col < width; ++col)
            y[static_cast<std::size_t>(row * width + col)] = col < width / 2 ? static_cast<char>(81) : static_cast<char>(41);
    }
    const int cw = width / 2;
    const int ch = height / 2;
    for (int row = 0; row < ch; ++row) {
        for (int col = 0; col < cw; ++col) {
            const bool left = col < cw / 2;
            u[static_cast<std::size_t>(row * cw + col)] = left ? static_cast<char>(90) : static_cast<char>(240);
            v[static_cast<std::size_t>(row * cw + col)] = left ? static_cast<char>(240) : static_cast<char>(110);
        }
    }
    for (int i = 0; i < frames; ++i) {
        out << "FRAME\n";
        out.write(y.data(), static_cast<std::streamsize>(y.size()));
        out.write(u.data(), static_cast<std::streamsize>(u.size()));
        out.write(v.data(), static_cast<std::streamsize>(v.size()));
    }
    return out.good();
}

struct Pixel {
    int r = 0;
    int g = 0;
    int b = 0;
};

static Pixel read_pixel(int x, int y) {
    unsigned char px[4] = {0, 0, 0, 0};
    glReadPixels(x, y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
    return Pixel{px[0], px[1], px[2]};
}

static void write_ppm(const std::string &path, int width, int height, const std::vector<unsigned char> &rgba) {
    std::ofstream out(path, std::ios::binary);
    if (!out)
        return;
    out << "P6\n" << width << " " << height << "\n255\n";
    for (int y = height - 1; y >= 0; --y) {
        for (int x = 0; x < width; ++x) {
            const std::size_t i = static_cast<std::size_t>((y * width + x) * 4);
            out.write(reinterpret_cast<const char *>(&rgba[i]), 3);
        }
    }
}

struct Shot {
    bool ok = false;
    std::string errors;
    Pixel left;
    Pixel right;
    int renders = 0;
};

static void note_log(mpv_event *ev, std::string &errors) {
    if (!ev || ev->event_id != MPV_EVENT_LOG_MESSAGE)
        return;
    auto *log = static_cast<mpv_event_log_message *>(ev->data);
    if (!log || !log->text)
        return;
    errors += log->text;
}

static Shot render_shader(const std::string &media, const std::string &shader, bool dumb, int width, int height,
                          const std::string &preview) {
    Shot shot;
    std::setlocale(LC_NUMERIC, "C");
    mpv_handle *mpv = mpv_create();
    if (!mpv) {
        shot.errors = "mpv_create failed\n";
        return shot;
    }
    mpv_set_option_string(mpv, "vo", "libmpv");
    mpv_set_option_string(mpv, "ao", "null");
    mpv_set_option_string(mpv, "hwdec", "no");
    mpv_set_option_string(mpv, "idle", "yes");
    mpv_set_option_string(mpv, "keep-open", "yes");
    mpv_set_option_string(mpv, "pause", "yes");
    mpv_set_option_string(mpv, "terminal", "no");
    mpv_set_option_string(mpv, "msg-level", "all=error");
    mpv_set_option_string(mpv, "interpolation", "no");
    if (mpv_initialize(mpv) < 0) {
        shot.errors = "mpv_initialize failed\n";
        mpv_terminate_destroy(mpv);
        return shot;
    }
    mpv_request_log_messages(mpv, "error");
    // The same bilinear scalers the player uses on llvmpipe. Without them the
    // default scaler paints black, which is not the picture the shader sees.
    mpv_set_property_string(mpv, "scale", "bilinear");
    mpv_set_property_string(mpv, "cscale", "bilinear");
    mpv_set_property_string(mpv, "dscale", "bilinear");
    mpv_set_property_string(mpv, "gpu-dumb-mode", dumb ? "yes" : "no");
    if (!shader.empty()) {
        const char *cmd[] = {"change-list", "glsl-shaders", "set", shader.c_str(), nullptr};
        const int listed = mpv_command(mpv, cmd);
        if (listed < 0) {
            const int prop = mpv_set_property_string(mpv, "glsl-shaders", shader.c_str());
            if (prop < 0)
                shot.errors += std::string("glsl-shaders: ") + mpv_error_string(prop) + "\n";
        }
    }

    mpv_opengl_init_params gl_init{};
    gl_init.get_proc_address = gl_proc;
    mpv_render_param params[] = {
        {MPV_RENDER_PARAM_API_TYPE, const_cast<char *>(MPV_RENDER_API_TYPE_OPENGL)},
        {MPV_RENDER_PARAM_OPENGL_INIT_PARAMS, &gl_init},
        {MPV_RENDER_PARAM_X11_DISPLAY, glXGetCurrentDisplay()},
        {MPV_RENDER_PARAM_INVALID, nullptr},
    };
    mpv_render_context *ctx = nullptr;
    if (mpv_render_context_create(&ctx, mpv, params) < 0) {
        shot.errors += "render context failed\n";
        mpv_terminate_destroy(mpv);
        return shot;
    }
    std::atomic<int> updates{0};
    mpv_render_context_set_update_callback(
        ctx, [](void *data) { static_cast<std::atomic<int> *>(data)->fetch_add(1); }, &updates);

    const char *load[] = {"loadfile", media.c_str(), "replace", nullptr};
    mpv_command(mpv, load);

    const int deadline = 8000;
    int waited = 0;
    bool loaded = false;
    while (waited < deadline && !loaded) {
        mpv_event *ev = mpv_wait_event(mpv, 0.05);
        note_log(ev, shot.errors);
        if (ev->event_id == MPV_EVENT_FILE_LOADED)
            loaded = true;
        else if (ev->event_id == MPV_EVENT_END_FILE) {
            auto *end = static_cast<mpv_event_end_file *>(ev->data);
            if (end && end->reason == MPV_END_FILE_REASON_ERROR)
                shot.errors += "file failed\n";
        }
        waited += 50;
    }
    if (!loaded)
        shot.errors += "file did not load\n";

    GLuint tex = 0;
    GLuint fbo = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);

    waited = 0;
    while (waited < deadline && updates.load() == 0) {
        mpv_wait_event(mpv, 0.05);
        waited += 50;
    }

    mpv_opengl_fbo mpfbo{};
    mpfbo.fbo = static_cast<int>(fbo);
    mpfbo.w = width;
    mpfbo.h = height;
    int flip = 1;
    int block = 0;
    mpv_render_param draw[] = {
        {MPV_RENDER_PARAM_OPENGL_FBO, &mpfbo},
        {MPV_RENDER_PARAM_FLIP_Y, &flip},
        {MPV_RENDER_PARAM_BLOCK_FOR_TARGET_TIME, &block},
        {MPV_RENDER_PARAM_INVALID, nullptr},
    };
    // The first update can be a reconfig before the picture exists.
    waited = 0;
    while (waited < deadline) {
        mpv_event *ev = mpv_wait_event(mpv, 0);
        note_log(ev, shot.errors);
        glClearColor(1.f, 0.f, 1.f, 1.f);
        glClear(GL_COLOR_BUFFER_BIT);
        mpv_render_context_update(ctx);
        const int rendered = mpv_render_context_render(ctx, draw);
        if (rendered < 0)
            shot.errors += std::string("render: ") + mpv_error_string(rendered) + "\n";
        ++shot.renders;
        glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo);
        shot.left = read_pixel(width / 4, height / 2);
        shot.right = read_pixel((3 * width) / 4, height / 2);
        const bool magenta = shot.left.r > 250 && shot.left.g < 8 && shot.left.b > 250;
        const bool painted = ((shot.left.r | shot.left.g | shot.left.b) != 0) && !magenta;
        if (painted)
            break;
        usleep(30000);
        waited += 30;
    }
    if (!preview.empty()) {
        std::vector<unsigned char> rgba(static_cast<std::size_t>(width * height * 4));
        glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
        write_ppm(preview, width, height, rgba);
    }
    glDeleteFramebuffers(1, &fbo);
    glDeleteTextures(1, &tex);

    mpv_render_context_set_update_callback(ctx, nullptr, nullptr);
    mpv_render_context_free(ctx);
    mpv_terminate_destroy(mpv);
    shot.ok = shot.errors.empty();
    return shot;
}

static bool gray(const Pixel &px, int slack) {
    return std::abs(px.r - px.g) <= slack && std::abs(px.g - px.b) <= slack && std::abs(px.r - px.b) <= slack;
}

static bool colored_red(const Pixel &px) {
    return px.r > px.b + 25 && px.r > 40;
}

static bool colored_blue(const Pixel &px) {
    return px.b > px.r + 25 && px.b > 40;
}

static bool video_selected(mpv_handle *mpv) {
    char *vid = nullptr;
    if (mpv_get_property(mpv, "vid", MPV_FORMAT_STRING, &vid) < 0 || !vid)
        return false;
    const bool selected = vid[0] != '\0' && std::strcmp(vid, "no") != 0;
    mpv_free(vid);
    return selected;
}

// None -> effect -> None on one render context. Destroying the context to
// flip gpu-dumb-mode drops the video track on libmpv 0.40.
static void test_live_switch(const std::string &media, const std::string &shader) {
    std::setlocale(LC_NUMERIC, "C");
    mpv_handle *mpv = mpv_create();
    expect(mpv != nullptr, "switch mpv");
    if (!mpv)
        return;
    mpv_set_option_string(mpv, "vo", "libmpv");
    mpv_set_option_string(mpv, "ao", "null");
    mpv_set_option_string(mpv, "hwdec", "no");
    mpv_set_option_string(mpv, "terminal", "no");
    mpv_set_option_string(mpv, "keep-open", "yes");
    mpv_set_option_string(mpv, "loop-file", "inf");
    mpv_set_option_string(mpv, "msg-level", "all=error");
    expect(mpv_initialize(mpv) >= 0, "switch init");
    mpv_set_property_string(mpv, "gpu-dumb-mode", "yes");
    mpv_set_property_string(mpv, "scale", "bilinear");

    mpv_opengl_init_params gl_init{};
    gl_init.get_proc_address = gl_proc;
    mpv_render_param params[] = {
        {MPV_RENDER_PARAM_API_TYPE, const_cast<char *>(MPV_RENDER_API_TYPE_OPENGL)},
        {MPV_RENDER_PARAM_OPENGL_INIT_PARAMS, &gl_init},
        {MPV_RENDER_PARAM_X11_DISPLAY, glXGetCurrentDisplay()},
        {MPV_RENDER_PARAM_INVALID, nullptr},
    };
    mpv_render_context *ctx = nullptr;
    expect(mpv_render_context_create(&ctx, mpv, params) >= 0, "switch context");
    if (!ctx) {
        mpv_terminate_destroy(mpv);
        return;
    }
    const char *load[] = {"loadfile", media.c_str(), "replace", nullptr};
    mpv_command(mpv, load);

    GLuint tex = 0;
    GLuint fbo = 0;
    const int width = 320;
    const int height = 180;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);

    auto draw_for = [&](int ms, Pixel &px) {
        int drawn = 0;
        for (int t = 0; t < ms; t += 20) {
            mpv_wait_event(mpv, 0);
            const uint64_t flags = mpv_render_context_update(ctx);
            if ((flags & MPV_RENDER_UPDATE_FRAME) == 0) {
                usleep(20000);
                continue;
            }
            mpv_opengl_fbo mpfbo{};
            mpfbo.fbo = static_cast<int>(fbo);
            mpfbo.w = width;
            mpfbo.h = height;
            int flip = 1;
            int block = 0;
            mpv_render_param draw[] = {
                {MPV_RENDER_PARAM_OPENGL_FBO, &mpfbo},
                {MPV_RENDER_PARAM_FLIP_Y, &flip},
                {MPV_RENDER_PARAM_BLOCK_FOR_TARGET_TIME, &block},
                {MPV_RENDER_PARAM_INVALID, nullptr},
            };
            if (mpv_render_context_render(ctx, draw) >= 0) {
                glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo);
                px = read_pixel(width / 4, height / 2);
                if ((px.r | px.g | px.b) != 0)
                    ++drawn;
            }
            usleep(20000);
        }
        return drawn;
    };

    Pixel plain{};
    const int plain_frames = draw_for(800, plain);
    const bool plain_vid = video_selected(mpv);
    std::cout << "switch none frames=" << plain_frames << " vid=" << plain_vid << " px " << plain.r << "," << plain.g
              << "," << plain.b << "\n";
    expect(plain_frames > 0, "none draws frames");
    expect(plain_vid, "none keeps vid");
    expect(colored_red(plain), "none is still color");

    // Dumb mode off, then the cheap software-GL settings, then the shader.
    // Same render context. The cheap settings have to still be set after
    // dumb mode has settled, or the expensive path comes back with it.
    expect(mpv_set_property_string(mpv, "gpu-dumb-mode", "no") >= 0, "dumb mode off");
    expect(mpv_set_property_string(mpv, "scale", "bilinear") >= 0, "bilinear after dumb off");
    expect(mpv_set_property_string(mpv, "dither-depth", "no") >= 0, "no dither");
    expect(mpv_set_property_string(mpv, "deband", "no") >= 0, "no deband");
    expect(mpv_set_property_string(mpv, "correct-downscaling", "no") >= 0, "no correct-downscaling");
    expect(mpv_set_property_string(mpv, "sigmoid-upscaling", "no") >= 0, "no sigmoid");
    expect(mpv_set_property_string(mpv, "linear-upscaling", "no") >= 0, "no linear up");
    expect(mpv_set_property_string(mpv, "linear-downscaling", "no") >= 0, "no linear down");
    expect(mpv_set_property_string(mpv, "fbo-format", "rgba8") >= 0, "rgba8 framebuffer");
    const char *set[] = {"change-list", "glsl-shaders", "set", shader.c_str(), nullptr};
    expect(mpv_command(mpv, set) >= 0, "set shader");
    usleep(200000);
    auto expect_prop = [&](const char *name, const char *want) {
        char *value = nullptr;
        const int err = mpv_get_property(mpv, name, MPV_FORMAT_STRING, &value);
        const bool ok = err >= 0 && value && std::strcmp(value, want) == 0;
        if (!ok)
            std::cerr << name << " is '" << (value ? value : "") << "' not '" << want << "'\n";
        expect(ok, name);
        mpv_free(value);
    };
    expect_prop("scale", "bilinear");
    expect_prop("dither-depth", "no");
    expect_prop("deband", "no");
    expect_prop("correct-downscaling", "no");
    expect_prop("sigmoid-upscaling", "no");
    expect_prop("linear-upscaling", "no");
    expect_prop("linear-downscaling", "no");
    expect_prop("fbo-format", "rgba8");
    Pixel effected{};
    const int effect_frames = draw_for(800, effected);
    const bool effect_vid = video_selected(mpv);
    std::cout << "switch effect frames=" << effect_frames << " vid=" << effect_vid << " px " << effected.r << ","
              << effected.g << "," << effected.b << "\n";
    expect(effect_frames > 0, "effect draws frames");
    expect(effect_vid, "effect keeps vid");
    expect(gray(effected, 40), "effect is grayscale");

    const char *clr[] = {"change-list", "glsl-shaders", "clr", "", nullptr};
    // The color shader has not been compiled in this context. Time one draw,
    // then draw it again after a clear. The second draw is the cache hit a
    // later switch gets once the idle precompile has rendered the shader.
    const auto slash = shader.rfind('/');
    const std::string color_shader =
        (slash == std::string::npos ? std::string("crt-color.glsl") : shader.substr(0, slash) + "/crt-color.glsl");
    auto time_shader = [&](const char *path) -> long {
        const char *cmd[] = {"change-list", "glsl-shaders", "set", path, nullptr};
        if (mpv_command(mpv, cmd) < 0)
            return -1;
        mpv_opengl_fbo once{};
        once.fbo = static_cast<int>(fbo);
        once.w = width;
        once.h = height;
        int flip_once = 1;
        int block_once = 0;
        mpv_render_param once_params[] = {
            {MPV_RENDER_PARAM_OPENGL_FBO, &once},
            {MPV_RENDER_PARAM_FLIP_Y, &flip_once},
            {MPV_RENDER_PARAM_BLOCK_FOR_TARGET_TIME, &block_once},
            {MPV_RENDER_PARAM_INVALID, nullptr},
        };
        const auto t0 = std::chrono::steady_clock::now();
        mpv_render_context_render(ctx, once_params);
        return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    };
    const long cold_ms = time_shader(color_shader.c_str());
    expect(mpv_command(mpv, clr) >= 0, "clear before warm switch");
    const long warm_ms = time_shader(color_shader.c_str());
    std::cout << "shader switch cold=" << cold_ms << "ms warm=" << warm_ms << "ms\n";
    expect(warm_ms >= 0 && warm_ms < 50, "a same-size switch stays under 50 ms");
    expect(mpv_command(mpv, clr) >= 0, "clear after warm switch");

    // Shaders cleared, then the framebuffer format, then dumb mode back on.
    expect(mpv_command(mpv, clr) >= 0, "clear shader");
    expect(mpv_set_property_string(mpv, "fbo-format", "auto") >= 0, "restore framebuffer");
    expect(mpv_set_property_string(mpv, "gpu-dumb-mode", "yes") >= 0, "dumb mode on");
    expect_prop("fbo-format", "auto");
    Pixel restored{};
    const int restored_frames = draw_for(800, restored);
    const bool restored_vid = video_selected(mpv);
    std::cout << "switch back frames=" << restored_frames << " vid=" << restored_vid << " px " << restored.r << ","
              << restored.g << "," << restored.b << "\n";
    expect(restored_frames > 0, "none again draws frames");
    expect(restored_vid, "none again keeps vid");
    expect(colored_red(restored), "none again is color");

    glDeleteFramebuffers(1, &fbo);
    glDeleteTextures(1, &tex);
    mpv_render_context_free(ctx);
    mpv_terminate_destroy(mpv);
}

static void show(const char *name, const Shot &shot) {
    std::cout << name << " left " << shot.left.r << "," << shot.left.g << "," << shot.left.b << " right "
              << shot.right.r << "," << shot.right.g << "," << shot.right.b << "\n";
    if (!shot.errors.empty())
        std::cout << name << " log: " << shot.errors;
}

int main(int argc, char **argv) {
    if (!std::getenv("DISPLAY")) {
        std::cout << "DISPLAY unset; skipped shader load\n";
        return 0;
    }
    if (argc < 2) {
        std::cerr << "usage: test_shader_load shader_dir [preview_dir]\n";
        return 2;
    }
    const std::string dir = argv[1];
    const std::string preview = argc >= 3 ? argv[2] : "";
    Gl gl;
    if (!gl_init(gl)) {
        std::cerr << "OpenGL context failed\n";
        gl_free(gl);
        return 1;
    }
    const GLubyte *renderer = glGetString(GL_RENDERER);
    std::cout << "renderer " << (renderer ? reinterpret_cast<const char *>(renderer) : "?") << "\n";

    char media_template[] = "/tmp/lunduke-video-shader-XXXXXX";
    const int tmp = mkstemp(media_template);
    if (tmp < 0) {
        std::cerr << "temp file failed\n";
        gl_free(gl);
        return 1;
    }
    close(tmp);
    const std::string media = std::string(media_template) + ".y4m";
    unlink(media_template);
    if (!write_y4m(media)) {
        std::cerr << "y4m failed\n";
        gl_free(gl);
        return 1;
    }

    const Shot plain = render_shader(media, "", false, 640, 360, preview.empty() ? "" : preview + "/none.ppm");
    show("none", plain);
    expect(plain.ok, "none loads");
    expect(colored_red(plain.left) && colored_blue(plain.right), "none keeps red and blue");

    const std::string bw = dir + "/crt-bw.glsl";
    const Shot mono = render_shader(media, bw, false, 640, 360, preview.empty() ? "" : preview + "/bw.ppm");
    show("bw", mono);
    expect(mono.ok, "bw shader loads");
    expect(gray(mono.left, 40) && gray(mono.right, 40), "bw is grayscale");
    expect(mono.left.r > 25 && mono.right.r > 15, "bw is not black");
    expect(std::abs(mono.left.r - mono.right.r) > 8, "bw still shows the two halves");

    const Shot color = render_shader(media, dir + "/crt-color.glsl", false, 640, 360,
                                     preview.empty() ? "" : preview + "/color.ppm");
    show("color", color);
    expect(color.ok, "color shader loads");
    expect(colored_red(color.left) && colored_blue(color.right), "color keeps red and blue");

    const Shot vhs = render_shader(media, dir + "/crt-vhs.glsl", false, 640, 360,
                                   preview.empty() ? "" : preview + "/vhs.ppm");
    show("vhs", vhs);
    expect(vhs.ok, "vhs shader loads");
    expect(colored_red(vhs.left) && colored_blue(vhs.right), "vhs keeps red and blue");

    // Dumb mode drops user shaders. The same monochrome file must not gray the
    // picture while it is on. The mode is a live property, not a new context.
    const Shot dumb = render_shader(media, bw, true, 640, 360, "");
    show("bw-dumb", dumb);
    expect(dumb.ok, "dumb mode still loads");
    expect(colored_red(dumb.left), "dumb mode ignores the shader");

    const std::string source = [&] {
        std::ifstream in(bw);
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    }();
    const std::string scaled = shader_source_for_scale(source, 2);
    const std::string scaled_path = std::string(media_template) + "-x2.glsl";
    {
        std::ofstream out(scaled_path);
        out << scaled;
    }
    const Shot hidpi = render_shader(media, scaled_path, false, 640, 360, "");
    show("bw-x2", hidpi);
    expect(hidpi.ok, "HiDPI rewrite loads");
    expect(gray(hidpi.left, 40), "HiDPI rewrite is still grayscale");
    unlink(scaled_path.c_str());

    // Playing asks for frames. Pausing must not. The shader's frame uniform
    // does not schedule draws by itself.
    {
        std::setlocale(LC_NUMERIC, "C");
        mpv_handle *mpv = mpv_create();
        expect(mpv != nullptr, "pause probe");
        if (mpv) {
            mpv_set_option_string(mpv, "vo", "libmpv");
            mpv_set_option_string(mpv, "ao", "null");
            mpv_set_option_string(mpv, "hwdec", "no");
            mpv_set_option_string(mpv, "terminal", "no");
            mpv_set_option_string(mpv, "keep-open", "yes");
            mpv_set_option_string(mpv, "loop-file", "inf");
            mpv_set_option_string(mpv, "msg-level", "all=error");
            expect(mpv_initialize(mpv) >= 0, "pause probe init");
            mpv_set_property_string(mpv, "gpu-dumb-mode", "no");
            const char *set[] = {"change-list", "glsl-shaders", "set", bw.c_str(), nullptr};
            if (mpv_command(mpv, set) < 0)
                mpv_set_property_string(mpv, "glsl-shaders", bw.c_str());
            mpv_opengl_init_params gl_init{};
            gl_init.get_proc_address = gl_proc;
            mpv_render_param params[] = {
                {MPV_RENDER_PARAM_API_TYPE, const_cast<char *>(MPV_RENDER_API_TYPE_OPENGL)},
                {MPV_RENDER_PARAM_OPENGL_INIT_PARAMS, &gl_init},
                {MPV_RENDER_PARAM_X11_DISPLAY, glXGetCurrentDisplay()},
                {MPV_RENDER_PARAM_INVALID, nullptr},
            };
            mpv_render_context *ctx = nullptr;
            expect(mpv_render_context_create(&ctx, mpv, params) >= 0, "pause probe context");
            std::atomic<int> updates{0};
            if (ctx) {
                mpv_render_context_set_update_callback(
                    ctx, [](void *data) { static_cast<std::atomic<int> *>(data)->fetch_add(1); }, &updates);
                const char *load[] = {"loadfile", media.c_str(), "replace", nullptr};
                mpv_command(mpv, load);
                const auto pump = [&](int ms) {
                    for (int t = 0; t < ms; t += 20) {
                        mpv_wait_event(mpv, 0);
                        if (updates.load() > 0) {
                            mpv_render_context_update(ctx);
                            GLuint fbo = 0;
                            glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, reinterpret_cast<GLint *>(&fbo));
                            mpv_opengl_fbo mpfbo{};
                            mpfbo.fbo = static_cast<int>(fbo);
                            mpfbo.w = 320;
                            mpfbo.h = 180;
                            int flip = 1;
                            int block = 0;
                            mpv_render_param draw[] = {
                                {MPV_RENDER_PARAM_OPENGL_FBO, &mpfbo},
                                {MPV_RENDER_PARAM_FLIP_Y, &flip},
                                {MPV_RENDER_PARAM_BLOCK_FOR_TARGET_TIME, &block},
                                {MPV_RENDER_PARAM_INVALID, nullptr},
                            };
                            mpv_render_context_render(ctx, draw);
                        }
                        usleep(20000);
                    }
                };
                pump(400);
                const int playing = updates.load();
                mpv_set_property_string(mpv, "pause", "yes");
                pump(200);
                const int settled = updates.load();
                pump(500);
                const int paused = updates.load() - settled;
                std::cout << "pause updates playing=" << playing << " paused=" << paused << "\n";
                expect(playing > 2, "playback requests frames");
                expect(paused <= 1, "paused shader does not request frames");
                mpv_render_context_set_update_callback(ctx, nullptr, nullptr);
                mpv_render_context_free(ctx);
            }
            mpv_terminate_destroy(mpv);
        }
    }

    test_live_switch(media, bw);

    unlink(media.c_str());
    gl_free(gl);

    if (failures) {
        std::cerr << failures << " failure(s)\n";
        return 1;
    }
    return 0;
}
