#include "capture.h"
#include "wgc_abi.h"

#include <d3d11.h>
#include <dxgi1_2.h>
#include <wincodec.h>
#include <winstring.h>

#include <cwchar>
#include <limits>

namespace kacha {

namespace {

using wgc::DirectXPixelFormat;
using wgc::IDirect3D11CaptureFrame;
using wgc::IDirect3D11CaptureFramePool;
using wgc::IDirect3D11CaptureFramePoolStatics2;
using wgc::IDirect3DDevice;
using wgc::IDirect3DDxgiInterfaceAccess;
using wgc::IDirect3DSurface;
using wgc::IGraphicsCaptureItem;
using wgc::IGraphicsCaptureItemInterop;
using wgc::IGraphicsCaptureSession;
using wgc::IGraphicsCaptureSession2;
using wgc::IGraphicsCaptureSession3;
using wgc::IID_IDirect3DDxgiInterfaceAccess;
using wgc::IID_IDirect3D11CaptureFramePoolStatics2;
using wgc::IID_IGraphicsCaptureItem;
using wgc::IID_IGraphicsCaptureItemInterop;
using wgc::IID_IGraphicsCaptureSession2;
using wgc::IID_IGraphicsCaptureSession3;
using wgc::SizeInt32;
using wgc::create_direct3d_device_from_dxgi;
using wgc::kClassDirect3D11CaptureFramePool;
using wgc::kClassGraphicsCaptureItem;
using wgc::safe_close_and_release;
using wgc::safe_release;
using wgc::winrt_create_string;
using wgc::winrt_delete_string;
using wgc::winrt_get_activation_factory;
using wgc::winrt_initialize;
using wgc::winrt_uninitialize;

double qpc_ms(LARGE_INTEGER start, LARGE_INTEGER end, LARGE_INTEGER freq) {
    if (freq.QuadPart <= 0) return 0.0;
    return (static_cast<double>(end.QuadPart - start.QuadPart) * 1000.0) /
           static_cast<double>(freq.QuadPart);
}

HRESULT make_hstring(const wchar_t* text, HSTRING* out) {
    if (!text || !out) return E_INVALIDARG;
    return winrt_create_string(text, static_cast<UINT32>(std::wcslen(text)), out);
}

bool is_path_sep(wchar_t ch) {
    return ch == L'\\' || ch == L'/';
}

bool directory_exists(const std::wstring& path) {
    DWORD attrs = GetFileAttributesW(path.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

bool create_directory_recursive(const std::wstring& dirPath) {
    if (dirPath.empty()) return true;
    if (directory_exists(dirPath)) return true;

    std::wstring current;
    current.reserve(dirPath.size());

    size_t i = 0;
    // Skip extended-length prefix \\?\ or UNC prefix \\server\share\ roots.
    if (dirPath.size() >= 4 && is_path_sep(dirPath[0]) && is_path_sep(dirPath[1]) &&
        dirPath[2] == L'?' && is_path_sep(dirPath[3])) {
        current = dirPath.substr(0, 4);
        i = 4;
    } else if (dirPath.size() >= 2 && is_path_sep(dirPath[0]) && is_path_sep(dirPath[1])) {
        // UNC path: \\server\share\...
        current = dirPath.substr(0, 2);
        i = 2;
        int sepCount = 0;
        while (i < dirPath.size() && sepCount < 2) {
            if (is_path_sep(dirPath[i])) ++sepCount;
            current.push_back(dirPath[i++]);
        }
    }

    // Drive letter root like C:\ or C:/
    if (i + 1 < dirPath.size() && dirPath[i + 1] == L':') {
        current.push_back(dirPath[i++]);
        current.push_back(dirPath[i++]);
        if (i < dirPath.size() && is_path_sep(dirPath[i])) {
            current.push_back(dirPath[i++]);
        }
    }

    for (; i < dirPath.size(); ++i) {
        wchar_t ch = dirPath[i];
        current.push_back(ch);
        if (is_path_sep(ch)) {
            if (!directory_exists(current)) {
                if (!CreateDirectoryW(current.c_str(), nullptr)) {
                    DWORD err = GetLastError();
                    if (err != ERROR_ALREADY_EXISTS || !directory_exists(current)) {
                        return false;
                    }
                }
            }
        }
    }

    if (!directory_exists(current)) {
        if (!CreateDirectoryW(current.c_str(), nullptr)) {
            DWORD err = GetLastError();
            if (err != ERROR_ALREADY_EXISTS || !directory_exists(current)) {
                return false;
            }
        }
    }

    return true;
}

CaptureResult capture_item_to_png(
    HWND targetHwnd,
    HMONITOR targetMonitor,
    const std::wstring& outPath,
    const CaptureOptions& opt) {
    CaptureResult result;
    result.hwnd = targetHwnd;
    result.monitor = targetMonitor;

    if (targetHwnd) {
        if (!IsWindow(targetHwnd)) {
            result.status = CaptureStatus::NoTarget;
            result.hr = HRESULT_FROM_WIN32(ERROR_INVALID_WINDOW_HANDLE);
            return result;
        }
        result.processExe = get_process_exe_name(targetHwnd);
        result.windowTitle = get_window_title(targetHwnd);
    } else if (!targetMonitor) {
        result.status = CaptureStatus::NoTarget;
        result.hr = E_INVALIDARG;
        return result;
    }

    if (outPath.empty()) {
        result.status = CaptureStatus::SaveFailed;
        result.hr = E_INVALIDARG;
        return result;
    }

    LARGE_INTEGER freq{};
    QueryPerformanceFrequency(&freq);
    LARGE_INTEGER t0{}, tFrame{}, tReadback{}, tEncoded{};
    QueryPerformanceCounter(&t0);

    HRESULT hr = winrt_initialize(RO_INIT_MULTITHREADED);
    bool winrtInit = SUCCEEDED(hr);
    if (FAILED(hr) && hr != RPC_E_CHANGED_MODE) {
        result.status = CaptureStatus::WgcInitFailed;
        result.hr = hr;
        return result;
    }

    ID3D11Device* d3dDevice = nullptr;
    ID3D11DeviceContext* d3dContext = nullptr;
    IDXGIDevice* dxgiDevice = nullptr;
    IDirect3DDevice* winrtDevice = nullptr;
    IGraphicsCaptureItemInterop* itemInterop = nullptr;
    IGraphicsCaptureItem* item = nullptr;
    IDirect3D11CaptureFramePoolStatics2* poolStatics = nullptr;
    IDirect3D11CaptureFramePool* framePool = nullptr;
    IGraphicsCaptureSession* session = nullptr;
    IDirect3D11CaptureFrame* frame = nullptr;
    IDirect3DSurface* surface = nullptr;
    IDirect3DDxgiInterfaceAccess* access = nullptr;
    ID3D11Texture2D* frameTex = nullptr;
    ID3D11Texture2D* stagingTex = nullptr;

    HSTRING itemClass = nullptr;
    HSTRING poolClass = nullptr;
    D3D11_MAPPED_SUBRESOURCE mapped{};
    bool isMapped = false;

    do {
        D3D_FEATURE_LEVEL featureLevel{};
        hr = D3D11CreateDevice(
            nullptr,
            D3D_DRIVER_TYPE_HARDWARE,
            nullptr,
            D3D11_CREATE_DEVICE_BGRA_SUPPORT,
            nullptr,
            0,
            D3D11_SDK_VERSION,
            &d3dDevice,
            &featureLevel,
            &d3dContext);
        if (FAILED(hr) || !d3dDevice || !d3dContext) {
            result.status = CaptureStatus::WgcInitFailed;
            result.hr = FAILED(hr) ? hr : E_FAIL;
            break;
        }

        hr = d3dDevice->QueryInterface(IID_IDXGIDevice, reinterpret_cast<void**>(&dxgiDevice));
        if (FAILED(hr) || !dxgiDevice) {
            result.status = CaptureStatus::WgcInitFailed;
            result.hr = FAILED(hr) ? hr : E_FAIL;
            break;
        }

        hr = create_direct3d_device_from_dxgi(dxgiDevice, &winrtDevice);
        if (FAILED(hr) || !winrtDevice) {
            result.status = CaptureStatus::WgcInitFailed;
            result.hr = FAILED(hr) ? hr : E_FAIL;
            break;
        }

        hr = make_hstring(kClassGraphicsCaptureItem, &itemClass);
        if (FAILED(hr)) {
            result.status = CaptureStatus::WgcInitFailed;
            result.hr = hr;
            break;
        }

        hr = winrt_get_activation_factory(
            itemClass,
            IID_IGraphicsCaptureItemInterop,
            reinterpret_cast<void**>(&itemInterop));
        if (FAILED(hr) || !itemInterop) {
            result.status = CaptureStatus::WgcInitFailed;
            result.hr = FAILED(hr) ? hr : E_FAIL;
            break;
        }

        if (targetHwnd) {
            hr = itemInterop->CreateForWindow(
                targetHwnd, IID_IGraphicsCaptureItem, reinterpret_cast<void**>(&item));
        } else {
            hr = itemInterop->CreateForMonitor(
                targetMonitor, IID_IGraphicsCaptureItem, reinterpret_cast<void**>(&item));
        }
        if (FAILED(hr) || !item) {
            result.status = CaptureStatus::CaptureFailed;
            result.hr = FAILED(hr) ? hr : E_FAIL;
            break;
        }

        SizeInt32 itemSize{0, 0};
        hr = item->get_Size(&itemSize);
        if (FAILED(hr) || itemSize.Width <= 0 || itemSize.Height <= 0) {
            result.status = CaptureStatus::CaptureFailed;
            result.hr = FAILED(hr) ? hr : E_FAIL;
            break;
        }

        hr = make_hstring(kClassDirect3D11CaptureFramePool, &poolClass);
        if (FAILED(hr)) {
            result.status = CaptureStatus::WgcInitFailed;
            result.hr = hr;
            break;
        }

        hr = winrt_get_activation_factory(
            poolClass,
            IID_IDirect3D11CaptureFramePoolStatics2,
            reinterpret_cast<void**>(&poolStatics));
        if (FAILED(hr) || !poolStatics) {
            result.status = CaptureStatus::WgcInitFailed;
            result.hr = FAILED(hr) ? hr : E_FAIL;
            break;
        }

        hr = poolStatics->CreateFreeThreaded(
            winrtDevice,
            DirectXPixelFormat::B8G8R8A8UIntNormalized,
            2,
            itemSize,
            &framePool);
        if (FAILED(hr) || !framePool) {
            result.status = CaptureStatus::CaptureFailed;
            result.hr = FAILED(hr) ? hr : E_FAIL;
            break;
        }

        hr = framePool->CreateCaptureSession(item, &session);
        if (FAILED(hr) || !session) {
            result.status = CaptureStatus::CaptureFailed;
            result.hr = FAILED(hr) ? hr : E_FAIL;
            break;
        }

        if (!opt.includeCursor) {
            IGraphicsCaptureSession2* s2 = nullptr;
            if (SUCCEEDED(session->QueryInterface(
                    IID_IGraphicsCaptureSession2, reinterpret_cast<void**>(&s2))) &&
                s2) {
                if (SUCCEEDED(s2->put_IsCursorCaptureEnabled(FALSE))) {
                    result.cursorHidden = true;
                }
                s2->Release();
            }
        }

        IGraphicsCaptureSession3* s3 = nullptr;
        if (SUCCEEDED(session->QueryInterface(
                IID_IGraphicsCaptureSession3, reinterpret_cast<void**>(&s3))) &&
            s3) {
            if (SUCCEEDED(s3->put_IsBorderRequired(FALSE))) {
                result.borderHidden = true;
            }
            s3->Release();
        }

        hr = session->StartCapture();
        if (FAILED(hr)) {
            result.status = CaptureStatus::CaptureFailed;
            result.hr = hr;
            break;
        }

        DWORD timeoutMs = opt.timeoutMs > 0 ? opt.timeoutMs : 3000;
        ULONGLONG startTick = GetTickCount64();
        SizeInt32 contentSize{0, 0};
        while (GetTickCount64() - startTick < static_cast<ULONGLONG>(timeoutMs)) {
            IDirect3D11CaptureFrame* candidate = nullptr;
            HRESULT tryHr = framePool->TryGetNextFrame(&candidate);
            if (SUCCEEDED(tryHr) && candidate) {
                SizeInt32 sz{0, 0};
                if (SUCCEEDED(candidate->get_ContentSize(&sz)) && sz.Width > 0 && sz.Height > 0) {
                    frame = candidate;
                    contentSize = sz;
                    break;
                }
                safe_close_and_release(candidate);
            }
            Sleep(5);
        }

        QueryPerformanceCounter(&tFrame);
        result.frameMs = qpc_ms(t0, tFrame, freq);

        if (!frame) {
            result.status = CaptureStatus::Timeout;
            result.hr = HRESULT_FROM_WIN32(WAIT_TIMEOUT);
            break;
        }

        hr = frame->get_Surface(&surface);
        if (FAILED(hr) || !surface) {
            result.status = CaptureStatus::CaptureFailed;
            result.hr = FAILED(hr) ? hr : E_FAIL;
            break;
        }

        hr = surface->QueryInterface(
            IID_IDirect3DDxgiInterfaceAccess, reinterpret_cast<void**>(&access));
        if (FAILED(hr) || !access) {
            result.status = CaptureStatus::CaptureFailed;
            result.hr = FAILED(hr) ? hr : E_FAIL;
            break;
        }

        hr = access->GetInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&frameTex));
        if (FAILED(hr) || !frameTex) {
            result.status = CaptureStatus::CaptureFailed;
            result.hr = FAILED(hr) ? hr : E_FAIL;
            break;
        }

        D3D11_TEXTURE2D_DESC frameDesc{};
        frameTex->GetDesc(&frameDesc);

        UINT availW = static_cast<UINT>(contentSize.Width);
        UINT availH = static_cast<UINT>(contentSize.Height);
        if (availW > frameDesc.Width) availW = frameDesc.Width;
        if (availH > frameDesc.Height) availH = frameDesc.Height;

        UINT srcLeft = 0;
        UINT srcTop = 0;
        UINT srcRight = availW;
        UINT srcBottom = availH;

        if (opt.hasCrop) {
            LONG cl = opt.cropRect.left;
            LONG ct = opt.cropRect.top;
            LONG cr = opt.cropRect.right;
            LONG cb = opt.cropRect.bottom;
            LONG maxW = static_cast<LONG>(availW);
            LONG maxH = static_cast<LONG>(availH);

            if (cl < 0) cl = 0;
            if (ct < 0) ct = 0;
            if (cr > maxW) cr = maxW;
            if (cb > maxH) cb = maxH;

            if (cr <= cl || cb <= ct) {
                result.status = CaptureStatus::CaptureFailed;
                result.hr = E_INVALIDARG;
                break;
            }

            srcLeft = static_cast<UINT>(cl);
            srcTop = static_cast<UINT>(ct);
            srcRight = static_cast<UINT>(cr);
            srcBottom = static_cast<UINT>(cb);
        }

        UINT cropW = srcRight - srcLeft;
        UINT cropH = srcBottom - srcTop;

        D3D11_TEXTURE2D_DESC stagingDesc{};
        stagingDesc.Width = cropW;
        stagingDesc.Height = cropH;
        stagingDesc.MipLevels = 1;
        stagingDesc.ArraySize = 1;
        stagingDesc.Format = frameDesc.Format;
        stagingDesc.SampleDesc.Count = 1;
        stagingDesc.Usage = D3D11_USAGE_STAGING;
        stagingDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;

        hr = d3dDevice->CreateTexture2D(&stagingDesc, nullptr, &stagingTex);
        if (FAILED(hr) || !stagingTex) {
            result.status = CaptureStatus::CaptureFailed;
            result.hr = FAILED(hr) ? hr : E_FAIL;
            break;
        }

        D3D11_BOX srcBox{srcLeft, srcTop, 0, srcRight, srcBottom, 1};
        d3dContext->CopySubresourceRegion(stagingTex, 0, 0, 0, 0, frameTex, 0, &srcBox);
        d3dContext->Flush();

        hr = d3dContext->Map(stagingTex, 0, D3D11_MAP_READ, 0, &mapped);
        if (FAILED(hr) || !mapped.pData) {
            result.status = CaptureStatus::CaptureFailed;
            result.hr = FAILED(hr) ? hr : E_FAIL;
            break;
        }
        isMapped = true;
        QueryPerformanceCounter(&tReadback);
        result.readbackMs = qpc_ms(tFrame, tReadback, freq);

        if (!ensure_parent_directory(outPath)) {
            DWORD err = GetLastError();
            result.status = CaptureStatus::SaveFailed;
            result.hr = err != 0 ? HRESULT_FROM_WIN32(err) : E_FAIL;
            break;
        }

        hr = save_bgra_to_png(
            outPath,
            static_cast<const uint8_t*>(mapped.pData),
            cropW,
            cropH,
            mapped.RowPitch);
        QueryPerformanceCounter(&tEncoded);
        result.encodeMs = qpc_ms(tReadback, tEncoded, freq);

        if (FAILED(hr)) {
            result.status = CaptureStatus::SaveFailed;
            result.hr = hr;
            break;
        }

        result.status = CaptureStatus::Ok;
        result.hr = S_OK;
        result.savedPath = outPath;
        result.width = cropW;
        result.height = cropH;
    } while (false);

    if (isMapped && d3dContext && stagingTex) {
        d3dContext->Unmap(stagingTex, 0);
    }
    safe_release(stagingTex);
    safe_release(frameTex);
    safe_release(access);
    safe_release(surface);
    safe_close_and_release(frame);
    safe_close_and_release(session);
    safe_close_and_release(framePool);
    safe_release(poolStatics);
    safe_release(item);
    safe_release(itemInterop);
    safe_close_and_release(winrtDevice);
    safe_release(dxgiDevice);
    safe_release(d3dContext);
    safe_release(d3dDevice);
    if (poolClass) winrt_delete_string(poolClass);
    if (itemClass) winrt_delete_string(itemClass);
    if (winrtInit) winrt_uninitialize();

    return result;
}

}  // namespace

std::wstring get_process_exe_name(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return L"";

    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (!pid) return L"";

    HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!proc) return L"";

    wchar_t path[1024] = {};
    DWORD size = static_cast<DWORD>(sizeof(path) / sizeof(path[0]));
    std::wstring name;
    if (QueryFullProcessImageNameW(proc, 0, path, &size)) {
        const wchar_t* slash = std::wcsrchr(path, L'\\');
        name = slash ? (slash + 1) : path;
    }
    CloseHandle(proc);
    return name;
}

std::wstring get_window_title(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return L"";

    int len = GetWindowTextLengthW(hwnd);
    if (len <= 0) return L"";

    std::wstring title(static_cast<size_t>(len) + 1, L'\0');
    int copied = GetWindowTextW(hwnd, title.data(), len + 1);
    title.resize(copied > 0 ? static_cast<size_t>(copied) : 0);
    return title;
}

CaptureResult capture_window_to_png(
    HWND hwnd,
    const std::wstring& outPath,
    const CaptureOptions& opt) {
    if (!hwnd || !IsWindow(hwnd)) {
        CaptureResult res;
        res.status = CaptureStatus::NoTarget;
        res.hr = HRESULT_FROM_WIN32(ERROR_INVALID_WINDOW_HANDLE);
        return res;
    }
    return capture_item_to_png(hwnd, nullptr, outPath, opt);
}

CaptureResult capture_monitor_to_png(
    HMONITOR monitor,
    const std::wstring& outPath,
    const CaptureOptions& opt) {
    if (!monitor) {
        CaptureResult res;
        res.status = CaptureStatus::NoTarget;
        res.hr = E_INVALIDARG;
        return res;
    }
    return capture_item_to_png(nullptr, monitor, outPath, opt);
}

CaptureResult capture_foreground_window_to_png(
    const std::wstring& outPath,
    const CaptureOptions& opt) {
    HWND fg = GetForegroundWindow();
    if (!fg || !IsWindow(fg)) {
        CaptureResult res;
        res.status = CaptureStatus::NoTarget;
        res.hr = HRESULT_FROM_WIN32(ERROR_INVALID_WINDOW_HANDLE);
        return res;
    }
    return capture_item_to_png(fg, nullptr, outPath, opt);
}

CaptureResult capture_monitor_from_point_to_png(
    POINT pt,
    const std::wstring& outPath,
    const CaptureOptions& opt) {
    HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    if (!mon) {
        CaptureResult res;
        res.status = CaptureStatus::NoTarget;
        res.hr = E_FAIL;
        return res;
    }
    return capture_item_to_png(nullptr, mon, outPath, opt);
}

bool ensure_parent_directory(const std::wstring& filePath) {
    if (filePath.empty()) return false;

    size_t lastSep = filePath.find_last_of(L"\\/");
    if (lastSep == std::wstring::npos) {
        return true;
    }

    std::wstring dir = filePath.substr(0, lastSep);
    while (dir.size() > 1 && is_path_sep(dir.back())) {
        if (dir.size() == 3 && dir[1] == L':') {
            break;
        }
        dir.pop_back();
    }

    if (dir.empty()) return true;
    if (dir.size() == 2 && dir[1] == L':') {
        dir.push_back(L'\\');
    }

    return create_directory_recursive(dir);
}

HRESULT save_bgra_to_png(
    const std::wstring& path,
    const uint8_t* pixels,
    UINT width,
    UINT height,
    UINT rowPitch) {
    if (path.empty() || !pixels || width == 0 || height == 0 || rowPitch < width * 4) {
        return E_INVALIDARG;
    }

    UINT64 bufferSize64 = static_cast<UINT64>(rowPitch) * static_cast<UINT64>(height);
    if (bufferSize64 > static_cast<UINT64>(std::numeric_limits<UINT>::max())) {
        return E_INVALIDARG;
    }

    if (!ensure_parent_directory(path)) {
        DWORD err = GetLastError();
        return err != 0 ? HRESULT_FROM_WIN32(err) : E_FAIL;
    }

    HRESULT coHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool coInit = SUCCEEDED(coHr);
    if (FAILED(coHr) && coHr != RPC_E_CHANGED_MODE) {
        return coHr;
    }

    IWICImagingFactory* factory = nullptr;
    IWICStream* stream = nullptr;
    IWICBitmapEncoder* encoder = nullptr;
    IWICBitmapFrameEncode* frame = nullptr;
    IPropertyBag2* props = nullptr;

    HRESULT hr = CoCreateInstance(
        CLSID_WICImagingFactory,
        nullptr,
        CLSCTX_INPROC_SERVER,
        IID_IWICImagingFactory,
        reinterpret_cast<void**>(&factory));
    if (SUCCEEDED(hr) && factory) {
        hr = factory->CreateStream(&stream);
        if (SUCCEEDED(hr) && stream) {
            hr = stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE);
        }
        if (SUCCEEDED(hr)) {
            hr = factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder);
        }
        if (SUCCEEDED(hr) && encoder) {
            hr = encoder->Initialize(stream, WICBitmapEncoderNoCache);
        }
        if (SUCCEEDED(hr)) {
            hr = encoder->CreateNewFrame(&frame, &props);
        }
        if (SUCCEEDED(hr) && frame) {
            hr = frame->Initialize(props);
        }
        if (SUCCEEDED(hr)) {
            hr = frame->SetSize(width, height);
        }

        WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
        if (SUCCEEDED(hr)) {
            hr = frame->SetPixelFormat(&format);
        }
        if (SUCCEEDED(hr)) {
            hr = frame->WritePixels(
                height,
                rowPitch,
                static_cast<UINT>(bufferSize64),
                const_cast<BYTE*>(pixels));
        }
        if (SUCCEEDED(hr)) {
            hr = frame->Commit();
        }
        if (SUCCEEDED(hr)) {
            hr = encoder->Commit();
        }
    } else if (SUCCEEDED(hr)) {
        hr = E_FAIL;
    }

    safe_release(props);
    safe_release(frame);
    safe_release(encoder);
    safe_release(stream);
    safe_release(factory);
    if (coInit) CoUninitialize();

    return hr;
}

}  // namespace kacha
