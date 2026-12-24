#pragma once
// Finds the Discord Phoenix install to launch.
//
// Phoenix is no longer always %LOCALAPPDATA%\DiscordPhoenix\app\Discord.exe:
// package 2.0.2 renamed the executable (DiscordDevelopment.exe,
// DiscordCanary.exe, DiscordPTB.exe), newer packages name it in
// discord-packaging.json, and Discord's own clients install Phoenix in
// versioned folders such as %LOCALAPPDATA%\Discord\phoenix-2.0.100825.
// This follows how Sunbird's launcher finds Phoenix
// (crates/inject/src/discord.rs in sunbird-tools/sunbird).

#include "config.hpp"

#include <string>
#include <vector>

namespace phoenix_themes {

// Phoenix's executable names from before discord-packaging.json named it.
inline const wchar_t* const kPhoenixClientNames[] = {
    L"Discord.exe", L"DiscordDevelopment.exe", L"DiscordCanary.exe", L"DiscordPTB.exe"};

inline bool IsFileAt(const std::wstring& path) {
    DWORD attrs = GetFileAttributesW(path.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

// The executable discord-packaging.json names, when it is a bare file name in app.
inline std::wstring PackagedClientExe(const std::wstring& app) {
    std::string json, name;
    if (!ReadTextFile(app + L"\\discord-packaging.json", json)) return L"";
    if (!ExtractJsonString(json, "runtime_executable", name) || name.empty()) return L"";
    // A bare file name, so the packaging file can't point outside app.
    if (name.find_first_of("\\/:") != std::string::npos || name == "." || name == "..") return L"";
    std::wstring exe = app + L"\\" + Utf8ToWide(name);
    return IsFileAt(exe) ? exe : L"";
}

// Phoenix's executable in app: the one discord-packaging.json names, else the
// most recently written of the known names (the later name on a tie).
inline std::wstring ClientExeIn(const std::wstring& app) {
    std::wstring exe = PackagedClientExe(app);
    if (!exe.empty()) return exe;
    ULONGLONG newest = 0;
    for (const wchar_t* name : kPhoenixClientNames) {
        std::wstring candidate = app + L"\\" + name;
        if (!IsFileAt(candidate)) continue;
        ULONGLONG written = GetFileWriteTime(candidate);
        if (exe.empty() || written >= newest) {
            exe = candidate;
            newest = written;
        }
    }
    return exe;
}

// Phoenix's executable when app is a Phoenix folder. Electron Discord shares
// these names (its app-<version> folders, and Squirrel's stub beside
// Update.exe) but keeps its media engine under modules, while every Phoenix
// build has discord_media.exe or discord-packaging.json beside its executable.
inline std::wstring PhoenixExeIn(const std::wstring& app) {
    bool marked = IsFileAt(app + L"\\discord_media.exe") || IsFileAt(app + L"\\discord-packaging.json");
    if (!marked || GetFileAttributesW((app + L"\\Update.exe").c_str()) != INVALID_FILE_ATTRIBUTES) return L"";
    return ClientExeIn(app);
}

// Whether text is a dotted version such as "2.0.100825" (not "2.0.1.partial").
inline bool IsDottedVersion(const wchar_t* text) {
    bool digits = false;
    for (const wchar_t* c = text; *c; ++c) {
        if (*c >= L'0' && *c <= L'9') digits = true;
        else if (*c == L'.' && digits) digits = false;
        else return false;
    }
    return digits;
}

struct PhoenixInstall {
    std::wstring app;  // the folder holding the executable
    std::wstring exe;
};

inline void AddPhoenixInstall(std::vector<PhoenixInstall>& found, const std::wstring& app) {
    std::wstring exe = PhoenixExeIn(app);
    if (exe.empty()) return;
    for (const auto& known : found) {
        if (_wcsicmp(known.app.c_str(), app.c_str()) == 0) return;
    }
    found.push_back({app, exe});
}

// dir's app folder for an install like the official installer's, else dir itself.
inline void AddPhoenixInstallIn(std::vector<PhoenixInstall>& found, const std::wstring& dir) {
    if (!PhoenixExeIn(dir + L"\\app").empty()) AddPhoenixInstall(found, dir + L"\\app");
    else AddPhoenixInstall(found, dir);
}

// Phoenix installs under local and local\Programs, including each Discord
// channel's phoenix-<version> folders. The official installer's comes first.
inline std::vector<PhoenixInstall> FindPhoenixInstalls(const std::wstring& local) {
    std::vector<PhoenixInstall> found;
    if (local.empty()) return found;
    AddPhoenixInstallIn(found, local + L"\\DiscordPhoenix");
    const std::wstring roots[2] = {local, local + L"\\Programs"};
    for (const auto& root : roots) {
        WIN32_FIND_DATAW entry{};
        HANDLE dirs = FindFirstFileW((root + L"\\*").c_str(), &entry);
        if (dirs == INVALID_HANDLE_VALUE) continue;
        do {
            if ((entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0 || entry.cFileName[0] == L'.') continue;
            std::wstring dir = root + L"\\" + entry.cFileName;
            AddPhoenixInstallIn(found, dir);
            WIN32_FIND_DATAW sub{};
            HANDLE versions = FindFirstFileW((dir + L"\\phoenix-*").c_str(), &sub);
            if (versions == INVALID_HANDLE_VALUE) continue;
            do {
                if ((sub.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0 &&
                    _wcsnicmp(sub.cFileName, L"phoenix-", 8) == 0 && IsDottedVersion(sub.cFileName + 8)) {
                    AddPhoenixInstall(found, dir + L"\\" + sub.cFileName);
                }
            } while (FindNextFileW(versions, &sub));
            FindClose(versions);
        } while (FindNextFileW(dirs, &entry));
        FindClose(dirs);
    }
    return found;
}

// A Phoenix the user named: its executable, the folder holding it, or an
// install folder with an app folder inside. Named paths skip the Phoenix-folder
// check, so they can point anywhere.
inline bool UseNamedPhoenix(std::wstring path, std::wstring& appDir, std::wstring& exe) {
    const wchar_t* trim = L" \t\r\n\"";
    size_t first = path.find_first_not_of(trim);
    if (first == std::wstring::npos) return false;
    path = path.substr(first, path.find_last_not_of(trim) - first + 1);
    while (path.size() > 3 && (path.back() == L'\\' || path.back() == L'/')) path.pop_back();
    if (IsFileAt(path)) {
        size_t slash = path.find_last_of(L"\\/");
        if (slash == std::wstring::npos) return false;
        appDir = path.substr(0, slash);
        exe = path;
        return true;
    }

    // Prefer the newest versioned phoenix-<version> folder inside a Discord root
    // (avoid returning the root launcher stub Discord.exe from Sunbird's discord.txt).
    std::wstring bestApp, bestExe;
    ULONGLONG newest = 0;
    WIN32_FIND_DATAW sub{};
    HANDLE versions = FindFirstFileW((path + L"\\phoenix-*").c_str(), &sub);
    if (versions != INVALID_HANDLE_VALUE) {
        do {
            if ((sub.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0 &&
                _wcsnicmp(sub.cFileName, L"phoenix-", 8) == 0 && IsDottedVersion(sub.cFileName + 8)) {
                std::wstring verDir = path + L"\\" + sub.cFileName;
                std::wstring client = ClientExeIn(verDir);
                if (!client.empty()) {
                    ULONGLONG written = GetFileWriteTime(client);
                    if (bestExe.empty() || written >= newest) {
                        newest = written;
                        bestApp = verDir;
                        bestExe = client;
                    }
                }
            }
        } while (FindNextFileW(versions, &sub));
        FindClose(versions);
    }
    if (!bestExe.empty()) {
        appDir = bestApp;
        exe = bestExe;
        return true;
    }

    for (const std::wstring& app : {path, path + L"\\app"}) {
        std::wstring client = ClientExeIn(app);
        if (!client.empty()) {
            appDir = app;
            exe = client;
            return true;
        }
    }
    return false;
}

// Which Phoenix to launch: `configured` (config.json's discord_path), else
// SUNBIRD_DISCORD, else the Discord Sunbird's launcher saved, else the official
// installer's, else the most recently updated install found.
inline bool LocatePhoenix(const std::wstring& local, const std::wstring& configured,
                          std::wstring& appDir, std::wstring& exe) {
    if (UseNamedPhoenix(configured, appDir, exe)) return true;
    if (UseNamedPhoenix(GetEnvVar(L"SUNBIRD_DISCORD"), appDir, exe)) return true;
    std::string saved;
    if (!local.empty() && ReadTextFile(local + L"\\Sunbird\\discord.txt", saved) &&
        UseNamedPhoenix(Utf8ToWide(saved), appDir, exe)) {
        return true;
    }
    if (local.empty()) return false;
    std::vector<PhoenixInstall> official;
    AddPhoenixInstallIn(official, local + L"\\DiscordPhoenix");
    std::vector<PhoenixInstall> found = official.empty() ? FindPhoenixInstalls(local) : official;
    if (found.empty()) return false;
    const PhoenixInstall* pick = &found.front();
    ULONGLONG newest = 0;
    for (const auto& install : found) {
        ULONGLONG written = GetFileWriteTime(install.exe);
        if (written >= newest) {
            newest = written;
            pick = &install;
        }
    }
    appDir = pick->app;
    exe = pick->exe;
    return true;
}

} // namespace phoenix_themes
