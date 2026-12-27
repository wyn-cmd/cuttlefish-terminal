// SPDX-FileCopyrightText: 2026 Reion Wong <reionwong@gmail.com>
// SPDX-License-Identifier: MIT

#include "terminalwindow.h"

#include "base/event_loop.h"
#include "base/i18n.h"
#include "base/strings.h"
#include "ui/about_dialog.h"
#include "ui/dialog_window.h"
#include "ui/window.h"

#include "processhelper.h"
#include "settingsdialog.h"
#include "updater.h"

using namespace cutefish::ui;
using cutefish::i18n::tr;
using cutefish::i18n::trn;
namespace strings = cutefish::base::strings;

void TerminalWindow::showSettings()
{
    if (!m_settingsDialog)
        m_settingsDialog = std::make_unique<SettingsDialog>(this);
    m_settingsDialog->show();
}

void TerminalWindow::showAbout()
{
    if (m_aboutDialog) {
        m_aboutDialog->show();
        return;
    }

    m_aboutDialog = std::make_unique<AboutDialog>(m_window.get());
    m_aboutDialog->setName("Cuttlefish Terminal");
    std::string description = tr("Runs a shell and the programs started in it.");
#ifdef CUTTLEFISH_TERMINAL_VERSION
    description += "\n";
    description += tr("Version ");
    description += CUTTLEFISH_TERMINAL_VERSION;
#endif
    m_aboutDialog->setDescription(std::move(description));
    m_aboutDialog->setIconSource("utilities-terminal");
    m_aboutDialog->onClosed = [this] {
        std::shared_ptr<AboutDialog> doomed(std::move(m_aboutDialog));
        cutefish::base::EventLoop::current()->post([doomed] {});
    };
    m_aboutDialog->show();
}

void TerminalWindow::checkForUpdates(bool manual)
{
    std::weak_ptr<bool> alive = m_alive;
    updater::checkAsync(m_settings, [this, alive, manual](updater::CheckResult result) {
        if (alive.expired())
            return;
        if (result.status == updater::CheckResult::Available) {
            showUpdatePrompt(result.release, result.plan);
            return;
        }
        if (!manual)
            return;
        if (!m_updateResult) {
            m_updateResult = std::make_unique<ConfirmDialog>(m_window.get(), std::string());
            m_updateResult->setCancelVisible(false);
            m_updateResult->setConfirmText(tr("OK"));
        }
        m_updateResult->setTitle(result.status == updater::CheckResult::UpToDate
                                     ? tr("No updates available")
                                     : tr("Could not check for updates"));
        m_updateResult->setText(result.message);
        m_updateResult->show();
    });
}

void TerminalWindow::showUpdatePrompt(const term::update::Release& release, const term::update::Plan& plan)
{
    m_pendingRelease = release;
    m_pendingPlan = plan;

    if (!m_updatePrompt) {
        m_updatePrompt = std::make_unique<ConfirmDialog>(m_window.get(), std::string());
        m_updatePrompt->onAccepted = [this] {
            std::weak_ptr<bool> alive = m_alive;
            updater::installAsync(m_pendingRelease, m_pendingPlan, [this, alive](updater::InstallResult res) {
                if (alive.expired() || res.openedPage)
                    return;
                if (!m_updateResult) {
                    m_updateResult = std::make_unique<ConfirmDialog>(m_window.get(), std::string());
                    m_updateResult->setCancelVisible(false);
                    m_updateResult->setConfirmText(tr("OK"));
                }
                m_updateResult->setTitle(res.ok ? tr("Update ready") : tr("Update failed"));
                std::string text = res.message;
                if (!res.command.empty())
                    text += "\n\n" + res.command;
                m_updateResult->setText(text);
                m_updateResult->show();
            });
        };
    }

    m_updatePrompt->setTitle(tr("Cuttlefish Terminal ") + release.version + tr(" is available"));
    switch (plan.kind) {
    case term::update::Plan::PackageAuto:
        m_updatePrompt->setText(tr("Download, verify with SHA-256, and install the package now?"));
        m_updatePrompt->setConfirmText(tr("Install"));
        break;
    case term::update::Plan::Package:
        m_updatePrompt->setText(tr("Download and verify the package, then show the install command?"));
        m_updatePrompt->setConfirmText(tr("Download"));
        break;
    default:
        m_updatePrompt->setText(tr("Open the release page in your browser?"));
        m_updatePrompt->setConfirmText(tr("Open"));
        break;
    }
    m_updatePrompt->show();
}

// A link in the output can name any scheme, and opening one starts whatever
// program claims it; only web and mail links open without asking.
void TerminalWindow::openLink(const std::string& url)
{
    const std::string lower = strings::toAsciiLower(url);
    if (lower.starts_with("http:") || lower.starts_with("https:") || lower.starts_with("mailto:")) {
        openLinkNow(url);
        return;
    }

    m_pendingLink = url;
    showLinkConfirm();
}

void TerminalWindow::openLinkNow(const std::string& url)
{
    m_window->requestActivationToken([url](const std::string& token) { ProcessHelper::openUrl(url, token); });
}

void TerminalWindow::showLinkConfirm()
{
    if (!m_linkConfirm) {
        m_linkConfirm = std::make_unique<ConfirmDialog>(m_window.get(), tr("Open this link?"));
        m_linkConfirm->setConfirmText(tr("Open"));
        m_linkConfirm->onAccepted = [this] { openLinkNow(m_pendingLink); };
    }
    const std::u16string utf16 = strings::utf8ToUtf16(m_pendingLink);
    m_linkConfirm->setText(utf16.size() > 300 ? strings::utf16ToUtf8(utf16.substr(0, 299)) + "\xe2\x80\xa6"
                                              : m_pendingLink);
    m_linkConfirm->show();
}

// Line breaks in a paste run as if Enter were pressed, so a paste with any
// waits here first.
void TerminalWindow::confirmPaste(const std::string& text, std::function<void()> action)
{
    std::string trimmed = text;
    while (!trimmed.empty() && trimmed.back() == '\n')
        trimmed.pop_back();
    const std::vector<std::string> lines = strings::split(trimmed, '\n');
    std::vector<std::string> shown;
    for (size_t i = 0; i < lines.size() && i < 4; ++i) {
        const std::u16string line = strings::utf8ToUtf16(lines[i]);
        shown.push_back(line.size() > 60 ? strings::utf16ToUtf8(line.substr(0, 59)) + "\xe2\x80\xa6" : lines[i]);
    }
    if (lines.size() > 4)
        shown.push_back("\xe2\x80\xa6");

    m_pasteLineCount = lines.size();
    m_pastePreview = strings::join(shown, "\n");
    m_pendingPaste = std::move(action);
    showPasteConfirm();
}

void TerminalWindow::showPasteConfirm()
{
    if (!m_pasteConfirm) {
        m_pasteConfirm = std::make_unique<ConfirmDialog>(m_window.get(), std::string());
        m_pasteConfirm->setConfirmText(tr("Paste"));
        m_pasteConfirm->onAccepted = [this] {
            if (auto pending = std::exchange(m_pendingPaste, nullptr))
                pending();
        };
        m_pasteConfirm->onRejected = [this] { m_pendingPaste = nullptr; };
    }

    m_pasteConfirm->setTitle(m_pasteLineCount > 1 ? trn("Paste {n} line?", "Paste {n} lines?", m_pasteLineCount)
                                                  : std::string(tr("Paste this line and press Enter?")));
    m_pasteConfirm->setText(m_pastePreview);
    m_pasteConfirm->show();
}
