#pragma once
// DeskPulse — Win32 helpers shared by the in-app updater and the temporary
// install helper: SHA-256 of a file, version-resource inspection, path helpers.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <bcrypt.h>
#include <string>
#include <vector>
#include "updater_core.h"

namespace DeskPulse::UpdaterWin {

inline bool Sha256FileHex(const std::wstring& path, std::string* hexLower, std::wstring* error = nullptr) {
    hexLower->clear();
    BCRYPT_ALG_HANDLE alg = nullptr;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0 || !alg) {
        if (error) *error = L"BCryptOpenAlgorithmProvider";
        return false;
    }
    DWORD objLen = 0, hashLen = 0, cb = 0;
    BCryptGetProperty(alg, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&objLen), sizeof(objLen), &cb, 0);
    BCryptGetProperty(alg, BCRYPT_HASH_LENGTH, reinterpret_cast<PUCHAR>(&hashLen), sizeof(hashLen), &cb, 0);
    std::vector<UCHAR> obj(objLen ? objLen : 1);
    std::vector<UCHAR> digest(hashLen ? hashLen : 32);
    BCRYPT_HASH_HANDLE hash = nullptr;
    if (BCryptCreateHash(alg, &hash, obj.data(), static_cast<ULONG>(obj.size()), nullptr, 0, 0) != 0 || !hash) {
        BCryptCloseAlgorithmProvider(alg, 0);
        if (error) *error = L"BCryptCreateHash";
        return false;
    }
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        if (error) *error = L"open file failed";
        BCryptDestroyHash(hash);
        BCryptCloseAlgorithmProvider(alg, 0);
        return false;
    }
    bool ok = true;
    std::vector<UCHAR> buf(64 * 1024);
    for (;;) {
        DWORD n = 0;
        if (!ReadFile(file, buf.data(), static_cast<DWORD>(buf.size()), &n, nullptr)) {
            ok = false;
            if (error) *error = L"read failed";
            break;
        }
        if (n == 0) break;
        if (BCryptHashData(hash, buf.data(), n, 0) != 0) {
            ok = false;
            if (error) *error = L"BCryptHashData";
            break;
        }
    }
    CloseHandle(file);
    if (ok) {
        if (BCryptFinishHash(hash, digest.data(), static_cast<ULONG>(digest.size()), 0) != 0) {
            ok = false;
            if (error) *error = L"BCryptFinishHash";
        }
    }
    BCryptDestroyHash(hash);
    BCryptCloseAlgorithmProvider(alg, 0);
    if (!ok) return false;
    static const char* kHex = "0123456789abcdef";
    hexLower->reserve(digest.size() * 2);
    for (UCHAR b : digest) {
        hexLower->push_back(kHex[(b >> 4) & 0xF]);
        hexLower->push_back(kHex[b & 0xF]);
    }
    return true;
}

struct FileVersionInfo {
    bool hasFixed = false;
    unsigned major = 0, minor = 0, patch = 0, build = 0;
    std::wstring productName;
    std::wstring originalFilename;
    std::wstring fileVersion;
};

inline std::wstring QueryVersionString(LPVOID block, const wchar_t* key) {
    struct Lang { WORD lang; WORD cp; };
    struct { WORD lang; WORD cp; }* trans = nullptr;
    UINT transLen = 0;
    std::wstring result;
    if (VerQueryValueW(block, L"\\VarFileInfo\\Translation", reinterpret_cast<LPVOID*>(&trans), &transLen) &&
        trans && transLen >= sizeof(*trans)) {
        wchar_t sub[96];
        swprintf_s(sub, L"\\StringFileInfo\\%04x%04x\\%s", trans[0].lang, trans[0].cp, key);
        wchar_t* value = nullptr;
        UINT len = 0;
        if (VerQueryValueW(block, sub, reinterpret_cast<LPVOID*>(&value), &len) && value && len > 0) {
            result.assign(value, wcsnlen(value, len));
        }
    }
    if (result.empty()) {
        wchar_t sub[96];
        swprintf_s(sub, L"\\StringFileInfo\\040904b0\\%s", key);
        wchar_t* value = nullptr;
        UINT len = 0;
        if (VerQueryValueW(block, sub, reinterpret_cast<LPVOID*>(&value), &len) && value && len > 0) {
            result.assign(value, wcsnlen(value, len));
        }
    }
    return result;
}

inline bool ReadFileVersionInfo(const std::wstring& path, FileVersionInfo* out) {
    *out = FileVersionInfo{};
    DWORD dummy = 0;
    const DWORD size = GetFileVersionInfoSizeW(path.c_str(), &dummy);
    if (size == 0) return false;
    std::vector<BYTE> data(size);
    if (!GetFileVersionInfoW(path.c_str(), 0, size, data.data())) return false;
    VS_FIXEDFILEINFO* fi = nullptr;
    UINT fiLen = 0;
    if (VerQueryValueW(data.data(), L"\\", reinterpret_cast<LPVOID*>(&fi), &fiLen) && fi && fiLen >= sizeof(*fi)) {
        out->hasFixed = true;
        out->major = HIWORD(fi->dwFileVersionMS);
        out->minor = LOWORD(fi->dwFileVersionMS);
        out->patch = HIWORD(fi->dwFileVersionLS);
        out->build = LOWORD(fi->dwFileVersionLS);
    }
    out->productName = QueryVersionString(data.data(), L"ProductName");
    out->originalFilename = QueryVersionString(data.data(), L"OriginalFilename");
    out->fileVersion = QueryVersionString(data.data(), L"FileVersion");
    return true;
}

// Verifies product == "DeskPulse" and the file version prefix matches the
// expected version (major.minor.patch; the 4th component is ignored).
inline bool VerifyProductAndVersion(const std::wstring& path, const std::string& expectedVersion,
                                    std::wstring* reason = nullptr) {
    std::string version = expectedVersion;
    if (!version.empty() && version[0] == 'v') version.erase(0, 1);
    UpdaterCore::Version want;
    if (!UpdaterCore::ParseVersionNumbers(version, &want)) {
        if (reason) *reason = L"bad expected version";
        return false;
    }
    FileVersionInfo info;
    if (!ReadFileVersionInfo(path, &info) || !info.hasFixed) {
        if (reason) *reason = L"no version resource";
        return false;
    }
    if (info.productName != L"DeskPulse") {
        if (reason) *reason = L"product is not DeskPulse";
        return false;
    }
    if (static_cast<int>(info.major) != want.major || static_cast<int>(info.minor) != want.minor ||
        static_cast<int>(info.patch) != want.patch) {
        if (reason) *reason = L"file version mismatch";
        return false;
    }
    return true;
}

inline bool VerifyPeFileX64(const std::wstring& path, std::wstring* reason = nullptr) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) {
        if (reason) *reason = L"cannot open exe";
        return false;
    }
    BYTE head[4096] = {};
    DWORD got = 0;
    const BOOL ok = ReadFile(f, head, sizeof(head), &got, nullptr);
    CloseHandle(f);
    if (!ok || got < 0x40) {
        if (reason) *reason = L"exe too small";
        return false;
    }
    // e_lfanew may point beyond the first 4 KB (unusual but legal); read the
    // COFF header explicitly at that offset when needed.
    const int32_t lfanew = static_cast<int32_t>(head[0x3C] | (head[0x3D] << 8) | (head[0x3E] << 16) | (head[0x3F] << 24));
    if (lfanew >= 0 && static_cast<size_t>(lfanew) + 26 > got) {
        std::vector<BYTE> full(static_cast<size_t>(lfanew) + 26);
        HANDLE f2 = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        bool read = false;
        if (f2 != INVALID_HANDLE_VALUE) {
            DWORD n = 0;
            read = ReadFile(f2, full.data(), static_cast<DWORD>(full.size()), &n, nullptr) && n >= full.size();
            CloseHandle(f2);
        }
        if (!read) {
            if (reason) *reason = L"cannot read PE header";
            return false;
        }
        return UpdaterCore::IsPeX64InMemory(full.data(), full.size());
    }
    if (!UpdaterCore::IsPeX64InMemory(head, got)) {
        if (reason) *reason = L"not a x64 PE image";
        return false;
    }
    return true;
}

inline std::wstring FileNameOf(const std::wstring& path) {
    const size_t p = path.find_last_of(L"\\/");
    return p == std::wstring::npos ? path : path.substr(p + 1);
}
inline std::wstring DirectoryOf(const std::wstring& path) {
    const size_t p = path.find_last_of(L"\\/");
    return p == std::wstring::npos ? std::wstring() : path.substr(0, p);
}
inline bool PathExists(const std::wstring& path) {
    return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
}
inline bool EnsureDirectoryTree(const std::wstring& dir) {
    if (dir.empty()) return false;
    if (PathExists(dir)) return true;
    const std::wstring parent = DirectoryOf(dir);
    if (!parent.empty() && parent != dir) EnsureDirectoryTree(parent);
    return CreateDirectoryW(dir.c_str(), nullptr) != 0 || GetLastError() == ERROR_ALREADY_EXISTS;
}

}  // namespace DeskPulse::UpdaterWin
