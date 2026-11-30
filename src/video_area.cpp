// SPDX-License-Identifier: GPL-3.0-or-later

#include "video_area.hpp"

#include <gdk/gdkx.h>
#include <epoxy/gl.h>

#include <algorithm>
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
        player_.block_video(std::string("OpenGL is not available. ") + error->message);
        return;
    }

    GdkDisplay *display = get_display()->gobj();
    if (!GDK_IS_X11_DISPLAY(display)) {
        player_.block_video("An X11 display is required (XLibre).");
        return;
    }
    // Passed through so libmpv can open VA-API against this XLibre display.
    // init_gl stops playback and reports the error if the render context fails,
    // so a file cannot play as audio with a black picture.
    Display *x11 = gdk_x11_display_get_xdisplay(display);
    const int scale = std::max(1, get_scale_factor());
    if (!player_.init_gl(x11, scale) && !player_.video_blocked())
        player_.block_video(player_.init_error().empty() ? "OpenGL is not available." : player_.init_error());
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
    // The update callback already queued this draw. Queueing another one here
    // painted every frame twice.
    player_.render(width, height);
    return true;
}
