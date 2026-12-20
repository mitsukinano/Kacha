#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <tlhelp32.h>

#include <string>

namespace {

constexpr int kResPayloadExe = 301;

void terminate_running_kacha() {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return;

    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(snap, &pe)) {
        do {
            if (_wcsicmp(pe.szExeFile, L"Kacha.exe") == 0) {
                HANDLE proc = OpenProcess(PROCESS_TERMINATE, FALSE, pe.th32ProcessID);
                if (proc) {
                    TerminateProcess(proc, 0);
                    WaitForSingleObject(proc, 1500);
                    CloseHandle(proc);
                }
            }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
}

bool get_known_folder_path(int csidl, std::wstring& out) {
    wchar_t buf[MAX_PATH]{};
    if (FAILED(SHGetFolderPathW(nullptr, csidl, nullptr, SHGFP_TYPE_CURRENT, buf))) {
        return false;
    }
    out = buf;
    return !out.empty();
}

bool write_embedded_exe(HINSTANCE hInst, const std::wstring& dstPath) {
    HRSRC res = FindResourceW(hInst, MAKEINTRESOURCEW(kResPayloadExe), RT_RCDATA);
    if (!res) return false;
    HGLOBAL loaded = LoadResource(hInst, res);
    if (!loaded) return false;
    const DWORD size = SizeofResource(hInst, res);
    const void* data = LockResource(loaded);
    if (!data || size == 0) return false;

    HANDLE file = CreateFileW(
        dstPath.c_str(), GENERIC_WRITE, 0, nullptr,
        CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;

    DWORD written = 0;
    const BOOL ok = WriteFile(file, data, size, &written, nullptr);
    CloseHandle(file);
    return ok && written == size;
}

bool create_start_menu_shortcut(const std::wstring& targetExe, const std::wstring& workDir) {
    std::wstring programsDir;
    if (!get_known_folder_path(CSIDL_PROGRAMS, programsDir)) {
        return false;
    }
    const std::wstring lnkPath = programsDir + L"\\Kacha.lnk";

    IShellLinkW* link = nullptr;
    HRESULT hr = CoCreateInstance(
        CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER,
        IID_IShellLinkW, reinterpret_cast<void**>(&link));
    if (FAILED(hr) || !link) return false;

    link->SetPath(targetExe.c_str());
    link->SetWorkingDirectory(workDir.c_str());
    link->SetDescription(L"Kacha - Game Screenshot Utility");
    link->SetIconLocation(targetExe.c_str(), 0);

    IPersistFile* pf = nullptr;
    hr = link->QueryInterface(IID_IPersistFile, reinterpret_cast<void**>(&pf));
    bool ok = false;
    if (SUCCEEDED(hr) && pf) {
        ok = SUCCEEDED(pf->Save(lnkPath.c_str(), TRUE));
        pf->Release();
    }
    link->Release();
    return ok;
}

} // namespace

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE, LPSTR, int) {
    const HRESULT coHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    std::wstring localAppData;
    if (!get_known_folder_path(CSIDL_LOCAL_APPDATA, localAppData)) {
        MessageBoxW(nullptr, L"Could not resolve %LOCALAPPDATA%.", L"Kacha Setup", MB_OK | MB_ICONERROR);
        if (SUCCEEDED(coHr)) CoUninitialize();
        return 1;
    }

    const std::wstring installDir = localAppData + L"\\Kacha";
    const std::wstring exePath = installDir + L"\\Kacha.exe";
    CreateDirectoryW(installDir.c_str(), nullptr);

    terminate_running_kacha();

    if (!write_embedded_exe(hInstance, exePath)) {
        MessageBoxW(nullptr, L"Failed to install Kacha.exe.\nPlease close Kacha if it is running and try again.",
                    L"Kacha Setup", MB_OK | MB_ICONERROR);
        if (SUCCEEDED(coHr)) CoUninitialize();
        return 1;
    }

    const bool shortcutOk = create_start_menu_shortcut(exePath, installDir);

    std::wstring msg = L"Kacha has been installed to:\n" + exePath + L"\n\n";
    msg += shortcutOk
               ? L"Start Menu shortcut created (searchable in Windows Search).\n\n"
               : L"Warning: Could not create Start Menu shortcut.\n\n";
    msg += L"Launch Kacha now?";

    const int choice = MessageBoxW(nullptr, msg.c_str(), L"Kacha Setup", MB_YESNO | MB_ICONINFORMATION);
    if (choice == IDYES) {
        ShellExecuteW(nullptr, L"open", exePath.c_str(), nullptr, installDir.c_str(), SW_SHOWNORMAL);
    }

    if (SUCCEEDED(coHr)) CoUninitialize();
    return 0;
}
