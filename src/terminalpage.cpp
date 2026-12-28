// SPDX-FileCopyrightText: 2026 Reion Wong <reionwong@gmail.com>
// SPDX-License-Identifier: MIT

#include "terminalpage.h"

#include <algorithm>
#include <cmath>

#include "base/event_loop.h"
#include "ui/event.h"
#include "ui/painter.h"
#include "ui/theme.h"

#include "session.h"
#include "terminalview.h"

#include "terminalwindow.h"

using namespace cutefish::ui;

// The line between two panes, and how far around it the pointer takes hold.
static constexpr double kDividerWidth = 1;
static constexpr double kDividerReach = 4;
static constexpr double kMinimumWidth = 120;
static constexpr double kMinimumHeight = 60;
// A divider dragged this near the middle settles there.
static constexpr double kSnapDistance = 8;

class TerminalPage::Divider : public View
{
public:
    Divider(TerminalPage* page, Node* node)
        : m_page(page)
        , m_node(node)
    {
        setName("tab:divider");
        setCursorShape(node->sideBySide ? CursorShape::ResizeHorizontal : CursorShape::ResizeVertical);
    }

    bool acceptsPointer() const override { return true; }

protected:
    void paint(Painter& painter) override
    {
        const RectF bounds = localRect();
        const Color color = m_page->m_window->chromeForeground().withAlpha(0.2);
        if (m_node->sideBySide)
            painter.fillRect({kDividerReach, 0, kDividerWidth, bounds.height}, color);
        else
            painter.fillRect({0, kDividerReach, bounds.width, kDividerWidth}, color);
    }

    // A double click makes both halves the same size again.
    void pointerPress(const PointerEvent& event) override
    {
        m_grab = (m_node->sideBySide ? event.position.x : event.position.y) - kDividerReach;
        if (event.clickCount == 2)
            setRatio(0.5);
    }

    void pointerMove(const PointerEvent& event) override
    {
        const RectF& rect = m_node->rect;
        const RectF& own = geometry();
        const double extent = (m_node->sideBySide ? rect.width : rect.height) - kDividerWidth;
        const double least = m_node->sideBySide ? kMinimumWidth : kMinimumHeight;
        if (extent < 2 * least)
            return;
        double at = (m_node->sideBySide ? own.x + event.position.x - rect.x : own.y + event.position.y - rect.y)
                - m_grab;
        if (std::abs(at - extent / 2) < kSnapDistance)
            at = extent / 2;
        setRatio(std::clamp(at, least, extent - least) / extent);
    }

private:
    void setRatio(double ratio)
    {
        if (ratio == m_node->ratio)
            return;
        m_node->ratio = ratio;
        m_page->requestLayout();
        m_page->requestPaint();
    }

    TerminalPage* m_page;
    Node* m_node;
    double m_grab = 0;
};

TerminalPage::TerminalPage(TerminalWindow* window, const std::string& path, const std::vector<std::string>& command)
    : m_window(window)
    , m_root(std::make_unique<Node>())
    , m_outputPacer(std::make_shared<term::OutputPacer>())
{
    setName("tab:page");
    m_active = m_root->pane = addPane(path, command);
}

TerminalPage::~TerminalPage()
{
    m_paneConnections.clear();
}

bool TerminalPage::hasPane(const TerminalPane* pane) const
{
    return std::find(m_panes.begin(), m_panes.end(), pane) != m_panes.end();
}

TerminalPane* TerminalPage::addPane(const std::string& path, const std::vector<std::string>& command)
{
    TerminalPane* pane = addChild<TerminalPane>(m_window, path, command);
    pane->terminal()->setOutputPacer(m_outputPacer);
    pane->terminal()->setTabVisible(m_tabVisible);
    m_panes.push_back(pane);
    std::vector<cutefish::base::Subscription> connections;
    connections.push_back(pane->titleChanged.connect([this, pane] {
        if (pane == m_active && m_customTitle.empty())
            titleChanged();
    }));
    connections.push_back(pane->focused.connect([this, pane] { activate(pane); }));
    connections.push_back(pane->terminalClosed.connect([this, pane] {
        // Later: the pane is still in its shell's own handler.
        if (m_panes.size() == 1) {
            terminalClosed();
            return;
        }
        cutefish::base::EventLoop::current()->post([this, pane, alive = std::weak_ptr<bool>(m_alive)] {
            if (!alive.lock() || !hasPane(pane))
                return;
            // Its neighbours' shells may have ended in the meantime.
            if (m_panes.size() == 1)
                terminalClosed();
            else
                closePane(pane);
        });
    }));
    m_paneConnections.emplace_back(pane, std::move(connections));
    return pane;
}

void TerminalPage::setTerminalWindow(TerminalWindow* window)
{
    m_window = window;
    for (TerminalPane* pane : m_panes)
        pane->setTerminalWindow(window);
}

void TerminalPage::setCustomTitle(const std::string& title)
{
    m_customTitle = title;
    titleChanged();
}

std::string TerminalPage::title() const
{
    return m_customTitle.empty() ? m_active->title() : m_customTitle;
}

void TerminalPage::applySettings()
{
    for (TerminalPane* pane : m_panes)
        pane->applySettings();
    requestPaint();
}

void TerminalPage::retranslate()
{
    for (TerminalPane* pane : m_panes)
        pane->retranslate();
}

void TerminalPage::setTabVisible(bool visible)
{
    m_tabVisible = visible;
    updateVisibility();
}

void TerminalPage::setWindowActive(bool active)
{
    for (TerminalPane* pane : m_panes)
        pane->terminal()->setWindowActive(active);
}

void TerminalPage::updateVisibility()
{
    for (TerminalPane* pane : m_panes) {
        const bool shown = !m_maximized || pane == m_maximized;
        pane->setVisible(shown);
        pane->terminal()->setTabVisible(m_tabVisible && shown);
        // Only the active pane's title is displayed in the header and tab bar.
        pane->session().setActive(m_tabVisible && shown && pane == m_active);
    }
}

void TerminalPage::toggleMaximized()
{
    m_maximized = m_maximized || m_panes.size() < 2 ? nullptr : m_active;
    updateFrames();
    m_active->focusTerminal();
}

void TerminalPage::startShell()
{
    m_active->startShell();
}

bool TerminalPage::needsConfirmClose() const
{
    return std::any_of(m_panes.begin(), m_panes.end(),
                       [](const TerminalPane* pane) { return pane->session().needsConfirmClose(); });
}

TerminalPage::Node* TerminalPage::nodeOf(Node& node, const TerminalPane* pane) const
{
    if (node.pane)
        return node.pane == pane ? &node : nullptr;
    Node* found = nodeOf(*node.first, pane);
    return found ? found : nodeOf(*node.second, pane);
}

bool TerminalPage::split(bool sideBySide)
{
    if (m_maximized) {
        toggleMaximized();
        place(*m_root, localRect());
    }
    Node* node = nodeOf(*m_root, m_active);
    const RectF rect = m_active->geometry();
    if (sideBySide ? rect.width < 2 * kMinimumWidth + kDividerWidth : rect.height < 2 * kMinimumHeight + kDividerWidth)
        return false;

    std::string directory = m_active->session().inheritedDirectory();
    TerminalPane* created = addPane(directory.empty() ? "$HOME" : directory, {});
    node->first = std::make_unique<Node>();
    node->second = std::make_unique<Node>();
    node->first->parent = node->second->parent = node;
    node->first->pane = std::exchange(node->pane, nullptr);
    node->second->pane = created;
    node->sideBySide = sideBySide;
    node->ratio = 0.5;
    node->divider = addChild<Divider>(this, node);
    updateFrames();
    created->startShell();
    return true;
}

void TerminalPage::closePane(TerminalPane* pane)
{
    Node* node = nodeOf(*m_root, pane);
    if (!node || !node->parent)
        return;
    // The other half takes the place of both.
    Node* parent = node->parent;
    const std::unique_ptr<View> divider = takeChild(parent->divider);
    std::unique_ptr<Node> kept = std::move(parent->first.get() == node ? parent->second : parent->first);
    kept->parent = parent->parent;
    Node* next = kept.get();
    std::unique_ptr<Node>& slot = !parent->parent ? m_root
            : parent->parent->first.get() == parent ? parent->parent->first
                                                    : parent->parent->second;
    slot = std::move(kept);

    std::erase(m_panes, pane);
    std::erase_if(m_paneConnections, [pane](const auto& entry) { return entry.first == pane; });
    if (pane == m_maximized || m_panes.size() < 2)
        m_maximized = nullptr;
    const bool wasActive = pane == m_active;
    if (wasActive) {
        while (!next->pane)
            next = next->first.get();
        m_active = next->pane;
    }
    takeChild(pane).reset();
    updateFrames();
    if (wasActive) {
        if (m_tabVisible)
            m_active->focusTerminal();
        titleChanged();
    }
}

bool TerminalPage::focusTowards(int dx, int dy)
{
    if (m_maximized)
        return false;
    const RectF from = m_active->geometry();
    const double x = from.x + from.width / 2;
    const double y = from.y + from.height / 2;
    TerminalPane* best = nullptr;
    double nearest = 0;
    for (TerminalPane* pane : m_panes) {
        const RectF to = pane->geometry();
        const bool beyond = dx > 0 ? to.x >= from.x + from.width
                : dx < 0           ? to.x + to.width <= from.x
                : dy > 0           ? to.y >= from.y + from.height
                                   : to.y + to.height <= from.y;
        if (pane == m_active || !beyond)
            continue;
        const double distance = std::hypot(to.x + to.width / 2 - x, to.y + to.height / 2 - y);
        if (!best || distance < nearest) {
            best = pane;
            nearest = distance;
        }
    }
    if (best)
        best->focusTerminal();
    return best;
}

void TerminalPage::damagePaneBorder(const TerminalPane* pane)
{
    if (!pane || m_panes.size() < 2)
        return;
    const RectF r = pane->geometry();
    if (r.width <= 0 || r.height <= 0)
        return;
    requestPaint({r.x, r.y, r.width, 1});
    requestPaint({r.x, r.y + r.height - 1, r.width, 1});
    requestPaint({r.x, r.y + 1, 1, std::max(0.0, r.height - 2)});
    requestPaint({r.x + r.width - 1, r.y + 1, 1, std::max(0.0, r.height - 2)});
}

void TerminalPage::activate(TerminalPane* pane)
{
    if (pane == m_active)
        return;
    TerminalPane* previous = m_active;
    m_active = pane;
    if (previous)
        previous->session().setActive(false);
    const bool shown = !m_maximized || pane == m_maximized;
    pane->session().setActive(m_tabVisible && shown);
    damagePaneBorder(previous);
    damagePaneBorder(pane);
    titleChanged();
}

void TerminalPage::updateFrames()
{
    for (TerminalPane* pane : m_panes)
        pane->setFramed(m_panes.size() > 1);
    // Over the panes, whose margins they reach into to be easy to hold.
    const auto raise = [this](const auto& self, const Node& node) -> void {
        if (node.pane)
            return;
        raiseChild(node.divider);
        node.divider->setVisible(!m_maximized);
        self(self, *node.first);
        self(self, *node.second);
    };
    raise(raise, *m_root);
    updateVisibility();
    requestLayout();
    requestPaint();
}

void TerminalPage::place(Node& node, const RectF& rect)
{
    node.rect = rect;
    if (node.pane) {
        node.pane->setGeometry(rect);
        return;
    }
    const double extent = std::max(0.0, (node.sideBySide ? rect.width : rect.height) - kDividerWidth);
    const double size = std::round(extent * node.ratio);
    const double after = size + kDividerWidth;
    if (node.sideBySide) {
        place(*node.first, {rect.x, rect.y, size, rect.height});
        place(*node.second, {rect.x + after, rect.y, extent - size, rect.height});
        node.divider->setGeometry({rect.x + size - kDividerReach, rect.y, kDividerWidth + 2 * kDividerReach, rect.height});
    } else {
        place(*node.first, {rect.x, rect.y, rect.width, size});
        place(*node.second, {rect.x, rect.y + after, rect.width, extent - size});
        node.divider->setGeometry({rect.x, rect.y + size - kDividerReach, rect.width, kDividerWidth + 2 * kDividerReach});
    }
}

void TerminalPage::layout()
{
    place(*m_root, localRect());
    if (m_maximized)
        m_maximized->setGeometry(localRect());
}

// A line around the active pane, in the margin its terminal leaves.
void TerminalPage::paint(Painter& painter)
{
    if (m_panes.size() < 2)
        return;
    const RectF r = m_active->geometry();
    const Color color = Theme::current().highlight.withAlpha(0.7);
    painter.fillRect({r.x, r.y, r.width, 1}, color);
    painter.fillRect({r.x, r.y + r.height - 1, r.width, 1}, color);
    painter.fillRect({r.x, r.y + 1, 1, r.height - 2}, color);
    painter.fillRect({r.x + r.width - 1, r.y + 1, 1, r.height - 2}, color);
}
