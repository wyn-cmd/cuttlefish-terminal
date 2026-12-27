// SPDX-FileCopyrightText: 2026 Reion Wong <reionwong@gmail.com>
// SPDX-License-Identifier: MIT

#include <gtest/gtest.h>

#include "update.h"

namespace {

using namespace term::update;

std::string makeReleaseJson(const std::string& tag, const std::string& assets = "[]",
                            bool draft = false, bool prerelease = false)
{
    return std::string("{\"draft\":") + (draft ? "true" : "false")
         + ",\"prerelease\":" + (prerelease ? "true" : "false")
         + ",\"tag_name\":\"" + tag + "\""
         + ",\"html_url\":\"" + kReleasePagePrefix + "tag/" + tag + "\""
         + ",\"assets\":" + assets + "}";
}

std::string makeAsset(const std::string& name)
{
    return "{\"name\":\"" + name + "\",\"browser_download_url\":\"" + kDownloadPrefix + "v1.2.0/" + name + "\"}";
}

TEST(UpdateTest, VersionComparison)
{
    EXPECT_TRUE(isNewer("1.0", "1.0.1"));
    EXPECT_TRUE(isNewer("1.0.0", "v1.2.0"));
    EXPECT_TRUE(isNewer("1.9", "1.10"));
    EXPECT_FALSE(isNewer("1.0", "1.0.0"));
    EXPECT_FALSE(isNewer("1.2.0", "1.1.9"));
    EXPECT_FALSE(isNewer("1.0", "not-a-version"));
    EXPECT_FALSE(isNewer("1.0", "1.0-rc1"));
}

TEST(UpdateTest, ParseReleaseAcceptsNewerValidRelease)
{
    const std::string assets = "[" + makeAsset("cuttlefish-terminal_1.2.0-1_amd64.deb") + ","
                             + makeAsset("cuttlefish-terminal_1.2.0-1_amd64.deb.sha256") + "]";
    Release r;
    EXPECT_EQ(parseRelease(makeReleaseJson("v1.2.0", assets), "1.0", r), Parse::Newer);
    EXPECT_EQ(r.version, "1.2.0");
    EXPECT_EQ(r.assets.size(), 2u);
}

TEST(UpdateTest, ParseReleaseIgnoresDraftsAndPrereleases)
{
    Release r;
    EXPECT_EQ(parseRelease(makeReleaseJson("v2.0.0", "[]", true, false), "1.0", r), Parse::UpToDate);
    EXPECT_EQ(parseRelease(makeReleaseJson("v2.0.0", "[]", false, true), "1.0", r), Parse::UpToDate);
    EXPECT_EQ(parseRelease(makeReleaseJson("v1.0.0", "[]", false, false), "1.0", r), Parse::UpToDate);
}

TEST(UpdateTest, ParseReleaseRejectsForeignUrls)
{
    Release r;
    const std::string bad = "{\"draft\":false,\"prerelease\":false,\"tag_name\":\"v2.0.0\","
                            "\"html_url\":\"https://example.com/releases/tag/v2.0.0\",\"assets\":[]}";
    EXPECT_EQ(parseRelease(bad, "1.0", r), Parse::Bad);
}

TEST(UpdateTest, ParseReleaseDropsForeignAndUnsafeAssets)
{
    const std::string assets = "["
        "{\"name\":\"../evil.deb\",\"browser_download_url\":\"" + std::string(kDownloadPrefix) + "v1.2.0/evil.deb\"},"
        "{\"name\":\"ok.deb\",\"browser_download_url\":\"https://example.com/ok.deb\"},"
        + makeAsset("cuttlefish-terminal_1.2.0-1_amd64.deb") + "]";
    Release r;
    EXPECT_EQ(parseRelease(makeReleaseJson("v1.2.0", assets), "1.0", r), Parse::Newer);
    ASSERT_EQ(r.assets.size(), 1u);
    EXPECT_EQ(r.assets[0].name, "cuttlefish-terminal_1.2.0-1_amd64.deb");
}

TEST(UpdateTest, PlanSelectsDebAndRpmWithChecksums)
{
    Release r;
    r.version = "1.2.0";
    r.url = std::string(kReleasePagePrefix) + "tag/v1.2.0";
    r.assets = {
        {"cuttlefish-terminal_1.2.0-1_amd64.deb", "u1"},
        {"cuttlefish-terminal_1.2.0-1_amd64.deb.sha256", "u2"},
        {"cuttlefish-terminal-1.2.0-1.fc43.x86_64.rpm", "u3"},
        {"cuttlefish-terminal-1.2.0-1.fc43.x86_64.rpm.sha256", "u4"},
    };

    Host debHost;
    debHost.arch = "x86_64";
    debHost.exe = "/usr/bin/cuttlefish-terminal";
    debHost.tools = {"dpkg"};
    debHost.pkexec = true;
    Plan p1 = plan(debHost, r);
    EXPECT_EQ(p1.kind, Plan::PackageAuto);
    EXPECT_EQ(p1.tool, Tool::Apt);
    EXPECT_EQ(p1.package.name, "cuttlefish-terminal_1.2.0-1_amd64.deb");

    Host rpmHost;
    rpmHost.arch = "x86_64";
    rpmHost.exe = "/usr/bin/cuttlefish-terminal";
    rpmHost.tools = {"dnf", "rpm"};
    rpmHost.pkexec = false;
    Plan p2 = plan(rpmHost, r);
    EXPECT_EQ(p2.kind, Plan::Package);
    EXPECT_EQ(p2.tool, Tool::Dnf);
    EXPECT_EQ(p2.package.name, "cuttlefish-terminal-1.2.0-1.fc43.x86_64.rpm");

    // Non-/usr installs fall back to the release page.
    debHost.exe = "/usr/local/bin/cuttlefish-terminal";
    EXPECT_EQ(plan(debHost, r).kind, Plan::Page);
}

TEST(UpdateTest, PlanRequiresChecksum)
{
    Release r;
    r.version = "1.2.0";
    r.assets = {{"cuttlefish-terminal_1.2.0-1_amd64.deb", "u1"}};
    Host h;
    h.arch = "x86_64";
    h.exe = "/usr/bin/cuttlefish-terminal";
    h.tools = {"dpkg"};
    h.pkexec = true;
    EXPECT_EQ(plan(h, r).kind, Plan::Page);
}

TEST(UpdateTest, ExpectedHashAndSha256)
{
    const std::string emptyHash = "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855";
    EXPECT_EQ(sha256(""), emptyHash);

    const std::string abcHash = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
    EXPECT_EQ(sha256("abc"), abcHash);

    const std::string sums = abcHash + "  pkg.deb\n" + emptyHash + " *other.rpm\n";
    EXPECT_EQ(expectedHash(sums, "pkg.deb"), abcHash);
    EXPECT_EQ(expectedHash(sums, "other.rpm"), emptyHash);
    EXPECT_EQ(expectedHash(sums, "missing.deb"), "");
}

TEST(UpdateTest, InstallCommandQuotesSingleQuotes)
{
    EXPECT_EQ(installCommand(Tool::Apt, "/tmp/a'b.deb"), "sudo apt install '/tmp/a'\\''b.deb'");
    EXPECT_EQ(installCommand(Tool::Dnf, "/tmp/pkg.rpm"), "sudo dnf install '/tmp/pkg.rpm'");
    EXPECT_EQ(installCommand(Tool::Zypper, "/tmp/pkg.rpm"), "sudo zypper install '/tmp/pkg.rpm'");
    EXPECT_EQ(installCommand(Tool::Rpm, "/tmp/pkg.rpm"), "sudo rpm -U '/tmp/pkg.rpm'");
}

} // namespace
