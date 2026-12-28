// SPDX-License-Identifier: MIT

#pragma once

#include <chrono>
#include <vector>

#include "base/timer.h"

namespace term {

class TerminalView;

// Holds output back to a frame rate cap. Views drawn in one window share one,
// so that what several of them wait to show goes into the same frame, where a
// cap for each would add up to a frame for each.
class OutputPacer
{
public:
    OutputPacer();

    // The view has output to draw: now if the last frame of output was the
    // interval ago, or else once it was, with all others that wait.
    void request(TerminalView* view, std::chrono::milliseconds interval);
    bool isWaiting(const TerminalView* view) const;
    // The view draws by itself, or not at all.
    void cancel(const TerminalView* view);
    // Pushes an already-waiting timer out to the new interval (e.g. when the
    // window loses focus) without shortening it.
    void delay(std::chrono::milliseconds interval);

private:
    void release();

    std::vector<TerminalView*> m_waiting;
    std::chrono::steady_clock::time_point m_lastFrame{};
    std::chrono::steady_clock::time_point m_nextFrame{};
    cutefish::base::Timer m_later;
};

}
