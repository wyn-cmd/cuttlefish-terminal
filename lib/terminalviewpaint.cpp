// SPDX-FileCopyrightText: 2026 Reion Wong <reionwong@gmail.com>
// SPDX-License-Identifier: MIT

#include <algorithm>
#include <cmath>
#include <cstring>

#include "base/event_loop.h"
#include "ui/painter.h"
#include "ui/window.h"

#include "session.h"
#include "terminalview.h"

namespace ui = cutefish::ui;
using cutefish::base::Rect;

namespace term {

// How long after input its output, such as echo, is drawn uncapped.
static constexpr auto kInputGrace = std::chrono::milliseconds(120);
// A frame not drawn for this long means nobody sees the window.
static constexpr auto kStallLimit = std::chrono::seconds(1);

void TerminalView::scheduleOutputUpdate()
{
    const auto now = std::chrono::steady_clock::now();
    if (!m_tabVisible || now - m_lastInput < kInputGrace) {
        scheduleUpdate();
        return;
    }
    // Held output draws nothing; the end of the hold comes with output too.
    if (m_held || m_outputPacer->isWaiting(this))
        return;
    const bool active = window() && window()->isActive() && hasFocus();
    m_outputPacer->request(this, active ? m_activeOutputInterval : m_inactiveOutputInterval);
}

// The user did something: what waits is drawn now, and what answers it too.
void TerminalView::noteInput()
{
    m_lastInput = std::chrono::steady_clock::now();
    if (m_outputPacer->isWaiting(this)) {
        m_outputPacer->cancel(this);
        scheduleUpdate();
    }
}

// Where the input method shows its candidates. Output that keeps the cursor
// moving would have a message to it and back for every frame, so without
// typing it hears once the cursor rests.
void TerminalView::reportCursorToInputMethod()
{
    if (!m_preedit.empty() || std::chrono::steady_clock::now() - m_lastInput < kInputGrace) {
        m_textInputLater.stop();
        updateTextInput();
    } else {
        m_textInputLater.start();
    }
}

void TerminalView::updateSessionRelaxed()
{
    if (m_session)
        m_session->setRelaxed(m_windowStalled || !m_windowActive);
}

void TerminalView::setWindowActive(bool active)
{
    if (active == m_windowActive)
        return;
    m_windowActive = active;
    updateSessionRelaxed();
    if (!active && m_outputPacer->isWaiting(this))
        m_outputPacer->delay(m_inactiveOutputInterval);
    if (!active) {
        updateCursorBlinkTimer();
        updateTextBlinkTimer();
    }
}

void TerminalView::setWindowStalled(bool stalled)
{
    if (stalled == m_windowStalled)
        return;
    m_windowStalled = stalled;
    updateSessionRelaxed();
    if (stalled) {
        updateCursorBlinkTimer();
        updateTextBlinkTimer();
    }
}

void TerminalView::scheduleUpdate()
{
    if (!m_tabVisible) {
        m_deferredUpdate = true;
        return;
    }
    // While a frame is already in flight on a live window, coalesce further
    // output bursts into the next frame callback instead of updating on every read.
    if (m_framePending && window() && window()->frameStatistics().rendered > 0) {
        m_deferredUpdate = true;
        requestFrameSync();
        if (std::chrono::steady_clock::now() - m_framePendingSince >= kStallLimit)
            setWindowStalled(true);
        return;
    }
    if (m_updatePending)
        return;
    m_updatePending = true;
    std::weak_ptr<bool> alive = m_alive;
    cutefish::base::EventLoop::current()->post([this, alive] {
        if (alive.lock() && m_updatePending)
            updateRenderState();
    });
}

// Takes what changed in the terminal into the render state and asks for the
// rows it touched to be drawn again; paint() only reads the render state.
void TerminalView::updateRenderState()
{
    m_updatePending = false;
    m_deferredUpdate = false;
    m_outputPacer->cancel(this);
    Terminal* terminal = this->terminal();
    if (!terminal)
        return;

    m_updatingRenderState = true;
    if (!m_held)
        ghostty_render_state_update(m_state, terminal->handle());
    scrollChanged(true);
    m_updatingRenderState = false;

    if (terminal->tracksMouse() != m_tracksMouse) {
        m_tracksMouse = !m_tracksMouse;
        m_lastMouseCell = {-1, -1};
        updatePointerShape();
    }

    GhosttyRenderStateDirty dirty = GHOSTTY_RENDER_STATE_DIRTY_FALSE;
    ghostty_render_state_get(m_state, GHOSTTY_RENDER_STATE_DATA_DIRTY, &dirty);
    if (dirty != GHOSTTY_RENDER_STATE_DIRTY_FALSE)
        noteActivity();

    bool painted = damageChangedColors();
    if (dirty != GHOSTTY_RENDER_STATE_DIRTY_FALSE && damageChangedCells(dirty == GHOSTTY_RENDER_STATE_DIRTY_FULL))
        painted = true;

    GhosttyRenderStateCursor cursor = GHOSTTY_INIT_SIZED(GhosttyRenderStateCursor);
    ghostty_render_state_get(m_state, GHOSTTY_RENDER_STATE_DATA_CURSOR, &cursor);
    const bool cursorVisible = cursor.visible && cursor.viewport_has_value;
    const std::pair<int, int> position = cursorVisible
            ? std::pair<int, int>{cursor.viewport_x, cursor.viewport_y}
            : std::pair<int, int>{-1, -1};
    const bool cursorChanged = position != m_lastCursor || cursorVisible != m_cursorVisible
            || cursor.visual_style != m_lastCursorStyle;
    if (cursorChanged) {
        if (m_lastCursor.second >= 0) {
            damage(cellRect(m_lastCursor.first, m_lastCursor.second));
            painted = true;
        }
        if (position.second >= 0) {
            damage(cellRect(position.first, position.second));
            painted = true;
        }
        const bool moved = position != m_lastCursor;
        m_lastCursor = position;
        m_cursorVisible = cursorVisible;
        m_lastCursorStyle = cursor.visual_style;
        if (moved && hasKeyboard())
            reportCursorToInputMethod();
        restartCursorBlink(false);
    }

    if (cursor.blinking != m_cursorBlinks) {
        m_cursorBlinks = cursor.blinking;
        if (!m_cursorBlinks)
            m_cursorHidden = false;
        updateCursorBlinkTimer();
    }

    ghostty_render_state_clean(m_state);
    if (painted && !m_framePending && window() && window()->frameStatistics().rendered > 0) {
        m_framePending = true;
        m_framePendingSince = std::chrono::steady_clock::now();
    }
}

// Cells refer to the default colours and the palette, so with another one any
// may look different, though the library need not mark a row for it.
bool TerminalView::damageChangedColors()
{
    GhosttyRenderStateColors colors = GHOSTTY_INIT_SIZED(GhosttyRenderStateColors);
    ghostty_render_state_get(m_state, GHOSTTY_RENDER_STATE_DATA_COLORS, &colors);
    const auto same = [](GhosttyColorRgb a, GhosttyColorRgb b) { return a.r == b.r && a.g == b.g && a.b == b.b; };
    static_assert(sizeof(GhosttyColorRgb) == 3);
    if (same(colors.foreground, m_lastColors.foreground) && same(colors.background, m_lastColors.background)
        && colors.cursor_has_value == m_lastColors.cursor_has_value && same(colors.cursor, m_lastColors.cursor)
        && std::memcmp(colors.palette, m_lastColors.palette, sizeof(colors.palette)) == 0)
        return false;
    m_lastColors = colors;
    requestPaint();
    return true;
}

// Asks for the cells that look different from the last update to be drawn.
// The library marks a row as soon as it is written to, and every row when the
// screen is cleared or scrolls, but programs that redraw a block of the screen
// mostly write what was already there.
bool TerminalView::damageChangedCells(bool everyRow)
{
    const size_t columns = size_t(m_columns);
    const size_t rows = size_t(m_lines) + 1;
    if (m_cellSignatures.size() != rows * columns || m_rowSigned.size() != rows) {
        m_cellSignatures.assign(rows * columns, 0);
        m_rowSigned.assign(rows, 0);
    }
    bool damaged = false;
    // Neighbouring rows are asked for as one rectangle.
    int runFirstLine = 0;
    int runLines = 0;
    int runFirst = 0;
    int runLast = 0;
    const auto flush = [&] {
        if (runLines > 0)
            damage(cellsRect(runFirst, runLast, runFirstLine, runLines));
        runLines = 0;
    };
    const auto mix = [](uint64_t hash, uint64_t value) {
        hash = (hash ^ value) * 0x9e3779b97f4a7c15u;
        return hash ^ (hash >> 32);
    };

    // The row below the viewport is there only while there is history below.
    // It is the last one, and comes and goes with every row marked.
    bool lastRowSeen = false;
    ghostty_render_state_get(m_state, GHOSTTY_RENDER_STATE_DATA_ROW_ITERATOR, &m_rows);
    while (ghostty_render_state_row_iterator_next(m_rows)) {
        bool rowDirty = everyRow;
        if (!everyRow)
            ghostty_render_state_row_get(m_rows, GHOSTTY_RENDER_STATE_ROW_DATA_DIRTY, &rowDirty);
        if (!rowDirty)
            continue;
        int32_t line = 0;
        ghostty_render_state_row_get(m_rows, GHOSTTY_RENDER_STATE_ROW_DATA_VIEWPORT_Y, &line);
        if (line < 0 || size_t(line) >= rows) {
            damage(rowRect(line));
            damaged = true;
            continue;
        }

        lastRowSeen = lastRowSeen || size_t(line) == rows - 1;

        GhosttyRow rawRow = 0;
        bool rowStyled = true;
        bool rowHasGrapheme = true;
        if (ghostty_render_state_row_get(m_rows, GHOSTTY_RENDER_STATE_ROW_DATA_RAW, &rawRow) == GHOSTTY_SUCCESS) {
            ghostty_row_get(rawRow, GHOSTTY_ROW_DATA_STYLED, &rowStyled);
            ghostty_row_get(rawRow, GHOSTTY_ROW_DATA_GRAPHEME, &rowHasGrapheme);
        }
        GhosttyRenderStateRowSelection selection = GHOSTTY_INIT_SIZED(GhosttyRenderStateRowSelection);
        const bool hasSelection = ghostty_render_state_row_get(m_rows, GHOSTTY_RENDER_STATE_ROW_DATA_SELECTION,
                                                                &selection) == GHOSTTY_SUCCESS;
        ghostty_render_state_row_get(m_rows, GHOSTTY_RENDER_STATE_ROW_DATA_CELLS, &m_cells);

        uint64_t* signatures = m_cellSignatures.data() + size_t(line) * columns;
        int first = -1;
        int last = -1;
        for (int column = 0; column < m_columns; ++column) {
            uint64_t signature = 0;
            if (ghostty_render_state_row_cells_next(m_cells)) {
                GhosttyCell raw = 0;
                ghostty_render_state_row_cells_get(m_cells, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_RAW, &raw);
                signature = mix(1, uint64_t(raw));
                bool styled = false;
                if (rowStyled)
                    ghostty_cell_get(raw, GHOSTTY_CELL_DATA_HAS_STYLING, &styled);
                if (styled) {
                    // The cell names its style by a number that can come to mean another.
                    GhosttyStyle style{};
                    ghostty_render_state_row_cells_get(m_cells, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_STYLE, &style);
                    const auto mixColor = [&](const GhosttyStyleColor& color) {
                        uint64_t value = uint64_t(color.tag) << 32;
                        if (color.tag == GHOSTTY_STYLE_COLOR_RGB)
                            value |= uint64_t(color.value.rgb.r) << 16 | uint64_t(color.value.rgb.g) << 8
                                    | color.value.rgb.b;
                        else if (color.tag != GHOSTTY_STYLE_COLOR_NONE)
                            value |= color.value.palette;
                        signature = mix(signature, value);
                    };
                    signature = mix(signature, style.flags);
                    mixColor(style.fg_color);
                    mixColor(style.bg_color);
                    mixColor(style.underline_color);
                }
                if (rowHasGrapheme) {
                    GhosttyCellContentTag contentTag = GHOSTTY_CELL_CONTENT_CODEPOINT;
                    ghostty_cell_get(raw, GHOSTTY_CELL_DATA_CONTENT_TAG, &contentTag);
                    if (contentTag == GHOSTTY_CELL_CONTENT_CODEPOINT_GRAPHEME) {
                        uint32_t codepoints[16];
                        GhosttyCodepointBuffer graphemes{codepoints, 16, 0};
                        ghostty_render_state_row_cells_get(m_cells, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_GRAPHEMES_BUF,
                                                           &graphemes);
                        for (size_t i = 0; i < std::min<size_t>(graphemes.len, 16); ++i)
                            signature = mix(signature, codepoints[i]);
                    }
                }
                if (hasSelection && column >= selection.start_x && column <= selection.end_x)
                    signature = mix(signature, 2);
            }
            if (signatures[column] != signature) {
                signatures[column] = signature;
                if (first < 0)
                    first = column;
                last = column;
            }
        }
        // A row not seen before is drawn whole, and so is one with blinking
        // text, as only a whole row tells whether it still has any.
        if (!m_rowSigned[size_t(line)]
            || (first >= 0 && size_t(line) < m_blinkingRows.size() && m_blinkingRows[size_t(line)])) {
            m_rowSigned[size_t(line)] = 1;
            first = 0;
            last = m_columns - 1;
        }
        if (first < 0)
            continue;
        damaged = true;
        if (runLines > 0 && runFirstLine + runLines == line) {
            runFirst = std::min(runFirst, first);
            runLast = std::max(runLast, last);
            ++runLines;
        } else {
            flush();
            runFirstLine = line;
            runLines = 1;
            runFirst = first;
            runLast = last;
        }
    }
    flush();
    if (everyRow && !lastRowSeen && m_rowBelowShown) {
        m_rowSigned[rows - 1] = 0;
        damage(rowRect(int(rows - 1)));
        damaged = true;
    }
    if (everyRow || lastRowSeen)
        m_rowBelowShown = lastRowSeen;
    return damaged;
}

static void fillDevice(ui::Painter& painter, const Rect& rect, ui::Color color)
{
    ui::fillDeviceRect(painter, ui::Rect{rect.x(), rect.y(), rect.width(), rect.height()}, color);
}

static ui::Color colorOf(GhosttyColorRgb rgb)
{
    return ui::Color{rgb.r, rgb.g, rgb.b, 255};
}

static ui::Color styleColor(const GhosttyStyleColor& color, const GhosttyRenderStateColors& colors)
{
    if (color.tag == GHOSTTY_STYLE_COLOR_RGB)
        return colorOf(color.value.rgb);
    return colorOf(colors.palette[color.value.palette]);
}

void TerminalView::paint(ui::Painter& painter)
{
    m_framePending = false;
    setWindowStalled(false);
    if (ui::Window* w = window())
        setWindowActive(w->isActive());
    ensureWindowClients();
    // The window repaints its focus view when the keyboard comes or goes.
    reportFocus();
    updateCursorBlinkTimer();
    if (m_deferredUpdate)
        requestFrameSync();
    if (painter.scale() != m_font.scale())
        updateGeometry(painter.scale());

    if (m_opacity > 0) {
        const double s = painter.scale();
        const int viewW = int(std::lround(geometry().width * s));
        const int viewH = int(std::lround(geometry().height * s));
        const ui::RectF clip = painter.clipBounds();
        const int x0 = std::max(0, int(std::floor(clip.x * s)));
        const int y0 = std::max(0, int(std::floor(clip.y * s)));
        const int x1 = std::min(viewW, int(std::ceil((clip.x + clip.width) * s)));
        const int y1 = std::min(viewH, int(std::ceil((clip.y + clip.height) * s)));
        if (x1 > x0 && y1 > y0)
            fillDevice(painter, Rect(x0, y0, x1 - x0, y1 - y0), m_background.withAlpha(m_opacity));
    }
    if (!terminal())
        return;
    // Rows shifted by a touchpad scroll, and the row below the viewport,
    // reach past the grid's margins: the header and the window's edge are
    // not the view's to draw over.
    painter.save();
    painter.clip(gridClipRect());
    paintRows(painter);
    paintPreedit(painter);
    painter.restore();
}

void TerminalView::paintRows(ui::Painter& painter)
{
    const CellMetrics& cell = m_font.metrics();
    const double s = m_font.scale();
    const int left = gridLeft();
    const int top = gridTop() - int(std::lround(m_scrollOffset * s));
    const int light = std::max(1, int(std::lround(s)));

    m_deviceClips.clear();
    const std::vector<ui::RectF> clipRects = painter.clipRects();
    if (!clipRects.empty()) {
        for (const ui::RectF& rect : clipRects) {
            m_deviceClips.push_back({int(std::floor(rect.x * s)), int(std::floor(rect.y * s)),
                                     int(std::ceil((rect.x + rect.width) * s)),
                                     int(std::ceil((rect.y + rect.height) * s))});
        }
    } else {
        const ui::RectF clip = painter.clipBounds();
        m_deviceClips.push_back({int(std::floor(clip.x * s)), int(std::floor(clip.y * s)),
                                 int(std::ceil((clip.x + clip.width) * s)),
                                 int(std::ceil((clip.y + clip.height) * s))});
    }

    GhosttyRenderStateColors colors = GHOSTTY_INIT_SIZED(GhosttyRenderStateColors);
    ghostty_render_state_get(m_state, GHOSTTY_RENDER_STATE_DATA_COLORS, &colors);
    const ui::Color defaultForeground = colorOf(colors.foreground);
    const ui::Color defaultBackground = colorOf(colors.background);
    GhosttyRenderStateCursor cursor = GHOSTTY_INIT_SIZED(GhosttyRenderStateCursor);
    ghostty_render_state_get(m_state, GHOSTTY_RENDER_STATE_DATA_CURSOR, &cursor);
    const bool focused = hasKeyboard();
    const bool showCursor = cursor.visible && cursor.viewport_has_value && m_preedit.empty()
            && (!focused || !m_cursorHidden);

    m_paintCodepoints.clear();
    m_paintGlyphs.clear();
    m_paintOver.clear();
    if (m_blinkingRows.size() < size_t(m_lines + 2))
        m_blinkingRows.resize(size_t(m_lines + 2), 0);

    auto addOverRect = [this](const Rect& rect, ui::Color color) {
        if (rect.width() <= 0 || rect.height() <= 0 || color.a == 0)
            return;
        if (!m_paintOver.empty()) {
            auto& [prev, prevColor] = m_paintOver.back();
            if (prevColor == color && prev.y() == rect.y() && prev.height() == rect.height()
                && prev.right() == rect.x()) {
                prev = Rect(prev.x(), prev.y(), prev.width() + rect.width(), prev.height());
                return;
            }
        }
        m_paintOver.emplace_back(rect, color);
    };

    uint32_t codepoints[16];

    ghostty_render_state_get(m_state, GHOSTTY_RENDER_STATE_DATA_ROW_ITERATOR, &m_rows);
    while (ghostty_render_state_row_iterator_next(m_rows)) {
        int32_t line = 0;
        ghostty_render_state_row_get(m_rows, GHOSTTY_RENDER_STATE_ROW_DATA_VIEWPORT_Y, &line);
        const int rowTop = top + line * cell.height;
        const int rowBottom = rowTop + cell.height;

        int rowClipLeft = 0;
        int rowClipRight = 0;
        bool rowVisible = false;
        for (const DeviceClip& clip : m_deviceClips) {
            if (rowTop >= clip.bottom || rowBottom <= clip.top)
                continue;
            if (!rowVisible) {
                rowClipLeft = clip.left;
                rowClipRight = clip.right;
                rowVisible = true;
            } else {
                rowClipLeft = std::min(rowClipLeft, clip.left);
                rowClipRight = std::max(rowClipRight, clip.right);
            }
        }
        if (!rowVisible)
            continue;

        // One-cell horizontal margin preserves wide glyphs and italic overhang at clip edges.
        const int firstCol = std::max(0, (rowClipLeft - left) / cell.width - 1);
        const int lastCol = std::min(m_columns - 1, (rowClipRight - left) / cell.width + 1);
        if (firstCol > lastCol)
            continue;

        GhosttyRow rawRow = 0;
        bool rowStyled = true;
        bool rowHasGrapheme = true;
        if (ghostty_render_state_row_get(m_rows, GHOSTTY_RENDER_STATE_ROW_DATA_RAW, &rawRow) == GHOSTTY_SUCCESS) {
            ghostty_row_get(rawRow, GHOSTTY_ROW_DATA_STYLED, &rowStyled);
            ghostty_row_get(rawRow, GHOSTTY_ROW_DATA_GRAPHEME, &rowHasGrapheme);
        }

        GhosttyRenderStateRowSelection selection = GHOSTTY_INIT_SIZED(GhosttyRenderStateRowSelection);
        const bool hasSelection = ghostty_render_state_row_get(m_rows, GHOSTTY_RENDER_STATE_ROW_DATA_SELECTION,
                                                                &selection) == GHOSTTY_SUCCESS;
        ghostty_render_state_row_get(m_rows, GHOSTTY_RENDER_STATE_ROW_DATA_CELLS, &m_cells);

        const bool cursorOnRow = showCursor && line == cursor.viewport_y;
        const int baseline = rowTop + cell.baseline;
        bool rowHasBlink = false;
        const size_t rowGlyphStart = m_paintGlyphs.size();

        bool bgRunActive = false;
        ui::Color bgRunColor;
        int bgRunX = 0;
        int bgRunRight = 0;
        auto flushBg = [&] {
            if (bgRunActive) {
                fillDevice(painter, Rect(bgRunX, rowTop, bgRunRight - bgRunX, cell.height), bgRunColor);
                bgRunActive = false;
            }
        };
        auto fillBg = [&](int x, int width, ui::Color color) {
            if (width <= 0 || color.a == 0)
                return;
            if (bgRunActive && bgRunColor == color && bgRunRight == x) {
                bgRunRight = x + width;
                return;
            }
            flushBg();
            bgRunActive = true;
            bgRunColor = color;
            bgRunX = x;
            bgRunRight = x + width;
        };

        bool hasCell = firstCol > 0
                ? (ghostty_render_state_row_cells_select(m_cells, uint16_t(firstCol)) == GHOSTTY_SUCCESS)
                : ghostty_render_state_row_cells_next(m_cells);

        for (int column = firstCol; hasCell && column <= lastCol;
             ++column, hasCell = ghostty_render_state_row_cells_next(m_cells)) {
            GhosttyCell raw = 0;
            ghostty_render_state_row_cells_get(m_cells, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_RAW, &raw);
            GhosttyCellWide wide = GHOSTTY_CELL_WIDE_NARROW;
            ghostty_cell_get(raw, GHOSTTY_CELL_DATA_WIDE, &wide);
            if (wide == GHOSTTY_CELL_WIDE_SPACER_TAIL || wide == GHOSTTY_CELL_WIDE_SPACER_HEAD)
                continue;
            const int span = wide == GHOSTTY_CELL_WIDE_WIDE ? 2 : 1;
            const int cellX = left + column * cell.width;
            const int cellW = cell.width * span;

            GhosttyCellContentTag contentTag = GHOSTTY_CELL_CONTENT_CODEPOINT;
            ghostty_cell_get(raw, GHOSTTY_CELL_DATA_CONTENT_TAG, &contentTag);

            bool styled = false;
            if (rowStyled)
                ghostty_cell_get(raw, GHOSTTY_CELL_DATA_HAS_STYLING, &styled);

            const bool selected = hasSelection && column >= selection.start_x && column <= selection.end_x;
            const bool isCursor = cursorOnRow && column == cursor.viewport_x;

            // Fast path: unstyled, unselected, non-cursor cell (the majority of screen cells).
            if (!styled && !selected && !isCursor) {
                if (contentTag == GHOSTTY_CELL_CONTENT_BG_COLOR_PALETTE) {
                    uint8_t index = 0;
                    ghostty_cell_get(raw, GHOSTTY_CELL_DATA_COLOR_PALETTE, &index);
                    const ui::Color bg = colorOf(colors.palette[index]);
                    if (bg != defaultBackground)
                        fillBg(cellX, cellW, bg);
                    continue;
                }
                if (contentTag == GHOSTTY_CELL_CONTENT_BG_COLOR_RGB) {
                    GhosttyColorRgb rgb{};
                    ghostty_cell_get(raw, GHOSTTY_CELL_DATA_COLOR_RGB, &rgb);
                    const ui::Color bg = colorOf(rgb);
                    if (bg != defaultBackground)
                        fillBg(cellX, cellW, bg);
                    continue;
                }
                if (contentTag == GHOSTTY_CELL_CONTENT_CODEPOINT) {
                    uint32_t cp = 0;
                    ghostty_cell_get(raw, GHOSTTY_CELL_DATA_CODEPOINT, &cp);
                    if (cp == 0 || cp == ' ')
                        continue;
                    if (BoxDrawing::covers(char32_t(cp))) {
                        const BoxDrawing::Shape& shape = m_boxes.shape(char32_t(cp), cellW, cell.height, light);
                        if (shape.shade > 0)
                            addOverRect(Rect(cellX, rowTop, cellW, cell.height),
                                        defaultForeground.withAlpha(defaultForeground.a / 255.0 * shape.shade));
                        for (const Rect& rect : shape.rects)
                            addOverRect(Rect(cellX + rect.x(), rowTop + rect.y(), rect.width(), rect.height()),
                                        defaultForeground);
                        continue;
                    }
                    const size_t offset = m_paintCodepoints.size();
                    m_paintCodepoints.push_back(char32_t(cp));
                    m_paintGlyphs.push_back({offset, 1, CellFont::Regular, defaultForeground, cellX, baseline});
                    continue;
                }
            }

            const Rect box(cellX, rowTop, cellW, cell.height);
            GhosttyStyle style;
            if (styled)
                ghostty_render_state_row_cells_get(m_cells, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_STYLE, &style);
            else
                ghostty_style_default(&style);

            ui::Color foreground = defaultForeground;
            if (styled) {
                if (style.fg_color.tag == GHOSTTY_STYLE_COLOR_PALETTE && style.fg_color.value.palette < 8
                    && (style.flags & GHOSTTY_STYLE_FLAG_BOLD))
                    foreground = colorOf(colors.palette[style.fg_color.value.palette + 8]);
                else if (style.fg_color.tag != GHOSTTY_STYLE_COLOR_NONE)
                    foreground = styleColor(style.fg_color, colors);
            }

            bool hasBackground = false;
            ui::Color background = defaultBackground;
            if (contentTag == GHOSTTY_CELL_CONTENT_BG_COLOR_PALETTE) {
                uint8_t index = 0;
                ghostty_cell_get(raw, GHOSTTY_CELL_DATA_COLOR_PALETTE, &index);
                background = colorOf(colors.palette[index]);
                hasBackground = true;
            } else if (contentTag == GHOSTTY_CELL_CONTENT_BG_COLOR_RGB) {
                GhosttyColorRgb rgb{};
                ghostty_cell_get(raw, GHOSTTY_CELL_DATA_COLOR_RGB, &rgb);
                background = colorOf(rgb);
                hasBackground = true;
            } else if (styled && style.bg_color.tag != GHOSTTY_STYLE_COLOR_NONE) {
                background = styleColor(style.bg_color, colors);
                hasBackground = true;
            }

            if (bool(style.flags & GHOSTTY_STYLE_FLAG_INVERSE) != selected) {
                std::swap(foreground, background);
                hasBackground = true;
            }
            // The default background is the window's own, translucent or not.
            if (hasBackground && background != defaultBackground)
                fillBg(cellX, cellW, background);

            ui::Color textColor = foreground;
            if (isCursor) {
                const ui::Color color = colors.cursor_has_value ? colorOf(colors.cursor) : foreground;
                const GhosttyCursorStyle shape = focused ? cursor.visual_style : GHOSTTY_CURSOR_STYLE_BLOCK_HOLLOW;
                if (shape == GHOSTTY_CURSOR_STYLE_BLOCK) {
                    fillBg(cellX, cellW, color);
                    textColor = background;
                } else if (shape == GHOSTTY_CURSOR_STYLE_UNDERLINE) {
                    addOverRect(Rect(box.x(), box.bottom() - light, box.width(), light), color);
                } else if (shape == GHOSTTY_CURSOR_STYLE_BAR) {
                    addOverRect(Rect(box.x(), box.y(), light, box.height()), color);
                } else {
                    addOverRect(Rect(box.x(), box.y(), box.width(), light), color);
                    addOverRect(Rect(box.x(), box.bottom() - light, box.width(), light), color);
                    addOverRect(Rect(box.x(), box.y(), light, box.height()), color);
                    addOverRect(Rect(box.right() - light, box.y(), light, box.height()), color);
                }
            }

            if (styled) {
                if (style.flags & GHOSTTY_STYLE_FLAG_BLINK) {
                    rowHasBlink = true;
                    if (m_textHidden)
                        continue;
                }
                if (style.flags & GHOSTTY_STYLE_FLAG_INVISIBLE)
                    continue;
                if (style.flags & GHOSTTY_STYLE_FLAG_FAINT)
                    textColor = textColor.withAlpha(0.5);

                const int underline = GHOSTTY_STYLE_UNDERLINE(style);
                if (underline) {
                    const ui::Color color = style.underline_color.tag != GHOSTTY_STYLE_COLOR_NONE
                            ? styleColor(style.underline_color, colors)
                            : textColor;
                    const int y = baseline + cell.underline;
                    addOverRect(Rect(box.x(), y, box.width(), cell.lineWidth), color);
                    // Double, and the curly, dotted and dashed styles, as a second line below.
                    if (underline >= 2)
                        addOverRect(Rect(box.x(), y + 2 * cell.lineWidth, box.width(), cell.lineWidth), color);
                }
                if (style.flags & GHOSTTY_STYLE_FLAG_STRIKETHROUGH)
                    addOverRect(Rect(box.x(), baseline - cell.strikeout, box.width(), cell.lineWidth), textColor);
                if (style.flags & GHOSTTY_STYLE_FLAG_OVERLINE)
                    addOverRect(Rect(box.x(), rowTop, box.width(), cell.lineWidth), textColor);
            }

            if (contentTag == GHOSTTY_CELL_CONTENT_BG_COLOR_PALETTE || contentTag == GHOSTTY_CELL_CONTENT_BG_COLOR_RGB)
                continue;

            size_t length = 0;
            if (!rowHasGrapheme || contentTag == GHOSTTY_CELL_CONTENT_CODEPOINT) {
                uint32_t cp = 0;
                ghostty_cell_get(raw, GHOSTTY_CELL_DATA_CODEPOINT, &cp);
                if (cp == 0 || cp == ' ')
                    continue;
                codepoints[0] = cp;
                length = 1;
            } else {
                GhosttyCodepointBuffer graphemes{codepoints, 16, 0};
                ghostty_render_state_row_cells_get(m_cells, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_GRAPHEMES_BUF,
                                                   &graphemes);
                length = std::min<size_t>(graphemes.len, 16);
                if (length == 0 || (length == 1 && codepoints[0] == ' '))
                    continue;
            }

            if (length == 1 && BoxDrawing::covers(char32_t(codepoints[0]))) {
                const BoxDrawing::Shape& shape = m_boxes.shape(char32_t(codepoints[0]), box.width(), box.height(), light);
                if (shape.shade > 0)
                    addOverRect(box, textColor.withAlpha(textColor.a / 255.0 * shape.shade));
                for (const Rect& rect : shape.rects)
                    addOverRect(Rect(box.x() + rect.x(), box.y() + rect.y(), rect.width(), rect.height()), textColor);
                continue;
            }
            int fontStyle = CellFont::Regular;
            if (styled) {
                if (style.flags & GHOSTTY_STYLE_FLAG_BOLD)
                    fontStyle |= CellFont::Bold;
                if (style.flags & GHOSTTY_STYLE_FLAG_ITALIC)
                    fontStyle |= CellFont::Italic;
            }
            const size_t offset = m_paintCodepoints.size();
            for (size_t i = 0; i < length; ++i)
                m_paintCodepoints.push_back(char32_t(codepoints[i]));
            m_paintGlyphs.push_back({offset, length, fontStyle, textColor, box.x(), baseline});
        }
        flushBg();

        if (m_paintGlyphs.size() - rowGlyphStart > 2) {
            size_t switches = 0;
            for (size_t i = rowGlyphStart + 1; i < m_paintGlyphs.size(); ++i) {
                const PaintGlyph& prev = m_paintGlyphs[i - 1];
                const PaintGlyph& cur = m_paintGlyphs[i];
                if (prev.style != cur.style || prev.color != cur.color) {
                    if (++switches >= 2) {
                        std::sort(m_paintGlyphs.begin() + std::ptrdiff_t(rowGlyphStart), m_paintGlyphs.end(),
                                  [](const PaintGlyph& a, const PaintGlyph& b) {
                                      if (a.style != b.style)
                                          return a.style < b.style;
                                      const uint32_t ka = a.color.argb();
                                      const uint32_t kb = b.color.argb();
                                      if (ka != kb)
                                          return ka < kb;
                                      return a.x < b.x;
                                  });
                        break;
                    }
                }
            }
        }

        if (line >= 0 && size_t(line) < m_blinkingRows.size()) {
            if (firstCol == 0 && lastCol >= m_columns - 1)
                m_blinkingRows[size_t(line)] = rowHasBlink ? 1 : 0;
            else if (rowHasBlink)
                m_blinkingRows[size_t(line)] = 1;
        }
    }

    // One call for each run of one style, colour and row.
    for (size_t i = 0; i < m_paintGlyphs.size();) {
        const PaintGlyph& first = m_paintGlyphs[i];
        m_paintRun.clear();
        size_t end = i;
        while (end < m_paintGlyphs.size() && m_paintGlyphs[end].style == first.style
               && m_paintGlyphs[end].color == first.color && m_paintGlyphs[end].baseline == first.baseline) {
            const PaintGlyph& g = m_paintGlyphs[end];
            m_paintRun.push_back({std::u32string_view(m_paintCodepoints.data() + g.textOffset, g.textLength),
                                  double(g.x)});
            ++end;
        }
        m_font.draw(painter, first.style, first.color, first.baseline, m_paintRun);
        i = end;
    }
    for (const auto& [rect, color] : m_paintOver)
        fillDevice(painter, rect, color);

    for (const LinkSegment& segment : m_linkSegments) {
        const int x = left + segment.column * cell.width;
        const int y = top + segment.line * cell.height + cell.baseline + cell.underline;
        const int width = segment.length * cell.width;
        const int height = cell.lineWidth;
        const bool visible = std::any_of(m_deviceClips.begin(), m_deviceClips.end(), [&](const DeviceClip& clip) {
            return x < clip.right && x + width > clip.left && y < clip.bottom && y + height > clip.top;
        });
        if (visible)
            fillDevice(painter, Rect(x, y, width, height), m_linkColor);
    }

    updateTextBlinkTimer();
}

std::u32string TerminalView::drawnText(int line) const
{
    GhosttyRenderStateRowIterator rows = m_rows;
    GhosttyRenderStateRowCells cells = m_cells;
    ghostty_render_state_get(m_state, GHOSTTY_RENDER_STATE_DATA_ROW_ITERATOR, &rows);
    while (ghostty_render_state_row_iterator_next(rows)) {
        int32_t y = 0;
        ghostty_render_state_row_get(rows, GHOSTTY_RENDER_STATE_ROW_DATA_VIEWPORT_Y, &y);
        if (y != line)
            continue;
        std::u32string text;
        ghostty_render_state_row_get(rows, GHOSTTY_RENDER_STATE_ROW_DATA_CELLS, &cells);
        uint32_t codepoints[16];
        while (ghostty_render_state_row_cells_next(cells)) {
            GhosttyCodepointBuffer graphemes{codepoints, 16, 0};
            ghostty_render_state_row_cells_get(cells, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_GRAPHEMES_BUF, &graphemes);
            if (graphemes.len == 0)
                text.push_back(U' ');
            else
                text.append(reinterpret_cast<const char32_t*>(codepoints), std::min<size_t>(graphemes.len, 16));
        }
        text.erase(text.find_last_not_of(U' ') + 1);
        return text;
    }
    return {};
}

// The input method's text over the cells at the cursor, underlined.
void TerminalView::paintPreedit(ui::Painter& painter)
{
    if (m_preedit.empty() || m_lastCursor.second < 0)
        return;
    const CellMetrics& cell = m_font.metrics();
    const int top = gridTop() - int(std::lround(m_scrollOffset * m_font.scale())) + m_lastCursor.second * cell.height;
    const int start = gridLeft() + m_lastCursor.first * cell.width;
    int x = start;
    m_paintRun.clear();
    for (size_t i = 0; i < m_preedit.size();) {
        const size_t begin = i;
        const int width = std::max<int>(1, ghostty_unicode_codepoint_width(uint32_t(m_preedit[i])));
        for (++i; i < m_preedit.size() && ghostty_unicode_codepoint_width(uint32_t(m_preedit[i])) == 0; ++i)
            ;
        m_paintRun.push_back({std::u32string_view(m_preedit.data() + begin, i - begin), double(x)});
        x += width * cell.width;
    }
    fillDevice(painter, Rect(start, top, x - start, cell.height), m_background);
    m_font.draw(painter, CellFont::Regular, m_foreground, top + cell.baseline, m_paintRun);
    fillDevice(painter, Rect(start, top + cell.baseline + cell.underline, x - start, cell.lineWidth), m_foreground);
}

}
