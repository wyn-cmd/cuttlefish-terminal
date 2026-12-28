// SPDX-FileCopyrightText: 2026 Reion Wong <reionwong@gmail.com>
// SPDX-License-Identifier: MIT

#include <gtest/gtest.h>

#include <chrono>
#include <clocale>
#include <cmath>
#include <cstdio>
#include <functional>
#include <iterator>
#include <random>
#include <string>
#include <vector>

#include <xkbcommon/xkbcommon-keysyms.h>

#include "base/event_loop.h"
#include "base/file.h"
#include "base/timer.h"
#include "ui/application.h"
#include "ui/event.h"
#include "ui/test_input.h"
#include "ui/view.h"
#include "ui/window.h"

#include "session.h"
#include "terminalview.h"

#include "terminalpage.h"
#include "terminalsettings.h"
#include "terminalwindow.h"
#include "windows.h"

using namespace cutefish;

// Runs the loop until the condition holds, for at most five seconds.
static bool waitFor(const std::function<bool()>& condition)
{
    base::EventLoop& loop = *base::EventLoop::current();
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!condition()) {
        if (std::chrono::steady_clock::now() > deadline)
            return false;
        base::Timer tick;
        tick.setSingleShot(true);
        tick.onTimeout = [] {};
        tick.start(std::chrono::milliseconds(10));
        loop.dispatch();
    }
    return true;
}

class WindowTest : public testing::Test
{
protected:
    void SetUp() override { ASSERT_TRUE(m_directory.isValid()); }

    TerminalWindow::Options shell() const
    {
        TerminalWindow::Options options;
        options.startDirectory = m_directory.path();
        options.command = {"/bin/sh"};
        options.restoresSize = false;
        return options;
    }

    base::file::TemporaryDirectory m_directory{"/tmp", "terminal-window-test"};
    TerminalSettings m_settings{m_directory.path() + "/terminal.conf"};
};

TEST_F(WindowTest, TabLeavingAWindowIsNoLongerHeard)
{
    Windows windows(m_settings);
    TerminalWindow* first = windows.create(shell());
    TerminalWindow* second = windows.create(shell());
    first->openTab(m_directory.path(), {"/bin/sh"});
    ASSERT_EQ(first->tabCount(), 2);

    std::unique_ptr<TerminalPage> page = first->takeTab(1);
    ASSERT_TRUE(page);
    EXPECT_TRUE(page->titleChanged.isEmpty());
    EXPECT_TRUE(page->terminalClosed.isEmpty());

    TerminalPage* moved = page.get();
    second->insertTab(std::move(page), 1);
    EXPECT_FALSE(moved->titleChanged.isEmpty());
    EXPECT_FALSE(moved->terminalClosed.isEmpty());
    EXPECT_EQ(second->tabCount(), 2);
}

TEST_F(WindowTest, CursorBlinksOnlyWithTheKeyboard)
{
    Windows windows(m_settings);
    TerminalWindow* window = windows.create(shell());
    ui::Window& surface = window->window();
    term::TerminalView* terminal = window->currentPage()->terminal();
    ASSERT_TRUE(terminal->hasFocus());
    // The terminal's cursor style reaches the view with its first update.
    base::EventLoop::current()->dispatch();

    ui::TestInput::setKeyboardFocus(surface, true);
    surface.grab();
    EXPECT_TRUE(terminal->isCursorBlinking());

    ui::TestInput::setKeyboardFocus(surface, false);
    surface.grab();
    EXPECT_FALSE(terminal->isCursorBlinking());

    ui::TestInput::setKeyboardFocus(surface, true);
    surface.grab();
    EXPECT_TRUE(terminal->isCursorBlinking());

    // Without a frame drawn, the next blink stops the timer.
    ui::TestInput::setKeyboardFocus(surface, false);
    EXPECT_TRUE(waitFor([&] { return !terminal->isCursorBlinking(); }));
}

TEST_F(WindowTest, CursorWithoutBlinkingNeverStartsTheTimer)
{
    m_settings.setBlinkingCursor(false);
    Windows windows(m_settings);
    TerminalWindow* window = windows.create(shell());
    ui::Window& surface = window->window();
    term::TerminalView* terminal = window->currentPage()->terminal();

    ui::TestInput::setKeyboardFocus(surface, true);
    surface.grab();
    EXPECT_FALSE(terminal->isCursorBlinking());

    ui::TestInput::setKeyboardFocus(surface, false);
    surface.grab();
    EXPECT_FALSE(terminal->isCursorBlinking());
}

// The setting is the default; a program's DECSCUSR asks for blinking or not.
TEST_F(WindowTest, CursorBlinksAsTheProgramAsks)
{
    for (const bool setting : {true, false}) {
        SCOPED_TRACE(setting ? "blinking by default" : "steady by default");
        m_settings.setBlinkingCursor(setting);
        Windows windows(m_settings);
        TerminalWindow::Options options = shell();
        options.command = {"/bin/sleep", "30"};
        TerminalWindow* window = windows.create(std::move(options));
        ui::Window& surface = window->window();
        TerminalPage* page = window->currentPage();
        term::TerminalView* terminal = page->terminal();
        ui::TestInput::setKeyboardFocus(surface, true);
        const auto show = [&](const char* sequence) {
            page->session().terminal().write(sequence);
            page->session().outputReceived();
            base::EventLoop::current()->dispatch();
            surface.grab();
            return terminal->isCursorBlinking();
        };
        EXPECT_EQ(show(""), setting);
        EXPECT_FALSE(show("\033[2 q"));
        EXPECT_TRUE(show("\033[1 q"));
        EXPECT_EQ(show("\033[0 q"), setting);
    }
}

TEST_F(WindowTest, TextKeepsBlinkingWhenAnotherRowIsRepainted)
{
    m_settings.setBlinkingCursor(false);
    Windows windows(m_settings);
    TerminalWindow::Options options = shell();
    options.command = {"/bin/sleep", "30"};
    TerminalWindow* window = windows.create(std::move(options));
    TerminalPage* page = window->currentPage();
    term::TerminalView* terminal = page->terminal();
    int64_t now = 1'000'000'000;
    const auto show = [&](const char* sequence) {
        page->session().terminal().write(sequence);
        page->session().outputReceived();
        base::EventLoop::current()->dispatch();
        ui::TestInput::presentFrame(window->window(), now += 16'666'667);
        return terminal->isTextBlinking();
    };
    EXPECT_FALSE(show("steady"));
    EXPECT_TRUE(show("\033[2;1H\033[5mblinking\033[0m\033[8;1H"));
    // Each of the three buffers first catches up on the blinking row; the
    // frames after that repaint only the row written to.
    for (int frame = 0; frame < 6; ++frame) {
        SCOPED_TRACE(frame);
        EXPECT_TRUE(show("x"));
    }

    // Once the text is gone, the next blink repaints every row and stops.
    show("\033[2;1H\033[2K");
    EXPECT_TRUE(waitFor([&] {
        ui::TestInput::presentFrame(window->window(), now += 16'666'667);
        return !terminal->isTextBlinking();
    }));
}

TEST_F(WindowTest, HiddenOrOffscreenCursorDoesNotBlink)
{
    Windows windows(m_settings);
    TerminalWindow::Options options = shell();
    options.command = {"/bin/sleep", "30"};
    TerminalWindow* window = windows.create(std::move(options));
    ui::Window& surface = window->window();
    TerminalPage* page = window->currentPage();
    term::TerminalView* terminal = page->terminal();
    ui::TestInput::setKeyboardFocus(surface, true);
    surface.grab();
    base::EventLoop::current()->dispatch();
    surface.grab();
    ASSERT_TRUE(terminal->isCursorBlinking());

    // Hiding the cursor (DECTCEM off) stops the blink timer.
    page->session().terminal().write("\033[?25l");
    page->session().outputReceived();
    base::EventLoop::current()->dispatch();
    surface.grab();
    EXPECT_FALSE(terminal->isCursorBlinking());

    // Showing it again resumes blinking.
    page->session().terminal().write("\033[?25h");
    page->session().outputReceived();
    base::EventLoop::current()->dispatch();
    surface.grab();
    EXPECT_TRUE(terminal->isCursorBlinking());

    // Scrolling into history so the cursor leaves the viewport stops the timer.
    std::string lines;
    for (int i = 0; i < 100; ++i)
        lines += "line " + std::to_string(i) + "\r\n";
    page->session().terminal().write(lines);
    page->session().outputReceived();
    base::EventLoop::current()->dispatch();
    surface.grab();
    ASSERT_GT(terminal->scrollbarMaximum(), 20);
    terminal->setScrollbarValue(0);
    base::EventLoop::current()->dispatch();
    surface.grab();
    EXPECT_FALSE(terminal->isCursorBlinking());

    terminal->setScrollbarValue(terminal->scrollbarMaximum());
    base::EventLoop::current()->dispatch();
    surface.grab();
    EXPECT_TRUE(terminal->isCursorBlinking());
}

TEST_F(WindowTest, HiddenTabStopsBlinkingAndResumesWhenShown)
{
    Windows windows(m_settings);
    TerminalWindow::Options options = shell();
    options.command = {"/bin/sleep", "30"};
    TerminalWindow* window = windows.create(std::move(options));
    ui::Window& surface = window->window();
    TerminalPage* first = window->currentPage();
    ui::TestInput::setKeyboardFocus(surface, true);
    surface.grab();
    base::EventLoop::current()->dispatch();
    surface.grab();
    ASSERT_TRUE(first->terminal()->isCursorBlinking());

    window->openTab(m_directory.path(), {"/bin/sleep", "30"});
    base::EventLoop::current()->dispatch();
    surface.grab();
    EXPECT_FALSE(first->terminal()->isCursorBlinking());
    EXPECT_TRUE(window->currentPage()->terminal()->isCursorBlinking());

    window->selectTab(0);
    base::EventLoop::current()->dispatch();
    surface.grab();
    EXPECT_TRUE(first->terminal()->isCursorBlinking());
}

TEST_F(WindowTest, CursorCellRepaintMatchesFullFrame)
{
    Windows windows(m_settings);
    TerminalWindow::Options options = shell();
    options.command = {"/bin/sleep", "30"};
    TerminalWindow* window = windows.create(std::move(options));
    ui::Window& surface = window->window();
    TerminalPage* page = window->currentPage();
    ui::TestInput::setKeyboardFocus(surface, true);
    page->session().terminal().write("hello world");
    page->session().outputReceived();
    base::EventLoop::current()->dispatch();
    uint64_t now = 16'666'667;
    ui::TestInput::presentFrame(surface, now);

    // Move the cursor and verify incremental cell repaint matches a full grab.
    page->session().terminal().write("\033[1;4H");
    page->session().outputReceived();
    base::EventLoop::current()->dispatch();
    const ui::Image presented = ui::TestInput::presentFrame(surface, now += 16'666'667);
    const ui::Image whole = surface.grab(now);
    ASSERT_EQ(presented.width(), whole.width());
    ASSERT_EQ(presented.height(), whole.height());
    int differing = 0;
    for (int y = 0; y < whole.height(); ++y) {
        for (int x = 0; x < whole.width(); ++x)
            differing += presented.pixel(x, y) != whole.pixel(x, y);
    }
    EXPECT_EQ(differing, 0);
}

// Output in quick succession waits for the frame rate cap; what answers the
// user does not.
TEST_F(WindowTest, OutputIsCappedUntilTheUserTypes)
{
    Windows windows(m_settings);
    TerminalWindow::Options options = shell();
    options.command = {"/bin/sleep", "30"};
    TerminalWindow* window = windows.create(std::move(options));
    TerminalPage* page = window->currentPage();
    term::TerminalView* terminal = page->terminal();
    ui::Window& surface = window->window();
    surface.grab();
    base::EventLoop::current()->dispatch();
    terminal->setOutputIntervals(std::chrono::milliseconds(300), std::chrono::milliseconds(300));
    const auto show = [&](const char* text) {
        page->session().terminal().write(text);
        page->session().outputReceived();
        base::EventLoop::current()->dispatch();
        return terminal->drawnText(0);
    };
    EXPECT_EQ(show("a"), U"a");
    EXPECT_EQ(show("b"), U"a");
    EXPECT_EQ(show("c"), U"a");
    EXPECT_TRUE(waitFor([&] { return terminal->drawnText(0) == U"abc"; }));

    EXPECT_EQ(show("d"), U"abc");
    ui::TestInput::setKeyboardFocus(surface, true);
    // Alone it sends nothing the pty would echo.
    ui::TestInput::typeKey(surface, XKB_KEY_Shift_L);
    base::EventLoop::current()->dispatch();
    EXPECT_EQ(terminal->drawnText(0), U"abcd");
    EXPECT_EQ(show("e"), U"abcde");
    EXPECT_EQ(show("f"), U"abcdef");
}

// Views that share a pacer draw what waits together, not a frame for each.
TEST_F(WindowTest, ViewsSharingAPacerDrawOutputTogether)
{
    term::Session sessions[2];
    term::TerminalView views[2];
    const auto pacer = std::make_shared<term::OutputPacer>();
    for (int i = 0; i < 2; ++i) {
        views[i].setSession(&sessions[i]);
        views[i].setOutputPacer(pacer);
        views[i].setGeometry({0, 0, 400, 200});
        views[i].setOutputIntervals(std::chrono::milliseconds(300), std::chrono::milliseconds(300));
    }
    base::EventLoop::current()->dispatch();
    const auto show = [&](int i, const char* text) {
        sessions[i].terminal().write(text);
        sessions[i].outputReceived();
        base::EventLoop::current()->dispatch();
    };
    show(0, "a");
    EXPECT_EQ(views[0].drawnText(0), U"a");
    // The other's first output waits for the frame after the one just drawn.
    show(1, "x");
    show(0, "b");
    EXPECT_EQ(views[0].drawnText(0), U"a");
    EXPECT_EQ(views[1].drawnText(0), U"");
    EXPECT_TRUE(waitFor([&] { return !pacer->isWaiting(&views[0]); }));
    EXPECT_FALSE(pacer->isWaiting(&views[1]));
    base::EventLoop::current()->dispatch();
    EXPECT_EQ(views[0].drawnText(0), U"ab");
    EXPECT_EQ(views[1].drawnText(0), U"x");
}

// The input method answers every report of the cursor's place, mostly with
// nothing, which is not the user typing.
TEST_F(WindowTest, EmptyInputMethodEventsKeepTheCap)
{
    Windows windows(m_settings);
    TerminalWindow::Options options = shell();
    options.command = {"/bin/sleep", "30"};
    TerminalWindow* window = windows.create(std::move(options));
    TerminalPage* page = window->currentPage();
    term::TerminalView* terminal = page->terminal();
    ui::Window& surface = window->window();
    ui::TestInput::setKeyboardFocus(surface, true);
    surface.grab();
    base::EventLoop::current()->dispatch();
    terminal->setOutputIntervals(std::chrono::seconds(60), std::chrono::seconds(60));
    const auto show = [&](const char* text) {
        page->session().terminal().write(text);
        page->session().outputReceived();
        base::EventLoop::current()->dispatch();
        return terminal->drawnText(0);
    };
    // The keyboard's arrival counts as input for a while.
    int count = 0;
    ASSERT_TRUE(waitFor([&] {
        const std::u32string before = terminal->drawnText(0);
        return show(("\r" + std::to_string(++count)).c_str()) == before;
    }));
    const std::u32string waiting = terminal->drawnText(0);
    ui::TestInput::inputMethod(surface, {});
    EXPECT_EQ(show("\rwaits"), waiting);

    ui::TextInputEvent preedit;
    preedit.preedit = "x";
    ui::TestInput::inputMethod(surface, preedit);
    base::EventLoop::current()->dispatch();
    EXPECT_NE(terminal->drawnText(0), waiting);
    // The end of a composition is an empty event too, and is heard.
    const ui::Image composing = surface.grab();
    ui::TestInput::inputMethod(surface, {});
    const ui::Image ended = surface.grab();
    int differing = 0;
    for (int y = 0; y < ended.height(); ++y) {
        for (int x = 0; x < ended.width(); ++x)
            differing += composing.pixel(x, y) != ended.pixel(x, y);
    }
    EXPECT_GT(differing, 0);
}

// A tab splits into halves, which the divider between them resizes, and what
// is left of a split takes its room when a terminal closes.
TEST_F(WindowTest, PanesSplitResizeAndClose)
{
    Windows windows(m_settings);
    TerminalWindow* window = windows.create(shell());
    ui::Window& surface = window->window();
    ui::TestInput::configure(surface, 1000, 700, {});
    ui::TestInput::setKeyboardFocus(surface, true);
    uint64_t now = 1'000'000'000;
    const auto settle = [&] {
        base::EventLoop::current()->dispatch();
        ui::TestInput::presentFrame(surface, now += 16'666'667);
    };
    settle();
    TerminalPage* page = window->currentPage();
    TerminalPane* left = page->activePane();
    const uint32_t ctrlShift = ui::ControlModifier | ui::ShiftModifier;

    ui::TestInput::typeKey(surface, 'e', ctrlShift);
    settle();
    ASSERT_EQ(page->panes().size(), 2u);
    TerminalPane* right = page->activePane();
    ASSERT_NE(right, left);
    EXPECT_TRUE(right->terminal()->hasFocus());
    EXPECT_NEAR(left->geometry().width, right->geometry().width, 1);
    EXPECT_EQ(left->geometry().height, right->geometry().height);
    EXPECT_EQ(left->terminal()->outputPacer(), right->terminal()->outputPacer());

    ui::TestInput::typeKey(surface, 'o', ctrlShift);
    settle();
    ASSERT_EQ(page->panes().size(), 3u);
    TerminalPane* below = page->activePane();
    EXPECT_NEAR(right->geometry().height, below->geometry().height, 1);
    EXPECT_EQ(right->geometry().x, below->geometry().x);
    if (const char* path = std::getenv("SPLIT_IMAGE"))
        surface.grab(now).savePng(path);

    // Alt with the arrows, and a click, choose the active one.
    ui::TestInput::typeKey(surface, XKB_KEY_Up, ui::AltModifier);
    EXPECT_EQ(page->activePane(), right);
    ui::TestInput::typeKey(surface, XKB_KEY_Left, ui::AltModifier);
    EXPECT_EQ(page->activePane(), left);
    ui::TestInput::click(surface, below->mapToWindow({60, 60}));
    EXPECT_EQ(page->activePane(), below);

    // Off the line, where a pane made later would be in the way.
    const double middle = right->geometry().x;
    const ui::PointF grip = page->mapToWindow({middle + 2, 300});
    ui::TestInput::movePointer(surface, grip);
    ui::TestInput::press(surface, grip);
    ui::TestInput::movePointer(surface, {grip.x + 100, grip.y});
    settle();
    EXPECT_NEAR(right->geometry().x, middle + 100, 1);
    EXPECT_EQ(right->geometry().x, below->geometry().x);
    ui::TestInput::movePointer(surface, {grip.x + 5, grip.y});
    ui::TestInput::release(surface, {grip.x + 5, grip.y});
    settle();
    EXPECT_NEAR(right->geometry().x, middle, 1);

    // One takes the whole tab and gives it back.
    const ui::RectF before = below->geometry();
    ui::TestInput::typeKey(surface, 'x', ctrlShift);
    settle();
    EXPECT_TRUE(page->isMaximized());
    EXPECT_NEAR(below->geometry().width, page->geometry().width, 1);
    EXPECT_NEAR(below->geometry().height, page->geometry().height, 1);
    EXPECT_FALSE(left->isVisible());
    EXPECT_FALSE(right->isVisible());
    EXPECT_TRUE(below->terminal()->hasFocus());
    if (const char* path = std::getenv("MAXIMIZED_IMAGE"))
        surface.grab(now).savePng(path);
    ui::TestInput::typeKey(surface, 'x', ctrlShift);
    settle();
    EXPECT_FALSE(page->isMaximized());
    EXPECT_TRUE(left->isVisible());
    EXPECT_EQ(below->geometry().width, before.width);
    EXPECT_EQ(below->geometry().y, before.y);
    // A split made while maximised brings the others back; so does closing it.
    ui::TestInput::typeKey(surface, 'x', ctrlShift);
    settle();
    ui::TestInput::typeKey(surface, 'e', ctrlShift);
    settle();
    EXPECT_FALSE(page->isMaximized());
    ASSERT_EQ(page->panes().size(), 4u);
    TerminalPane* extra = page->activePane();
    EXPECT_LT(extra->geometry().width, before.width);
    ui::TestInput::typeKey(surface, 'x', ctrlShift);
    settle();
    EXPECT_TRUE(page->isMaximized());
    extra->session().sendText("exit\r");
    EXPECT_TRUE(waitFor([&] { return page->panes().size() == 3; }));
    settle();
    EXPECT_FALSE(page->isMaximized());
    EXPECT_TRUE(left->isVisible());
    ui::TestInput::click(surface, below->mapToWindow({60, 60}));
    EXPECT_EQ(page->activePane(), below);

    // The shell's end closes only its own.
    left->session().sendText("exit\r");
    EXPECT_TRUE(waitFor([&] { return page->panes().size() == 2; }));
    settle();
    EXPECT_EQ(right->geometry().x, 0);
    EXPECT_NEAR(right->geometry().width, page->geometry().width, 1);
    ui::TestInput::typeKey(surface, 'w', ctrlShift);
    // A shell still starting up counts as a program running, and is asked about.
    if (!below->session().needsConfirmClose()) {
        EXPECT_TRUE(waitFor([&] { return page->panes().size() == 1; }));
        settle();
        EXPECT_EQ(page->activePane(), right);
        EXPECT_NEAR(right->geometry().height, page->geometry().height, 1);
        EXPECT_EQ(window->tabCount(), 1);
    }
}

// A tab hidden while its output waits shows it when it comes back.
TEST_F(WindowTest, OutputWaitingInAHiddenTabShowsLater)
{
    Windows windows(m_settings);
    TerminalWindow::Options options = shell();
    options.command = {"/bin/sleep", "30"};
    TerminalWindow* window = windows.create(std::move(options));
    TerminalPage* page = window->currentPage();
    window->window().grab();
    base::EventLoop::current()->dispatch();
    page->terminal()->setOutputIntervals(std::chrono::seconds(60), std::chrono::seconds(60));
    for (const char* text : {"a", "b"}) {
        page->session().terminal().write(text);
        page->session().outputReceived();
        base::EventLoop::current()->dispatch();
    }
    ASSERT_EQ(page->terminal()->drawnText(0), U"a");
    window->openTab(m_directory.path(), {"/bin/sleep", "30"});
    window->selectTab(0);
    base::EventLoop::current()->dispatch();
    EXPECT_EQ(page->terminal()->drawnText(0), U"ab");
}

// A window whose frames are not drawn, as one minimised, stops its blinking
// until a frame is drawn again.
TEST_F(WindowTest, WindowThatDrawsNoFramesRests)
{
    Windows windows(m_settings);
    TerminalWindow::Options options = shell();
    options.command = {"/bin/sleep", "30"};
    TerminalWindow* window = windows.create(std::move(options));
    TerminalPage* page = window->currentPage();
    term::TerminalView* terminal = page->terminal();
    ui::Window& surface = window->window();
    ui::TestInput::setKeyboardFocus(surface, true);
    uint64_t now = 1'000'000'000;
    for (int frame = 0; frame < 3; ++frame) {
        base::EventLoop::current()->dispatch();
        ui::TestInput::presentFrame(surface, now += 16'666'667);
    }
    ASSERT_TRUE(terminal->isCursorBlinking());
    EXPECT_TRUE(waitFor([&] {
        page->session().terminal().write("x");
        page->session().outputReceived();
        return !terminal->isCursorBlinking();
    }));
    for (int frame = 0; frame < 2; ++frame) {
        ui::TestInput::presentFrame(surface, now += 16'666'667);
        base::EventLoop::current()->dispatch();
    }
    EXPECT_TRUE(terminal->isCursorBlinking());
}

// Only cells that changed are drawn again: whatever a program does, the
// frame on screen equals one painted whole.
TEST_F(WindowTest, ChangedCellsRepaintMatchesFullFrame)
{
    m_settings.setBlinkingCursor(false);
    for (const double scale : {1.0, 1.75}) {
        Windows windows(m_settings);
        TerminalWindow::Options options = shell();
        options.command = {"/bin/sleep", "30"};
        TerminalWindow* window = windows.create(std::move(options));
        TerminalPage* page = window->currentPage();
        term::TerminalView* terminal = page->terminal();
        ui::Window& surface = window->window();
        surface.setScale(scale);
        terminal->setOutputIntervals({}, {});
        ui::TestInput::setKeyboardFocus(surface, true);
        static const char* const pieces[] = {
            "plain", "\033[1mbold", "\033[3mitalic fj", "\033[4munder", "\033[7minverse", "\033[2mfaint", "\033[0m",
            "\033[38;2;200;90;40mrgb", "\033[31m", "\033[42mgreen", "\033[K", "\033[2K", "\033[J", "\033[2J", "\033[L",
            "\033[M", "\033[3P", "\033[2@", "\r\n", "你好", "e\xcc\x81", "😀", "─█▒",
            "\033[S", "\033[T", "\033[?25l", "\033[?25h", "\033]11;#203040\a", "\033]111\a", "\033]4;1;#00ff00\a",
            "\033]104\a", "\033]12;#ff00ff\a", "\033[?5h", "\033[?5l", "\033[?1049h", "\033[?1049l", "\n\n\n", "\033[1 q",
            "\033[4 q", "\033[6 q",
        };
        std::minstd_rand random(7);
        uint64_t now = 1'000'000'000;
        for (int step = 0; step < 600; ++step) {
            std::string output;
            for (int piece = 0; piece < 4; ++piece) {
                output += "\033[" + std::to_string(1 + random() % 24) + ";" + std::to_string(1 + random() % 80) + "H";
                output += pieces[random() % std::size(pieces)];
            }
            page->session().terminal().write(output);
            page->session().outputReceived();
            if (step % 23 == 0)
                terminal->selectAll();
            else if (step % 23 == 5)
                terminal->clearSelection();
            else if (step % 41 == 7)
                terminal->setScrollbarValue(terminal->scrollbarMaximum() / 2);
            else if (step % 41 == 12)
                terminal->setScrollbarValue(terminal->scrollbarMaximum());
            base::EventLoop::current()->dispatch();
            ui::TestInput::presentFrame(surface, now += 16'666'667);
            base::EventLoop::current()->dispatch();
            const ui::Image presented = ui::TestInput::presentFrame(surface, now += 16'666'667);
            const ui::Image whole = surface.grab(now);
            int differing = 0;
            ui::PointF at;
            for (int y = 0; y < whole.height(); ++y) {
                for (int x = 0; x < whole.width(); ++x) {
                    if (presented.pixel(x, y) != whole.pixel(x, y) && differing++ == 0)
                        at = {double(x), double(y)};
                }
            }
            ASSERT_EQ(differing, 0) << "step " << step << ", scale " << scale << ", first at " << at.x << "," << at.y
                                    << ", after " << testing::PrintToString(output);
        }
    }
}

// After a while without typing or output the cursor stays solid and its timer
// stops; output, a key or the keyboard's return start it again.
TEST_F(WindowTest, IdleCursorStaysSolidUntilThereIsActivity)
{
    Windows windows(m_settings);
    TerminalWindow::Options options = shell();
    options.command = {"/bin/sleep", "30"};
    TerminalWindow* window = windows.create(std::move(options));
    ui::Window& surface = window->window();
    TerminalPage* page = window->currentPage();
    term::TerminalView* terminal = page->terminal();
    terminal->setCursorIdleLimit(std::chrono::milliseconds(100));
    ui::TestInput::setKeyboardFocus(surface, true);
    surface.grab();
    base::EventLoop::current()->dispatch();
    const ui::Image solid = surface.grab();
    ASSERT_TRUE(terminal->isCursorBlinking());
    const auto idles = [&] {
        return waitFor([&] {
            surface.grab();
            return !terminal->isCursorBlinking();
        });
    };
    ASSERT_TRUE(idles());
    const ui::Image idle = surface.grab();
    int differing = 0;
    // Below the header, whose title follows the program.
    for (int y = 60; y < idle.height(); ++y) {
        for (int x = 0; x < idle.width(); ++x)
            differing += idle.pixel(x, y) != solid.pixel(x, y);
    }
    EXPECT_EQ(differing, 0);

    page->session().terminal().write("x");
    page->session().outputReceived();
    base::EventLoop::current()->dispatch();
    EXPECT_TRUE(terminal->isCursorBlinking());

    ASSERT_TRUE(idles());
    ui::TestInput::typeKey(surface, 'a');
    EXPECT_TRUE(terminal->isCursorBlinking());

    ASSERT_TRUE(idles());
    ui::TestInput::setKeyboardFocus(surface, false);
    surface.grab();
    ui::TestInput::setKeyboardFocus(surface, true);
    surface.grab();
    EXPECT_TRUE(terminal->isCursorBlinking());
}

// Links are underlined under the pointer only while Control is held.
TEST_F(WindowTest, LinksShowWithControl)
{
    Windows windows(m_settings);
    TerminalWindow::Options options = shell();
    options.command = {"/bin/sleep", "30"};
    TerminalWindow* window = windows.create(std::move(options));
    ui::Window& surface = window->window();
    TerminalPage* page = window->currentPage();
    term::TerminalView* view = page->terminal();
    ui::TestInput::setKeyboardFocus(surface, true);
    page->session().terminal().write("\033[?25lsee https://example.com/x here");
    page->session().outputReceived();
    base::EventLoop::current()->dispatch();
    surface.grab();
    const ui::Color mark = ui::Color::rgb(0xff00ff);
    view->setLinkColor(mark);

    const auto marked = [&] {
        base::EventLoop::current()->dispatch();
        const ui::Image frame = surface.grab();
        int count = 0;
        for (int y = 0; y < frame.height(); ++y) {
            for (int x = 0; x < frame.width(); ++x)
                count += frame.pixel(x, y) == mark;
        }
        return count;
    };
    const term::CellMetrics& cell = view->cellMetrics();
    const double scale = surface.scale();
    const ui::PointF over = view->mapToWindow({(1 + 8.5 * cell.width) / scale, (1 + 0.5 * cell.height) / scale});
    // Entering, then moving over the link.
    ui::TestInput::movePointer(surface, {over.x - 1, over.y});
    ui::TestInput::movePointer(surface, over);
    EXPECT_EQ(marked(), 0);

    ui::KeyEvent control;
    control.key = XKB_KEY_Control_L;
    ui::TestInput::pressKey(surface, control);
    EXPECT_GT(marked(), 0);
    ui::TestInput::releaseKey(surface, control);
    EXPECT_EQ(marked(), 0);
}

TEST_F(WindowTest, PointerShowsWhetherTheProgramTakesTheMouse)
{
    Windows windows(m_settings);
    TerminalWindow::Options options = shell();
    options.command = {"/bin/sleep", "30"};
    TerminalWindow* window = windows.create(std::move(options));
    TerminalPage* page = window->currentPage();
    window->window().grab();
    EXPECT_EQ(page->terminal()->cursorShape(), ui::CursorShape::Text);

    page->session().terminal().write("\033[?1000h");
    page->session().outputReceived();
    EXPECT_TRUE(waitFor([&] { return page->terminal()->cursorShape() == ui::CursorShape::Default; }));
    page->session().terminal().write("\033[?1000l");
    page->session().outputReceived();
    EXPECT_TRUE(waitFor([&] { return page->terminal()->cursorShape() == ui::CursorShape::Text; }));
}

TEST_F(WindowTest, ATinyViewLeavesTheTerminalAsItIs)
{
    Windows windows(m_settings);
    TerminalWindow::Options options = shell();
    options.command = {"/bin/sleep", "30"};
    TerminalWindow* window = windows.create(std::move(options));
    TerminalPage* page = window->currentPage();
    window->window().grab();
    term::Terminal& terminal = page->session().terminal();
    const int columns = terminal.columns();
    ASSERT_GT(columns, 20);

    terminal.write("a line long enough to wrap in a narrow terminal");
    const ui::RectF geometry = page->terminal()->geometry();
    page->terminal()->setGeometry({geometry.x, geometry.y, 1, 1});
    window->window().grab();
    EXPECT_EQ(terminal.columns(), columns);
    EXPECT_EQ(terminal.logicalLine(0).cells.back().first, 0);
}

TEST_F(WindowTest, BoldBrightensOnlyTheFirstEightPaletteColors)
{
    Windows windows(m_settings);
    TerminalWindow::Options options = shell();
    options.command = {"/bin/sleep", "30"};
    TerminalWindow* window = windows.create(std::move(options));
    TerminalPage* page = window->currentPage();
    window->window().grab();
    page->session().terminal().write("\033[?25l\033[2J\033[H"
                                     "\033[31m█\033[1m█\033[91m█\033[38;2;20;70;150m█\033[0m█");
    page->session().outputReceived();
    window->window().grab();
    base::EventLoop::current()->dispatch();
    const ui::Image frame = window->window().grab();
    term::TerminalView* view = page->terminal();
    const ui::PointF origin = view->mapToWindow({0, 0});
    const double scale = window->window().scale();
    const auto& cell = view->cellMetrics();
    const int left = int(std::lround((origin.x + 1) * scale));
    const int y = int(std::lround((origin.y + 1) * scale)) + cell.height / 2;
    const auto at = [&](int column) { return frame.pixel(left + column * cell.width + cell.width / 2, y); };
    EXPECT_EQ(at(0), ui::Color::rgb(0xf7768e));
    EXPECT_EQ(at(1), ui::Color::rgb(0xff899d));
    EXPECT_EQ(at(2), ui::Color::rgb(0xff899d));
    EXPECT_EQ(at(3), ui::Color::rgb(0x144696));
    EXPECT_EQ(at(4), ui::Color::rgb(0xc0caf5));
}

// What a TUI frame looks like: the lines of one cell run on into the next,
// with no row of pixels between them, at a scale that is not whole.
TEST_F(WindowTest, BoxLinesJoinAcrossCellsAtFractionalScale)
{
    Windows windows(m_settings);
    TerminalWindow::Options options = shell();
    options.command = {"/bin/sleep", "30"};
    TerminalWindow* window = windows.create(std::move(options));
    TerminalPage* page = window->currentPage();
    ASSERT_NE(page, nullptr);
    page->session().terminal().write("\033[?25l\033[2J\033[H"
                                     "\xe2\x94\x8c\xe2\x94\x80\xe2\x94\x80\xe2\x94\x80\xe2\x94\x90\r\n"
                                     "\xe2\x94\x82   \xe2\x94\x82\r\n"
                                     "\xe2\x94\x82   \xe2\x94\x82\r\n"
                                     "\xe2\x94\x94\xe2\x94\x80\xe2\x94\x80\xe2\x94\x80\xe2\x94\x98");
    window->window().setScale(1.75);
    page->session().outputReceived();
    window->window().grab();
    base::EventLoop::current()->dispatch();
    const ui::Image frame = window->window().grab();

    // The scheme's foreground, which only the frame's lines are drawn in.
    const ui::Color line = ui::Color::rgb(0xc0caf5);
    term::TerminalView* view = page->terminal();
    const ui::PointF origin = view->mapToWindow({0, 0});
    const int x0 = int(std::lround(origin.x * 1.75));
    const int y0 = int(std::lround(origin.y * 1.75));
    const int x1 = std::min(frame.width(), int(std::lround((origin.x + view->geometry().width) * 1.75)));
    const int y1 = std::min(frame.height(), int(std::lround((origin.y + view->geometry().height) * 1.75)));
    int left = x1;
    int right = -1;
    int top = y1;
    int bottom = -1;
    for (int y = y0; y < y1; ++y) {
        for (int x = x0; x < x1; ++x) {
            if (frame.pixel(x, y) == line) {
                left = std::min(left, x);
                right = std::max(right, x);
                top = std::min(top, y);
                bottom = std::max(bottom, y);
            }
        }
    }
    ASSERT_LT(left, right);
    ASSERT_LT(top, bottom);
    // Each side of the frame is unbroken from corner to corner.
    for (int y = top; y <= bottom; ++y) {
        EXPECT_EQ(frame.pixel(left, y), line) << "left side, y " << y;
        EXPECT_EQ(frame.pixel(right, y), line) << "right side, y " << y;
    }
    for (int x = left; x <= right; ++x) {
        EXPECT_EQ(frame.pixel(x, top), line) << "top side, x " << x;
        EXPECT_EQ(frame.pixel(x, bottom), line) << "bottom side, x " << x;
    }

    // Light lines are two device pixels at 1.75, the frame five cells by four.
    const term::CellMetrics& cell = view->cellMetrics();
    EXPECT_EQ(right - left + 1, 4 * cell.width + 2);
    EXPECT_EQ(bottom - top + 1, 3 * cell.height + 2);
    std::printf("view at device %d,%d; cell %dx%d, baseline %d; %d columns, %d lines; right gap %d, bottom gap %d px\n",
                x0, y0, cell.width, cell.height, cell.baseline, view->columns(), view->lines(),
                x1 - x0 - 2 * 2 - view->columns() * cell.width, y1 - y0 - 2 * 2 - view->lines() * cell.height);
}

int main(int argc, char** argv)
{
    testing::InitGoogleTest(&argc, argv);
    ui::Application application(argc, argv, ui::Application::Platform::Headless);
    // Character widths follow the locale, as in the application.
    std::setlocale(LC_ALL, "");
    return RUN_ALL_TESTS();
}