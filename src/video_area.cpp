// SPDX-License-Identifier: GPL-3.0-or-later

#include "video_area.hpp"

#include <gdk/gdkx.h>
#include <epoxy/gl.h>

#include <algorithm>
#include <cstdio>
#include <string>

VideoArea::VideoArea(Player &player) : player_(player) {
    set_required_version(3, 2);
    set_has_depth_buffer(false);
    set_has_stencil_buffer(false);
    set_auto_render(true);
    set_can_focus(true);
    set_hexpand(true);
    set_vexpand(true);
    add_events(Gdk::BUTTON_PRESS_MASK | Gdk::BUTTON_RELEASE_MASK | Gdk::POINTER_MOTION_MASK |
               Gdk::SCROLL_MASK | Gdk::ENTER_NOTIFY_MASK | Gdk::LEAVE_NOTIFY_MASK);
}

void VideoArea::queue_frame() {
    if (get_realized() && !has_error())
        queue_render();
}

void VideoArea::on_realize() {
    Gtk::GLArea::on_realize();
    make_current();
    if (GError *error = gtk_gl_area_get_error(GTK_GL_AREA(gobj()))) {
        std::fprintf(stderr, "lunduke-video: GL context: %s\n", error->message);
        player_.block_video(std::string("OpenGL is not available. ") + error->message);
        return;
    }

    GdkDisplay *display = get_display()->gobj();
    if (!GDK_IS_X11_DISPLAY(display)) {
        std::fprintf(stderr, "lunduke-video: an X11 display is required (XLibre).\n");
    } else {
        // Passed through so libmpv can open VA-API against this XLibre display.
        Display *x11 = gdk_x11_display_get_xdisplay(display);
        player_.init_gl(x11);
    }
    // A redraw requested before the widget was realized or mapped was dropped.
    queue_frame();
}

void VideoArea::on_map() {
    Gtk::GLArea::on_map();
    queue_frame();
}

void VideoArea::release_gl() {
    if (!get_realized() || has_error())
        return;
    make_current();
    player_.shutdown_gl();
}

void VideoArea::on_unrealize() {
    // Runs when the widget is unrealized while the C++ object is still alive.
    // Destruction itself does not get here; ~MainWindow calls release_gl().
    release_gl();
    Gtk::GLArea::on_unrealize();
}

bool VideoArea::on_render(const Glib::RefPtr<Gdk::GLContext> &) {
    const int scale = std::max(1, get_scale_factor());
    const int width = std::max(0, get_allocated_width()) * scale;
    const int height = std::max(0, get_allocated_height()) * scale;

    // Clearing every expose wipes the last frame when mpv has nothing new to
    // draw (paused, or held open at the end) and the picture goes black.
    if (!player_.has_file()) {
        glClearColor(0.f, 0.f, 0.f, 1.f);
        glClear(GL_COLOR_BUFFER_BIT);
    }
    if (player_.render(width, height))
        queue_render();
    return true;
}
