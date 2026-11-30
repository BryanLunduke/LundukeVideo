// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <gtkmm.h>

#include "main_window.hpp"

class App : public Gtk::Application {
public:
    static Glib::RefPtr<App> create();

protected:
    App();

    void on_startup() override;
    void on_activate() override;
    void on_open(const Gio::Application::type_vec_files &files, const Glib::ustring &hint) override;
    int on_command_line(const Glib::RefPtr<Gio::ApplicationCommandLine> &command_line) override;

private:
    void ensure_window();
    void install_icon();
    void install_accels();
    MainWindow *window_ = nullptr;
};
