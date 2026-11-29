// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <gtkmm.h>

#include "player.hpp"

// OpenGL drawing surface. libmpv renders into the framebuffer GTK already
// bound for this widget.
class VideoArea : public Gtk::GLArea {
public:
    explicit VideoArea(Player &player);

protected:
    void on_realize() override;
    void on_unrealize() override;
    bool on_render(const Glib::RefPtr<Gdk::GLContext> &context) override;

private:
    Player &player_;
};
