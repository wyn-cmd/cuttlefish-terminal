// SPDX-License-Identifier: MIT

#include "outputpacer.h"

#include <algorithm>
#include <utility>

#include "terminalview.h"

namespace term {

OutputPacer::OutputPacer()
{
    m_later.setSingleShot(true);
    m_later.onTimeout = [this] { release(); };
}

void OutputPacer::request(TerminalView* view, std::chrono::milliseconds interval)
{
    if (!isWaiting(view))
        m_waiting.push_back(view);
    const auto now = std::chrono::steady_clock::now();
    const auto since = now - m_lastFrame;
    // The first output after a quiet spell does not wait.
    if (since >= interval) {
        release();
        return;
    }
    const auto target = m_lastFrame + interval;
    if (!m_later.isActive() || target < m_nextFrame) {
        m_nextFrame = target;
        m_later.start(interval - since);
    }
}

bool OutputPacer::isWaiting(const TerminalView* view) const
{
    return std::find(m_waiting.begin(), m_waiting.end(), view) != m_waiting.end();
}

void OutputPacer::cancel(const TerminalView* view)
{
    if (std::erase(m_waiting, view) && m_waiting.empty())
        m_later.stop();
}

void OutputPacer::delay(std::chrono::milliseconds interval)
{
    if (m_waiting.empty())
        return;
    const auto now = std::chrono::steady_clock::now();
    const auto target = m_lastFrame + interval;
    if (target > m_nextFrame && target > now) {
        m_nextFrame = target;
        m_later.start(target - now);
    }
}

void OutputPacer::release()
{
    m_later.stop();
    m_lastFrame = std::chrono::steady_clock::now();
    for (TerminalView* view : std::exchange(m_waiting, {}))
        view->scheduleUpdate();
}

}
