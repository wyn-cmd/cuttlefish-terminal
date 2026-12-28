// SPDX-FileCopyrightText: 2026 Reion Wong <reionwong@gmail.com>
// SPDX-License-Identifier: MIT

#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "base/signal.h"
#include "ui/view.h"

#include "terminalpane.h"

namespace term {
class OutputPacer;
}

// One tab: a terminal, or several that share the tab, each split in two as
// often as there is room for. One of them is the active one, which the tab's
// title and the window's menus are about.
class TerminalPage : public cutefish::ui::View
{
public:
    TerminalPage(TerminalWindow* window, const std::string& path, const std::vector<std::string>& command);
    ~TerminalPage() override;

    TerminalPane* activePane() const { return m_active; }
    const std::vector<TerminalPane*>& panes() const { return m_panes; }
    bool hasPane(const TerminalPane* pane) const;

    // The active pane's.
    term::Session& session() const { return m_active->session(); }
    term::TerminalView* terminal() const { return m_active->terminal(); }

    // The tab is in this window now, moved there with its shells.
    void setTerminalWindow(TerminalWindow* window);

    // Set by renaming the tab; empty follows the active pane.
    void setCustomTitle(const std::string& title);
    std::string title() const;

    void applySettings();
    void retranslate();
    void setTabVisible(bool visible);
    void setWindowActive(bool active);
    void startShell();
    void openFind() { m_active->openFind(); }
    void focusTerminal() { m_active->focusTerminal(); }
    bool needsConfirmClose() const;

    // Halves the active pane, a new shell in the right or the lower half;
    // false when the halves would be too small.
    bool split(bool sideBySide);
    // The last pane is the tab's to close.
    void closePane(TerminalPane* pane);
    // The active pane over the whole tab, the others hidden with their shells
    // running on, and back. A split or the pane's end brings them back too.
    void toggleMaximized();
    bool isMaximized() const { return m_maximized; }
    // To the pane on that side of the active one; false without one.
    bool focusTowards(int dx, int dy);

    cutefish::base::Signal<> titleChanged;
    // The last shell ended.
    cutefish::base::Signal<> terminalClosed;

protected:
    void layout() override;
    void paint(cutefish::ui::Painter& painter) override;

private:
    class Divider;
    // A pane, or two halves with a divider between them.
    struct Node
    {
        Node* parent = nullptr;
        TerminalPane* pane = nullptr;
        bool sideBySide = false;
        double ratio = 0.5;
        Divider* divider = nullptr;
        std::unique_ptr<Node> first;
        std::unique_ptr<Node> second;
        cutefish::ui::RectF rect;
    };

    TerminalPane* addPane(const std::string& path, const std::vector<std::string>& command);
    void place(Node& node, const cutefish::ui::RectF& rect);
    Node* nodeOf(Node& node, const TerminalPane* pane) const;
    void activate(TerminalPane* pane);
    void updateFrames();
    void updateVisibility();
    void damagePaneBorder(const TerminalPane* pane);

    TerminalWindow* m_window;
    std::string m_customTitle;
    std::unique_ptr<Node> m_root;
    std::vector<TerminalPane*> m_panes;
    // The panes draw their output in the same frames.
    std::shared_ptr<term::OutputPacer> m_outputPacer;
    TerminalPane* m_active = nullptr;
    TerminalPane* m_maximized = nullptr;
    bool m_tabVisible = true;
    std::vector<std::pair<TerminalPane*, std::vector<cutefish::base::Subscription>>> m_paneConnections;
    std::shared_ptr<bool> m_alive = std::make_shared<bool>(true);
};
