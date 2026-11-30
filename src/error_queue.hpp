// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <string>
#include <vector>

// Startup can fail several files before the main loop draws anything.
// Messages are kept and shown together. A message that arrives while a
// dialog is already up waits, so the dialogs do not stack.
struct ErrorQueue {
    std::vector<std::string> pending;
    bool showing = false;
    bool scheduled = false;

    // True when the caller should schedule the dialog idle.
    bool push(const std::string &message) {
        if (message.empty())
            return false;
        pending.push_back(message);
        if (showing || scheduled)
            return false;
        scheduled = true;
        return true;
    }

    // Text for the dialog that is about to open, or empty when there is
    // nothing to show. Every message queued so far is one dialog.
    std::string take_for_dialog() {
        scheduled = false;
        if (showing || pending.empty())
            return {};
        std::string text;
        for (std::size_t i = 0; i < pending.size(); ++i) {
            if (i != 0)
                text += '\n';
            text += pending[i];
        }
        pending.clear();
        showing = true;
        return text;
    }

    // True when another dialog should be scheduled for messages that arrived
    // while this one was open.
    bool dialog_closed() {
        showing = false;
        if (pending.empty() || scheduled)
            return false;
        scheduled = true;
        return true;
    }
};
