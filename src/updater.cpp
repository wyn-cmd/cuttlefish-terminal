// SPDX-FileCopyrightText: 2026 Reion Wong <reionwong@gmail.com>
// SPDX-License-Identifier: MIT

#include "updater.h"

#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <poll.h>
#include <sstream>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

#include "base/event_loop.h"
#include "processhelper.h"
#include "terminalsettings.h"

#ifndef CUTTLEFISH_TERMINAL_VERSION
#define CUTTLEFISH_TERMINAL_VERSION "1.0"
#endif

namespace updater {

namespace up = term::update;
namespace fs = std::filesystem;

namespace {

constexpr int64_t kCheckIntervalSeconds = 24 * 60 * 60;

bool commandExists(const char* name)
{
    const char* pathEnv = std::getenv("PATH");
    if (!pathEnv || !*pathEnv)
        return false;
    std::string paths(pathEnv);
    size_t pos = 0;
    while (pos <= paths.size()) {
        const size_t sep = paths.find(':', pos);
        const std::string dir = paths.substr(pos, sep == std::string::npos ? std::string::npos : sep - pos);
        if (!dir.empty()) {
            std::error_code ec;
            const fs::path candidate = fs::path(dir) / name;
            if (fs::is_regular_file(candidate, ec) && ::access(candidate.c_str(), X_OK) == 0)
                return true;
        }
        if (sep == std::string::npos)
            break;
        pos = sep + 1;
    }
    return false;
}

std::string cacheDir()
{
    if (const char* xdg = std::getenv("XDG_CACHE_HOME"); xdg && *xdg)
        return std::string(xdg) + "/cuttlefish-terminal/updates";
    if (const char* home = std::getenv("HOME"); home && *home)
        return std::string(home) + "/.cache/cuttlefish-terminal/updates";
    return "/tmp/cuttlefish-terminal-updates";
}

bool runProgram(const std::vector<std::string>& args, std::string* out, std::string* err)
{
    if (args.empty())
        return false;

    int outPipe[2] = {-1, -1};
    int errPipe[2] = {-1, -1};
    if (::pipe(outPipe) != 0)
        return false;
    if (::pipe(errPipe) != 0) {
        ::close(outPipe[0]);
        ::close(outPipe[1]);
        return false;
    }

    const pid_t pid = ::fork();
    if (pid < 0) {
        ::close(outPipe[0]);
        ::close(outPipe[1]);
        ::close(errPipe[0]);
        ::close(errPipe[1]);
        return false;
    }
    if (pid == 0) {
        ::dup2(outPipe[1], STDOUT_FILENO);
        ::dup2(errPipe[1], STDERR_FILENO);
        ::close(outPipe[0]);
        ::close(outPipe[1]);
        ::close(errPipe[0]);
        ::close(errPipe[1]);
        std::vector<char*> argv;
        argv.reserve(args.size() + 1);
        for (const auto& a : args)
            argv.push_back(const_cast<char*>(a.c_str()));
        argv.push_back(nullptr);
        ::execvp(argv[0], argv.data());
        _exit(127);
    }

    ::close(outPipe[1]);
    ::close(errPipe[1]);

    std::string stdoutBuf;
    std::string stderrBuf;
    pollfd fds[2] = {
        {outPipe[0], POLLIN, 0},
        {errPipe[0], POLLIN, 0},
    };
    int openCount = 2;
    char buf[4096];
    while (openCount > 0) {
        const int r = ::poll(fds, 2, -1);
        if (r < 0) {
            if (errno == EINTR)
                continue;
            break;
        }
        for (int i = 0; i < 2; ++i) {
            if (fds[i].fd < 0)
                continue;
            if (fds[i].revents & (POLLIN | POLLHUP | POLLERR)) {
                const ssize_t n = ::read(fds[i].fd, buf, sizeof(buf));
                if (n > 0) {
                    if (i == 0 && out)
                        stdoutBuf.append(buf, size_t(n));
                    else if (i == 1 && err)
                        stderrBuf.append(buf, size_t(n));
                } else {
                    ::close(fds[i].fd);
                    fds[i].fd = -1;
                    --openCount;
                }
            }
        }
    }
    if (fds[0].fd >= 0)
        ::close(fds[0].fd);
    if (fds[1].fd >= 0)
        ::close(fds[1].fd);

    int status = 0;
    while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    const bool ok = WIFEXITED(status) && WEXITSTATUS(status) == 0;
    if (out)
        *out = std::move(stdoutBuf);
    if (err) {
        while (!stderrBuf.empty() && (stderrBuf.back() == '\n' || stderrBuf.back() == ' ' || stderrBuf.back() == '\r'))
            stderrBuf.pop_back();
        const size_t nl = stderrBuf.rfind('\n');
        *err = nl == std::string::npos ? stderrBuf : stderrBuf.substr(nl + 1);
        if (err->size() > 300)
            err->resize(300);
    }
    return ok;
}

std::vector<std::string> curlArgs(const std::vector<std::string>& extra, const std::string& url)
{
    std::vector<std::string> args = {
        "curl", "-fsSL", "--proto", "=https", "--proto-redir", "=https",
        "--connect-timeout", "15",
        "-A", std::string("CuttlefishTerminal/") + CUTTLEFISH_TERMINAL_VERSION
    };
    args.insert(args.end(), extra.begin(), extra.end());
    args.push_back(url);
    return args;
}

up::Host detectHost()
{
    up::Host host;
    std::error_code ec;
    host.exe = fs::read_symlink("/proc/self/exe", ec).string();
    utsname u{};
    if (::uname(&u) == 0)
        host.arch = u.machine;
    for (const char* tool : {"dpkg", "dnf", "zypper", "rpm"}) {
        if (commandExists(tool))
            host.tools.emplace_back(tool);
    }
    host.pkexec = commandExists("pkexec");
    return host;
}

std::string readFile(const std::string& path)
{
    std::ifstream in(path, std::ios::binary);
    if (!in)
        return {};
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

} // namespace

bool checkDue(const TerminalSettings& settings)
{
    if (!settings.checkUpdates())
        return false;
    const int64_t now = int64_t(std::time(nullptr));
    const int64_t last = settings.lastUpdateCheck();
    return last <= 0 || now < last || (now - last) >= kCheckIntervalSeconds;
}

void checkAsync(TerminalSettings& settings, std::function<void(CheckResult)> callback)
{
    auto* loop = cutefish::base::EventLoop::current();
    settings.setLastUpdateCheck(int64_t(std::time(nullptr)));

    std::thread([loop, callback = std::move(callback)]() mutable {
        CheckResult res;
        std::string body;
        std::string err;
        if (!runProgram(curlArgs({"-H", "Accept: application/vnd.github+json"}, up::kLatestReleaseApi), &body, &err)) {
            res.status = CheckResult::Error;
            res.message = err.empty() ? "Could not check for updates." : err;
        } else {
            up::Release release;
            const up::Parse parsed = up::parseRelease(body, CUTTLEFISH_TERMINAL_VERSION, release);
            if (parsed == up::Parse::Bad) {
                res.status = CheckResult::Error;
                res.message = "Received an invalid release response.";
            } else if (parsed == up::Parse::UpToDate) {
                res.status = CheckResult::UpToDate;
                res.message = "You are up to date (" + std::string(CUTTLEFISH_TERMINAL_VERSION) + ").";
            } else {
                res.status = CheckResult::Available;
                res.plan = up::plan(detectHost(), release);
                res.message = "Version " + release.version + " is available.";
                res.release = std::move(release);
            }
        }
        loop->post([callback = std::move(callback), res = std::move(res)]() mutable {
            if (callback)
                callback(std::move(res));
        });
    }).detach();
}

void installAsync(up::Release release, up::Plan plan, std::function<void(InstallResult)> callback)
{
    auto* loop = cutefish::base::EventLoop::current();

    if (plan.kind == up::Plan::Page) {
        ProcessHelper::openUrl(release.url, {});
        InstallResult res;
        res.ok = true;
        res.openedPage = true;
        res.message = "Opened the release page.";
        loop->post([callback = std::move(callback), res = std::move(res)]() mutable {
            if (callback)
                callback(std::move(res));
        });
        return;
    }

    std::thread([loop, plan = std::move(plan), callback = std::move(callback)]() mutable {
        InstallResult res;
        std::error_code ec;
        const fs::path dir(cacheDir());
        fs::create_directories(dir, ec);
        if (ec) {
            res.message = "Could not create update cache directory.";
            loop->post([callback = std::move(callback), res = std::move(res)]() mutable {
                if (callback)
                    callback(std::move(res));
            });
            return;
        }

        const fs::path sumPath = dir / plan.checksum.name;
        const fs::path pkgPath = dir / plan.package.name;
        std::string err;

        if (!runProgram(curlArgs({"-o", sumPath.string()}, plan.checksum.url), nullptr, &err)) {
            res.message = err.empty() ? "Could not download checksum file." : err;
        } else if (const std::string expected = up::expectedHash(readFile(sumPath.string()), plan.package.name);
                   expected.empty()) {
            res.message = "Checksum file does not contain the expected package hash.";
        } else if (!runProgram(curlArgs({"-o", pkgPath.string()}, plan.package.url), nullptr, &err)) {
            res.message = err.empty() ? "Could not download update package." : err;
        } else if (const std::string actual = up::fileSha256(pkgPath.string()); actual != expected) {
            fs::remove(pkgPath, ec);
            res.message = "Downloaded package failed SHA-256 verification.";
        } else {
            fs::remove(sumPath, ec);
            if (plan.kind == up::Plan::PackageAuto) {
                std::vector<std::string> installArgs;
                switch (plan.tool) {
                case up::Tool::Apt:
                    installArgs = {"pkexec", "apt", "install", "-y", pkgPath.string()};
                    break;
                case up::Tool::Dnf:
                    installArgs = {"pkexec", "dnf", "install", "-y", pkgPath.string()};
                    break;
                case up::Tool::Zypper:
                    installArgs = {"pkexec", "zypper", "--non-interactive", "install", pkgPath.string()};
                    break;
                default:
                    installArgs = {"pkexec", "rpm", "-U", pkgPath.string()};
                    break;
                }
                if (runProgram(installArgs, nullptr, &err)) {
                    res.ok = true;
                    res.message = "Update installed. Restart Cuttlefish Terminal to use the new version.";
                } else {
                    res.command = up::installCommand(plan.tool, pkgPath.string());
                    res.message = err.empty() ? "Automatic installation failed." : err;
                }
            } else {
                res.ok = true;
                res.command = up::installCommand(plan.tool, pkgPath.string());
                res.message = "Update downloaded and verified.";
            }
        }

        loop->post([callback = std::move(callback), res = std::move(res)]() mutable {
            if (callback)
                callback(std::move(res));
        });
    }).detach();
}

} // namespace updater
