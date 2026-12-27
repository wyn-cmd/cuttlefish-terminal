// SPDX-FileCopyrightText: 2026 Reion Wong <reionwong@gmail.com>
// SPDX-License-Identifier: MIT

#include "update.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <map>

namespace term {
namespace update {

const char* const kLatestReleaseApi = "https://api.github.com/repos/wyn-cmd/cuttlefish-terminal/releases/latest";
const char* const kReleasePagePrefix = "https://github.com/wyn-cmd/cuttlefish-terminal/releases/";
const char* const kDownloadPrefix = "https://github.com/wyn-cmd/cuttlefish-terminal/releases/download/";

namespace {

bool startsWith(const std::string& s, const std::string& p)
{
    return s.compare(0, p.size(), p) == 0;
}

bool endsWith(const std::string& s, const std::string& p)
{
    return s.size() >= p.size() && s.compare(s.size() - p.size(), p.size(), p) == 0;
}

std::vector<unsigned long> versionParts(std::string v)
{
    while (!v.empty() && (v[0] == 'v' || v[0] == 'V' || v[0] == ' '))
        v.erase(0, 1);
    const size_t cut = v.find_first_of("-+");
    if (cut != std::string::npos)
        v.resize(cut);
    while (!v.empty() && v.back() == ' ')
        v.pop_back();

    std::vector<unsigned long> out;
    if (v.empty())
        return out;

    size_t i = 0;
    while (true) {
        const size_t j = v.find('.', i);
        const std::string p = v.substr(i, j == std::string::npos ? std::string::npos : j - i);
        if (p.empty() || p.size() > 9 || p.find_first_not_of("0123456789") != std::string::npos)
            return {};
        out.push_back(std::stoul(p));
        if (j == std::string::npos)
            break;
        i = j + 1;
    }
    return out;
}

bool plainName(const std::string& name)
{
    return !name.empty() && name[0] != '.' && name.find_first_of("/\\:") == std::string::npos;
}

// Minimal JSON parser for reading GitHub's release response without extra deps.
struct JsonValue {
    enum Type { Null, Bool, Number, String, Array, Object } type = Null;
    bool boolean = false;
    std::string str;
    std::vector<JsonValue> arr;
    std::map<std::string, JsonValue> obj;

    const JsonValue* get(const std::string& key) const
    {
        if (type != Object)
            return nullptr;
        const auto it = obj.find(key);
        return it == obj.end() ? nullptr : &it->second;
    }
};

class JsonParser {
public:
    explicit JsonParser(const std::string& input)
        : m_s(input)
    {
    }

    bool parse(JsonValue& out)
    {
        skipWs();
        if (!parseValue(out, 0))
            return false;
        skipWs();
        return m_i == m_s.size();
    }

private:
    static constexpr int kMaxDepth = 32;

    void skipWs()
    {
        while (m_i < m_s.size() && (m_s[m_i] == ' ' || m_s[m_i] == '\t' || m_s[m_i] == '\r' || m_s[m_i] == '\n'))
            ++m_i;
    }

    bool match(const char* lit)
    {
        size_t j = 0;
        while (lit[j] != '\0') {
            if (m_i + j >= m_s.size() || m_s[m_i + j] != lit[j])
                return false;
            ++j;
        }
        m_i += j;
        return true;
    }

    static void appendUtf8(std::string& out, uint32_t cp)
    {
        if (cp <= 0x7F) {
            out.push_back(static_cast<char>(cp));
        } else if (cp <= 0x7FF) {
            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp <= 0xFFFF) {
            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp <= 0x10FFFF) {
            out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }

    bool parseHex4(uint32_t& out)
    {
        if (m_i + 4 > m_s.size())
            return false;
        out = 0;
        for (int k = 0; k < 4; ++k) {
            const char c = m_s[m_i++];
            out <<= 4;
            if (c >= '0' && c <= '9')
                out |= uint32_t(c - '0');
            else if (c >= 'a' && c <= 'f')
                out |= uint32_t(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F')
                out |= uint32_t(c - 'A' + 10);
            else
                return false;
        }
        return true;
    }

    bool parseString(std::string& out)
    {
        if (m_i >= m_s.size() || m_s[m_i] != '"')
            return false;
        ++m_i;
        out.clear();
        while (m_i < m_s.size()) {
            const char c = m_s[m_i++];
            if (c == '"')
                return true;
            if (c == '\\') {
                if (m_i >= m_s.size())
                    return false;
                const char esc = m_s[m_i++];
                switch (esc) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'u': {
                    uint32_t cp = 0;
                    if (!parseHex4(cp))
                        return false;
                    if (cp >= 0xD800 && cp <= 0xDBFF) {
                        if (m_i + 2 > m_s.size() || m_s[m_i] != '\\' || m_s[m_i + 1] != 'u')
                            return false;
                        m_i += 2;
                        uint32_t low = 0;
                        if (!parseHex4(low) || low < 0xDC00 || low > 0xDFFF)
                            return false;
                        cp = 0x10000 + (((cp - 0xD800) << 10) | (low - 0xDC00));
                    }
                    appendUtf8(out, cp);
                    break;
                }
                default:
                    return false;
                }
            } else if (static_cast<unsigned char>(c) < 0x20) {
                return false;
            } else {
                out.push_back(c);
            }
        }
        return false;
    }

    bool parseNumber()
    {
        if (m_i < m_s.size() && m_s[m_i] == '-')
            ++m_i;
        if (m_i >= m_s.size())
            return false;
        if (m_s[m_i] == '0') {
            ++m_i;
        } else if (m_s[m_i] >= '1' && m_s[m_i] <= '9') {
            while (m_i < m_s.size() && m_s[m_i] >= '0' && m_s[m_i] <= '9')
                ++m_i;
        } else {
            return false;
        }
        if (m_i < m_s.size() && m_s[m_i] == '.') {
            ++m_i;
            if (m_i >= m_s.size() || m_s[m_i] < '0' || m_s[m_i] > '9')
                return false;
            while (m_i < m_s.size() && m_s[m_i] >= '0' && m_s[m_i] <= '9')
                ++m_i;
        }
        if (m_i < m_s.size() && (m_s[m_i] == 'e' || m_s[m_i] == 'E')) {
            ++m_i;
            if (m_i < m_s.size() && (m_s[m_i] == '+' || m_s[m_i] == '-'))
                ++m_i;
            if (m_i >= m_s.size() || m_s[m_i] < '0' || m_s[m_i] > '9')
                return false;
            while (m_i < m_s.size() && m_s[m_i] >= '0' && m_s[m_i] <= '9')
                ++m_i;
        }
        return true;
    }

    bool parseValue(JsonValue& out, int depth)
    {
        if (depth > kMaxDepth)
            return false;
        skipWs();
        if (m_i >= m_s.size())
            return false;
        const char c = m_s[m_i];
        if (c == 'n') {
            if (!match("null"))
                return false;
            out.type = JsonValue::Null;
            return true;
        }
        if (c == 't') {
            if (!match("true"))
                return false;
            out.type = JsonValue::Bool;
            out.boolean = true;
            return true;
        }
        if (c == 'f') {
            if (!match("false"))
                return false;
            out.type = JsonValue::Bool;
            out.boolean = false;
            return true;
        }
        if (c == '"') {
            out.type = JsonValue::String;
            return parseString(out.str);
        }
        if (c == '[') {
            ++m_i;
            out.type = JsonValue::Array;
            skipWs();
            if (m_i < m_s.size() && m_s[m_i] == ']') {
                ++m_i;
                return true;
            }
            while (true) {
                JsonValue elem;
                if (!parseValue(elem, depth + 1))
                    return false;
                out.arr.push_back(std::move(elem));
                skipWs();
                if (m_i >= m_s.size())
                    return false;
                if (m_s[m_i] == ']') {
                    ++m_i;
                    return true;
                }
                if (m_s[m_i] != ',')
                    return false;
                ++m_i;
            }
        }
        if (c == '{') {
            ++m_i;
            out.type = JsonValue::Object;
            skipWs();
            if (m_i < m_s.size() && m_s[m_i] == '}') {
                ++m_i;
                return true;
            }
            while (true) {
                skipWs();
                std::string key;
                if (!parseString(key))
                    return false;
                skipWs();
                if (m_i >= m_s.size() || m_s[m_i] != ':')
                    return false;
                ++m_i;
                JsonValue val;
                if (!parseValue(val, depth + 1))
                    return false;
                out.obj[std::move(key)] = std::move(val);
                skipWs();
                if (m_i >= m_s.size())
                    return false;
                if (m_s[m_i] == '}') {
                    ++m_i;
                    return true;
                }
                if (m_s[m_i] != ',')
                    return false;
                ++m_i;
            }
        }
        if (c == '-' || (c >= '0' && c <= '9')) {
            out.type = JsonValue::Number;
            return parseNumber();
        }
        return false;
    }

    const std::string& m_s;
    size_t m_i = 0;
};

} // namespace

const Asset* Release::find(const std::string& name) const
{
    for (const auto& a : assets) {
        if (a.name == name)
            return &a;
    }
    return nullptr;
}

bool isNewer(const std::string& current, const std::string& candidate)
{
    const auto a = versionParts(current);
    const auto b = versionParts(candidate);
    if (a.empty() || b.empty())
        return false;
    const size_t n = std::max(a.size(), b.size());
    for (size_t i = 0; i < n; ++i) {
        const unsigned long x = i < a.size() ? a[i] : 0;
        const unsigned long y = i < b.size() ? b[i] : 0;
        if (y > x)
            return true;
        if (y < x)
            return false;
    }
    return false;
}

Parse parseRelease(const std::string& json, const std::string& current, Release& out)
{
    JsonValue root;
    JsonParser parser(json);
    if (!parser.parse(root) || root.type != JsonValue::Object)
        return Parse::Bad;

    const JsonValue* tagVal = root.get("tag_name");
    const JsonValue* urlVal = root.get("html_url");
    if (!tagVal || tagVal->type != JsonValue::String || tagVal->str.empty())
        return Parse::Bad;
    if (!urlVal || urlVal->type != JsonValue::String || !startsWith(urlVal->str, kReleasePagePrefix))
        return Parse::Bad;

    const JsonValue* draftVal = root.get("draft");
    const JsonValue* preVal = root.get("prerelease");
    const bool draft = draftVal && draftVal->type == JsonValue::Bool && draftVal->boolean;
    const bool pre = preVal && preVal->type == JsonValue::Bool && preVal->boolean;
    if (draft || pre)
        return Parse::UpToDate;

    std::string version = tagVal->str;
    while (!version.empty() && (version[0] == 'v' || version[0] == 'V'))
        version.erase(0, 1);
    if (!isNewer(current, version))
        return Parse::UpToDate;

    Release r;
    r.version = std::move(version);
    r.url = urlVal->str;

    if (const JsonValue* assets = root.get("assets"); assets && assets->type == JsonValue::Array) {
        for (const auto& entry : assets->arr) {
            const JsonValue* nameVal = entry.get("name");
            const JsonValue* dlVal = entry.get("browser_download_url");
            if (!nameVal || nameVal->type != JsonValue::String)
                continue;
            if (!dlVal || dlVal->type != JsonValue::String)
                continue;
            if (plainName(nameVal->str) && startsWith(dlVal->str, kDownloadPrefix))
                r.assets.push_back({nameVal->str, dlVal->str});
        }
    }

    out = std::move(r);
    return Parse::Newer;
}

bool Host::has(const std::string& tool) const
{
    return std::find(tools.begin(), tools.end(), tool) != tools.end();
}

Plan plan(const Host& host, const Release& release)
{
    Plan p;
    std::string debArch;
    std::string rpmArch;
    if (host.arch == "x86_64") {
        debArch = "_amd64.deb";
        rpmArch = ".x86_64.rpm";
    } else if (host.arch == "aarch64") {
        debArch = "_arm64.deb";
        rpmArch = ".aarch64.rpm";
    } else {
        return p;
    }

    // Only packaged installs under /usr are updated in place.
    if (!startsWith(host.exe, "/usr/") || startsWith(host.exe, "/usr/local/"))
        return p;

    auto pick = [&](const std::string& prefix, const std::string& suffix) -> const Asset* {
        for (const auto& a : release.assets) {
            if (startsWith(a.name, prefix) && endsWith(a.name, suffix))
                return &a;
        }
        return nullptr;
    };

    const std::string& v = release.version;
    const Asset* pkg = nullptr;
    Tool tool = Tool::Apt;
    if (host.has("dpkg")) {
        pkg = pick("cuttlefish-terminal_" + v + "-", debArch);
        tool = Tool::Apt;
    } else if (host.has("dnf")) {
        pkg = pick("cuttlefish-terminal-" + v + "-", rpmArch);
        tool = Tool::Dnf;
    } else if (host.has("zypper")) {
        pkg = pick("cuttlefish-terminal-" + v + "-", rpmArch);
        tool = Tool::Zypper;
    } else if (host.has("rpm")) {
        pkg = pick("cuttlefish-terminal-" + v + "-", rpmArch);
        tool = Tool::Rpm;
    }
    if (!pkg)
        return p;

    const Asset* sum = release.find(pkg->name + ".sha256");
    if (!sum)
        return Plan();

    p.kind = host.pkexec ? Plan::PackageAuto : Plan::Package;
    p.tool = tool;
    p.package = *pkg;
    p.checksum = *sum;
    return p;
}

std::string installCommand(Tool tool, const std::string& file)
{
    std::string quoted = "'";
    for (char c : file)
        quoted += c == '\'' ? std::string("'\\''") : std::string(1, c);
    quoted += "'";

    switch (tool) {
    case Tool::Apt: return "sudo apt install " + quoted;
    case Tool::Dnf: return "sudo dnf install " + quoted;
    case Tool::Zypper: return "sudo zypper install " + quoted;
    default: return "sudo rpm -U " + quoted;
    }
}

std::string expectedHash(const std::string& sums, const std::string& name)
{
    size_t pos = 0;
    while (pos <= sums.size()) {
        const size_t end = sums.find('\n', pos);
        const std::string line = sums.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
        pos = end == std::string::npos ? sums.size() + 1 : end + 1;

        const size_t sp = line.find_first_of(" \t");
        if (sp == std::string::npos)
            continue;
        std::string hash = line.substr(0, sp);
        std::string file = line.substr(sp);
        const size_t fileStart = file.find_first_not_of(" \t*");
        if (fileStart == std::string::npos)
            continue;
        file.erase(0, fileStart);
        while (!file.empty() && (file.back() == '\r' || file.back() == ' '))
            file.pop_back();
        if (file != name || hash.size() != 64 || hash.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos)
            continue;
        std::transform(hash.begin(), hash.end(), hash.begin(), [](unsigned char c) { return char(std::tolower(c)); });
        return hash;
    }
    return "";
}

namespace {

const uint32_t K[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2
};

inline uint32_t rotr(uint32_t x, int n)
{
    return (x >> n) | (x << (32 - n));
}

struct Sha {
    uint32_t h[8] = {
        0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
        0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19
    };
    uint8_t buf[64] = {};
    size_t fill = 0;
    uint64_t total = 0;

    void block(const uint8_t* p)
    {
        uint32_t w[64];
        for (int i = 0; i < 16; ++i) {
            w[i] = (uint32_t(p[4 * i]) << 24) | (uint32_t(p[4 * i + 1]) << 16)
                 | (uint32_t(p[4 * i + 2]) << 8) | uint32_t(p[4 * i + 3]);
        }
        for (int i = 16; i < 64; ++i) {
            const uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            const uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3];
        uint32_t e = h[4], f = h[5], g = h[6], hh = h[7];
        for (int i = 0; i < 64; ++i) {
            const uint32_t t1 = hh + (rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25)) + ((e & f) ^ (~e & g)) + K[i] + w[i];
            const uint32_t t2 = (rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
            hh = g;
            g = f;
            f = e;
            e = d + t1;
            d = c;
            c = b;
            b = a;
            a = t1 + t2;
        }
        h[0] += a;
        h[1] += b;
        h[2] += c;
        h[3] += d;
        h[4] += e;
        h[5] += f;
        h[6] += g;
        h[7] += hh;
    }

    void add(const uint8_t* p, size_t n)
    {
        total += n;
        while (n > 0) {
            const size_t take = std::min(n, 64 - fill);
            std::copy(p, p + take, buf + fill);
            fill += take;
            p += take;
            n -= take;
            if (fill == 64) {
                block(buf);
                fill = 0;
            }
        }
    }

    std::string finish()
    {
        const uint64_t bits = total * 8;
        const uint8_t pad = 0x80;
        add(&pad, 1);
        const uint8_t zero = 0;
        while (fill != 56)
            add(&zero, 1);
        uint8_t len[8];
        for (int i = 0; i < 8; ++i)
            len[i] = uint8_t(bits >> (56 - 8 * i));
        add(len, 8);
        char hex[65];
        for (int i = 0; i < 8; ++i)
            std::snprintf(hex + 8 * i, 9, "%08x", h[i]);
        return hex;
    }
};

} // namespace

std::string sha256(const std::string& data)
{
    Sha s;
    s.add(reinterpret_cast<const uint8_t*>(data.data()), data.size());
    return s.finish();
}

std::string fileSha256(const std::string& path)
{
    std::ifstream in(path, std::ios::binary);
    if (!in)
        return "";
    Sha s;
    std::vector<char> buf(64 * 1024);
    while (in.read(buf.data(), static_cast<std::streamsize>(buf.size())) || in.gcount() > 0)
        s.add(reinterpret_cast<const uint8_t*>(buf.data()), static_cast<size_t>(in.gcount()));
    if (in.bad())
        return "";
    return s.finish();
}

} // namespace update
} // namespace term
