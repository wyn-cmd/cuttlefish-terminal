// SPDX-FileCopyrightText: 2026 Reion Wong <reionwong@gmail.com>
// SPDX-License-Identifier: MIT

#pragma once

#include <memory>
#include <string>
#include <vector>

#include "base/signal.h"
#include "base/timer.h"
#include "ui/view.h"

namespace term {
class Session;
class TerminalView;
}

namespace cutefish::ui {
class Menu;
class ScrollBar;
}

class FindBar;
class TerminalWindow;

// One shell of a tab: its pty, its terminal view with the scroll bar over its
// right margin, the find bar and the context menu.
class TerminalPane : public cutefish::ui::View
{
public:
    // `path` is where the shell starts ("$PWD", "$HOME" or a directory),
    // `command` a program and its arguments to run instead.
    TerminalPane(TerminalWindow* window, const std::string& path, const std::vector<std::string>& command);
    ~TerminalPane() override;

    term::Session& session() const { return *m_session; }
    term::TerminalView* terminal() const { return m_terminal; }

    // The tab is in this window now, moved there with its shell.
    void setTerminalWindow(TerminalWindow* window);
    TerminalWindow* terminalWindow() const { return m_window; }

    std::string title() const;

    // The settings and the window's zoom and colours, applied again.
    void applySettings();
    // The menu closes and the find bar takes the new language, keeping its
    // search; the shell and its output stay as they are.
    void retranslate();

    // Beside other panes the terminal keeps clear of the top edge too.
    void setFramed(bool framed);

    void startShell();
    void openFind();
    void focusTerminal();
    // A drop: paths and links as one shell word each, text pasted.
    void dropUrls(const std::vector<std::string>& urls);

    cutefish::base::Signal<> titleChanged;
    // Its terminal took the keyboard focus.
    cutefish::base::Signal<> focused;
    // The shell ended.
    cutefish::base::Signal<> terminalClosed;

protected:
    void layout() override;
    bool canDrop(const cutefish::ui::DropOffer& offer) const override;
    uint32_t dragUpdate(const cutefish::ui::DragEvent& event) override;
    uint32_t drop(const cutefish::ui::DragEvent& event) override;

private:
    bool handleShortcut(const cutefish::ui::KeyEvent& event);
    void openMenu(double x, double y);
    void updateScrollBar();

    TerminalWindow* m_window;
    bool m_framed = false;
    mutable std::string m_cachedTitle;
    mutable bool m_titleDirty = true;
    std::vector<std::string> m_command;
    std::unique_ptr<term::Session> m_session;
    term::TerminalView* m_terminal;
    cutefish::ui::ScrollBar* m_scrollBar;
    FindBar* m_findBar = nullptr;
    std::unique_ptr<cutefish::ui::Menu> m_menu;
    cutefish::base::Timer m_scrollActivity;
    std::vector<cutefish::base::Subscription> m_connections;

    std::shared_ptr<bool> m_alive = std::make_shared<bool>(true);

    // What the menu was opened over.
    std::string m_menuLink;
    std::string m_menuPath;
    bool m_menuCanPaste = false;
};
