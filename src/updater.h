// SPDX-FileCopyrightText: 2026 Reion Wong <reionwong@gmail.com>
// SPDX-License-Identifier: MIT

// Checks GitHub Releases for a newer version, downloads the matching .deb or
// .rpm package with SHA-256 verification, and installs it via pkexec (or
// provides the install command / release page link).

#pragma once

#include <functional>
#include <string>

#include "update.h"

class TerminalSettings;

namespace updater {

struct CheckResult {
    enum Status {
        UpToDate,
        Available,
        Error
    } status = UpToDate;

    std::string message;
    term::update::Release release;
    term::update::Plan plan;
};

struct InstallResult {
    bool ok = false;
    bool openedPage = false;
    std::string message;
    std::string command; // set when the user should run a manual install command
};

// Returns true when at least 24 hours have passed since the last check.
bool checkDue(const TerminalSettings& settings);

// Checks GitHub Releases on a worker thread and invokes callback on the main loop.
void checkAsync(TerminalSettings& settings, std::function<void(CheckResult)> callback);

// Downloads and verifies the update package, then installs it via pkexec or
// returns a manual install command. Callback runs on the main loop.
void installAsync(term::update::Release release, term::update::Plan plan,
                  std::function<void(InstallResult)> callback);

} // namespace updater
