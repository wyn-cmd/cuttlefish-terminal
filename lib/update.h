// SPDX-FileCopyrightText: 2026 Reion Wong <reionwong@gmail.com>
// SPDX-License-Identifier: MIT

// Self-update logic with no toolkit dependency: reading a GitHub release,
// comparing versions, choosing a package for the host, and verifying a
// download against its SHA-256 checksum.

#pragma once

#include <string>
#include <vector>

namespace term {
namespace update {

extern const char* const kLatestReleaseApi;
extern const char* const kReleasePagePrefix;
extern const char* const kDownloadPrefix;

struct Asset {
    std::string name;
    std::string url;
};

struct Release {
    std::string version; // without leading "v", e.g. "1.0.1"
    std::string url;     // the release page
    std::vector<Asset> assets;

    const Asset* find(const std::string& name) const;
};

// True when candidate is newer than current using dotted numeric versions.
// A missing part counts as zero and suffixes after '-' or '+' are ignored.
bool isNewer(const std::string& current, const std::string& candidate);

enum class Parse {
    Newer,
    UpToDate,
    Bad
};

// Parses GitHub's latest release JSON. Drafts and pre-releases count as up to
// date; a release page outside this repository returns Bad. Assets with unsafe
// names or URLs outside this repository are ignored.
Parse parseRelease(const std::string& json, const std::string& current, Release& out);

enum class Tool {
    Apt,
    Dnf,
    Zypper,
    Rpm
};

struct Host {
    std::string arch = "x86_64";
    std::string exe;
    std::vector<std::string> tools; // dpkg, dnf, zypper, rpm
    bool pkexec = false;

    bool has(const std::string& tool) const;
};

struct Plan {
    enum Kind {
        Page,        // open the release page
        PackageAuto, // download and install via pkexec
        Package      // download and show the install command
    } kind = Page;

    Asset package;
    Asset checksum;
    Tool tool = Tool::Apt;
};

// Chooses how to update to release on host. Automatic and package routes
// require both the package and its <name>.sha256 file in the release assets.
Plan plan(const Host& host, const Release& release);

// Returns the shell command that installs file with the path single-quoted.
std::string installCommand(Tool tool, const std::string& file);

// Returns the lower-case SHA-256 hex digest for name from a sha256sum file.
std::string expectedHash(const std::string& sums, const std::string& name);

// Returns lower-case hex SHA-256, or "" if the file cannot be read.
std::string fileSha256(const std::string& path);
std::string sha256(const std::string& data);

} // namespace update
} // namespace term
