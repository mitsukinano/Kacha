#pragma once

// Minimal, self-contained COM/WinRT ABI declarations for Windows.Graphics.Capture.
// Needed because Zig's bundled MinGW headers omit windows.graphics.capture*.h.
// Compiled cleanly with zig c++ -std=c++20 -fno-exceptions -fno-rtti -Wall -Wextra -Wpedantic.

#include <windows.h>
#include <inspectable.h>
#include <roapi.h>
#include <winstring.h>
#include <dxgi.h>
#include <cstdint>

namespace kacha::wgc {

// WinRT runtime class names.
inline constexpr const wchar_t* kClassGraphicsCaptureItem =
    L"Windows.Graphics.Capture.GraphicsCaptureItem";
inline constexpr const wchar_t* kClassDirect3D11CaptureFramePool =
    L"Windows.Graphics.Capture.Direct3D11CaptureFramePool";

// Windows.Graphics.SizeInt32
struct SizeInt32 {
    int32_t Width;
    int32_t Height;
};

// Windows.Graphics.DirectX.DirectXPixelFormat (subset)
enum class DirectXPixelFormat : int32_t {
    B8G8R8A8UIntNormalized = 87,
};

// Windows.Foundation.TimeSpan (100ns units)
struct TimeSpan {
    int64_t Duration;
};

// Windows.Foundation.EventRegistrationToken
struct EventRegistrationToken {
    int64_t value;
};

// Forward declarations.
struct IDirect3DDevice;
struct IDirect3DSurface;
struct IGraphicsCaptureItem;
struct IDirect3D11CaptureFrame;
struct IDirect3D11CaptureFramePool;
struct IGraphicsCaptureSession;

// Windows.Foundation.IClosable
// {30D5A829-7FA4-4026-83BB-D75BAE4EA99E}
inline constexpr GUID IID_IClosable = {
    0x30d5a829, 0x7fa4, 0x4026, {0x83, 0xbb, 0xd7, 0x5b, 0xae, 0x4e, 0xa9, 0x9e}
};
struct IClosable : public IInspectable {
    virtual HRESULT STDMETHODCALLTYPE Close() = 0;
};

// Windows.Graphics.DirectX.Direct3D11.IDirect3DDxgiInterfaceAccess
// {A9B3D012-3DF2-4EE3-B8D1-8695F457D3C1}
inline constexpr GUID IID_IDirect3DDxgiInterfaceAccess = {
    0xa9b3d012, 0x3df2, 0x4ee3, {0xb8, 0xd1, 0x86, 0x95, 0xf4, 0x57, 0xd3, 0xc1}
};
struct IDirect3DDxgiInterfaceAccess : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetInterface(REFIID iid, void** p) = 0;
};

// Windows.Graphics.DirectX.Direct3D11.IDirect3DDevice
// {A37624AB-8D5F-4650-9D3E-9EAE3D9BC670}
inline constexpr GUID IID_IDirect3DDevice = {
    0xa37624ab, 0x8d5f, 0x4650, {0x9d, 0x3e, 0x9e, 0xae, 0x3d, 0x9b, 0xc6, 0x70}
};
struct IDirect3DDevice : public IInspectable {
    virtual HRESULT STDMETHODCALLTYPE Trim() = 0;
};

// Windows.Graphics.DirectX.Direct3D11.IDirect3DSurface (marker; interop via IDirect3DDxgiInterfaceAccess)
// {0BF4A146-13C1-4694-BEE3-7ABF15EAF586}
struct IDirect3DSurface : public IInspectable {};

// Windows.Graphics.Capture.IGraphicsCaptureItem
// {79C3F95B-31F7-4EC2-A464-632EF5D30760}
inline constexpr GUID IID_IGraphicsCaptureItem = {
    0x79c3f95b, 0x31f7, 0x4ec2, {0xa4, 0x64, 0x63, 0x2e, 0xf5, 0xd3, 0x07, 0x60}
};
struct IGraphicsCaptureItem : public IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_DisplayName(HSTRING* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Size(SizeInt32* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_Closed(IUnknown* handler, EventRegistrationToken* token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_Closed(EventRegistrationToken token) = 0;
};

// IGraphicsCaptureItemInterop (windows.graphics.capture.interop.h)
// {3628E81B-3CAC-4C60-B7F4-23CE0E0C3356}
inline constexpr GUID IID_IGraphicsCaptureItemInterop = {
    0x3628e81b, 0x3cac, 0x4c60, {0xb7, 0xf4, 0x23, 0xce, 0x0e, 0x0c, 0x33, 0x56}
};
struct IGraphicsCaptureItemInterop : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE CreateForWindow(HWND window, REFIID riid, void** result) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateForMonitor(HMONITOR monitor, REFIID riid, void** result) = 0;
};

// Windows.Graphics.Capture.IDirect3D11CaptureFrame
// {FA50C623-38DA-4B32-ACF3-FA9734AD800E}
inline constexpr GUID IID_IDirect3D11CaptureFrame = {
    0xfa50c623, 0x38da, 0x4b32, {0xac, 0xf3, 0xfa, 0x97, 0x34, 0xad, 0x80, 0x0e}
};
struct IDirect3D11CaptureFrame : public IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_Surface(IDirect3DSurface** value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_SystemRelativeTime(TimeSpan* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_ContentSize(SizeInt32* value) = 0;
};

// Windows.Graphics.Capture.IDirect3D11CaptureFramePool
// {24EB6D22-1975-422E-82E7-780DBD8DDF24}
inline constexpr GUID IID_IDirect3D11CaptureFramePool = {
    0x24eb6d22, 0x1975, 0x422e, {0x82, 0xe7, 0x78, 0x0d, 0xbd, 0x8d, 0xdf, 0x24}
};
struct IDirect3D11CaptureFramePool : public IInspectable {
    virtual HRESULT STDMETHODCALLTYPE Recreate(
        IDirect3DDevice* device,
        DirectXPixelFormat pixelFormat,
        int32_t numberOfBuffers,
        SizeInt32 size) = 0;
    virtual HRESULT STDMETHODCALLTYPE TryGetNextFrame(IDirect3D11CaptureFrame** result) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_FrameArrived(IUnknown* handler, EventRegistrationToken* token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_FrameArrived(EventRegistrationToken token) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateCaptureSession(
        IGraphicsCaptureItem* item,
        IGraphicsCaptureSession** result) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_DispatcherQueue(IInspectable** value) = 0;
};

// Windows.Graphics.Capture.IDirect3D11CaptureFramePoolStatics2
// {589B103F-6BBC-5DF5-A991-02E28B3B66D5}
inline constexpr GUID IID_IDirect3D11CaptureFramePoolStatics2 = {
    0x589b103f, 0x6bbc, 0x5df5, {0xa9, 0x91, 0x02, 0xe2, 0x8b, 0x3b, 0x66, 0xd5}
};
struct IDirect3D11CaptureFramePoolStatics2 : public IInspectable {
    virtual HRESULT STDMETHODCALLTYPE CreateFreeThreaded(
        IDirect3DDevice* device,
        DirectXPixelFormat pixelFormat,
        int32_t numberOfBuffers,
        SizeInt32 size,
        IDirect3D11CaptureFramePool** result) = 0;
};

// Windows.Graphics.Capture.IGraphicsCaptureSession
// {814E42A9-F70F-4AD7-939B-FDDCC6EB880D}
inline constexpr GUID IID_IGraphicsCaptureSession = {
    0x814e42a9, 0xf70f, 0x4ad7, {0x93, 0x9b, 0xfd, 0xdc, 0xc6, 0xeb, 0x88, 0x0d}
};
struct IGraphicsCaptureSession : public IInspectable {
    virtual HRESULT STDMETHODCALLTYPE StartCapture() = 0;
};

// Windows.Graphics.Capture.IGraphicsCaptureSession2 (Windows 10 2004+)
// {2C39AE40-7D2E-5044-804E-8B6799D4CF9E}
inline constexpr GUID IID_IGraphicsCaptureSession2 = {
    0x2c39ae40, 0x7d2e, 0x5044, {0x80, 0x4e, 0x8b, 0x67, 0x99, 0xd4, 0xcf, 0x9e}
};
struct IGraphicsCaptureSession2 : public IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_IsCursorCaptureEnabled(boolean* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_IsCursorCaptureEnabled(boolean value) = 0;
};

// Windows.Graphics.Capture.IGraphicsCaptureSession3 (Windows 11 20348+)
// {F2CDD966-22AE-5EA1-9596-3A289344C3BE}
inline constexpr GUID IID_IGraphicsCaptureSession3 = {
    0xf2cdd966, 0x22ae, 0x5ea1, {0x95, 0x96, 0x3a, 0x28, 0x93, 0x44, 0xc3, 0xbe}
};
struct IGraphicsCaptureSession3 : public IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_IsBorderRequired(boolean* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_IsBorderRequired(boolean value) = 0;
};

// Deterministic COM/WinRT helpers (no exceptions, no RTTI).
template <typename T>
inline void safe_release(T*& p) {
    if (p) {
        p->Release();
        p = nullptr;
    }
}

inline void safe_close_and_release(IInspectable* p) {
    if (!p) return;
    IClosable* closable = nullptr;
    if (SUCCEEDED(p->QueryInterface(IID_IClosable, reinterpret_cast<void**>(&closable))) && closable) {
        closable->Close();
        closable->Release();
    }
    p->Release();
}

// WinRT base exports loaded dynamically from combase.dll so builds do not
// require an external runtimeobject.lib import library under zig c++.
inline HMODULE get_combase_module() {
    HMODULE mod = GetModuleHandleW(L"combase.dll");
    if (!mod) mod = LoadLibraryW(L"combase.dll");
    return mod;
}

inline HRESULT winrt_initialize(RO_INIT_TYPE initType) {
    HMODULE mod = get_combase_module();
    if (!mod) return HRESULT_FROM_WIN32(GetLastError());
    using Fn = HRESULT(WINAPI*)(RO_INIT_TYPE);
    auto fn = reinterpret_cast<Fn>(reinterpret_cast<void*>(GetProcAddress(mod, "RoInitialize")));
    return fn ? fn(initType) : HRESULT_FROM_WIN32(GetLastError());
}

inline void winrt_uninitialize() {
    HMODULE mod = GetModuleHandleW(L"combase.dll");
    if (!mod) return;
    using Fn = void(WINAPI*)();
    auto fn = reinterpret_cast<Fn>(reinterpret_cast<void*>(GetProcAddress(mod, "RoUninitialize")));
    if (fn) fn();
}

inline HRESULT winrt_get_activation_factory(HSTRING classId, REFIID iid, void** factory) {
    HMODULE mod = get_combase_module();
    if (!mod) return HRESULT_FROM_WIN32(GetLastError());
    using Fn = HRESULT(WINAPI*)(HSTRING, REFIID, void**);
    auto fn = reinterpret_cast<Fn>(
        reinterpret_cast<void*>(GetProcAddress(mod, "RoGetActivationFactory")));
    return fn ? fn(classId, iid, factory) : HRESULT_FROM_WIN32(GetLastError());
}

inline HRESULT winrt_create_string(const wchar_t* text, UINT32 length, HSTRING* out) {
    HMODULE mod = get_combase_module();
    if (!mod) return HRESULT_FROM_WIN32(GetLastError());
    using Fn = HRESULT(WINAPI*)(LPCWSTR, UINT32, HSTRING*);
    auto fn = reinterpret_cast<Fn>(
        reinterpret_cast<void*>(GetProcAddress(mod, "WindowsCreateString")));
    return fn ? fn(text, length, out) : HRESULT_FROM_WIN32(GetLastError());
}

inline HRESULT winrt_delete_string(HSTRING str) {
    if (!str) return S_OK;
    HMODULE mod = GetModuleHandleW(L"combase.dll");
    if (!mod) return S_OK;
    using Fn = HRESULT(WINAPI*)(HSTRING);
    auto fn = reinterpret_cast<Fn>(
        reinterpret_cast<void*>(GetProcAddress(mod, "WindowsDeleteString")));
    return fn ? fn(str) : S_OK;
}

// CreateDirect3D11DeviceFromDXGIDevice loaded dynamically from d3d11.dll.
inline HRESULT create_direct3d_device_from_dxgi(IDXGIDevice* dxgiDevice, IDirect3DDevice** outDevice) {
    if (!dxgiDevice || !outDevice) return E_INVALIDARG;
    *outDevice = nullptr;

    HMODULE d3d11 = GetModuleHandleW(L"d3d11.dll");
    if (!d3d11) d3d11 = LoadLibraryW(L"d3d11.dll");
    if (!d3d11) return HRESULT_FROM_WIN32(GetLastError());

    using FnCreate = HRESULT(WINAPI*)(IDXGIDevice*, IInspectable**);
    auto fn = reinterpret_cast<FnCreate>(
        reinterpret_cast<void*>(GetProcAddress(d3d11, "CreateDirect3D11DeviceFromDXGIDevice")));
    if (!fn) return HRESULT_FROM_WIN32(GetLastError());

    IInspectable* insp = nullptr;
    HRESULT hr = fn(dxgiDevice, &insp);
    if (FAILED(hr) || !insp) return FAILED(hr) ? hr : E_FAIL;

    hr = insp->QueryInterface(IID_IDirect3DDevice, reinterpret_cast<void**>(outDevice));
    insp->Release();
    return hr;
}

}  // namespace kacha::wgc
