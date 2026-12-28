// SPDX-License-Identifier: MIT

// The CPU time and wakeups of the terminal window under typical work, drawn
// headless as on screen: viewbench [opacity] [idle seconds].

#include <poll.h>
#include <sys/resource.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <string>

#include "base/event_loop.h"
#include "base/file.h"
#include "base/timer.h"
#include "ui/application.h"
#include "ui/test_input.h"
#include "ui/window.h"

#include "session.h"
#include "terminalview.h"

#include "terminalpage.h"
#include "terminalsettings.h"
#include "terminalwindow.h"
#include "windows.h"

using namespace cutefish;

namespace {

struct Usage
{
    double cpu = 0;
    long switches = 0;
};

Usage usage()
{
    rusage now{};
    getrusage(RUSAGE_SELF, &now);
    const auto seconds = [](const timeval& time) { return double(time.tv_sec) + double(time.tv_usec) / 1e6; };
    return {seconds(now.ru_utime) + seconds(now.ru_stime), now.ru_nvcsw};
}

uint64_t hashOf(const ui::Image& image)
{
    uint64_t hash = 1469598103934665603u;
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x)
            hash = (hash ^ image.pixel(x, y).argb()) * 1099511628211u;
    }
    return hash;
}

}

int main(int argc, char** argv)
{
    const double opacity = argc > 1 ? std::atof(argv[1]) : 1;
    const int idleSeconds = argc > 2 ? std::atoi(argv[2]) : 0;
    ui::Application application(argc, argv, ui::Application::Platform::Headless);
    base::file::TemporaryDirectory directory("/tmp", "viewbench");
    TerminalSettings settings(directory.path() + "/terminal.conf");
    settings.setOpacity(opacity);
    // Steady, so what is drawn does not depend on the time it took.
    settings.setBlinkingCursor(false);
    Windows windows(settings);
    TerminalWindow::Options options;
    options.startDirectory = directory.path();
    options.command = {"/bin/sleep", "600"};
    options.restoresSize = false;
    TerminalWindow* window = windows.create(std::move(options));
    ui::Window& surface = window->window();
    ui::TestInput::configure(surface, 1200, 800, {});
    ui::TestInput::setKeyboardFocus(surface, true);
    TerminalPage* page = window->currentPage();
    page->setCustomTitle("viewbench");
    // Frames come faster than on screen here, and each is to show its output.
    page->terminal()->setOutputIntervals({}, {});
    base::EventLoop& loop = *base::EventLoop::current();
    uint64_t now = 1'000'000'000;
    const auto frame = [&] { ui::TestInput::presentFrame(surface, now += 16'666'667); };
    const auto output = [&](TerminalPage* to, const std::string& text) {
        to->session().terminal().write(text);
        to->session().outputReceived();
        loop.dispatch();
    };
    for (int i = 0; i < 5; ++i) {
        loop.dispatch();
        frame();
    }

    const auto measure = [&](const char* name, int frames, const std::function<void(int)>& step) {
        const Usage before = usage();
        for (int i = 0; i < frames; ++i) {
            step(i);
            frame();
        }
        const Usage after = usage();
        if (const char* images = std::getenv("VIEWBENCH_IMAGES"))
            surface.grab(now).savePng(std::string(images) + "/" + name + ".png");
        std::printf("%-22s %8.1f us/frame  %016lx\n", name, (after.cpu - before.cpu) * 1e6 / frames,
                    static_cast<unsigned long>(hashOf(surface.grab(now))));
        std::fflush(stdout);
    };
    const auto line = [](int i) {
        return "\033[3" + std::to_string(1 + i % 7) + "mline " + std::to_string(i)
                + "\033[0m the quick brown fox jumps over the lazy dog, 0123456789 /usr/share/doc\r\n";
    };

    measure("nothing changes", 1000, [](int) {});
    measure("typing", 1500, [&](int i) { output(page, i % 90 == 89 ? "\r\n" : std::string(1, char('a' + i % 26))); });
    measure("scrolling, 1 line", 1500, [&](int i) { output(page, line(i)); });
    measure("flood, 40 reads", 400, [&](int i) {
        for (int read = 0; read < 40; ++read) {
            std::string text;
            for (int row = 0; row < 8; ++row)
                text += line(i * 320 + read * 8 + row);
            output(page, text);
        }
    });
    measure("whole screen redrawn", 500, [&](int i) {
        std::string text = "\033[H";
        for (int row = 0; row < 38; ++row)
            text += "\033[4" + std::to_string((row + i) % 7) + "m" + line(i + row).substr(0, 80) + "\033[0m\r\n";
        output(page, text);
    });
    window->openTab(directory.path(), {"/bin/sleep", "600"});
    measure("output in hidden tab", 1500, [&](int i) { output(page, line(i)); });
    window->selectTab(0);

    if (idleSeconds > 0) {
        settings.setBlinkingCursor(true);
        loop.dispatch();
        frame();
        int frames = 0;
        base::Timer end;
        bool done = false;
        end.setSingleShot(true);
        end.onTimeout = [&] { done = true; };
        end.start(std::chrono::seconds(idleSeconds));
        const Usage before = usage();
        while (!done) {
            pollfd descriptor{loop.fd(), POLLIN, 0};
            ::poll(&descriptor, 1, -1);
            loop.dispatch();
            frame();
            ++frames;
        }
        const Usage after = usage();
        std::printf("idle for %d s: %d wakeups, %ld switches, %.2f ms of CPU\n", idleSeconds, frames,
                    after.switches - before.switches, (after.cpu - before.cpu) * 1e3);
    }
    return 0;
}
