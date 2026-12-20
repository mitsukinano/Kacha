#include "config.h"

#include <combaseapi.h>
#include <objbase.h>
#include <oleauto.h>
#include <shlobj.h>
#include <taskschd.h>

#include <algorithm>
#include <cstdio>
#include <cwctype>

namespace kacha {
namespace {

constexpr wchar_t kSectionGeneral[] = L"General";
constexpr wchar_t kSectionOsd[]     = L"OSD";
constexpr wchar_t kSectionAudio[]   = L"Audio";
constexpr wchar_t kSectionHotkeys[] = L"Hotkeys";
constexpr wchar_t kSectionAliases[] = L"GameAliases";
constexpr wchar_t kTaskName[]       = L"Kacha_Autorun";

constexpr int kMinOsdDurationMs = 500;
constexpr int kMaxOsdDurationMs = 15000;

template <typename T>
struct ComPtr {
    T* ptr = nullptr;
    ComPtr() = default;
    ~ComPtr() { reset(); }
    ComPtr(const ComPtr&) = delete;
    ComPtr& operator=(const ComPtr&) = delete;

    void reset() {
        if (ptr) {
            ptr->Release();
            ptr = nullptr;
        }
    }
    T** put() {
        reset();
        return &ptr;
    }
    T* operator->() const { return ptr; }
    explicit operator bool() const { return ptr != nullptr; }
};

struct ScopedBstr {
    BSTR val = nullptr;
    explicit ScopedBstr(const wchar_t* s) : val(s ? SysAllocString(s) : nullptr) {}
    ~ScopedBstr() {
        if (val) {
            SysFreeString(val);
        }
    }
    ScopedBstr(const ScopedBstr&) = delete;
    ScopedBstr& operator=(const ScopedBstr&) = delete;
    operator BSTR() const { return val; }
};

struct ScopedCoInit {
    bool shouldUninit = false;
    bool ok = false;

    ScopedCoInit() {
        HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        if (hr == S_OK || hr == S_FALSE) {
            shouldUninit = true;
            ok = true;
        } else if (hr == RPC_E_CHANGED_MODE) {
            ok = true;
        }
    }

    ~ScopedCoInit() {
        if (shouldUninit) {
            CoUninitialize();
        }
    }

    ScopedCoInit(const ScopedCoInit&) = delete;
    ScopedCoInit& operator=(const ScopedCoInit&) = delete;
};

int clamp_int(int v, int lo, int hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

std::wstring get_exe_path() {
    std::wstring buf(MAX_PATH, L'\0');
    for (;;) {
        DWORD len = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (len == 0) {
            return {};
        }
        if (len < buf.size() - 1) {
            buf.resize(len);
            return buf;
        }
        if (buf.size() >= 32768) {
            return {};
        }
        buf.resize(buf.size() * 2);
    }
}

std::wstring get_directory_part(const std::wstring& path) {
    size_t pos = path.find_last_of(L"\\/");
    if (pos == std::wstring::npos) {
        return {};
    }
    return path.substr(0, pos);
}

std::wstring get_filename_part(const std::wstring& path) {
    size_t pos = path.find_last_of(L"\\/");
    if (pos == std::wstring::npos) {
        return path;
    }
    return path.substr(pos + 1);
}

std::wstring trim_ws(const std::wstring& s) {
    size_t start = 0;
    while (start < s.size() && std::iswspace(s[start])) {
        ++start;
    }
    size_t end = s.size();
    while (end > start && std::iswspace(s[end - 1])) {
        --end;
    }
    return s.substr(start, end - start);
}

std::wstring to_lower_ascii(std::wstring s) {
    for (wchar_t& ch : s) {
        if (ch >= L'A' && ch <= L'Z') {
            ch = static_cast<wchar_t>(ch - L'A' + L'a');
        }
    }
    return s;
}

bool equals_ignore_case(const std::wstring& a, const std::wstring& b) {
    if (a.size() != b.size()) return false;
    return _wcsicmp(a.c_str(), b.c_str()) == 0;
}

std::wstring strip_exe_suffix(const std::wstring& name) {
    if (name.size() >= 4 && _wcsicmp(name.c_str() + name.size() - 4, L".exe") == 0) {
        return name.substr(0, name.size() - 4);
    }
    return name;
}

bool is_reserved_device_name(const std::wstring& stem) {
    std::wstring upper = stem;
    for (wchar_t& ch : upper) {
        if (ch >= L'a' && ch <= L'z') {
            ch = static_cast<wchar_t>(ch - L'a' + L'A');
        }
    }
    if (upper == L"CON" || upper == L"PRN" || upper == L"AUX" || upper == L"NUL") {
        return true;
    }
    if (upper.size() == 4) {
        if ((upper.compare(0, 3, L"COM") == 0 || upper.compare(0, 3, L"LPT") == 0) &&
            upper[3] >= L'1' && upper[3] <= L'9') {
            return true;
        }
    }
    return false;
}

std::wstring sanitize_filename_segment(const std::wstring& input, const wchar_t* fallback) {
    std::wstring out;
    out.reserve(input.size());
    for (wchar_t ch : input) {
        if (ch < 0x20 || ch == L'<' || ch == L'>' || ch == L':' || ch == L'"' ||
            ch == L'/' || ch == L'\\' || ch == L'|' || ch == L'?' || ch == L'*') {
            out.push_back(L'_');
        } else {
            out.push_back(ch);
        }
    }

    while (!out.empty() && (out.back() == L'.' || out.back() == L' ')) {
        out.pop_back();
    }
    while (!out.empty() && out.front() == L' ') {
        out.erase(out.begin());
    }

    if (out.empty()) {
        out = fallback;
    }
    if (is_reserved_device_name(out)) {
        out.push_back(L'_');
    }
    return out;
}

std::wstring format_num(WORD value, int width) {
    wchar_t buf[16] = {};
    swprintf_s(buf, 16, L"%0*u", width, static_cast<unsigned>(value));
    return buf;
}

void replace_all(std::wstring& target, const std::wstring& needle, const std::wstring& replacement) {
    if (needle.empty()) return;
    size_t pos = 0;
    while ((pos = target.find(needle, pos)) != std::wstring::npos) {
        target.replace(pos, needle.size(), replacement);
        pos += replacement.size();
    }
}

std::wstring read_ini_string(
    const wchar_t* section,
    const wchar_t* key,
    const std::wstring& defaultVal,
    const std::wstring& iniPath) {
    std::wstring buf(256, L'\0');
    for (;;) {
        DWORD read = GetPrivateProfileStringW(
            section, key, defaultVal.c_str(), buf.data(),
            static_cast<DWORD>(buf.size()), iniPath.c_str());
        if (read < buf.size() - 1) {
            buf.resize(read);
            return buf;
        }
        if (buf.size() >= 32768) {
            buf.resize(read);
            return buf;
        }
        buf.resize(buf.size() * 2);
    }
}

bool read_ini_bool(
    const wchar_t* section,
    const wchar_t* key,
    bool defaultVal,
    const std::wstring& iniPath) {
    UINT val = GetPrivateProfileIntW(section, key, defaultVal ? 1u : 0u, iniPath.c_str());
    return val != 0;
}

int read_ini_int(
    const wchar_t* section,
    const wchar_t* key,
    int defaultVal,
    int minVal,
    int maxVal,
    const std::wstring& iniPath) {
    int val = static_cast<int>(GetPrivateProfileIntW(section, key, defaultVal, iniPath.c_str()));
    return clamp_int(val, minVal, maxVal);
}

bool write_ini_int(const wchar_t* section, const wchar_t* key, int val, const std::wstring& iniPath) {
    wchar_t buf[32] = {};
    swprintf_s(buf, 32, L"%d", val);
    return WritePrivateProfileStringW(section, key, buf, iniPath.c_str()) != 0;
}

std::wstring osd_style_to_string(OsdStyle style) {
    switch (style) {
        case OsdStyle::CompactCard:     return L"CompactCard";
        case OsdStyle::DynamicIsland:   return L"DynamicIsland";
        case OsdStyle::EdgeAccentStrip: return L"EdgeAccentStrip";
    }
    return L"CompactCard";
}

OsdStyle parse_osd_style(const std::wstring& text) {
    std::wstring low = to_lower_ascii(trim_ws(text));
    if (low == L"dynamicisland" || low == L"island" || low == L"1") {
        return OsdStyle::DynamicIsland;
    }
    if (low == L"edgeaccentstrip" || low == L"strip" || low == L"edge" || low == L"2") {
        return OsdStyle::EdgeAccentStrip;
    }
    return OsdStyle::CompactCard;
}

std::wstring osd_size_to_string(OsdSize size) {
    switch (size) {
        case OsdSize::Compact: return L"Compact";
        case OsdSize::Normal:  return L"Normal";
        case OsdSize::Large:   return L"Large";
    }
    return L"Normal";
}

OsdSize parse_osd_size(const std::wstring& text) {
    std::wstring low = to_lower_ascii(trim_ws(text));
    if (low == L"compact" || low == L"small" || low == L"0") {
        return OsdSize::Compact;
    }
    if (low == L"large" || low == L"2") {
        return OsdSize::Large;
    }
    return OsdSize::Normal;
}

std::wstring osd_corner_to_string(OsdCorner corner) {
    switch (corner) {
        case OsdCorner::TopLeft:     return L"TopLeft";
        case OsdCorner::TopRight:    return L"TopRight";
        case OsdCorner::BottomLeft:  return L"BottomLeft";
        case OsdCorner::BottomRight: return L"BottomRight";
        case OsdCorner::TopCenter:   return L"TopCenter";
    }
    return L"BottomRight";
}

OsdCorner parse_osd_corner(const std::wstring& text) {
    std::wstring low = to_lower_ascii(trim_ws(text));
    if (low == L"topleft" || low == L"tl" || low == L"0") return OsdCorner::TopLeft;
    if (low == L"topright" || low == L"tr" || low == L"1") return OsdCorner::TopRight;
    if (low == L"bottomleft" || low == L"bl" || low == L"2") return OsdCorner::BottomLeft;
    if (low == L"topcenter" || low == L"tc" || low == L"4") return OsdCorner::TopCenter;
    return OsdCorner::BottomRight;
}

std::vector<GameAlias> read_aliases_section(const std::wstring& iniPath) {
    std::vector<GameAlias> aliases;
    std::wstring buf(1024, L'\0');
    for (;;) {
        DWORD read = GetPrivateProfileSectionW(
            kSectionAliases, buf.data(), static_cast<DWORD>(buf.size()), iniPath.c_str());
        if (read == 0) {
            return aliases;
        }
        if (read < buf.size() - 2) {
            buf.resize(read);
            break;
        }
        if (buf.size() >= 65536) {
            buf.resize(read);
            break;
        }
        buf.resize(buf.size() * 2);
    }

    const wchar_t* p = buf.c_str();
    const wchar_t* end = buf.c_str() + buf.size();
    while (p < end && *p != L'\0') {
        std::wstring entry(p);
        p += entry.size() + 1;

        size_t eq = entry.find(L'=');
        if (eq == std::wstring::npos) {
            continue;
        }
        std::wstring exe = trim_ws(entry.substr(0, eq));
        std::wstring friendly = trim_ws(entry.substr(eq + 1));
        if (!exe.empty() && !friendly.empty()) {
            aliases.push_back(GameAlias{exe, friendly});
        }
    }
    return aliases;
}

bool write_aliases_section(const std::vector<GameAlias>& aliases, const std::wstring& iniPath) {
    std::wstring block;
    for (const GameAlias& a : aliases) {
        std::wstring exe = trim_ws(a.exeName);
        std::wstring friendly = trim_ws(a.friendlyName);
        if (exe.empty() || friendly.empty()) {
            continue;
        }
        block.append(exe);
        block.push_back(L'=');
        block.append(friendly);
        block.push_back(L'\0');
    }
    block.push_back(L'\0');
    if (block.size() == 1) {
        block.push_back(L'\0');
    }
    return WritePrivateProfileSectionW(kSectionAliases, block.c_str(), iniPath.c_str()) != 0;
}

bool get_current_user_domain_name(wchar_t* outBuf, DWORD cap) {
    if (!outBuf || cap == 0) return false;
    outBuf[0] = L'\0';

    HANDLE hToken = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &hToken)) {
        return false;
    }

    BYTE buf[512] = {};
    DWORD needed = 0;
    bool ok = false;
    if (GetTokenInformation(hToken, TokenUser, buf, sizeof(buf), &needed)) {
        auto* tu = reinterpret_cast<TOKEN_USER*>(buf);
        wchar_t name[128] = {};
        wchar_t domain[128] = {};
        DWORD nameLen = 128;
        DWORD domainLen = 128;
        SID_NAME_USE use{};
        if (LookupAccountSidW(nullptr, tu->User.Sid, name, &nameLen, domain, &domainLen, &use)) {
            if (domain[0] != L'\0') {
                swprintf_s(outBuf, cap, L"%ls\\%ls", domain, name);
            } else {
                swprintf_s(outBuf, cap, L"%ls", name);
            }
            ok = true;
        }
    }
    CloseHandle(hToken);
    return ok;
}

bool connect_task_folder(ComPtr<ITaskService>& outSvc, ComPtr<ITaskFolder>& outRoot) {
    HRESULT hr = CoCreateInstance(
        CLSID_TaskScheduler, nullptr, CLSCTX_INPROC_SERVER,
        IID_ITaskService, reinterpret_cast<void**>(outSvc.put()));
    if (FAILED(hr) || !outSvc) {
        return false;
    }

    VARIANT empty{};
    VariantInit(&empty);
    hr = outSvc->Connect(empty, empty, empty, empty);
    if (FAILED(hr)) {
        return false;
    }

    ScopedBstr rootPath(L"\\");
    hr = outSvc->GetFolder(rootPath, outRoot.put());
    return SUCCEEDED(hr) && outRoot;
}

UINT parse_vk_token(const std::wstring& lowerToken) {
    if (lowerToken.size() == 1) {
        wchar_t ch = lowerToken[0];
        if (ch >= L'a' && ch <= L'z') {
            return static_cast<UINT>(L'A' + (ch - L'a'));
        }
        if (ch >= L'0' && ch <= L'9') {
            return static_cast<UINT>(ch);
        }
        return 0;
    }

    if (lowerToken[0] == L'f' && lowerToken.size() <= 3) {
        int num = 0;
        for (size_t i = 1; i < lowerToken.size(); ++i) {
            if (lowerToken[i] < L'0' || lowerToken[i] > L'9') {
                num = 0;
                break;
            }
            num = num * 10 + (lowerToken[i] - L'0');
        }
        if (num >= 1 && num <= 24) {
            return static_cast<UINT>(VK_F1 + (num - 1));
        }
    }

    if (lowerToken == L"printscreen" || lowerToken == L"prtsc" || lowerToken == L"prtscr" || lowerToken == L"snapshot") {
        return VK_SNAPSHOT;
    }
    if (lowerToken == L"space") return VK_SPACE;
    if (lowerToken == L"tab") return VK_TAB;
    if (lowerToken == L"enter" || lowerToken == L"return") return VK_RETURN;
    if (lowerToken == L"esc" || lowerToken == L"escape") return VK_ESCAPE;
    if (lowerToken == L"insert" || lowerToken == L"ins") return VK_INSERT;
    if (lowerToken == L"delete" || lowerToken == L"del") return VK_DELETE;
    if (lowerToken == L"home") return VK_HOME;
    if (lowerToken == L"end") return VK_END;
    if (lowerToken == L"pageup" || lowerToken == L"pgup") return VK_PRIOR;
    if (lowerToken == L"pagedown" || lowerToken == L"pgdn") return VK_NEXT;
    if (lowerToken == L"up") return VK_UP;
    if (lowerToken == L"down") return VK_DOWN;
    if (lowerToken == L"left") return VK_LEFT;
    if (lowerToken == L"right") return VK_RIGHT;
    if (lowerToken == L"pause") return VK_PAUSE;
    if (lowerToken == L"scrolllock") return VK_SCROLL;
    if (lowerToken == L"capslock") return VK_CAPITAL;
    if (lowerToken == L"numlock") return VK_NUMLOCK;

    if (lowerToken.size() == 4 && lowerToken.compare(0, 3, L"num") == 0 &&
        lowerToken[3] >= L'0' && lowerToken[3] <= L'9') {
        return static_cast<UINT>(VK_NUMPAD0 + (lowerToken[3] - L'0'));
    }
    if (lowerToken.size() == 7 && lowerToken.compare(0, 6, L"numpad") == 0 &&
        lowerToken[6] >= L'0' && lowerToken[6] <= L'9') {
        return static_cast<UINT>(VK_NUMPAD0 + (lowerToken[6] - L'0'));
    }

    return 0;
}

std::wstring format_vk_name(UINT vk) {
    if (vk >= L'A' && vk <= L'Z') {
        return std::wstring(1, static_cast<wchar_t>(vk));
    }
    if (vk >= L'0' && vk <= L'9') {
        return std::wstring(1, static_cast<wchar_t>(vk));
    }
    if (vk >= VK_F1 && vk <= VK_F24) {
        return L"F" + std::to_wstring(static_cast<unsigned>(vk - VK_F1 + 1));
    }
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) {
        return L"Num" + std::to_wstring(static_cast<unsigned>(vk - VK_NUMPAD0));
    }

    switch (vk) {
        case VK_SNAPSHOT: return L"PrintScreen";
        case VK_SPACE:    return L"Space";
        case VK_TAB:      return L"Tab";
        case VK_RETURN:   return L"Enter";
        case VK_ESCAPE:   return L"Esc";
        case VK_INSERT:   return L"Insert";
        case VK_DELETE:   return L"Delete";
        case VK_HOME:     return L"Home";
        case VK_END:      return L"End";
        case VK_PRIOR:    return L"PageUp";
        case VK_NEXT:     return L"PageDown";
        case VK_UP:       return L"Up";
        case VK_DOWN:     return L"Down";
        case VK_LEFT:     return L"Left";
        case VK_RIGHT:    return L"Right";
        case VK_PAUSE:    return L"Pause";
        case VK_SCROLL:   return L"ScrollLock";
        case VK_CAPITAL:  return L"CapsLock";
        case VK_NUMLOCK:  return L"NumLock";
        default:          return {};
    }
}

} // namespace

std::wstring get_default_ini_path() {
    std::wstring dir = get_directory_part(get_exe_path());
    if (dir.empty()) {
        return L"Kacha.ini";
    }
    return dir + L"\\Kacha.ini";
}

std::wstring get_default_output_root() {
    PWSTR raw = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Pictures, 0, nullptr, &raw)) && raw) {
        std::wstring result(raw);
        CoTaskMemFree(raw);
        if (!result.empty() && result.back() != L'\\' && result.back() != L'/') {
            result.push_back(L'\\');
        }
        result.append(L"Kacha");
        return result;
    }

    wchar_t userProfile[MAX_PATH] = {};
    DWORD len = GetEnvironmentVariableW(L"USERPROFILE", userProfile, MAX_PATH);
    if (len > 0 && len < MAX_PATH) {
        std::wstring result(userProfile, len);
        if (!result.empty() && result.back() != L'\\' && result.back() != L'/') {
            result.push_back(L'\\');
        }
        result.append(L"Pictures\\Kacha");
        return result;
    }

    std::wstring exeDir = get_directory_part(get_exe_path());
    if (!exeDir.empty()) {
        return exeDir + L"\\Captures";
    }
    return L"Captures";
}

bool load_config(Config& cfg, const std::wstring& iniPath) {
    cfg = Config{};
    cfg.outputRoot = get_default_output_root();

    if (iniPath.empty()) {
        return false;
    }

    DWORD attrs = GetFileAttributesW(iniPath.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        return false;
    }

    cfg.outputRoot = read_ini_string(kSectionGeneral, L"OutputRoot", cfg.outputRoot, iniPath);
    if (cfg.outputRoot.empty()) {
        cfg.outputRoot = get_default_output_root();
    }
    cfg.perGameSubfolder = read_ini_bool(kSectionGeneral, L"PerGameSubfolder", true, iniPath);
    cfg.filenameTemplate = read_ini_string(
        kSectionGeneral, L"FilenameTemplate", L"{game}_{yyyy}{MM}{dd}_{HH}{mm}{ss}", iniPath);
    if (cfg.filenameTemplate.empty()) {
        cfg.filenameTemplate = L"{game}_{yyyy}{MM}{dd}_{HH}{mm}{ss}";
    }
    cfg.autoCopyClipboard = read_ini_bool(kSectionGeneral, L"AutoCopyClipboard", false, iniPath);
    cfg.runAtStartup = read_ini_bool(kSectionGeneral, L"RunAtStartup", false, iniPath);

    cfg.osdEnabled = read_ini_bool(kSectionOsd, L"Enabled", true, iniPath);
    cfg.osdStyle = parse_osd_style(read_ini_string(kSectionOsd, L"Style", L"CompactCard", iniPath));
    cfg.osdSize = parse_osd_size(read_ini_string(kSectionOsd, L"Size", L"Normal", iniPath));
    cfg.osdCorner = parse_osd_corner(read_ini_string(kSectionOsd, L"Corner", L"BottomRight", iniPath));
    cfg.osdDurationMs = read_ini_int(
        kSectionOsd, L"DurationMs", 3500, kMinOsdDurationMs, kMaxOsdDurationMs, iniPath);
    cfg.osdBurstStack = read_ini_bool(kSectionOsd, L"BurstStack", true, iniPath);
    cfg.osdAnimate = read_ini_bool(kSectionOsd, L"Animate", true, iniPath);
    cfg.osdClickThroughIdle = read_ini_bool(kSectionOsd, L"ClickThroughIdle", true, iniPath);

    cfg.shutterEnabled = read_ini_bool(kSectionAudio, L"ShutterEnabled", true, iniPath);
    cfg.shutterVolume = read_ini_int(kSectionAudio, L"ShutterVolume", 80, 0, 100, iniPath);
    cfg.shutterWavPath = read_ini_string(kSectionAudio, L"ShutterWavPath", L"", iniPath);

    HotkeySpec parsed{};
    std::wstring hkWin = read_ini_string(kSectionHotkeys, L"Window", L"Alt+F1", iniPath);
    if (parse_hotkey(hkWin, parsed)) {
        cfg.hotkeyWindow = parsed;
    }
    std::wstring hkMon = read_ini_string(kSectionHotkeys, L"Monitor", L"Shift+F1", iniPath);
    if (parse_hotkey(hkMon, parsed)) {
        cfg.hotkeyMonitor = parsed;
    }
    std::wstring hkReg = read_ini_string(kSectionHotkeys, L"Region", L"Alt+F2", iniPath);
    if (parse_hotkey(hkReg, parsed)) {
        cfg.hotkeyRegion = parsed;
    }

    cfg.gameAliases = read_aliases_section(iniPath);
    return true;
}

bool save_config(const Config& cfg, const std::wstring& iniPath) {
    if (iniPath.empty()) {
        return false;
    }

    std::wstring outRoot = cfg.outputRoot.empty() ? get_default_output_root() : cfg.outputRoot;
    std::wstring tmpl = cfg.filenameTemplate.empty()
        ? std::wstring(L"{game}_{yyyy}{MM}{dd}_{HH}{mm}{ss}")
        : cfg.filenameTemplate;

    bool ok = true;
    ok = (WritePrivateProfileStringW(kSectionGeneral, L"OutputRoot", outRoot.c_str(), iniPath.c_str()) != 0) && ok;
    ok = write_ini_int(kSectionGeneral, L"PerGameSubfolder", cfg.perGameSubfolder ? 1 : 0, iniPath) && ok;
    ok = (WritePrivateProfileStringW(kSectionGeneral, L"FilenameTemplate", tmpl.c_str(), iniPath.c_str()) != 0) && ok;
    ok = write_ini_int(kSectionGeneral, L"AutoCopyClipboard", cfg.autoCopyClipboard ? 1 : 0, iniPath) && ok;
    ok = write_ini_int(kSectionGeneral, L"RunAtStartup", cfg.runAtStartup ? 1 : 0, iniPath) && ok;

    ok = write_ini_int(kSectionOsd, L"Enabled", cfg.osdEnabled ? 1 : 0, iniPath) && ok;
    ok = (WritePrivateProfileStringW(kSectionOsd, L"Style", osd_style_to_string(cfg.osdStyle).c_str(), iniPath.c_str()) != 0) && ok;
    ok = (WritePrivateProfileStringW(kSectionOsd, L"Size", osd_size_to_string(cfg.osdSize).c_str(), iniPath.c_str()) != 0) && ok;
    ok = (WritePrivateProfileStringW(kSectionOsd, L"Corner", osd_corner_to_string(cfg.osdCorner).c_str(), iniPath.c_str()) != 0) && ok;
    ok = write_ini_int(kSectionOsd, L"DurationMs", clamp_int(cfg.osdDurationMs, kMinOsdDurationMs, kMaxOsdDurationMs), iniPath) && ok;
    ok = write_ini_int(kSectionOsd, L"BurstStack", cfg.osdBurstStack ? 1 : 0, iniPath) && ok;
    ok = write_ini_int(kSectionOsd, L"Animate", cfg.osdAnimate ? 1 : 0, iniPath) && ok;
    ok = write_ini_int(kSectionOsd, L"ClickThroughIdle", cfg.osdClickThroughIdle ? 1 : 0, iniPath) && ok;

    ok = write_ini_int(kSectionAudio, L"ShutterEnabled", cfg.shutterEnabled ? 1 : 0, iniPath) && ok;
    ok = write_ini_int(kSectionAudio, L"ShutterVolume", clamp_int(cfg.shutterVolume, 0, 100), iniPath) && ok;
    ok = (WritePrivateProfileStringW(kSectionAudio, L"ShutterWavPath", cfg.shutterWavPath.c_str(), iniPath.c_str()) != 0) && ok;

    ok = (WritePrivateProfileStringW(kSectionHotkeys, L"Window", format_hotkey(cfg.hotkeyWindow).c_str(), iniPath.c_str()) != 0) && ok;
    ok = (WritePrivateProfileStringW(kSectionHotkeys, L"Monitor", format_hotkey(cfg.hotkeyMonitor).c_str(), iniPath.c_str()) != 0) && ok;
    ok = (WritePrivateProfileStringW(kSectionHotkeys, L"Region", format_hotkey(cfg.hotkeyRegion).c_str(), iniPath.c_str()) != 0) && ok;

    ok = write_aliases_section(cfg.gameAliases, iniPath) && ok;
    return ok;
}

std::wstring resolve_game_name(const Config& cfg, const std::wstring& exeName) {
    std::wstring fileName = trim_ws(get_filename_part(exeName));
    if (fileName.empty()) {
        return L"Unknown";
    }

    std::wstring stem = strip_exe_suffix(fileName);

    for (const GameAlias& alias : cfg.gameAliases) {
        std::wstring aliasExe = trim_ws(get_filename_part(alias.exeName));
        if (aliasExe.empty() || alias.friendlyName.empty()) {
            continue;
        }
        if (equals_ignore_case(aliasExe, fileName) ||
            equals_ignore_case(strip_exe_suffix(aliasExe), stem)) {
            return alias.friendlyName;
        }
    }

    return stem.empty() ? fileName : stem;
}

std::wstring format_output_path(
    const Config& cfg,
    const std::wstring& gameName,
    const SYSTEMTIME& st,
    const std::wstring& ext) {
    std::wstring safeGame = sanitize_filename_segment(gameName, L"Capture");

    std::wstring fileStem = cfg.filenameTemplate.empty()
        ? std::wstring(L"{game}_{yyyy}{MM}{dd}_{HH}{mm}{ss}")
        : cfg.filenameTemplate;

    replace_all(fileStem, L"{game}", safeGame);
    replace_all(fileStem, L"{yyyy}", format_num(st.wYear, 4));
    replace_all(fileStem, L"{MM}", format_num(st.wMonth, 2));
    replace_all(fileStem, L"{dd}", format_num(st.wDay, 2));
    replace_all(fileStem, L"{HH}", format_num(st.wHour, 2));
    replace_all(fileStem, L"{mm}", format_num(st.wMinute, 2));
    replace_all(fileStem, L"{ss}", format_num(st.wSecond, 2));
    replace_all(fileStem, L"{fff}", format_num(st.wMilliseconds, 3));

    fileStem = sanitize_filename_segment(fileStem, L"Capture");

    std::wstring cleanExt = trim_ws(ext);
    while (!cleanExt.empty() && cleanExt.front() == L'.') {
        cleanExt.erase(cleanExt.begin());
    }
    cleanExt = sanitize_filename_segment(cleanExt, L"png");

    std::wstring root = cfg.outputRoot.empty() ? get_default_output_root() : cfg.outputRoot;
    while (!root.empty() && (root.back() == L'\\' || root.back() == L'/')) {
        root.pop_back();
    }

    std::wstring path = root;
    if (cfg.perGameSubfolder) {
        if (!path.empty()) path.push_back(L'\\');
        path.append(safeGame);
    }
    if (!path.empty()) path.push_back(L'\\');
    path.append(fileStem);
    path.push_back(L'.');
    path.append(cleanExt);
    return path;
}

bool parse_hotkey(const std::wstring& text, HotkeySpec& out) {
    std::wstring trimmed = trim_ws(text);
    if (trimmed.empty()) {
        return false;
    }

    UINT mods = 0;
    UINT vk = 0;

    size_t pos = 0;
    while (pos <= trimmed.size()) {
        size_t plus = trimmed.find(L'+', pos);
        std::wstring rawToken = (plus == std::wstring::npos)
            ? trimmed.substr(pos)
            : trimmed.substr(pos, plus - pos);
        std::wstring token = to_lower_ascii(trim_ws(rawToken));

        if (!token.empty()) {
            if (token == L"alt") {
                mods |= MOD_ALT;
            } else if (token == L"ctrl" || token == L"control") {
                mods |= MOD_CONTROL;
            } else if (token == L"shift") {
                mods |= MOD_SHIFT;
            } else if (token == L"win" || token == L"super" || token == L"meta") {
                mods |= MOD_WIN;
            } else {
                if (vk != 0) {
                    return false;
                }
                vk = parse_vk_token(token);
                if (vk == 0) {
                    return false;
                }
            }
        }

        if (plus == std::wstring::npos) {
            break;
        }
        pos = plus + 1;
    }

    if (vk == 0) {
        return false;
    }

    out.modifiers = mods;
    out.vk = vk;
    return true;
}

std::wstring format_hotkey(const HotkeySpec& spec) {
    if (spec.vk == 0) {
        return {};
    }

    std::wstring keyName = format_vk_name(spec.vk);
    if (keyName.empty()) {
        return {};
    }

    std::wstring result;
    if (spec.modifiers & MOD_CONTROL) result.append(L"Ctrl+");
    if (spec.modifiers & MOD_ALT)     result.append(L"Alt+");
    if (spec.modifiers & MOD_SHIFT)   result.append(L"Shift+");
    if (spec.modifiers & MOD_WIN)     result.append(L"Win+");
    result.append(keyName);
    return result;
}

bool is_startup_task_enabled() {
    ScopedCoInit co;
    if (!co.ok) return false;

    ComPtr<ITaskService> svc;
    ComPtr<ITaskFolder> root;
    if (!connect_task_folder(svc, root)) {
        return false;
    }

    ComPtr<IRegisteredTask> task;
    ScopedBstr taskName(kTaskName);
    HRESULT hr = root->GetTask(taskName, task.put());
    if (FAILED(hr) || !task) {
        return false;
    }

    VARIANT_BOOL enabled = VARIANT_FALSE;
    if (FAILED(task->get_Enabled(&enabled))) {
        return false;
    }
    return enabled == VARIANT_TRUE;
}

bool set_startup_task_enabled(bool enabled) {
    ScopedCoInit co;
    if (!co.ok) return false;

    ComPtr<ITaskService> svc;
    ComPtr<ITaskFolder> root;
    if (!connect_task_folder(svc, root)) {
        return false;
    }

    ScopedBstr taskName(kTaskName);
    if (!enabled) {
        HRESULT hr = root->DeleteTask(taskName, 0);
        return SUCCEEDED(hr) || hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
    }

    std::wstring exePath = get_exe_path();
    std::wstring exeDir = get_directory_part(exePath);
    if (exePath.empty()) {
        return false;
    }

    wchar_t userId[260] = {};
    get_current_user_domain_name(userId, 260);

    ComPtr<ITaskDefinition> def;
    if (FAILED(svc->NewTask(0, def.put())) || !def) {
        return false;
    }

    ComPtr<IRegistrationInfo> regInfo;
    if (SUCCEEDED(def->get_RegistrationInfo(regInfo.put())) && regInfo) {
        ScopedBstr author(L"Kacha");
        regInfo->put_Author(author);
    }

    ComPtr<IPrincipal> principal;
    if (SUCCEEDED(def->get_Principal(principal.put())) && principal) {
        if (userId[0] != L'\0') {
            ScopedBstr bUser(userId);
            principal->put_UserId(bUser);
        }
        principal->put_LogonType(TASK_LOGON_INTERACTIVE_TOKEN);
        principal->put_RunLevel(TASK_RUNLEVEL_LUA);
    }

    ComPtr<ITaskSettings> settings;
    if (SUCCEEDED(def->get_Settings(settings.put())) && settings) {
        settings->put_DisallowStartIfOnBatteries(VARIANT_FALSE);
        settings->put_StopIfGoingOnBatteries(VARIANT_FALSE);
        settings->put_AllowDemandStart(VARIANT_TRUE);
        settings->put_StartWhenAvailable(VARIANT_TRUE);
        settings->put_MultipleInstances(TASK_INSTANCES_IGNORE_NEW);
        ScopedBstr noLimit(L"PT0S");
        settings->put_ExecutionTimeLimit(noLimit);
    }

    ComPtr<ITriggerCollection> triggers;
    if (FAILED(def->get_Triggers(triggers.put())) || !triggers) {
        return false;
    }
    ComPtr<ITrigger> baseTrig;
    if (FAILED(triggers->Create(TASK_TRIGGER_LOGON, baseTrig.put())) || !baseTrig) {
        return false;
    }
    ComPtr<ILogonTrigger> logonTrig;
    if (SUCCEEDED(baseTrig->QueryInterface(IID_ILogonTrigger, reinterpret_cast<void**>(logonTrig.put()))) && logonTrig) {
        if (userId[0] != L'\0') {
            ScopedBstr bUser(userId);
            logonTrig->put_UserId(bUser);
        }
        logonTrig->put_Enabled(VARIANT_TRUE);
    }

    ComPtr<IActionCollection> actions;
    if (FAILED(def->get_Actions(actions.put())) || !actions) {
        return false;
    }
    ComPtr<IAction> baseAct;
    if (FAILED(actions->Create(TASK_ACTION_EXEC, baseAct.put())) || !baseAct) {
        return false;
    }
    ComPtr<IExecAction> execAct;
    if (FAILED(baseAct->QueryInterface(IID_IExecAction, reinterpret_cast<void**>(execAct.put()))) || !execAct) {
        return false;
    }

    ScopedBstr bExe(exePath.c_str());
    ScopedBstr bDir(exeDir.c_str());
    execAct->put_Path(bExe);
    if (!exeDir.empty()) {
        execAct->put_WorkingDirectory(bDir);
    }

    VARIANT empty{};
    VariantInit(&empty);
    ComPtr<IRegisteredTask> regTask;
    HRESULT hr = root->RegisterTaskDefinition(
        taskName, def.ptr, TASK_CREATE_OR_UPDATE,
        empty, empty, TASK_LOGON_INTERACTIVE_TOKEN, empty, regTask.put());
    return SUCCEEDED(hr);
}

} // namespace kacha
