#pragma once
// DeskPulse — updater core (pure, unit-testable).
// No Win32 or network calls live here: release JSON parsing, strict release
// tag validation, numeric version comparison, official asset URL validation,
// SHA-256 policy decisions, PE x64 inspection and monthly-schedule rules.
//
// Security policy (confirmed for V.1.1):
//   * only the official GitHub Releases source over HTTPS is accepted;
//   * Draft and Pre-release entries are excluded (stable channel);
//   * tag format is strictly vMAJOR.MINOR.PATCH and compared numerically;
//   * unconfirmed source        -> download and install are blocked;
//   * SHA-256 absent            -> manual browser download only, with a
//                                  warning that integrity cannot be verified;
//                                  automatic install is forbidden;
//   * SHA-256 mismatch/conflict -> install is blocked and the temp file is
//                                  deleted;
//   * SHA-256 match             -> install allowed only after a separate,
//                                  explicit user confirmation in the UI.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <cwchar>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace DeskPulse::UpdaterCore {

// ── minimal JSON (depth-limited, UTF-8) ─────────────────────────────────────
struct JValue {
    enum class Type { Null, Bool, Number, String, Array, Object };
    Type type = Type::Null;
    bool boolean = false;
    double number = 0.0;
    std::string str;
    std::vector<JValue> arr;
    std::vector<std::pair<std::string, JValue>> obj;

    const JValue* Find(std::string_view key) const {
        if (type != Type::Object) return nullptr;
        for (const auto& kv : obj) {
            if (kv.first == key) return &kv.second;
        }
        return nullptr;
    }
};

class JsonParser {
public:
    explicit JsonParser(std::string_view text) : s_(text) {}

    bool Parse(JValue* out) {
        if (!ParseValue(out, 0)) return false;
        SkipWs();
        return i_ == s_.size();
    }

private:
    void SkipWs() {
        while (i_ < s_.size()) {
            const unsigned char c = static_cast<unsigned char>(s_[i_]);
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') ++i_;
            else break;
        }
    }

    static void AppendUtf8(std::string* out, uint32_t cp) {
        if (cp <= 0x7F) {
            out->push_back(static_cast<char>(cp));
        } else if (cp <= 0x7FF) {
            out->push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out->push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp <= 0xFFFF) {
            out->push_back(static_cast<char>(0xE0 | (cp >> 12)));
            out->push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out->push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
            out->push_back(static_cast<char>(0xF0 | (cp >> 18)));
            out->push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            out->push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out->push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }

    bool ParseHex4(uint32_t* out) {
        if (i_ + 4 > s_.size()) return false;
        uint32_t v = 0;
        for (int k = 0; k < 4; ++k) {
            const char c = s_[i_++];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= static_cast<uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f') v |= static_cast<uint32_t>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v |= static_cast<uint32_t>(c - 'A' + 10);
            else return false;
        }
        *out = v;
        return true;
    }

    bool ParseString(std::string* out) {
        SkipWs();
        if (i_ >= s_.size() || s_[i_] != '"') return false;
        ++i_;
        std::string result;
        while (i_ < s_.size()) {
            const unsigned char c = static_cast<unsigned char>(s_[i_++]);
            if (c == '"') {
                out->assign(result.begin(), result.end());
                return true;
            }
            if (c < 0x20) return false;
            if (c != '\\') {
                result.push_back(static_cast<char>(c));
                continue;
            }
            if (i_ >= s_.size()) return false;
            const char esc = s_[i_++];
            switch (esc) {
                case '"': result.push_back('"'); break;
                case '\\': result.push_back('\\'); break;
                case '/': result.push_back('/'); break;
                case 'b': result.push_back('\b'); break;
                case 'f': result.push_back('\f'); break;
                case 'n': result.push_back('\n'); break;
                case 'r': result.push_back('\r'); break;
                case 't': result.push_back('\t'); break;
                case 'u': {
                    uint32_t cp = 0;
                    if (!ParseHex4(&cp)) return false;
                    if (cp >= 0xD800 && cp <= 0xDBFF) {
                        // High surrogate: must be followed by \uDC00..\uDFFF.
                        if (i_ + 2 <= s_.size() && s_[i_] == '\\' && s_[i_ + 1] == 'u') {
                            const size_t save = i_;
                            i_ += 2;
                            uint32_t low = 0;
                            if (ParseHex4(&low) && low >= 0xDC00 && low <= 0xDFFF) {
                                cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                            } else {
                                i_ = save;
                                cp = 0xFFFD;
                            }
                        } else {
                            cp = 0xFFFD;
                        }
                    } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                        cp = 0xFFFD;
                    }
                    AppendUtf8(&result, cp);
                    break;
                }
                default: return false;
            }
        }
        return false;
    }

    bool ParseNumber(double* out) {
        SkipWs();
        const size_t start = i_;
        if (i_ < s_.size() && s_[i_] == '-') ++i_;
        while (i_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[i_]))) ++i_;
        if (i_ < s_.size() && s_[i_] == '.') {
            ++i_;
            while (i_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[i_]))) ++i_;
        }
        if (i_ < s_.size() && (s_[i_] == 'e' || s_[i_] == 'E')) {
            ++i_;
            if (i_ < s_.size() && (s_[i_] == '+' || s_[i_] == '-')) ++i_;
            while (i_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[i_]))) ++i_;
        }
        if (i_ == start) return false;
        const std::string tmp(s_.substr(start, i_ - start));
        char* end = nullptr;
        const double v = std::strtod(tmp.c_str(), &end);
        if (!end || *end != '\0' || !std::isfinite(v)) return false;
        *out = v;
        return true;
    }

    bool ParseValue(JValue* out, int depth) {
        if (depth > 24) return false;
        SkipWs();
        if (i_ >= s_.size()) return false;
        const char c = s_[i_];
        if (c == '{') {
            out->type = JValue::Type::Object;
            ++i_;
            SkipWs();
            if (i_ < s_.size() && s_[i_] == '}') { ++i_; return true; }
            for (;;) {
                std::string key;
                if (!ParseString(&key)) return false;
                SkipWs();
                if (i_ >= s_.size() || s_[i_] != ':') return false;
                ++i_;
                JValue v;
                if (!ParseValue(&v, depth + 1)) return false;
                out->obj.emplace_back(std::move(key), std::move(v));
                SkipWs();
                if (i_ < s_.size() && s_[i_] == ',') { ++i_; continue; }
                if (i_ < s_.size() && s_[i_] == '}') { ++i_; return true; }
                return false;
            }
        }
        if (c == '[') {
            out->type = JValue::Type::Array;
            ++i_;
            SkipWs();
            if (i_ < s_.size() && s_[i_] == ']') { ++i_; return true; }
            for (;;) {
                JValue v;
                if (!ParseValue(&v, depth + 1)) return false;
                out->arr.push_back(std::move(v));
                SkipWs();
                if (i_ < s_.size() && s_[i_] == ',') { ++i_; continue; }
                if (i_ < s_.size() && s_[i_] == ']') { ++i_; return true; }
                return false;
            }
        }
        if (c == '"') {
            out->type = JValue::Type::String;
            return ParseString(&out->str);
        }
        if (s_.substr(i_, 4) == "true") {
            out->type = JValue::Type::Bool; out->boolean = true; i_ += 4; return true;
        }
        if (s_.substr(i_, 5) == "false") {
            out->type = JValue::Type::Bool; out->boolean = false; i_ += 5; return true;
        }
        if (s_.substr(i_, 4) == "null") {
            out->type = JValue::Type::Null; i_ += 4; return true;
        }
        out->type = JValue::Type::Number;
        return ParseNumber(&out->number);
    }

    std::string_view s_;
    size_t i_ = 0;
};

inline bool ParseJson(std::string_view text, JValue* out) {
    return JsonParser(text).Parse(out);
}

// ── versions ────────────────────────────────────────────────────────────────
struct Version {
    int major = 0;
    int minor = 0;
    int patch = 0;
};

inline bool ParseStrictNumber(const std::string& s, size_t& pos, int* out) {
    if (pos >= s.size() || !std::isdigit(static_cast<unsigned char>(s[pos]))) return false;
    if (s[pos] == '0' && pos + 1 < s.size() && std::isdigit(static_cast<unsigned char>(s[pos + 1]))) {
        return false;  // no leading zeros ("01")
    }
    long long v = 0;
    while (pos < s.size() && std::isdigit(static_cast<unsigned char>(s[pos]))) {
        v = v * 10 + (s[pos] - '0');
        if (v > 1000000) return false;
        ++pos;
    }
    *out = static_cast<int>(v);
    return true;
}

// Strict: "v" + major.minor.patch, decimal digits only, no prefix/suffix.
inline bool ParseStrictVersion(const std::string& tag, Version* out) {
    if (tag.size() < 2 || tag[0] != 'v') return false;
    size_t pos = 1;
    Version v;
    if (!ParseStrictNumber(tag, pos, &v.major)) return false;
    if (pos >= tag.size() || tag[pos] != '.') return false;
    ++pos;
    if (!ParseStrictNumber(tag, pos, &v.minor)) return false;
    if (pos >= tag.size() || tag[pos] != '.') return false;
    ++pos;
    if (!ParseStrictNumber(tag, pos, &v.patch)) return false;
    if (pos != tag.size()) return false;
    *out = v;
    return true;
}

inline bool ParseVersionNumbers(const std::string& version, Version* out) {
    if (version.empty() || version[0] == 'v') return false;
    return ParseStrictVersion("v" + version, out);
}

inline int CompareVersions(const Version& a, const Version& b) {
    if (a.major != b.major) return a.major < b.major ? -1 : 1;
    if (a.minor != b.minor) return a.minor < b.minor ? -1 : 1;
    if (a.patch != b.patch) return a.patch < b.patch ? -1 : 1;
    return 0;
}

inline bool IsNewerVersion(const Version& candidate, const Version& installed) {
    return CompareVersions(candidate, installed) > 0;
}

inline std::string VersionToString(const Version& v) {
    return std::to_string(v.major) + "." + std::to_string(v.minor) + "." + std::to_string(v.patch);
}

// Numeric version ("1.1.4") from a strict release tag ("v1.1.4"), or empty.
// The install helper's --version argument uses this numeric form.
inline std::string VersionNumberFromTag(const std::string& tag) {
    Version v;
    return ParseStrictVersion(tag, &v) ? VersionToString(v) : std::string();
}

// User-visible download file name in the Windows Downloads folder.
inline std::string UpdateDownloadFileName(const std::string& tag) {
    const std::string version = VersionNumberFromTag(tag);
    return version.empty() ? std::string() : "DeskPulse-" + version + ".exe";
}

// Builds from 1.1.4 onward signal a named event when startup finished.
inline bool RequiresUpdateReadySignal(const Version& version) {
    return CompareVersions(version, Version{1, 1, 4}) >= 0;
}

// ── releases / assets ───────────────────────────────────────────────────────
inline constexpr const char* kExpectedAssetName = "DeskPulse.exe";
inline constexpr const char* kChecksumsAssetName = "SHA256SUMS.txt";
inline constexpr const char* kOfficialRepo = "DeskHunt/DeskPulse";

struct Asset {
    std::string name;
    std::string url;     // browser_download_url
    std::string digest;  // GitHub API "digest" (e.g. "sha256:<hex>") or empty
    long long size = 0;
};

struct Release {
    std::string tag;
    std::string name;
    std::string publishedAt;  // ISO-8601 from GitHub
    std::string body;         // release notes (UTF-8)
    std::string htmlUrl;
    bool draft = false;
    bool prerelease = false;
    bool versionValid = false;
    Version version;
    std::vector<Asset> assets;
};

inline bool ParseReleasesJson(const std::string& json, std::vector<Release>* out, std::string* error = nullptr) {
    out->clear();
    JValue root;
    if (!ParseJson(json, &root) || root.type != JValue::Type::Array) {
        if (error) *error = "release-json-invalid";
        return false;
    }
    for (const JValue& item : root.arr) {
        if (item.type != JValue::Type::Object) continue;
        Release r;
        auto getStr = [&](const char* key, std::string* dst) {
            if (const JValue* v = item.Find(key); v && v->type == JValue::Type::String) *dst = v->str;
        };
        auto getBool = [&](const char* key, bool* dst) {
            if (const JValue* v = item.Find(key); v && v->type == JValue::Type::Bool) *dst = v->boolean;
        };
        getStr("tag_name", &r.tag);
        getStr("name", &r.name);
        getStr("published_at", &r.publishedAt);
        getStr("body", &r.body);
        getStr("html_url", &r.htmlUrl);
        getBool("draft", &r.draft);
        getBool("prerelease", &r.prerelease);
        if (const JValue* assets = item.Find("assets"); assets && assets->type == JValue::Type::Array) {
            for (const JValue& a : assets->arr) {
                if (a.type != JValue::Type::Object) continue;
                Asset asset;
                if (const JValue* v = a.Find("name"); v && v->type == JValue::Type::String) asset.name = v->str;
                if (const JValue* v = a.Find("browser_download_url"); v && v->type == JValue::Type::String) asset.url = v->str;
                if (const JValue* v = a.Find("digest"); v && v->type == JValue::Type::String) asset.digest = v->str;
                if (const JValue* v = a.Find("size"); v && v->type == JValue::Type::Number && v->number >= 0) {
                    asset.size = static_cast<long long>(v->number);
                }
                if (!asset.name.empty()) r.assets.push_back(std::move(asset));
            }
        }
        r.versionValid = ParseStrictVersion(r.tag, &r.version);
        out->push_back(std::move(r));
    }
    return true;
}

// Stable channel: published (not draft), not pre-release, strict tag format.
inline bool IsEligibleStable(const Release& r) {
    return !r.draft && !r.prerelease && r.versionValid;
}

// Highest eligible version; nullptr when none exist.
inline const Release* SelectLatestStable(const std::vector<Release>& releases) {
    const Release* best = nullptr;
    for (const Release& r : releases) {
        if (!IsEligibleStable(r)) continue;
        if (!best || CompareVersions(r.version, best->version) > 0) best = &r;
    }
    return best;
}

inline const Asset* FindAsset(const Release& r, const char* name) {
    for (const Asset& a : r.assets) {
        if (a.name == name) return &a;
    }
    return nullptr;
}

// Exact expected URL: https://github.com/<repo>/releases/download/<tag>/<asset>
inline bool IsOfficialReleaseAssetUrl(const std::string& url, const std::string& repo,
                                      const std::string& tag, const std::string& assetName) {
    if (tag.empty() || assetName.empty()) return false;
    if (url.rfind("https://", 0) != 0) return false;
    if (url.find_first_of("?#") != std::string::npos) return false;
    for (char c : url) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (u <= 0x20 || u == 0x7F || c == '\\') return false;
    }
    const std::string expected = "https://github.com/" + repo + "/releases/download/" + tag + "/" + assetName;
    return url == expected;
}

inline bool IsOfficialApiUrl(const std::wstring& url) {
    // https://api.github.com/repos/DeskHunt/DeskPulse/releases?per_page=...
    static const wchar_t* prefix = L"https://api.github.com/repos/DeskHunt/DeskPulse/releases";
    return url.rfind(prefix, 0) == 0 && (url.size() == wcslen(prefix) || url[wcslen(prefix)] == L'?');
}

// ── SHA-256 policy ──────────────────────────────────────────────────────────
inline bool IsValidSha256Hex(const std::string& s) {
    if (s.size() != 64) return false;
    for (char c : s) {
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) return false;
    }
    return true;
}

inline std::string LowerHex(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'F') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

// Parses "SHA256SUMS.txt": one "<64-hex>  <filename>" per line (binary marker
// '*' before the filename is also accepted). Malformed lines are ignored.
inline bool ParseSha256Sums(const std::string& text, std::map<std::string, std::string>* out) {
    out->clear();
    size_t pos = 0;
    bool anyValid = false;
    while (pos <= text.size()) {
        const size_t nl = text.find('\n', pos);
        std::string line = text.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const size_t first = line.find_first_not_of(" \t");
        if (first != std::string::npos && line[first] != '#') {
            const size_t hashEnd = line.find_first_of(" \t", first);
            if (hashEnd != std::string::npos) {
                const std::string hash = line.substr(first, hashEnd - first);
                size_t nameStart = line.find_first_not_of(" \t", hashEnd);
                if (nameStart != std::string::npos && line[nameStart] == '*') ++nameStart;
                if (IsValidSha256Hex(hash) && nameStart != std::string::npos && nameStart < line.size()) {
                    std::string name = line.substr(nameStart);
                    while (!name.empty() && (name.back() == ' ' || name.back() == '\t')) name.pop_back();
                    const size_t slash = name.find_last_of('/');
                    if (slash != std::string::npos) name = name.substr(slash + 1);
                    if (!name.empty()) {
                        (*out)[name] = LowerHex(hash);
                        anyValid = true;
                    }
                }
            }
        }
        if (nl == std::string::npos) break;
        pos = nl + 1;
    }
    return anyValid;
}

enum class HashSource { Absent, ReleaseDigest, ChecksumFile };

struct HashDecision {
    HashSource source = HashSource::Absent;
    std::string expectedHex;  // lowercase, valid only when conflict == false and source != Absent
    bool conflict = false;    // metadata present but malformed or disagreeing -> block
    bool present() const { return source != HashSource::Absent; }
};

// Combines the API asset digest ("sha256:<hex>") and the optional entry from
// the release's SHA256SUMS.txt. Any malformed or disagreeing value is a
// conflict (installation is blocked; nothing is guessed).
inline HashDecision ResolveExpectedSha256(const Asset& asset, const std::string* sumsEntry) {
    HashDecision d;
    bool haveDigest = false;
    std::string digestHex;
    if (!asset.digest.empty()) {
        if (asset.digest.rfind("sha256:", 0) == 0) {
            const std::string hex = asset.digest.substr(7);
            if (IsValidSha256Hex(hex)) {
                haveDigest = true;
                digestHex = LowerHex(hex);
            } else {
                d.conflict = true;
            }
        } else {
            d.conflict = true;
        }
    }
    bool haveSums = false;
    std::string sumsHex;
    if (sumsEntry && !sumsEntry->empty()) {
        if (IsValidSha256Hex(*sumsEntry)) {
            haveSums = true;
            sumsHex = LowerHex(*sumsEntry);
        } else {
            d.conflict = true;
        }
    }
    if (haveDigest && haveSums && digestHex != sumsHex) {
        d.conflict = true;
    }
    if (d.conflict) {
        d.source = (haveDigest || haveSums) ? HashSource::ReleaseDigest : HashSource::Absent;
        d.expectedHex.clear();
        return d;
    }
    if (haveDigest) {
        d.source = HashSource::ReleaseDigest;
        d.expectedHex = digestHex;
    } else if (haveSums) {
        d.source = HashSource::ChecksumFile;
        d.expectedHex = sumsHex;
    }
    return d;
}

enum class PolicyDecision {
    AllowAutoDownload,   // explicit user action still required
    ManualDownloadOnly,  // open official release page in the browser; no auto-install
    BlockSource,         // unconfirmed source / non-official URL
    BlockConflict,       // malformed or conflicting SHA metadata
    AllowInstall,        // explicit separate user confirmation still required
    BlockNoHash,         // automatic install forbidden without SHA-256
    BlockMismatch        // computed SHA-256 differs -> delete temp file
};

inline PolicyDecision DecideDownloadPolicy(bool sourceConfirmed, const HashDecision& hash) {
    if (!sourceConfirmed) return PolicyDecision::BlockSource;
    if (hash.conflict) return PolicyDecision::BlockConflict;
    if (!hash.present()) return PolicyDecision::ManualDownloadOnly;
    return PolicyDecision::AllowAutoDownload;
}

// hashMatched is only consulted for an install attempt after download.
inline PolicyDecision DecideInstallPolicy(bool sourceConfirmed, const HashDecision& hash, bool hashMatched) {
    if (!sourceConfirmed) return PolicyDecision::BlockSource;
    if (hash.conflict) return PolicyDecision::BlockConflict;
    if (!hash.present()) return PolicyDecision::BlockNoHash;
    return hashMatched ? PolicyDecision::AllowInstall : PolicyDecision::BlockMismatch;
}

// ── PE / version resource inspection (pure part) ────────────────────────────
inline bool IsPeX64InMemory(const uint8_t* data, size_t size) {
    if (!data || size < 0x40) return false;
    if (data[0] != 'M' || data[1] != 'Z') return false;
    const int32_t lfanew = static_cast<int32_t>(
        (static_cast<uint32_t>(data[0x3C])) | (static_cast<uint32_t>(data[0x3D]) << 8) |
        (static_cast<uint32_t>(data[0x3E]) << 16) | (static_cast<uint32_t>(data[0x3F]) << 24));
    if (lfanew < 0x40 || static_cast<size_t>(lfanew) + 24 > size) return false;
    const uint8_t* nt = data + lfanew;
    if (nt[0] != 'P' || nt[1] != 'E' || nt[2] != 0 || nt[3] != 0) return false;
    const uint16_t machine = static_cast<uint16_t>(nt[4] | (nt[5] << 8));
    if (machine != 0x8664) return false;  // IMAGE_FILE_MACHINE_AMD64
    const uint16_t optMagic = static_cast<uint16_t>(nt[24] | (nt[25] << 8));
    return optMagic == 0x20B;  // PE32+
}

// ── update check statuses (as required by the specification) ───────────────
enum class CheckStatus {
    Idle,                 // no check has run yet
    Checking,             // "Проверка…"
    UpToDate,             // "Установлена последняя версия"
    UpdateAvailable,      // "Доступно обновление"
    CheckFailed,          // "Не удалось проверить"
    Offline,              // "Нет подключения к интернету"
    ReleaseInfoFailed     // "Не удалось получить сведения о релизе"
};

inline const wchar_t* StatusTextRu(CheckStatus s) {
    switch (s) {
        case CheckStatus::Idle: return L"Проверка ещё не выполнялась";
        case CheckStatus::Checking: return L"Проверка…";
        case CheckStatus::UpToDate: return L"Установлена последняя версия";
        case CheckStatus::UpdateAvailable: return L"Доступно обновление";
        case CheckStatus::CheckFailed: return L"Не удалось проверить";
        case CheckStatus::Offline: return L"Нет подключения к интернету";
        case CheckStatus::ReleaseInfoFailed: return L"Не удалось получить сведения о релизе";
        default: return L"";
    }
}

inline std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}
inline std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string s(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

}  // namespace DeskPulse::UpdaterCore
