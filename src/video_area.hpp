// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <gtkmm.h>

#include "player.hpp"

// OpenGL drawing surface. libmpv renders into the framebuffer GTK already
// bound for this widget.
class VideoArea : public Gtk::GLArea {
public:
    explicit VideoArea(Player &player);

    // Frees the mpv render context while this widget's GL context is current.
    // Safe to call more than once. The window calls it before members are
    // destroyed because gtkmm skips on_unrealize during C++ destruction.
    void release_gl();

protected:
    void on_realize() override;
    void on_unrealize() override;
    void on_map() override;
    bool on_render(const Glib::RefPtr<Gdk::GLContext> &context) override;

private:
    void queue_frame();

    Player &player_;
};
