// SPDX-FileCopyrightText: 2026 Reion Wong <reionwong@gmail.com>
// SPDX-License-Identifier: MIT

#include "terminalview.h"

#include <algorithm>
#include <cmath>
#include <filesystem>

#include "base/paths.h"
#include "ui/clipboard.h"
#include "ui/frame_client.h"
#include "ui/window.h"

#include "colorschemes.h"
#include "links.h"
#include "search.h"
#include "session.h"

namespace ui = cutefish::ui;

namespace term {

static constexpr auto kCursorBlinkInterval = std::chrono::milliseconds(600);
static constexpr auto kTextBlinkInterval = std::chrono::milliseconds(500);
// A program that holds the screen longer than this is drawn anyway.
static constexpr auto kRenderHoldLimit = std::chrono::seconds(1);
// The grid's inset from the view's edges, logical pixels.
static constexpr double kGridMargin = 1;

static ui::Color colorOf(uint32_t rgb)
{
    return ui::Color::rgb(rgb);
}

class TerminalView::FrameSync : public ui::FrameClient
{
public:
    FrameSync(ui::Window* window, TerminalView* view)
        : ui::FrameClient(window)
        , m_view(view)
    {
    }

    void request()
    {
        if (!isTicking())
            startTicking();
    }

    void cancel()
    {
        if (isTicking())
            stopTicking();
    }

protected:
    void tick(uint64_t) override
    {
        stopTicking();
        if (m_view->m_deferredUpdate) {
            m_view->m_deferredUpdate = false;
            m_view->updateRenderState();
        }
    }

private:
    TerminalView* m_view;
};

TerminalView::TerminalView()
{
    setName("terminal:view");
    setTracksHover(true);
    View::setCursorShape(ui::CursorShape::Text);

    ghostty_render_state_new(nullptr, &m_state);
    ghostty_render_state_row_iterator_new(nullptr, &m_rows);
    ghostty_render_state_row_cells_new(nullptr, &m_cells);
    // The row below the viewport, which a touchpad scroll between lines
    // shows part of; the grid only ever moves up from the viewport's top.
    const GhosttyRenderStateOverscan overscan{0, 1};
    ghostty_render_state_set(m_state, GHOSTTY_RENDER_STATE_OPT_OVERSCAN, &overscan);

    ghostty_selection_gesture_new(nullptr, &m_gesture);
    ghostty_selection_gesture_event_new(nullptr, &m_pressEvent, GHOSTTY_SELECTION_GESTURE_EVENT_TYPE_PRESS);
    ghostty_selection_gesture_event_new(nullptr, &m_dragEvent, GHOSTTY_SELECTION_GESTURE_EVENT_TYPE_DRAG);
    ghostty_selection_gesture_event_new(nullptr, &m_releaseEvent, GHOSTTY_SELECTION_GESTURE_EVENT_TYPE_RELEASE);
    ghostty_selection_gesture_event_new(nullptr, &m_tickEvent, GHOSTTY_SELECTION_GESTURE_EVENT_TYPE_AUTOSCROLL_TICK);

    m_cursorBlinkTimer.setInterval(kCursorBlinkInterval);
    m_cursorBlinkTimer.onTimeout = [this] { blinkCursor(); };
    m_textBlinkTimer.setInterval(kTextBlinkInterval);
    m_textBlinkTimer.onTimeout = [this] {
        if (!m_tabVisible || m_windowStalled || !window() || !window()->isActive() || !hasFocus() || !hasBlinkingText()) {
            m_textBlinkTimer.stop();
            m_textHidden = false;
            return;
        }
        m_textHidden = !m_textHidden;
        for (size_t line = 0; line < m_blinkingRows.size(); ++line) {
            if (m_blinkingRows[line])
                damage(rowRect(int(line)));
        }
    };
    m_textInputLater.setSingleShot(true);
    m_textInputLater.setInterval(std::chrono::milliseconds(200));
    m_textInputLater.onTimeout = [this] {
        if (hasKeyboard())
            updateTextInput();
    };
    m_holdTimeout.setSingleShot(true);
    m_holdTimeout.onTimeout = [this] {
        if (Terminal* terminal = this->terminal()) {
            GhosttyTerminalModeConfig mode{GHOSTTY_MODE_SYNCHRONIZED_OUTPUT, false};
            ghostty_terminal_set(terminal->handle(), GHOSTTY_TERMINAL_OPT_MODE, &mode);
        }
        m_held = false;
        scheduleUpdate();
    };
    m_autoscroll.setInterval(std::chrono::milliseconds(15));
    m_autoscroll.onTimeout = [this] { autoscroll(); };

    setColorScheme(std::string());
}

TerminalView::~TerminalView()
{
    *m_alive = false;
    m_outputPacer->cancel(this);
    m_frameSync.reset();
    m_search.reset();
    ghostty_selection_gesture_event_free(m_tickEvent);
    ghostty_selection_gesture_event_free(m_releaseEvent);
    ghostty_selection_gesture_event_free(m_dragEvent);
    ghostty_selection_gesture_event_free(m_pressEvent);
    ghostty_selection_gesture_free(m_gesture, terminal() ? terminal()->handle() : nullptr);
    if (Terminal* terminal = this->terminal())
        terminal->onRenderHold = nullptr;
    ghostty_render_state_row_cells_free(m_cells);
    ghostty_render_state_row_iterator_free(m_rows);
    ghostty_render_state_free(m_state);
}

Terminal* TerminalView::terminal() const
{
    return m_session ? &m_session->terminal() : nullptr;
}

void TerminalView::setSession(Session* session)
{
    m_sessionConnections.clear();
    m_session = session;
    if (!session)
        return;

    m_sessionConnections.push_back(session->outputReceived.connect([this] { scheduleOutputUpdate(); }));
    m_sessionConnections.push_back(session->bell.connect([this] {
        if (m_notifiesBell)
            notifyBell();
    }));
    session->terminal().onRenderHold = [this](bool held) {
        // The frame the program wants left on screen is the terminal as it is now.
        if (held && !m_held) {
            ghostty_render_state_update(m_state, terminal()->handle());
            m_holdTimeout.start(kRenderHoldLimit);
        } else if (!held) {
            m_holdTimeout.stop();
        }
        m_held = held;
    };
    setColorScheme(m_colorScheme);
    applyCursorStyle();
    updateSessionRelaxed();
    updateGeometry();
    scheduleUpdate();
}

void TerminalView::setOutputPacer(std::shared_ptr<OutputPacer> pacer)
{
    if (!pacer || pacer == m_outputPacer)
        return;
    const bool waiting = m_outputPacer->isWaiting(this);
    m_outputPacer->cancel(this);
    m_outputPacer = std::move(pacer);
    if (waiting)
        scheduleOutputUpdate();
}

void TerminalView::setTabVisible(bool visible)
{
    if (visible == m_tabVisible)
        return;
    m_tabVisible = visible;
    if (m_session)
        m_session->setActive(visible);
    if (!visible) {
        if (m_outputPacer->isWaiting(this)) {
            m_outputPacer->cancel(this);
            m_deferredUpdate = true;
        }
        m_cursorBlinkTimer.stop();
        m_cursorHidden = false;
        m_textBlinkTimer.stop();
        m_textHidden = false;
        m_textInputLater.stop();
        if (m_frameSync)
            m_frameSync->cancel();
        m_framePending = false;
        return;
    }
    if (m_deferredUpdate || m_updatePending) {
        m_deferredUpdate = false;
        m_updatePending = false;
        updateRenderState();
    }
    noteActivity();
    updateCursorBlinkTimer();
    updateTextBlinkTimer();
}

void TerminalView::setColorScheme(const std::string& name)
{
    if (m_colorSchemeApplied && name == m_colorScheme && m_session == m_colorSchemeSession)
        return;
    m_colorScheme = name;
    m_colorSchemeApplied = true;
    m_colorSchemeSession = m_session;
    const ColorScheme& scheme = colorScheme(name);
    m_background = colorOf(scheme.background);
    m_foreground = colorOf(scheme.foreground);
    if (Terminal* terminal = this->terminal())
        terminal->setColorScheme(scheme);
    scheduleUpdate();
    requestPaint();
}

void TerminalView::setBackgroundOpacity(double opacity)
{
    const double clamped = std::clamp(opacity, 0.0, 1.0);
    if (clamped == m_opacity)
        return;
    m_opacity = clamped;
    requestPaint();
}

void TerminalView::setLinkColor(ui::Color color)
{
    if (color == m_linkColor)
        return;
    m_linkColor = color;
    damageLinkSegments(m_linkSegments);
}

void TerminalView::setTerminalFont(const std::string& family, double pointSize)
{
    if (family == m_fontFamily && pointSize == m_fontPointSize)
        return;
    m_fontFamily = family;
    m_fontPointSize = pointSize;
    m_font.setFont(family, pointSize);
    updateGeometry();
    requestPaint();
}

void TerminalView::setBlinkingCursor(bool blinking)
{
    if (blinking != m_blinkingCursor)
        noteActivity();
    m_blinkingCursor = blinking;
    applyCursorStyle();
}

void TerminalView::setCursorShape(int shape)
{
    m_cursorShape = std::clamp(shape, 0, 2);
    applyCursorStyle();
}

// The settings are the cursor's defaults; a program's DECSCUSR overrides them.
void TerminalView::applyCursorStyle()
{
    Terminal* terminal = this->terminal();
    const std::pair<int, bool> style{m_cursorShape, m_blinkingCursor};
    if (!terminal || style == m_appliedCursorStyle)
        return;
    m_appliedCursorStyle = style;
    const GhosttyCursorStyle shape = m_cursorShape == 1 ? GHOSTTY_CURSOR_STYLE_UNDERLINE
            : m_cursorShape == 2                       ? GHOSTTY_CURSOR_STYLE_BAR
                                                       : GHOSTTY_CURSOR_STYLE_BLOCK;
    ghostty_terminal_set(terminal->handle(), GHOSTTY_TERMINAL_OPT_DEFAULT_CURSOR_STYLE, &shape);
    ghostty_terminal_set(terminal->handle(), GHOSTTY_TERMINAL_OPT_DEFAULT_CURSOR_BLINK, &m_blinkingCursor);
    // DECSCUSR 0 takes the defaults, until a program sets a style of its own.
    if (!terminal->usesAlternateScreen())
        terminal->write("\033[0 q");
    scheduleUpdate();
}

double TerminalView::scale() const
{
    const ui::Window* window = this->window();
    return window ? window->scale() : 1;
}

double TerminalView::cellHeightLogical() const
{
    return m_font.metrics().height / m_font.scale();
}

int TerminalView::gridLeft() const
{
    return int(std::lround(kGridMargin * m_font.scale()));
}

int TerminalView::gridTop() const
{
    return int(std::lround(kGridMargin * m_font.scale()));
}

std::pair<int, int> TerminalView::cellAt(ui::PointF point) const
{
    const CellMetrics& cell = m_font.metrics();
    const double s = m_font.scale();
    const double x = point.x * s - gridLeft();
    const double y = point.y * s - gridTop() + m_scrollOffset * s;
    return {std::clamp(int(std::floor(x / cell.width)), 0, m_columns - 1),
            std::clamp(int(std::floor(y / cell.height)), 0, m_lines - 1)};
}

static ui::RectF intersectRect(const ui::RectF& a, const ui::RectF& b)
{
    const double x0 = std::max(a.x, b.x);
    const double y0 = std::max(a.y, b.y);
    const double x1 = std::min(a.x + a.width, b.x + b.width);
    const double y1 = std::min(a.y + a.height, b.y + b.height);
    if (x1 <= x0 || y1 <= y0)
        return {};
    return {x0, y0, x1 - x0, y1 - y0};
}

ui::RectF TerminalView::rowRect(int line, int count) const
{
    const double s = m_font.scale();
    const double top = (gridTop() + line * m_font.metrics().height) / s - m_scrollOffset;
    return intersectRect({0, top - 1, geometry().width, count * cellHeightLogical() + 2}, gridClipRect());
}

ui::RectF TerminalView::cellRect(int column, int line) const
{
    return cellsRect(column, column, line, 1);
}

ui::RectF TerminalView::cellsRect(int firstColumn, int lastColumn, int line, int count) const
{
    const CellMetrics& cell = m_font.metrics();
    const double s = m_font.scale();
    // One cell of horizontal padding on each side covers wide glyphs and italic overhang.
    const int first = std::max(0, firstColumn - 1);
    const int last = std::min(m_columns - 1, lastColumn + 2);
    const double x = (gridLeft() + first * cell.width) / s;
    const double width = double((last - first + 1) * cell.width) / s;
    const double top = (gridTop() + line * cell.height) / s - m_scrollOffset;
    return intersectRect({x - 1, top - 1, width + 2, count * cellHeightLogical() + 2}, gridClipRect());
}

ui::RectF TerminalView::gridClipRect() const
{
    const double margin = gridTop() / m_font.scale();
    return {margin, margin, std::max(0.0, geometry().width - 2 * margin),
            std::max(0.0, geometry().height - 2 * margin)};
}

void TerminalView::damage(const ui::RectF& rect)
{
    if (rect.width > 0 && rect.height > 0)
        requestPaint(rect);
}

void TerminalView::ensureWindowClients()
{
    if (window() && (!m_scroller || m_scroller->window() != window()))
        m_scroller = std::make_unique<ui::Scroller>(window(), this);
    if (window() && (!m_frameSync || m_frameSync->window() != window()))
        m_frameSync = std::make_unique<FrameSync>(window(), this);
}

void TerminalView::requestFrameSync()
{
    ensureWindowClients();
    if (m_frameSync)
        m_frameSync->request();
}

void TerminalView::layout()
{
    ensureWindowClients();
    updateGeometry();
    requestPaint();
}

void TerminalView::updateGeometry(double scale)
{
    m_font.setScale(scale > 0 ? scale : this->scale());
    m_rowSigned.clear();
    const CellMetrics& cell = m_font.metrics();
    const double s = m_font.scale();
    const int width = int(std::floor(geometry().width * s)) - 2 * gridLeft();
    const int height = int(std::floor(geometry().height * s)) - 2 * gridTop();
    const int columns = std::max(1, width / cell.width);
    const int lines = std::max(1, height / cell.height);
    // A view not given its size yet, or folded away while its tab moves,
    // would reflow the whole history into one column.
    if (columns < 2 || lines < 2) {
        scheduleUpdate();
        return;
    }
    if (m_session)
        m_session->resize(columns, lines, cell.width, cell.height);
    if (columns != m_columns || lines != m_lines) {
        m_columns = columns;
        m_lines = lines;
        m_blinkingRows.assign(size_t(m_lines + 2), 0);
        if (m_scroller)
            m_scroller->cancel(false);
        m_scrollOffset = 0;
        sizeChanged();
    }
    scheduleUpdate();
}

int TerminalView::scrollbarMaximum() const
{
    return int(m_scrollbar.total > m_scrollbar.length ? m_scrollbar.total - m_scrollbar.length : 0);
}

void TerminalView::setScrollbarValue(int value)
{
    if (Terminal* terminal = this->terminal()) {
        terminal->scrollToRow(uint64_t(std::clamp(value, 0, scrollbarMaximum())));
        setScrollOffset(0);
        scrollChanged();
    }
}

void TerminalView::scrollLines(int lines)
{
    if (Terminal* terminal = this->terminal()) {
        terminal->scrollBy(lines);
        setScrollOffset(0);
        scrollChanged();
    }
}

void TerminalView::setScrollOffset(double offset)
{
    if (offset == m_scrollOffset)
        return;
    const double s = m_font.scale();
    const bool moved = std::lround(offset * s) != std::lround(m_scrollOffset * s);
    m_scrollOffset = offset;
    // Rows are drawn on whole device pixels, so less than one shows nothing new.
    if (moved)
        requestPaint();
}

// Output only grows the history, follows it at the bottom or drops its
// oldest rows: a scroll in progress goes on and the scroll bar stays hidden.
void TerminalView::scrollChanged(bool byOutput)
{
    Terminal* terminal = this->terminal();
    if (!terminal)
        return;
    const Terminal::Scrollbar bar = terminal->scrollbar();
    if (bar == m_scrollbar)
        return;
    const bool moved = bar.offset != m_scrollbar.offset;
    if (moved && byOutput && m_scroller && m_scroller->isActive())
        m_scrollerShift += int64_t(m_scrollbar.offset) - int64_t(bar.offset);
    m_scrollbar = bar;
    if (moved && !byOutput && m_scroller && !m_applyingScroll) {
        m_scroller->viewMoved();
        m_scrollerShift = 0;
    }
    scrollbarParamsChanged();
    if (moved && !byOutput)
        scrollbarValueChanged();
    // The scroller moves the view while a frame is prepared, and that frame
    // has to show the rows moved to.
    if (moved && !byOutput)
        updateRenderState();
    else if (!m_updatingRenderState)
        scheduleUpdate();
}

// Takes in output read since the last update, before the scroller reads or
// moves the view.
void TerminalView::syncScroll()
{
    scrollChanged(true);
    if (m_scroller && !m_scroller->isActive())
        m_scrollerShift = 0;
}

ui::Scroller::Axis TerminalView::horizontalAxis() const
{
    return {};
}

ui::Scroller::Axis TerminalView::verticalAxis() const
{
    const double line = cellHeightLogical();
    const double minimum = double(m_scrollerShift) * line;
    return {minimum, minimum + scrollbarMaximum() * line, geometry().height, scrollbarMaximum() > 0};
}

ui::PointF TerminalView::position() const
{
    return {0, double(int64_t(m_scrollbar.offset) + m_scrollerShift) * cellHeightLogical() + m_scrollOffset};
}

void TerminalView::applyPosition(ui::PointF position)
{
    Terminal* terminal = this->terminal();
    if (!terminal)
        return;
    syncScroll();
    const double line = cellHeightLogical();
    const int64_t shifted = int64_t(std::floor(position.y / line)) - m_scrollerShift;
    const int row = int(std::clamp<int64_t>(shifted, 0, scrollbarMaximum()));
    m_applyingScroll = true;
    if (uint64_t(row) != m_scrollbar.offset) {
        terminal->scrollToRow(uint64_t(row));
        scrollChanged();
    }
    m_applyingScroll = false;
    setScrollOffset(position.y - double(row + m_scrollerShift) * line);
}

bool TerminalView::hasKeyboard() const
{
    const ui::Window* window = this->window();
    return window && hasFocus() && window->hasKeyboardFocus();
}

bool TerminalView::shouldBlinkCursor() const
{
    return m_cursorBlinks && !m_cursorIdle && m_cursorVisible && m_lastCursor.second >= 0 && m_tabVisible
            && !m_windowStalled && hasKeyboard();
}

// Typing, output or the keyboard's arrival: an idle cursor blinks again.
void TerminalView::noteActivity()
{
    m_lastActivity = std::chrono::steady_clock::now();
    if (m_cursorIdle) {
        m_cursorIdle = false;
        updateCursorBlinkTimer();
    }
}

void TerminalView::updateCursorBlinkTimer()
{
    if (shouldBlinkCursor()) {
        if (!m_cursorBlinkTimer.isActive())
            m_cursorBlinkTimer.start();
        return;
    }
    if (m_cursorBlinkTimer.isActive())
        m_cursorBlinkTimer.stop();
    if (m_cursorHidden) {
        m_cursorHidden = false;
        if (m_lastCursor.second >= 0)
            damage(cellRect(m_lastCursor.first, m_lastCursor.second));
    }
}

void TerminalView::restartCursorBlink(bool paintNow)
{
    const bool wasHidden = m_cursorHidden;
    m_cursorHidden = false;
    if (shouldBlinkCursor())
        m_cursorBlinkTimer.start();
    else
        m_cursorBlinkTimer.stop();
    if ((paintNow || wasHidden) && m_lastCursor.second >= 0)
        damage(cellRect(m_lastCursor.first, m_lastCursor.second));
}

void TerminalView::blinkCursor()
{
    // Without the keyboard, visibility, or a cursor on screen, stay steady.
    if (!shouldBlinkCursor()) {
        m_cursorBlinkTimer.stop();
        if (!m_cursorHidden)
            return;
        m_cursorHidden = false;
    } else {
        m_cursorHidden = !m_cursorHidden;
        // Stops only as the cursor shows, so it is never left hidden.
        if (!m_cursorHidden && std::chrono::steady_clock::now() - m_lastActivity >= m_cursorIdleLimit) {
            m_cursorIdle = true;
            m_cursorBlinkTimer.stop();
        }
    }
    if (m_lastCursor.second >= 0)
        damage(cellRect(m_lastCursor.first, m_lastCursor.second));
}

bool TerminalView::hasBlinkingText() const
{
    return std::any_of(m_blinkingRows.begin(), m_blinkingRows.end(), [](uint8_t row) { return row != 0; });
}

void TerminalView::updateTextBlinkTimer()
{
    const bool active = hasBlinkingText() && m_tabVisible && !m_windowStalled && window() && window()->isActive()
            && hasFocus();
    if (active) {
        if (!m_textBlinkTimer.isActive())
            m_textBlinkTimer.start();
    } else {
        if (m_textBlinkTimer.isActive())
            m_textBlinkTimer.stop();
        if (m_textHidden) {
            m_textHidden = false;
            for (size_t line = 0; line < m_blinkingRows.size(); ++line) {
                if (m_blinkingRows[line])
                    damage(rowRect(int(line)));
            }
        }
    }
}

void TerminalView::damageLinkSegments(const std::vector<LinkSegment>& segments)
{
    for (const LinkSegment& segment : segments)
        damage(rowRect(segment.line));
}

// A program that asked hears when the keyboard comes or goes, the view's
// focus or the window's.
void TerminalView::reportFocus()
{
    const bool focused = hasKeyboard();
    if (focused == m_reportedFocus)
        return;
    m_reportedFocus = focused;
    if (focused) {
        noteActivity();
        noteInput();
    }
    else
        releaseHeldKey();
    if (Terminal* terminal = this->terminal())
        terminal->sendFocus(focused);
}

void TerminalView::focusIn(ui::FocusReason)
{
    if (onFocused)
        onFocused();
    reportFocus();
    restartCursorBlink(false);
    updateTextBlinkTimer();
    if (m_lastCursor.second >= 0)
        damage(cellRect(m_lastCursor.first, m_lastCursor.second));
}

void TerminalView::focusOut()
{
    reportFocus();
    m_cursorBlinkTimer.stop();
    m_cursorHidden = false;
    m_textInputLater.stop();
    updateTextBlinkTimer();
    if (m_outputPacer->isWaiting(this))
        m_outputPacer->delay(m_inactiveOutputInterval);
    if (m_lastCursor.second >= 0)
        damage(cellRect(m_lastCursor.first, m_lastCursor.second));
}

bool TerminalView::hasSelection() const
{
    return terminal() && terminal()->hasSelection();
}

std::string TerminalView::selectedText() const
{
    return terminal() ? terminal()->selectedText() : std::string();
}

void TerminalView::selectionChanged()
{
    scheduleUpdate();
}

void TerminalView::clearSelection()
{
    Terminal* terminal = this->terminal();
    if (!terminal || !terminal->hasSelection())
        return;
    terminal->clearSelection();
    selectionChanged();
}

void TerminalView::selectAll()
{
    if (Terminal* terminal = this->terminal()) {
        terminal->selectAll();
        ui::Clipboard::setText(terminal->selectedText(), ui::ClipboardMode::Selection);
        selectionChanged();
    }
}

void TerminalView::copyClipboard()
{
    const std::string text = selectedText();
    if (!text.empty())
        ui::Clipboard::setText(text);
}

void TerminalView::pasteClipboard()
{
    std::weak_ptr<bool> alive = m_alive;
    ui::Clipboard::requestText([this, alive](std::string text) {
        if (alive.lock())
            sendPaste(text, false);
    });
}

void TerminalView::pasteSelection()
{
    std::weak_ptr<bool> alive = m_alive;
    ui::Clipboard::requestText(
            [this, alive](std::string text) {
                if (alive.lock())
                    sendPaste(text, false);
            },
            ui::ClipboardMode::Selection);
}

void TerminalView::pasteText(const std::string& text)
{
    sendPaste(text, true);
}

void TerminalView::sendPaste(const std::string& text, bool typed)
{
    Terminal* terminal = this->terminal();
    if (!terminal || text.empty())
        return;
    noteInput();
    // The library refuses what could run commands: line breaks outside a
    // bracketed paste, or the end of the brackets inside one.
    if (!terminal->paste(text, typed, !m_confirmMultilinePaste)) {
        m_pendingPaste = text;
        multilinePasteRequested(text);
        return;
    }
    terminal->scrollToBottom();
    scrollChanged();
}

void TerminalView::confirmPaste()
{
    Terminal* terminal = this->terminal();
    const std::string text = std::exchange(m_pendingPaste, std::string());
    if (!terminal || text.empty())
        return;
    terminal->scrollToBottom();
    terminal->paste(text);
    scrollChanged();
}

bool TerminalView::isSelectedAt(double x, double y) const
{
    const auto [column, line] = cellAt({x, y});
    return terminal() && terminal()->isSelected(column, line);
}

bool TerminalView::selectWordAt(double x, double y)
{
    const auto [column, line] = cellAt({x, y});
    Terminal* terminal = this->terminal();
    if (!terminal || !terminal->selectWord(column, line))
        return false;
    ui::Clipboard::setText(terminal->selectedText(), ui::ClipboardMode::Selection);
    selectionChanged();
    return true;
}

std::string TerminalView::linkAt(double x, double y) const
{
    Terminal* terminal = this->terminal();
    if (!terminal)
        return {};
    const auto [column, line] = cellAt({x, y});
    if (std::string uri = terminal->hyperlinkAt(column, line); !uri.empty())
        return uri;
    const Terminal::LogicalLine text = terminal->logicalLine(line);
    for (size_t i = 0; i < text.cells.size(); ++i) {
        if (text.cells[i] != std::pair<int, int>{line, column})
            continue;
        const Link link = term::linkAt(text.text, i);
        return link.path ? resolvedPath(link.url) : link.url;
    }
    return {};
}

// A relative path that exists from the shell's directory, as the shell
// reported it or else as the process has it, opens from there; any other
// path opens as written.
std::string TerminalView::resolvedPath(const std::string& path) const
{
    namespace fs = std::filesystem;
    std::error_code error;
    if (path.starts_with("~/")) {
        const fs::path home = fs::path(cutefish::base::paths::home()) / path.substr(2);
        return fs::exists(home, error) ? home.lexically_normal().string() : path;
    }
    if (fs::path(path).is_absolute())
        return path;
    std::string base = terminal()->reportedDirectory();
    if (base.empty() && m_session)
        base = m_session->currentDir();
    if (base.empty())
        return path;
    const fs::path full = (fs::path(base) / path).lexically_normal();
    return fs::exists(full, error) ? full.string() : path;
}

void TerminalView::find(const std::string& text, bool forwards, bool fromSelection, bool caseSensitive)
{
    Terminal* terminal = this->terminal();
    if (!terminal)
        return;
    // Typing searches again from the newest output.
    if (!m_search || !fromSelection)
        m_search = std::make_unique<Search>(*terminal);
    const bool found = m_search->find(text, forwards, caseSensitive);
    scrollChanged();
    selectionChanged();
    findResult(found || text.empty());
}

void TerminalView::clearFind()
{
    m_search.reset();
    if (Terminal* terminal = this->terminal())
        terminal->clearSelection();
    selectionChanged();
}

}
