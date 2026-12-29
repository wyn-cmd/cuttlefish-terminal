// SPDX-FileCopyrightText: 2026 Reion Wong <reionwong@gmail.com>
// SPDX-License-Identifier: MIT

#pragma once

#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <ghostty/vt.h>

#include "base/signal.h"
#include "base/timer.h"
#include "ui/scroller.h"
#include "ui/view.h"

#include "boxdrawing.h"
#include "cellfont.h"
#include "outputpacer.h"
#include "terminal.h"

namespace term {

class Search;
class Session;

// Shows a session's terminal from a libghostty-vt render state, cells on whole
// device pixels; takes the keys, the pointer, the wheel and pastes for it; and
// keeps the selection, the scrollback position and the cursor.
class TerminalView : public cutefish::ui::View, public cutefish::ui::Scroller::Target
{
public:
    TerminalView();
    ~TerminalView() override;

    void setSession(Session* session);
    Session* session() const { return m_session; }
    void setTabVisible(bool visible);
    void setWindowActive(bool active);

    void setColorScheme(const std::string& name);
    void setTerminalFont(const std::string& family, double pointSize);
    void setBlinkingCursor(bool blinking);
    bool isCursorBlinking() const { return m_cursorBlinkTimer.isActive(); }
    // How long without typing or output until the cursor stays solid.
    void setCursorIdleLimit(std::chrono::milliseconds limit) { m_cursorIdleLimit = limit; }
    // The shortest time between frames of output, in the active window and in others.
    void setOutputIntervals(std::chrono::milliseconds active, std::chrono::milliseconds inactive)
    {
        m_activeOutputInterval = active;
        m_inactiveOutputInterval = inactive;
    }
    // Shared by the views drawn in one window; a view has its own unless set.
    void setOutputPacer(std::shared_ptr<OutputPacer> pacer);
    const std::shared_ptr<OutputPacer>& outputPacer() const { return m_outputPacer; }
    bool isTextBlinking() const { return m_textBlinkTimer.isActive(); }
    // 0 block, 1 underline, 2 I-beam.
    void setCursorShape(int shape);
    // The bell is passed on through notifyBell, or ignored.
    void setNotifiesBell(bool notifies) { m_notifiesBell = notifies; }
    void setConfirmMultilinePaste(bool confirm) { m_confirmMultilinePaste = confirm; }
    // The default background over the window's; 0 leaves it to the window.
    void setBackgroundOpacity(double opacity);
    // What links under the pointer are underlined in.
    void setLinkColor(cutefish::ui::Color color);

    int lines() const { return m_lines; }
    int columns() const { return m_columns; }
    const CellMetrics& cellMetrics() const { return m_font.metrics(); }
    // The characters drawn on a line of the viewport, blank cells as spaces,
    // trailing ones dropped; empty for a line the view holds nothing for.
    std::u32string drawnText(int line) const;

    // The first line shown, from 0 at the top of the scrollback.
    int scrollbarValue() const { return int(m_scrollbar.offset); }
    int scrollbarMinimum() const { return 0; }
    int scrollbarMaximum() const;
    void setScrollbarValue(int value);

    bool hasSelection() const;
    std::string selectedText() const;
    void selectAll();
    void clearSelection();
    void copyClipboard();
    void pasteClipboard();
    void pasteSelection();
    // Text for the program, as a paste.
    void pasteText(const std::string& text);
    // The paste multilinePasteRequested held back.
    void confirmPaste();
    bool isSelectedAt(double x, double y) const;
    bool selectWordAt(double x, double y);

    // The link under the point, as it opens; empty for none.
    std::string linkAt(double x, double y) const;

    void find(const std::string& text, bool forwards, bool fromSelection, bool caseSensitive);
    void clearFind();

    cutefish::base::Signal<> notifyBell;
    cutefish::base::Signal<const std::string&> multilinePasteRequested;
    cutefish::base::Signal<> scrollbarParamsChanged;
    cutefish::base::Signal<> scrollbarValueChanged;
    cutefish::base::Signal<bool> findResult;
    cutefish::base::Signal<> sizeChanged;

    // The window's shortcuts see keys first; a right click, or Shift+right
    // click under a program that takes the mouse, asks for the menu; a
    // Control+click on a link asks to open it.
    std::function<bool(const cutefish::ui::KeyEvent&)> onShortcut;
    std::function<void()> onFocused;
    std::function<void(double x, double y)> onContextMenu;
    std::function<void(const std::string& url)> onLinkActivated;

    bool acceptsFocus() const override { return true; }
    bool acceptsPointer() const override { return true; }

protected:
    void layout() override;
    void paint(cutefish::ui::Painter& painter) override;
    void pointerPress(const cutefish::ui::PointerEvent& event) override;
    void pointerMove(const cutefish::ui::PointerEvent& event) override;
    void pointerRelease(const cutefish::ui::PointerEvent& event) override;
    void hoverMove(const cutefish::ui::PointerEvent& event) override;
    void hoverChanged() override;
    void focusIn(cutefish::ui::FocusReason reason) override;
    void focusOut() override;
    bool keyPress(const cutefish::ui::KeyEvent& event) override;
    bool keyRelease(const cutefish::ui::KeyEvent& event) override;
    bool scroll(const cutefish::ui::ScrollEvent& event) override;
    bool acceptsTextInput() const override { return true; }
    cutefish::ui::TextInputState textInputState() const override;
    void textInput(const cutefish::ui::TextInputEvent& event) override;

private:
    friend class OutputPacer;

    // Scroller::Target: the scrollback in logical pixels.
    cutefish::ui::Scroller::Axis horizontalAxis() const override;
    cutefish::ui::Scroller::Axis verticalAxis() const override;
    cutefish::ui::PointF position() const override;
    void applyPosition(cutefish::ui::PointF position) override;

    Terminal* terminal() const;
    std::string resolvedPath(const std::string& path) const;
    double scale() const;
    double cellHeightLogical() const;
    // The grid's top left in device pixels from the view's.
    int gridLeft() const;
    int gridTop() const;
    // The viewport cell under a point of the view.
    std::pair<int, int> cellAt(cutefish::ui::PointF point) const;
    cutefish::ui::RectF rowRect(int line, int count = 1) const;
    cutefish::ui::RectF cellRect(int column, int line) const;
    cutefish::ui::RectF cellsRect(int firstColumn, int lastColumn, int line, int count) const;
    cutefish::ui::RectF gridClipRect() const;
    void damage(const cutefish::ui::RectF& rect);
    // At the window's scale, or another a frame is drawn at.
    void updateGeometry(double scale = 0);
    void ensureWindowClients();
    void requestFrameSync();

    // terminalviewpaint.cpp
    // Output waits for its turn under the frame rate cap; anything the user
    // does is drawn at once.
    void scheduleOutputUpdate();
    void scheduleUpdate();
    void updateRenderState();
    bool damageChangedColors();
    bool damageChangedCells(bool everyRow);
    void noteInput();
    void reportCursorToInputMethod();
    void setWindowStalled(bool stalled);
    void updateSessionRelaxed();
    void paintRows(cutefish::ui::Painter& painter);
    void paintPreedit(cutefish::ui::Painter& painter);

    // terminalviewinput.cpp
    bool sendKey(const cutefish::ui::KeyEvent& event);
    void sendKeyRelease(const cutefish::ui::KeyEvent& event);
    void releaseHeldKey();
    bool handleScrollKey(const cutefish::ui::KeyEvent& event);
    bool sendMouse(MouseInput::Action action, int button, cutefish::ui::PointF position, uint32_t modifiers);
    bool programTakesMouse(uint32_t modifiers) const;
    // Without `apply` the gesture only counts the press, leaving the selection.
    void selectionPress(const cutefish::ui::PointerEvent& event, bool apply = true);
    // The link under the position, as a selection.
    bool linkSelection(cutefish::ui::PointF position, GhosttySelection* selection) const;
    void selectionDrag(cutefish::ui::PointF position);
    void selectionRelease(cutefish::ui::PointF position);
    void startTextDrag();
    void autoscroll();
    GhosttyGridRef refAt(cutefish::ui::PointF position, bool* ok) const;

    // The link under the pointer, underlined while it is over it.
    struct LinkSegment
    {
        int line;
        int column;
        int length;

        bool operator==(const LinkSegment&) const = default;
    };

    void scrollLines(int lines);
    void scrollChanged(bool byOutput = false);
    void syncScroll();
    void setScrollOffset(double offset);
    void applyCursorStyle();
    bool shouldBlinkCursor() const;
    void noteActivity();
    void updateCursorBlinkTimer();
    void restartCursorBlink(bool paintNow = true);
    void blinkCursor();
    bool hasBlinkingText() const;
    void damageBlinkingRows();
    void updateTextBlinkTimer();
    void damageLinkSegments(const std::vector<LinkSegment>& segments);
    void selectionChanged();
    void sendPaste(const std::string& text, bool typed);
    bool showsLinks(uint32_t modifiers) const;
    void updateLinkHover(cutefish::ui::PointF position, uint32_t modifiers);
    void clearLinkHover();
    void updatePointerShape();
    bool hasKeyboard() const;
    void reportFocus();

    class FrameSync;

    Session* m_session = nullptr;
    std::vector<cutefish::base::Subscription> m_sessionConnections;

    std::string m_colorScheme;
    bool m_colorSchemeApplied = false;
    Session* m_colorSchemeSession = nullptr;
    cutefish::ui::Color m_background;
    cutefish::ui::Color m_foreground;
    double m_opacity = 1;
    CellFont m_font;
    BoxDrawing m_boxes;
    std::string m_fontFamily = "Monospace";
    double m_fontPointSize = 10;
    int m_cursorShape = 0;
    bool m_blinkingCursor = true;
    std::pair<int, bool> m_appliedCursorStyle{-1, false};
    // Whether the cursor blinks now, by the settings or the program.
    bool m_cursorBlinks = false;
    bool m_cursorVisible = false;
    GhosttyCursorStyle m_lastCursorStyle = GHOSTTY_CURSOR_STYLE_BLOCK;

    int m_columns = 1;
    int m_lines = 1;

    GhosttyRenderState m_state = nullptr;
    GhosttyRenderStateRowIterator m_rows = nullptr;
    GhosttyRenderStateRowCells m_cells = nullptr;
    bool m_tabVisible = true;
    bool m_updatePending = false;
    bool m_updatingRenderState = false;
    bool m_deferredUpdate = false;
    bool m_framePending = false;
    bool m_held = false;
    cutefish::base::Timer m_holdTimeout;
    // Output is drawn at most this often in the window the user works in, and
    // in one that is only looked at. Some interactive programs redraw
    // spinners and counters far more often than anyone reads them, and each
    // frame costs a pass of the compositor too.
    std::chrono::milliseconds m_activeOutputInterval{50};
    std::chrono::milliseconds m_inactiveOutputInterval{200};
    std::shared_ptr<OutputPacer> m_outputPacer = std::make_shared<OutputPacer>();
    cutefish::base::Timer m_textInputLater;
    std::chrono::steady_clock::time_point m_lastInput{};
    // A frame asked for and long not drawn: the compositor shows the window
    // nowhere, as when it is minimised or covered.
    std::chrono::steady_clock::time_point m_framePendingSince{};
    bool m_windowStalled = false;
    bool m_windowActive = true;
    // What each cell of the render state looked like at the last update, a
    // row after another, to repaint only the cells that differ.
    std::vector<uint64_t> m_cellSignatures;
    std::vector<uint8_t> m_rowSigned;
    // Whether the row below the viewport had anything to draw.
    bool m_rowBelowShown = false;
    GhosttyRenderStateColors m_lastColors{};
    std::unique_ptr<FrameSync> m_frameSync;
    std::pair<int, int> m_lastCursor{-1, -1};

    // Reusable scratch buffers for paintRows(), avoiding per-frame allocations.
    struct PaintGlyph
    {
        size_t textOffset;
        size_t textLength;
        int style;
        cutefish::ui::Color color;
        int x;
        int baseline;
    };
    struct DeviceClip
    {
        int left;
        int top;
        int right;
        int bottom;
    };
    std::vector<DeviceClip> m_deviceClips;
    std::vector<char32_t> m_paintCodepoints;
    std::vector<PaintGlyph> m_paintGlyphs;
    std::vector<std::pair<cutefish::base::Rect, cutefish::ui::Color>> m_paintOver;
    std::vector<cutefish::ui::GlyphCluster> m_paintRun;

    // The scrollback position and the touchpad's offset within a line,
    // logical pixels, negative or past a line at the ends' stretch.
    Terminal::Scrollbar m_scrollbar;
    double m_scrollOffset = 0;
    bool m_applyingScroll = false;
    std::unique_ptr<cutefish::ui::Scroller> m_scroller;
    // Rows the scroller's positions lead the scrollback's by: output that
    // moves the view during a scroll moves the scroller's origin with it.
    int64_t m_scrollerShift = 0;
    double m_wheelRemainder = 0;
    cutefish::ui::PointF m_lastPointer;

    // The cursor's blink: hidden in the off half.
    cutefish::base::Timer m_cursorBlinkTimer;
    bool m_cursorHidden = false;
    // Without activity for a while the cursor stays drawn and nothing wakes
    // the process until there is some again.
    std::chrono::milliseconds m_cursorIdleLimit{std::chrono::seconds(10)};
    std::chrono::steady_clock::time_point m_lastActivity = std::chrono::steady_clock::now();
    bool m_cursorIdle = false;
    // Text with the blink attribute, tracked per viewport row.
    cutefish::base::Timer m_textBlinkTimer;
    bool m_textHidden = false;
    std::vector<uint8_t> m_blinkingRows;

    bool m_reportedFocus = false;
    // The last key pressed and not yet released.
    std::optional<cutefish::ui::KeyEvent> m_pressedKey;

    bool m_notifiesBell = false;
    bool m_confirmMultilinePaste = true;
    std::string m_pendingPaste;

    // The pointer.
    GhosttySelectionGesture m_gesture = nullptr;
    GhosttySelectionGestureEvent m_pressEvent = nullptr;
    GhosttySelectionGestureEvent m_dragEvent = nullptr;
    GhosttySelectionGestureEvent m_releaseEvent = nullptr;
    GhosttySelectionGestureEvent m_tickEvent = nullptr;
    cutefish::base::Timer m_autoscroll;
    uint32_t m_buttons = 0;
    uint32_t m_lastModifiers = 0;
    bool m_selecting = false;
    bool m_menuPress = false;
    bool m_mousePress = false;
    std::string m_pressedLink;
    // A press on selected text drags it out once the pointer moves far enough.
    enum class Drag { None, Pending, Dragging };
    Drag m_drag = Drag::None;
    cutefish::ui::PointF m_dragStart;

    std::vector<LinkSegment> m_linkSegments;
    cutefish::ui::Color m_linkColor;
    bool m_tracksMouse = false;
    std::pair<int, int> m_hoverCell{-1, -1};
    std::pair<int, int> m_lastMouseCell{-1, -1};

    std::unique_ptr<Search> m_search;

    // The input method's text, shown at the cursor.
    std::u32string m_preedit;

    std::shared_ptr<bool> m_alive = std::make_shared<bool>(true);
};

}
