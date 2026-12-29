// SPDX-FileCopyrightText: 2026 Reion Wong <reionwong@gmail.com>
// SPDX-License-Identifier: MIT

#pragma once

#include <cstdint>
#include <memory>
#include <string>

#include "base/signal.h"

namespace cutefish::base {
class Settings;
}

// The terminal's settings in ~/.config/cutefish/terminal.conf, one object for
// every window of the process, so a change shows in all of them at once.
class TerminalSettings
{
public:
    explicit TerminalSettings(const std::string& path);
    ~TerminalSettings();

    static std::string defaultPath();
    static std::string formatFontPointSize(double size);

    double fontPointSize() const { return m_fontPointSize; }
    const std::string& fontName() const { return m_fontName; }
    bool blinkingCursor() const { return m_blinkingCursor; }
    // 0 block, 1 underline, 2 I-beam.
    int cursorShape() const { return m_cursorShape; }
    // Lines kept above the screen; -1 keeps everything.
    int scrollbackLines() const { return m_scrollbackLines; }
    bool visualBell() const { return m_visualBell; }
    bool confirmMultilinePaste() const { return m_confirmMultilinePaste; }
    // A bundled colour scheme, by file name; an empty one from before themes
    // existed reads as TokyoNight.
    const std::string& colorScheme() const { return m_colorScheme; }
    double opacity() const { return m_opacity; }
    bool blur() const { return m_blur; }
    bool checkUpdates() const { return m_checkUpdates; }
    int64_t lastUpdateCheck() const { return m_lastUpdateCheck; }

    void setFontPointSize(double size);
    void setFontName(const std::string& name);
    void setBlinkingCursor(bool blinking);
    void setCursorShape(int shape);
    void setScrollbackLines(int lines);
    void setVisualBell(bool visual);
    void setConfirmMultilinePaste(bool confirm);
    void setColorScheme(const std::string& scheme);
    void setOpacity(double opacity);
    void setBlur(bool blur);
    void setCheckUpdates(bool check);
    void setLastUpdateCheck(int64_t timestamp);

    // After any setting changed.
    cutefish::base::Signal<> changed;

private:
    void save(const std::string& key);

    std::unique_ptr<cutefish::base::Settings> m_settings;
    double m_fontPointSize = 10;
    std::string m_fontName = "Noto Mono";
    bool m_blinkingCursor = true;
    int m_cursorShape = 0;
    int m_scrollbackLines = 10000;
    bool m_visualBell = false;
    bool m_confirmMultilinePaste = true;
    std::string m_colorScheme = "TokyoNight";
    double m_opacity = 0.85;
    bool m_blur = true;
    bool m_checkUpdates = true;
    int64_t m_lastUpdateCheck = 0;
};
