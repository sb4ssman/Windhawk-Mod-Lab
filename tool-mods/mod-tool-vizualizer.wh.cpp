// ==WindhawkMod==
// @id              mod-tool-vizualizer
// @name            Windhawk-Mod-Lab Tool: Mod Vizualizer
// @description     For mod authors and users: shows which Windhawk mods are installed, which are really loaded in which process and in what order, when each one appeared after a restart, and which mods touch the same taskbar parts. Read-only.
// @version         0.1
// @author          sb4ssman
// @github          https://github.com/sb4ssman
// @include         windhawk.exe
// @architecture    x86-64
// @compilerOptions -lpsapi -ladvapi32
// ==/WindhawkMod==

// ==WindhawkModReadme==
/*
# Windhawk-Mod-Lab Tool: Mod Vizualizer

A tool for **mod authors and anyone chasing a "works after I toggle it"
problem**. It writes plain text files that show how your Windhawk mods really
exist on this machine, and what happened to them after a restart. It changes
nothing: no mod is enabled, disabled, reordered or reloaded.

## Why

Windhawk's own list says which mods are enabled. It does not say which are
actually loaded into Explorer right now, in what order they arrived, or which
of them reach for the same taskbar element. After a restart some mods come up
"close but wrong" until they are toggled off and on, which looks like a race
between mods that share the same XAML tree. This tool records the facts that
decide that: who loaded, in which order, and how many seconds apart.

## What it writes

Three kinds of fact, into the output folder:

- **Report** (`mod-report_<time>[_label].txt`): every installed mod with its
  version, enabled state, target processes and when its settings last changed;
  then, for each running target process, the mods loaded into it **in load
  order**; then findings; then the taskbar parts that more than one mod touches.
- **Timeline** (`mod-timeline_<time>.log`): one line per event, with seconds
  since the tool started. A mod DLL appearing in or leaving a process, and
  processes starting and exiting, are all logged. If the tool is running when
  you restart, the timeline is the boot sequence of your mods.
- Reports are written once when the tool starts, once when the watch window
  ends, and again whenever you change any setting. Type a word into **Label**
  to take a report on demand; it is added to the file name.

## Findings it reports

- Enabled mod that is not loaded in a target process that is running.
- Mod DLL loaded in a process although the mod is disabled.
- Loaded DLL that is not the build the registry currently points to (a stale
  build left in the process).
- Target processes it could not read (for example elevated ones).

## Shared taskbar parts (heuristic)

It scans each installed mod's source for the names of well-known taskbar
elements and system modules (`SystemTrayFrameGrid`, `taskbar.dll`, ...) and
lists the ones that more than one enabled mod mentions. This is a search for
**candidates for conflict**, not proof: a mod that names an element may only
read it. Treat it as where to look first.

## Timing

While running it checks the target processes once a second for the **Watch
window** (default 180 seconds), then every five seconds. It only enumerates
loaded modules. Disable it when you are done.

## Privacy

Reports contain mod ids, versions, process names and ids, and times. They do
not contain mod settings, window titles, user names or file paths.

## Settings

| Setting | Default | Meaning |
|---|---|---|
| Output folder | `%USERPROFILE%\Documents\Windhawk Mod Reports` | Environment variables are expanded; missing folders are created |
| Label | empty | Added to the next report's file name; changing any setting writes a report |
| Watch window (seconds) | 180 | How long to poll every second after the tool starts |
| Scan mod sources | on | Look for shared taskbar parts in installed mod sources |

## Status

Version 0.1 is the first population of the idea: facts only. Reordering mods or
changing what loads is deliberately not attempted.
*/
// ==/WindhawkModReadme==

// ==WindhawkModSettings==
/*
- OutputFolder: "%USERPROFILE%\\Documents\\Windhawk Mod Reports"
  $name: Output folder
  $description: >-
    Environment variables such as %USERPROFILE% are expanded, and missing
    folders are created.
- Label: ""
  $name: Label
  $description: >-
    Added to the next report's file name. Changing any setting writes a report
    at once, so typing a label is the way to take one on demand.
- WatchSeconds: 180
  $name: Watch window (seconds)
  $description: >-
    How long to check the target processes every second after the tool starts.
    Afterwards it checks every five seconds.
- ScanSources: true
  $name: Scan mod sources
  $description: >-
    Look in installed mod sources for taskbar parts that more than one mod
    names. A heuristic, not proof of a conflict.
*/
// ==/WindhawkModSettings==

#include <windhawk_utils.h>

#include <psapi.h>
#include <tlhelp32.h>

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cwctype>
#include <set>
#include <string>
#include <vector>

////////////////////////////////////////////////////////////////////////////////
// Tool implementation (runs only in the dedicated tool process)
////////////////////////////////////////////////////////////////////////////////

namespace {

// Only trivially destructible globals: the tool process ends with ExitProcess.
struct Settings {
    WCHAR outputFolder[MAX_PATH];
    WCHAR label[64];
    int watchSeconds;
    bool scanSources;
};

Settings g_settings;
SRWLOCK g_settingsLock = SRWLOCK_INIT;
HANDLE g_stopEvent;
HANDLE g_wakeEvent;
HANDLE g_thread;

// Well-known shared taskbar parts. Matched case-insensitively against sources.
const char* const kSharedParts[] = {
    "TaskbarFrameRepeater", "SystemTrayFrameGrid", "MainStack",
    "NotifyIconStack",      "ControlCenterButton", "NotificationCenterButton",
    "ShowDesktopStack",     "ShowDesktopButton",   "TaskListButton",
    "ChevronIconView",      "TaskbarFrame",        "RootGrid",
    "ExperienceToggleButton",
    "taskbar.dll",          "SystemTray.dll",      "Taskbar.View.dll",
    "ExplorerExtensions.dll", "udwm.dll",
};

std::wstring Fmt(const wchar_t* format, ...) {
    wchar_t buffer[1024];
    va_list args;
    va_start(args, format);
    _vsnwprintf(buffer, ARRAYSIZE(buffer) - 1, format, args);
    va_end(args);
    buffer[ARRAYSIZE(buffer) - 1] = 0;
    return buffer;
}

std::wstring Lower(std::wstring s) {
    for (wchar_t& c : s) {
        c = (wchar_t)towlower(c);
    }
    return s;
}

std::wstring FileTimeStr(const FILETIME& ft) {
    SYSTEMTIME utc, local;
    if (!FileTimeToSystemTime(&ft, &utc) ||
        !SystemTimeToTzSpecificLocalTime(nullptr, &utc, &local)) {
        return L"?";
    }
    return Fmt(L"%04d-%02d-%02d %02d:%02d:%02d", local.wYear, local.wMonth,
               local.wDay, local.wHour, local.wMinute, local.wSecond);
}

std::wstring NowStr() {
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    return FileTimeStr(ft);
}

std::wstring StampForFile() {
    SYSTEMTIME t;
    GetLocalTime(&t);
    return Fmt(L"%04d%02d%02d-%02d%02d%02d", t.wYear, t.wMonth, t.wDay,
               t.wHour, t.wMinute, t.wSecond);
}

void LoadSettings() {
    Settings next{};
    PCWSTR folder = Wh_GetStringSetting(L"OutputFolder");
    WCHAR raw[MAX_PATH];
    wcscpy_s(raw, (folder && *folder)
                      ? folder
                      : L"%USERPROFILE%\\Documents\\Windhawk Mod Reports");
    Wh_FreeStringSetting(folder);
    if (!ExpandEnvironmentStringsW(raw, next.outputFolder,
                                   ARRAYSIZE(next.outputFolder))) {
        wcscpy_s(next.outputFolder, raw);
    }
    size_t len = wcslen(next.outputFolder);
    while (len && (next.outputFolder[len - 1] == L'\\' ||
                   next.outputFolder[len - 1] == L'/')) {
        next.outputFolder[--len] = 0;
    }

    // The label becomes part of a file name: keep only safe characters.
    PCWSTR label = Wh_GetStringSetting(L"Label");
    size_t out = 0;
    for (PCWSTR p = label; p && *p && out + 1 < ARRAYSIZE(next.label); p++) {
        if (iswalnum(*p) || *p == L'-' || *p == L'_') {
            next.label[out++] = *p;
        }
    }
    next.label[out] = 0;
    Wh_FreeStringSetting(label);

    next.watchSeconds = std::clamp(Wh_GetIntSetting(L"WatchSeconds"), 0, 3600);
    next.scanSources = Wh_GetIntSetting(L"ScanSources") != 0;

    AcquireSRWLockExclusive(&g_settingsLock);
    g_settings = next;
    ReleaseSRWLockExclusive(&g_settingsLock);
}

Settings CopySettings() {
    AcquireSRWLockShared(&g_settingsLock);
    Settings copy = g_settings;
    ReleaseSRWLockShared(&g_settingsLock);
    return copy;
}

void MakeDirs(const std::wstring& path) {
    for (size_t i = 3; i <= path.size(); i++) {
        if (i == path.size() || path[i] == L'\\' || path[i] == L'/') {
            CreateDirectoryW(path.substr(0, i).c_str(), nullptr);
        }
    }
}

std::string ToUtf8(const std::wstring& s) {
    if (s.empty()) {
        return {};
    }
    int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), nullptr,
                                0, nullptr, nullptr);
    std::string out(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), out.data(), n,
                        nullptr, nullptr);
    return out;
}

bool WriteTextFile(const std::wstring& path, const std::wstring& text) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ,
                              nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL,
                              nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return false;
    }
    std::string bytes = "\xEF\xBB\xBF" + ToUtf8(text);
    DWORD written;
    bool ok = WriteFile(file, bytes.data(), (DWORD)bytes.size(), &written,
                        nullptr);
    CloseHandle(file);
    return ok;
}

// -- Registry ----------------------------------------------------------------

std::wstring RegString(HKEY key, PCWSTR name) {
    DWORD size = 0;
    if (RegGetValueW(key, nullptr, name, RRF_RT_REG_SZ, nullptr, nullptr,
                     &size) != ERROR_SUCCESS ||
        size < sizeof(WCHAR)) {
        return {};
    }
    std::wstring value(size / sizeof(WCHAR), L'\0');
    if (RegGetValueW(key, nullptr, name, RRF_RT_REG_SZ, nullptr, value.data(),
                     &size) != ERROR_SUCCESS) {
        return {};
    }
    value.resize(wcslen(value.c_str()));
    return value;
}

DWORD RegDword(HKEY key, PCWSTR name, DWORD fallback) {
    DWORD value = 0, size = sizeof(value);
    if (RegGetValueW(key, nullptr, name, RRF_RT_REG_DWORD, nullptr, &value,
                     &size) != ERROR_SUCCESS) {
        return fallback;
    }
    return value;
}

struct ModReg {
    std::wstring id, include, exclude, arch, version, dll;
    bool disabled = false;
    DWORD changeTime = 0;
    std::vector<int> parts;  // indices into kSharedParts the source names
};

std::vector<ModReg> ReadInstalledMods() {
    std::vector<ModReg> mods;
    HKEY root;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                      L"SOFTWARE\\Windhawk\\Engine\\Mods", 0,
                      KEY_READ | KEY_WOW64_64KEY, &root) != ERROR_SUCCESS) {
        return mods;
    }
    for (DWORD i = 0;; i++) {
        WCHAR name[256];
        DWORD nameLen = ARRAYSIZE(name);
        if (RegEnumKeyExW(root, i, name, &nameLen, nullptr, nullptr, nullptr,
                          nullptr) != ERROR_SUCCESS) {
            break;
        }
        HKEY key;
        if (RegOpenKeyExW(root, name, 0, KEY_READ, &key) != ERROR_SUCCESS) {
            continue;
        }
        ModReg mod;
        mod.id = name;
        mod.include = RegString(key, L"Include");
        mod.exclude = RegString(key, L"Exclude");
        mod.arch = RegString(key, L"Architecture");
        mod.version = RegString(key, L"Version");
        mod.dll = RegString(key, L"LibraryFileName");
        mod.disabled = RegDword(key, L"Disabled", 0) != 0;
        mod.changeTime = RegDword(key, L"SettingsChangeTime", 0);
        RegCloseKey(key);
        mods.push_back(std::move(mod));
    }
    RegCloseKey(root);
    std::sort(mods.begin(), mods.end(),
              [](const ModReg& a, const ModReg& b) { return a.id < b.id; });
    return mods;
}

std::wstring WindowsBuild() {
    HKEY key;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                      L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", 0,
                      KEY_READ | KEY_WOW64_64KEY, &key) != ERROR_SUCCESS) {
        return L"?";
    }
    std::wstring build = RegString(key, L"CurrentBuild");
    DWORD ubr = RegDword(key, L"UBR", 0);
    RegCloseKey(key);
    return Fmt(L"%ls.%lu", build.c_str(), ubr);
}

std::wstring ModsSourceDir() {
    for (PCWSTR sub : {L"SOFTWARE\\Windhawk", L"SOFTWARE\\Windhawk\\Engine"}) {
        HKEY key;
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, sub, 0,
                          KEY_READ | KEY_WOW64_64KEY, &key) == ERROR_SUCCESS) {
            std::wstring dir = RegString(key, L"AppDataPath");
            RegCloseKey(key);
            if (!dir.empty()) {
                return dir + L"\\ModsSource";
            }
        }
    }
    WCHAR programData[MAX_PATH];
    if (!ExpandEnvironmentStringsW(L"%ProgramData%\\Windhawk\\ModsSource",
                                   programData, ARRAYSIZE(programData))) {
        return {};
    }
    return programData;
}

// -- Mod source scan -----------------------------------------------------------

std::string ReadWholeFile(const std::wstring& path) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ,
                              FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return {};
    }
    LARGE_INTEGER size;
    std::string data;
    if (GetFileSizeEx(file, &size) && size.QuadPart > 0 &&
        size.QuadPart < 16 * 1024 * 1024) {
        data.resize((size_t)size.QuadPart);
        DWORD read = 0;
        if (!ReadFile(file, data.data(), (DWORD)data.size(), &read,
                      nullptr)) {
            read = 0;
        }
        data.resize(read);
    }
    CloseHandle(file);
    return data;
}

void ScanSources(std::vector<ModReg>& mods) {
    std::wstring dir = ModsSourceDir();
    if (dir.empty()) {
        return;
    }
    for (ModReg& mod : mods) {
        std::string source = ReadWholeFile(dir + L"\\" + mod.id + L".wh.cpp");
        if (source.empty()) {
            source = ReadWholeFile(dir + L"\\local@" + mod.id + L".wh.cpp");
        }
        if (source.empty()) {
            continue;
        }
        for (char& c : source) {
            c = (char)tolower((unsigned char)c);
        }
        for (int i = 0; i < (int)ARRAYSIZE(kSharedParts); i++) {
            std::string part = kSharedParts[i];
            for (char& c : part) {
                c = (char)tolower((unsigned char)c);
            }
            if (source.find(part) != std::string::npos) {
                mod.parts.push_back(i);
            }
        }
    }
}

// -- Live processes ------------------------------------------------------------

struct ProcInfo {
    DWORD pid = 0;
    std::wstring exe;
    FILETIME created{};
    bool readable = false;
    std::vector<std::wstring> mods;  // mod DLL file names, in load order
    std::vector<ULONG_PTR> bases;
};

std::wstring BaseName(const std::wstring& path) {
    size_t slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? path : path.substr(slash + 1);
}

bool IsModDll(const std::wstring& path, const std::set<std::wstring>& known) {
    std::wstring lower = Lower(path);
    std::wstring name = BaseName(lower);
    if (name.size() < 4 || name.substr(name.size() - 4) != L".dll" ||
        name == L"windhawk-mod-shim.dll") {
        return false;
    }
    return known.count(name) ||
           lower.find(L"\\engine\\mods\\") != std::wstring::npos;
}

std::vector<ProcInfo> SnapshotProcesses(const std::set<std::wstring>& targets,
                                        const std::set<std::wstring>& known) {
    std::vector<ProcInfo> procs;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) {
        return procs;
    }
    PROCESSENTRY32W entry{.dwSize = sizeof(entry)};
    for (BOOL ok = Process32FirstW(snap, &entry); ok;
         ok = Process32NextW(snap, &entry)) {
        std::wstring exe = Lower(entry.szExeFile);
        if (!targets.count(exe)) {
            continue;
        }
        ProcInfo info;
        info.pid = entry.th32ProcessID;
        info.exe = exe;
        HANDLE process = OpenProcess(
            PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_VM_READ, FALSE,
            info.pid);
        if (process) {
            FILETIME exitTime, kernel, user;
            GetProcessTimes(process, &info.created, &exitTime, &kernel, &user);
            std::vector<HMODULE> modules(512);
            DWORD needed = 0;
            for (int attempt = 0; attempt < 3; attempt++) {
                if (!EnumProcessModulesEx(
                        process, modules.data(),
                        (DWORD)(modules.size() * sizeof(HMODULE)), &needed,
                        LIST_MODULES_ALL)) {
                    needed = 0;
                    break;
                }
                if (needed <= modules.size() * sizeof(HMODULE)) {
                    break;
                }
                modules.resize(needed / sizeof(HMODULE) + 16);
            }
            info.readable = needed > 0;
            size_t count = std::min(modules.size(), needed / sizeof(HMODULE));
            for (size_t i = 0; i < count; i++) {
                WCHAR path[MAX_PATH];
                if (!GetModuleFileNameExW(process, modules[i], path,
                                          ARRAYSIZE(path))) {
                    continue;
                }
                if (IsModDll(path, known)) {
                    info.mods.push_back(BaseName(path));
                    info.bases.push_back((ULONG_PTR)modules[i]);
                }
            }
            CloseHandle(process);
        }
        procs.push_back(std::move(info));
    }
    CloseHandle(snap);
    return procs;
}

// Which processes to watch: every plain exe name an enabled mod includes, plus
// windhawk.exe (tool mods live there). Patterns and paths are not resolved.
std::set<std::wstring> TargetProcesses(const std::vector<ModReg>& mods) {
    std::set<std::wstring> targets{L"windhawk.exe"};
    for (const ModReg& mod : mods) {
        if (mod.disabled) {
            continue;
        }
        size_t pos = 0;
        while (pos <= mod.include.size()) {
            size_t end = mod.include.find(L'|', pos);
            if (end == std::wstring::npos) {
                end = mod.include.size();
            }
            std::wstring item = Lower(mod.include.substr(pos, end - pos));
            if (!item.empty() && item.find_first_of(L"*?\\/") ==
                                     std::wstring::npos) {
                targets.insert(item);
            }
            pos = end + 1;
        }
    }
    return targets;
}

std::set<std::wstring> KnownDllNames(const std::vector<ModReg>& mods) {
    std::set<std::wstring> known;
    for (const ModReg& mod : mods) {
        if (!mod.dll.empty()) {
            known.insert(Lower(mod.dll));
        }
    }
    return known;
}

// A loaded DLL's mod id, or "" when no registry entry points at that build.
std::wstring ModIdForDll(const std::vector<ModReg>& mods,
                         const std::wstring& dll) {
    std::wstring lower = Lower(dll);
    for (const ModReg& mod : mods) {
        if (!mod.dll.empty() && Lower(mod.dll) == lower) {
            return mod.id;
        }
    }
    return {};
}

// -- Report --------------------------------------------------------------------

bool ListsExe(const ModReg& mod, const std::wstring& exe) {
    std::wstring include = L"|" + Lower(mod.include) + L"|";
    return include.find(L"|" + exe + L"|") != std::wstring::npos;
}

std::wstring BuildReport(const std::vector<ModReg>& mods,
                         const std::vector<ProcInfo>& procs,
                         bool scanned) {
    std::wstring out;
    int enabled = 0;
    for (const ModReg& mod : mods) {
        enabled += mod.disabled ? 0 : 1;
    }
    out += L"Windhawk-Mod-Lab Tool: Mod Vizualizer 0.1 - report\r\n";
    out += Fmt(L"Generated: %ls\r\nWindows build: %ls\r\n", NowStr().c_str(),
               WindowsBuild().c_str());
    out += Fmt(L"Installed mods: %d (%d enabled)\r\n\r\n", (int)mods.size(),
               enabled);

    out += L"== Installed mods ==\r\n";
    for (const ModReg& mod : mods) {
        FILETIME ft;
        ULONGLONG t = ((ULONGLONG)mod.changeTime + 11644473600ULL) *
                      10000000ULL;
        ft.dwLowDateTime = (DWORD)t;
        ft.dwHighDateTime = (DWORD)(t >> 32);
        out += Fmt(L"%ls  v%ls  %ls  include=%ls%ls  settings changed %ls\r\n",
                   mod.id.c_str(), mod.version.c_str(),
                   mod.disabled ? L"DISABLED" : L"enabled",
                   mod.include.c_str(),
                   mod.exclude.empty()
                       ? L""
                       : Fmt(L"  exclude=%ls", mod.exclude.c_str()).c_str(),
                   mod.changeTime ? FileTimeStr(ft).c_str() : L"never");
    }

    out += L"\r\n== Loaded mods per running process, in load order ==\r\n";
    std::vector<std::wstring> findings;
    for (const ProcInfo& proc : procs) {
        out += Fmt(L"\r\n%ls  pid %lu  started %ls\r\n", proc.exe.c_str(),
                   proc.pid, FileTimeStr(proc.created).c_str());
        if (!proc.readable) {
            out += L"  (modules could not be read - protected or elevated)\r\n";
            findings.push_back(Fmt(L"Could not read %ls (pid %lu).",
                                   proc.exe.c_str(), proc.pid));
            continue;
        }
        if (proc.mods.empty()) {
            out += L"  (no mod DLLs loaded)\r\n";
        }
        for (size_t i = 0; i < proc.mods.size(); i++) {
            std::wstring id = ModIdForDll(mods, proc.mods[i]);
            out += Fmt(L"  %2d. %ls  %ls  base %p\r\n", (int)i + 1,
                       id.empty() ? L"(not the registered build)" : id.c_str(),
                       proc.mods[i].c_str(), (void*)proc.bases[i]);
            if (id.empty()) {
                findings.push_back(
                    Fmt(L"%ls (pid %lu) holds %ls, which no mod's current "
                        L"build points at (stale build or removed mod).",
                        proc.exe.c_str(), proc.pid, proc.mods[i].c_str()));
            } else {
                for (const ModReg& mod : mods) {
                    if (mod.id == id && mod.disabled) {
                        findings.push_back(Fmt(
                            L"%ls is DISABLED but still loaded in %ls (pid "
                            L"%lu).",
                            id.c_str(), proc.exe.c_str(), proc.pid));
                    }
                }
            }
        }
        for (const ModReg& mod : mods) {
            if (mod.disabled || !ListsExe(mod, proc.exe)) {
                continue;
            }
            bool loaded = false;
            for (const std::wstring& dll : proc.mods) {
                loaded = loaded || ModIdForDll(mods, dll) == mod.id;
            }
            if (!loaded) {
                findings.push_back(Fmt(L"%ls is enabled for %ls but is NOT "
                                       L"loaded in pid %lu.",
                                       mod.id.c_str(), proc.exe.c_str(),
                                       proc.pid));
            }
        }
    }

    out += L"\r\n== Findings ==\r\n";
    if (findings.empty()) {
        out += L"None.\r\n";
    }
    for (const std::wstring& f : findings) {
        out += L"- " + f + L"\r\n";
    }

    out += L"\r\n== Taskbar parts named by more than one enabled mod "
           L"(candidates, not proof) ==\r\n";
    if (!scanned) {
        out += L"Source scan is off.\r\n";
    } else {
        bool any = false;
        for (int i = 0; i < (int)ARRAYSIZE(kSharedParts); i++) {
            std::wstring who;
            int count = 0;
            for (const ModReg& mod : mods) {
                if (mod.disabled ||
                    std::find(mod.parts.begin(), mod.parts.end(), i) ==
                        mod.parts.end()) {
                    continue;
                }
                who += (count++ ? L", " : L"") + mod.id;
            }
            if (count > 1) {
                any = true;
                out += Fmt(L"%hs (%d): %ls\r\n", kSharedParts[i], count,
                           who.c_str());
            }
        }
        if (!any) {
            out += L"None found.\r\n";
        }
    }
    return out;
}

// -- Worker --------------------------------------------------------------------

std::wstring ProcKey(const ProcInfo& p) {
    return Fmt(L"%ls(%lu)", p.exe.c_str(), p.pid);
}

void AppendLine(HANDLE file, const std::wstring& line) {
    if (file == INVALID_HANDLE_VALUE) {
        return;
    }
    std::string bytes = ToUtf8(line + L"\r\n");
    DWORD written;
    WriteFile(file, bytes.data(), (DWORD)bytes.size(), &written, nullptr);
}

void WriteReport(const std::vector<ModReg>& mods,
                 const std::vector<ProcInfo>& procs, const Settings& s,
                 PCWSTR tag) {
    MakeDirs(s.outputFolder);
    std::wstring name = Fmt(L"%ls\\mod-report_%ls", s.outputFolder,
                            StampForFile().c_str());
    if (*s.label) {
        name += std::wstring(L"_") + s.label;
    } else if (tag && *tag) {
        name += std::wstring(L"_") + tag;
    }
    name += L".txt";
    if (WriteTextFile(name, BuildReport(mods, procs, s.scanSources))) {
        Wh_Log(L"Wrote %ls", name.c_str());
    } else {
        Wh_Log(L"Could not write %ls", name.c_str());
    }
}

DWORD WINAPI Worker(LPVOID) {
    ULONGLONG start = GetTickCount64();
    Settings s = CopySettings();
    MakeDirs(s.outputFolder);
    HANDLE timeline = CreateFileW(
        Fmt(L"%ls\\mod-timeline_%ls.log", s.outputFolder,
            StampForFile().c_str())
            .c_str(),
        GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL, nullptr);
    AppendLine(timeline, Fmt(L"Mod Vizualizer timeline, started %ls. "
                             L"t+ is seconds since the tool started.",
                             NowStr().c_str()));

    std::vector<ModReg> mods = ReadInstalledMods();
    if (s.scanSources) {
        ScanSources(mods);
    }
    std::vector<ProcInfo> previous =
        SnapshotProcesses(TargetProcesses(mods), KnownDllNames(mods));
    for (const ProcInfo& p : previous) {
        AppendLine(timeline, Fmt(L"t+0.0  %ls present at start, %d mod DLLs",
                                 ProcKey(p).c_str(), (int)p.mods.size()));
        for (const std::wstring& dll : p.mods) {
            AppendLine(timeline, Fmt(L"t+0.0    = %ls", dll.c_str()));
        }
    }
    WriteReport(mods, previous, s, L"start");

    bool settledWritten = false;
    HANDLE waits[2] = {g_stopEvent, g_wakeEvent};
    for (;;) {
        ULONGLONG elapsedMs = GetTickCount64() - start;
        s = CopySettings();
        bool watching = elapsedMs < (ULONGLONG)s.watchSeconds * 1000;
        DWORD wait = WaitForMultipleObjects(2, waits, FALSE,
                                            watching ? 1000 : 5000);
        if (wait == WAIT_OBJECT_0) {
            break;
        }
        s = CopySettings();
        elapsedMs = GetTickCount64() - start;

        mods = ReadInstalledMods();
        if (s.scanSources) {
            ScanSources(mods);
        }
        std::vector<ProcInfo> now =
            SnapshotProcesses(TargetProcesses(mods), KnownDllNames(mods));
        std::wstring stamp = Fmt(L"t+%.1f", elapsedMs / 1000.0);

        for (const ProcInfo& p : now) {
            const ProcInfo* old = nullptr;
            for (const ProcInfo& q : previous) {
                if (q.pid == p.pid && q.exe == p.exe) {
                    old = &q;
                }
            }
            if (!old) {
                AppendLine(timeline, Fmt(L"%ls  %ls started", stamp.c_str(),
                                         ProcKey(p).c_str()));
            }
            for (const std::wstring& dll : p.mods) {
                if (!old || std::find(old->mods.begin(), old->mods.end(),
                                      dll) == old->mods.end()) {
                    AppendLine(timeline,
                               Fmt(L"%ls  %ls  + %ls", stamp.c_str(),
                                   ProcKey(p).c_str(), dll.c_str()));
                }
            }
            if (old) {
                for (const std::wstring& dll : old->mods) {
                    if (std::find(p.mods.begin(), p.mods.end(), dll) ==
                        p.mods.end()) {
                        AppendLine(timeline,
                                   Fmt(L"%ls  %ls  - %ls", stamp.c_str(),
                                       ProcKey(p).c_str(), dll.c_str()));
                    }
                }
            }
        }
        for (const ProcInfo& q : previous) {
            bool alive = false;
            for (const ProcInfo& p : now) {
                alive = alive || (p.pid == q.pid && p.exe == q.exe);
            }
            if (!alive) {
                AppendLine(timeline, Fmt(L"%ls  %ls exited", stamp.c_str(),
                                         ProcKey(q).c_str()));
            }
        }
        previous = std::move(now);

        if (wait == WAIT_OBJECT_0 + 1) {
            WriteReport(mods, previous, s, L"");
        } else if (!settledWritten &&
                   elapsedMs >= (ULONGLONG)s.watchSeconds * 1000) {
            settledWritten = true;
            WriteReport(mods, previous, s, L"settled");
        }
    }
    if (timeline != INVALID_HANDLE_VALUE) {
        CloseHandle(timeline);
    }
    return 0;
}

}  // namespace

BOOL WhTool_ModInit() {
    LoadSettings();
    g_stopEvent = CreateEvent(nullptr, TRUE, FALSE, nullptr);
    g_wakeEvent = CreateEvent(nullptr, FALSE, FALSE, nullptr);
    if (!g_stopEvent || !g_wakeEvent) {
        return FALSE;
    }
    g_thread = CreateThread(nullptr, 0, Worker, nullptr, 0, nullptr);
    return g_thread != nullptr;
}

void WhTool_ModSettingsChanged() {
    LoadSettings();
    SetEvent(g_wakeEvent);
}

void WhTool_ModUninit() {
    if (g_thread) {
        SetEvent(g_stopEvent);
        WaitForSingleObject(g_thread, 5000);
        CloseHandle(g_thread);
        g_thread = nullptr;
    }
}

////////////////////////////////////////////////////////////////////////////////
// Windhawk tool mod implementation
////////////////////////////////////////////////////////////////////////////////

bool g_isToolModProcessLauncher;
HANDLE g_toolModProcessMutex;
HANDLE g_toolModChildProcess = nullptr;

void WINAPI EntryPoint_Hook() {
    Wh_Log(L">");
    ExitThread(0);
}

BOOL Wh_ModInit() {
    bool isService = false;
    bool isToolModProcess = false;
    bool isCurrentToolModProcess = false;
    int argc;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLine(), &argc);
    if (!argv) {
        Wh_Log(L"CommandLineToArgvW failed");
        return FALSE;
    }

    for (int i = 1; i < argc; i++) {
        if (wcscmp(argv[i], L"-service") == 0) {
            isService = true;
            break;
        }
    }

    for (int i = 1; i < argc - 1; i++) {
        if (wcscmp(argv[i], L"-tool-mod") == 0) {
            isToolModProcess = true;
            if (wcscmp(argv[i + 1], WH_MOD_ID) == 0) {
                isCurrentToolModProcess = true;
            }
            break;
        }
    }

    LocalFree(argv);

    if (isService) {
        return FALSE;
    }

    if (isCurrentToolModProcess) {
        g_toolModProcessMutex =
            CreateMutex(nullptr, TRUE, L"windhawk-tool-mod_" WH_MOD_ID);
        if (!g_toolModProcessMutex) {
            Wh_Log(L"CreateMutex failed");
            ExitProcess(1);
        }

        if (GetLastError() == ERROR_ALREADY_EXISTS) {
            Wh_Log(L"Tool mod already running (%s)", WH_MOD_ID);
            ExitProcess(1);
        }

        if (!WhTool_ModInit()) {
            ExitProcess(1);
        }

        IMAGE_DOS_HEADER* dosHeader =
            (IMAGE_DOS_HEADER*)GetModuleHandle(nullptr);
        IMAGE_NT_HEADERS* ntHeaders =
            (IMAGE_NT_HEADERS*)((BYTE*)dosHeader + dosHeader->e_lfanew);

        DWORD entryPointRVA = ntHeaders->OptionalHeader.AddressOfEntryPoint;
        void* entryPoint = (BYTE*)dosHeader + entryPointRVA;

        Wh_SetFunctionHook(entryPoint, (void*)EntryPoint_Hook, nullptr);
        return TRUE;
    }

    if (isToolModProcess) {
        return FALSE;
    }

    g_isToolModProcessLauncher = true;
    return TRUE;
}

void Wh_ModAfterInit() {
    if (!g_isToolModProcessLauncher) {
        return;
    }

    WCHAR currentProcessPath[MAX_PATH];
    switch (GetModuleFileName(nullptr, currentProcessPath,
                              ARRAYSIZE(currentProcessPath))) {
        case 0:
        case ARRAYSIZE(currentProcessPath):
            Wh_Log(L"GetModuleFileName failed");
            return;
    }

    WCHAR
    commandLine[MAX_PATH + 2 +
                (sizeof(L" -tool-mod \"" WH_MOD_ID "\"") / sizeof(WCHAR)) - 1];
    swprintf_s(commandLine, L"\"%s\" -tool-mod \"%s\"", currentProcessPath,
               WH_MOD_ID);

    HMODULE kernelModule = GetModuleHandle(L"kernelbase.dll");
    if (!kernelModule) {
        kernelModule = GetModuleHandle(L"kernel32.dll");
        if (!kernelModule) {
            Wh_Log(L"No kernelbase.dll/kernel32.dll");
            return;
        }
    }

    using CreateProcessInternalW_t = BOOL(WINAPI*)(
        HANDLE hUserToken, LPCWSTR lpApplicationName, LPWSTR lpCommandLine,
        LPSECURITY_ATTRIBUTES lpProcessAttributes,
        LPSECURITY_ATTRIBUTES lpThreadAttributes, WINBOOL bInheritHandles,
        DWORD dwCreationFlags, LPVOID lpEnvironment, LPCWSTR lpCurrentDirectory,
        LPSTARTUPINFOW lpStartupInfo,
        LPPROCESS_INFORMATION lpProcessInformation,
        PHANDLE hRestrictedUserToken);
    CreateProcessInternalW_t pCreateProcessInternalW =
        (CreateProcessInternalW_t)GetProcAddress(kernelModule,
                                                 "CreateProcessInternalW");
    if (!pCreateProcessInternalW) {
        Wh_Log(L"No CreateProcessInternalW");
        return;
    }

    STARTUPINFO si{
        .cb = sizeof(STARTUPINFO),
        .dwFlags = STARTF_FORCEOFFFEEDBACK,
    };
    PROCESS_INFORMATION pi;
    if (!pCreateProcessInternalW(nullptr, currentProcessPath, commandLine,
                                 nullptr, nullptr, FALSE, NORMAL_PRIORITY_CLASS,
                                 nullptr, nullptr, &si, &pi, nullptr)) {
        Wh_Log(L"CreateProcess failed");
        return;
    }

    g_toolModChildProcess = pi.hProcess;
    CloseHandle(pi.hThread);
}

void Wh_ModSettingsChanged() {
    if (g_isToolModProcessLauncher) {
        return;
    }

    WhTool_ModSettingsChanged();
}

void Wh_ModUninit() {
    if (g_isToolModProcessLauncher) {
        if (g_toolModChildProcess) {
            TerminateProcess(g_toolModChildProcess, 0);
            CloseHandle(g_toolModChildProcess);
            g_toolModChildProcess = nullptr;
        }
        return;
    }

    WhTool_ModUninit();
    ExitProcess(0);
}
