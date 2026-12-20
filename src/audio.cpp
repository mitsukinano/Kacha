#include "audio.h"
#include "resource_ids.h"

#include <mmsystem.h>
#include <shlobj.h>
#include <wincodec.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <mutex>
#include <vector>

namespace kacha {
namespace {

constexpr DWORD kMaxWavBytes = 16u * 1024u * 1024u;
constexpr size_t kMaxDibBytes = 256u * 1024u * 1024u;
constexpr int kClipboardRetries = 5;
constexpr DWORD kClipboardRetryDelayMs = 10;

template <typename T>
class ScopedComPtr {
public:
    ScopedComPtr() = default;
    ~ScopedComPtr() { reset(); }

    ScopedComPtr(const ScopedComPtr&) = delete;
    ScopedComPtr& operator=(const ScopedComPtr&) = delete;

    T* get() const { return ptr_; }
    T** put() {
        reset();
        return &ptr_;
    }
    T* operator->() const { return ptr_; }
    explicit operator bool() const { return ptr_ != nullptr; }

    void reset() {
        if (ptr_ != nullptr) {
            ptr_->Release();
            ptr_ = nullptr;
        }
    }

private:
    T* ptr_ = nullptr;
};

class ScopedHandle {
public:
    explicit ScopedHandle(HANDLE h) : handle_(h) {}
    ~ScopedHandle() {
        if (handle_ != INVALID_HANDLE_VALUE && handle_ != nullptr) {
            CloseHandle(handle_);
        }
    }

    ScopedHandle(const ScopedHandle&) = delete;
    ScopedHandle& operator=(const ScopedHandle&) = delete;

    HANDLE get() const { return handle_; }
    explicit operator bool() const {
        return handle_ != INVALID_HANDLE_VALUE && handle_ != nullptr;
    }

private:
    HANDLE handle_ = INVALID_HANDLE_VALUE;
};

class ScopedCoInit {
public:
    ScopedCoInit() {
        hr_ = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        shouldUninit_ = SUCCEEDED(hr_);
    }
    ~ScopedCoInit() {
        if (shouldUninit_) {
            CoUninitialize();
        }
    }

    ScopedCoInit(const ScopedCoInit&) = delete;
    ScopedCoInit& operator=(const ScopedCoInit&) = delete;

    bool ok() const { return SUCCEEDED(hr_) || hr_ == RPC_E_CHANGED_MODE; }

private:
    HRESULT hr_ = E_FAIL;
    bool shouldUninit_ = false;
};

class ScopedClipboard {
public:
    explicit ScopedClipboard(HWND owner) {
        for (int attempt = 0; attempt < kClipboardRetries; ++attempt) {
            if (OpenClipboard(owner)) {
                open_ = true;
                break;
            }
            if (attempt + 1 < kClipboardRetries) {
                Sleep(kClipboardRetryDelayMs);
            }
        }
    }
    ~ScopedClipboard() {
        if (open_) {
            CloseClipboard();
        }
    }

    ScopedClipboard(const ScopedClipboard&) = delete;
    ScopedClipboard& operator=(const ScopedClipboard&) = delete;

    bool is_open() const { return open_; }

private:
    bool open_ = false;
};

uint16_t read_u16_le(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) |
           static_cast<uint16_t>(static_cast<uint16_t>(p[1]) << 8);
}

int16_t read_i16_le(const uint8_t* p) {
    return static_cast<int16_t>(read_u16_le(p));
}

uint32_t read_u32_le(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

void write_u16_le(uint8_t* p, uint16_t v) {
    p[0] = static_cast<uint8_t>(v & 0xFFu);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
}

void write_i16_le(uint8_t* p, int16_t v) {
    write_u16_le(p, static_cast<uint16_t>(v));
}

void write_u32_le(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>(v & 0xFFu);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    p[2] = static_cast<uint8_t>((v >> 16) & 0xFFu);
    p[3] = static_cast<uint8_t>((v >> 24) & 0xFFu);
}

bool load_and_scale_pcm_wav(const std::wstring& path, int volumePercent, std::vector<uint8_t>& out) {
    if (path.empty()) {
        return false;
    }

    ScopedHandle file(CreateFileW(
        path.c_str(),
        GENERIC_READ,
        FILE_SHARE_READ,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        nullptr));
    if (!file) {
        return false;
    }

    LARGE_INTEGER fileSize{};
    if (!GetFileSizeEx(file.get(), &fileSize)) {
        return false;
    }
    if (fileSize.QuadPart < 44 || fileSize.QuadPart > static_cast<LONGLONG>(kMaxWavBytes)) {
        return false;
    }

    const DWORD totalBytes = static_cast<DWORD>(fileSize.QuadPart);
    std::vector<uint8_t> buf(totalBytes);
    DWORD bytesRead = 0;
    if (!ReadFile(file.get(), buf.data(), totalBytes, &bytesRead, nullptr) || bytesRead != totalBytes) {
        return false;
    }

    if (std::memcmp(buf.data(), "RIFF", 4) != 0 || std::memcmp(buf.data() + 8, "WAVE", 4) != 0) {
        return false;
    }

    bool foundFmt = false;
    bool foundData = false;
    uint16_t audioFormat = 0;
    uint16_t bitsPerSample = 0;
    size_t dataOffset = 0;
    size_t dataSize = 0;

    size_t offset = 12;
    while (offset + 8 <= buf.size()) {
        const uint8_t* chunkHeader = buf.data() + offset;
        const uint32_t chunkSize = read_u32_le(chunkHeader + 4);
        const size_t payloadOffset = offset + 8;
        if (chunkSize > buf.size() - payloadOffset) {
            return false;
        }

        if (std::memcmp(chunkHeader, "fmt ", 4) == 0 && chunkSize >= 16) {
            audioFormat = read_u16_le(buf.data() + payloadOffset);
            bitsPerSample = read_u16_le(buf.data() + payloadOffset + 14);
            foundFmt = true;
        } else if (std::memcmp(chunkHeader, "data", 4) == 0) {
            dataOffset = payloadOffset;
            dataSize = chunkSize;
            foundData = true;
        }

        const size_t paddedSize = static_cast<size_t>(chunkSize) + (chunkSize & 1u);
        if (paddedSize > buf.size() - payloadOffset) {
            break;
        }
        offset = payloadOffset + paddedSize;
    }

    if (!foundFmt || !foundData || audioFormat != 1 || dataSize == 0) {
        return false;
    }
    if (bitsPerSample != 8 && bitsPerSample != 16) {
        return false;
    }

    const float scale = static_cast<float>(volumePercent) / 100.0f;
    uint8_t* data = buf.data() + dataOffset;

    if (bitsPerSample == 8) {
        for (size_t i = 0; i < dataSize; ++i) {
            const int centered = static_cast<int>(data[i]) - 128;
            const int scaled = 128 + static_cast<int>(std::lround(static_cast<float>(centered) * scale));
            data[i] = static_cast<uint8_t>(std::clamp(scaled, 0, 255));
        }
    } else {
        const size_t sampleCount = dataSize / 2;
        for (size_t i = 0; i < sampleCount; ++i) {
            const int16_t sample = read_i16_le(data + i * 2);
            const int scaled = static_cast<int>(std::lround(static_cast<float>(sample) * scale));
            write_i16_le(data + i * 2, static_cast<int16_t>(std::clamp(scaled, -32768, 32767)));
        }
    }

    out.swap(buf);
    return true;
}

void build_shutter_click_wav(int volumePercent, std::vector<uint8_t>& out) {
    constexpr uint32_t kSampleRate = 44100;
    constexpr uint16_t kChannels = 1;
    constexpr uint16_t kBitsPerSample = 16;
    constexpr uint32_t kBlockAlign = kChannels * (kBitsPerSample / 8);
    constexpr uint32_t kByteRate = kSampleRate * kBlockAlign;
    constexpr size_t kNumSamples = (kSampleRate * 80) / 1000; // 80 ms dual-click shutter
    constexpr uint32_t kDataSize = static_cast<uint32_t>(kNumSamples * kBlockAlign);
    constexpr uint32_t kRiffSize = 36u + kDataSize;
    constexpr double kPi = 3.14159265358979323846;

    std::vector<uint8_t> wav(44u + kDataSize, 0);
    std::memcpy(wav.data(), "RIFF", 4);
    write_u32_le(wav.data() + 4, kRiffSize);
    std::memcpy(wav.data() + 8, "WAVE", 4);

    std::memcpy(wav.data() + 12, "fmt ", 4);
    write_u32_le(wav.data() + 16, 16u);
    write_u16_le(wav.data() + 20, 1u); // PCM
    write_u16_le(wav.data() + 22, kChannels);
    write_u32_le(wav.data() + 24, kSampleRate);
    write_u32_le(wav.data() + 28, kByteRate);
    write_u16_le(wav.data() + 32, static_cast<uint16_t>(kBlockAlign));
    write_u16_le(wav.data() + 34, kBitsPerSample);

    std::memcpy(wav.data() + 36, "data", 4);
    write_u32_le(wav.data() + 40, kDataSize);

    const double volume = static_cast<double>(volumePercent) / 100.0;
    uint32_t rng = 0x5A17C3E9u;
    auto next_noise = [&rng]() -> double {
        rng ^= rng << 13;
        rng ^= rng >> 17;
        rng ^= rng << 5;
        return (static_cast<double>(rng & 0xFFFFu) / 32767.5) - 1.0;
    };

    double lastNoise = 0.0;
    uint8_t* pcm = wav.data() + 44;

    for (size_t i = 0; i < kNumSamples; ++i) {
        const double t = static_cast<double>(i) / static_cast<double>(kSampleRate);
        const double rawNoise = next_noise();
        const double hpNoise = rawNoise - 0.65 * lastNoise;
        lastNoise = rawNoise;

        double s = 0.0;

        // First curtain transient (0 ms .. 24 ms).
        if (t < 0.024) {
            const double env = std::exp(-t / 0.0042);
            const double tone = std::sin(2.0 * kPi * 1950.0 * t);
            s += env * (0.55 * hpNoise + 0.45 * tone);
        }

        // Second curtain snap (38 ms .. 72 ms).
        if (t >= 0.038 && t < 0.072) {
            const double t2 = t - 0.038;
            const double env = std::exp(-t2 / 0.0052);
            const double tone = std::sin(2.0 * kPi * 1280.0 * t2);
            s += 0.72 * env * (0.50 * hpNoise + 0.50 * tone);
        }

        const int sample = static_cast<int>(std::lround(s * 24000.0 * volume));
        write_i16_le(pcm + i * 2, static_cast<int16_t>(std::clamp(sample, -32767, 32767)));
    }

    out.swap(wav);
}

std::mutex& shutter_mutex() {
    static std::mutex m;
    return m;
}

std::vector<uint8_t>& active_wav_buffer() {
    static std::vector<uint8_t> buf;
    return buf;
}

} // namespace

bool scale_pcm_wav_buffer(std::vector<uint8_t>& buf, int volumePercent) {
    if (buf.size() < 44) return false;
    if (std::memcmp(buf.data(), "RIFF", 4) != 0 || std::memcmp(buf.data() + 8, "WAVE", 4) != 0) {
        return false;
    }

    bool foundFmt = false;
    bool foundData = false;
    uint16_t audioFormat = 0;
    uint16_t bitsPerSample = 0;
    size_t dataOffset = 0;
    size_t dataSize = 0;

    size_t offset = 12;
    while (offset + 8 <= buf.size()) {
        const uint8_t* chunkHeader = buf.data() + offset;
        const uint32_t chunkSize = read_u32_le(chunkHeader + 4);
        const size_t payloadOffset = offset + 8;
        if (chunkSize > buf.size() - payloadOffset) {
            return false;
        }

        if (std::memcmp(chunkHeader, "fmt ", 4) == 0 && chunkSize >= 16) {
            audioFormat = read_u16_le(buf.data() + payloadOffset);
            bitsPerSample = read_u16_le(buf.data() + payloadOffset + 14);
            foundFmt = true;
        } else if (std::memcmp(chunkHeader, "data", 4) == 0) {
            dataOffset = payloadOffset;
            dataSize = chunkSize;
            foundData = true;
        }

        const size_t paddedSize = static_cast<size_t>(chunkSize) + (chunkSize & 1u);
        if (paddedSize > buf.size() - payloadOffset) {
            break;
        }
        offset = payloadOffset + paddedSize;
    }

    if (!foundFmt || !foundData || audioFormat != 1 || dataSize == 0) {
        return false;
    }
    if (bitsPerSample != 8 && bitsPerSample != 16) {
        return false;
    }

    const float scale = static_cast<float>(volumePercent) / 100.0f;
    uint8_t* data = buf.data() + dataOffset;

    if (bitsPerSample == 8) {
        for (size_t i = 0; i < dataSize; ++i) {
            const int centered = static_cast<int>(data[i]) - 128;
            const int scaled = 128 + static_cast<int>(std::lround(static_cast<float>(centered) * scale));
            data[i] = static_cast<uint8_t>(std::clamp(scaled, 0, 255));
        }
    } else {
        const size_t sampleCount = dataSize / 2;
        for (size_t i = 0; i < sampleCount; ++i) {
            const int16_t sample = read_i16_le(data + i * 2);
            const int scaled = static_cast<int>(std::lround(static_cast<float>(sample) * scale));
            write_i16_le(data + i * 2, static_cast<int16_t>(std::clamp(scaled, -32768, 32767)));
        }
    }

    return true;
}

bool load_embedded_default_wav(int volumePercent, std::vector<uint8_t>& out) {
    HMODULE mod = GetModuleHandleW(nullptr);
    HRSRC res = FindResourceW(mod, MAKEINTRESOURCEW(IDR_DEFAULT_SHUTTER), RT_RCDATA);
    if (!res) return false;
    HGLOBAL loaded = LoadResource(mod, res);
    if (!loaded) return false;
    const DWORD size = SizeofResource(mod, res);
    const void* data = LockResource(loaded);
    if (!data || size < 44 || size > kMaxWavBytes) return false;

    std::vector<uint8_t> buf(static_cast<size_t>(size));
    std::memcpy(buf.data(), data, buf.size());
    if (!scale_pcm_wav_buffer(buf, volumePercent)) {
        // Non-PCM or unscaled WAV fallback: play raw bytes directly.
        std::memcpy(buf.data(), data, buf.size());
    }
    out.swap(buf);
    return true;
}

bool play_shutter_sound(const std::wstring& wavPath, int volumePercent, bool enabled) {
    if (!enabled || volumePercent <= 0) {
        return true;
    }

    const int clampedVol = std::clamp(volumePercent, 1, 100);
    std::vector<uint8_t> nextWav;
    if (!load_and_scale_pcm_wav(wavPath, clampedVol, nextWav)) {
        if (!load_embedded_default_wav(clampedVol, nextWav)) {
            build_shutter_click_wav(clampedVol, nextWav);
        }
    }

    std::lock_guard<std::mutex> lock(shutter_mutex());
    PlaySoundW(nullptr, nullptr, 0);

    std::vector<uint8_t>& active = active_wav_buffer();
    active.swap(nextWav);

    const BOOL ok = PlaySoundW(
        reinterpret_cast<LPCWSTR>(active.data()),
        nullptr,
        SND_MEMORY | SND_ASYNC | SND_NODEFAULT);
    return ok != FALSE;
}

bool copy_bgra_to_clipboard(HWND owner, const uint8_t* bgra, UINT width, UINT height, UINT rowPitch) {
    if (bgra == nullptr || width == 0 || height == 0) {
        return false;
    }

    if (width > static_cast<UINT>(std::numeric_limits<LONG>::max()) / 4u ||
        height > static_cast<UINT>(std::numeric_limits<LONG>::max())) {
        return false;
    }
    const size_t dstStride = static_cast<size_t>(width) * 4u;
    if (static_cast<size_t>(rowPitch) < dstStride) {
        return false;
    }

    if (height > (kMaxDibBytes / dstStride)) {
        return false;
    }
    const size_t imageBytes = dstStride * static_cast<size_t>(height);
    if (imageBytes > (std::numeric_limits<size_t>::max() - sizeof(BITMAPINFOHEADER))) {
        return false;
    }
    const size_t totalBytes = sizeof(BITMAPINFOHEADER) + imageBytes;

    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, totalBytes);
    if (hMem == nullptr) {
        return false;
    }

    void* locked = GlobalLock(hMem);
    if (locked == nullptr) {
        GlobalFree(hMem);
        return false;
    }

    auto* dst = static_cast<uint8_t*>(locked);
    std::memset(dst, 0, sizeof(BITMAPINFOHEADER));
    auto* bih = reinterpret_cast<BITMAPINFOHEADER*>(dst);
    bih->biSize = sizeof(BITMAPINFOHEADER);
    bih->biWidth = static_cast<LONG>(width);
    bih->biHeight = static_cast<LONG>(height); // bottom-up DIB for maximum app compatibility
    bih->biPlanes = 1;
    bih->biBitCount = 32;
    bih->biCompression = BI_RGB;
    bih->biSizeImage = static_cast<DWORD>(imageBytes);

    uint8_t* dstPixels = dst + sizeof(BITMAPINFOHEADER);
    for (UINT y = 0; y < height; ++y) {
        const uint8_t* srcRow = bgra + static_cast<size_t>(height - 1 - y) * rowPitch;
        uint8_t* dstRow = dstPixels + static_cast<size_t>(y) * dstStride;
        std::memcpy(dstRow, srcRow, dstStride);
    }

    GlobalUnlock(hMem);

    ScopedClipboard clipboard(owner);
    if (!clipboard.is_open()) {
        GlobalFree(hMem);
        return false;
    }

    if (!EmptyClipboard()) {
        GlobalFree(hMem);
        return false;
    }

    if (SetClipboardData(CF_DIB, hMem) == nullptr) {
        GlobalFree(hMem);
        return false;
    }

    return true;
}

bool copy_png_file_to_clipboard(HWND owner, const std::wstring& pngPath) {
    if (pngPath.empty()) {
        return false;
    }

    ScopedCoInit coInit;
    if (!coInit.ok()) {
        return false;
    }

    ScopedComPtr<IWICImagingFactory> factory;
    if (FAILED(CoCreateInstance(
            CLSID_WICImagingFactory,
            nullptr,
            CLSCTX_INPROC_SERVER,
            IID_PPV_ARGS(factory.put())))) {
        return false;
    }

    ScopedComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(factory->CreateDecoderFromFilename(
            pngPath.c_str(),
            nullptr,
            GENERIC_READ,
            WICDecodeMetadataCacheOnDemand,
            decoder.put()))) {
        return false;
    }

    ScopedComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, frame.put()))) {
        return false;
    }

    ScopedComPtr<IWICFormatConverter> converter;
    if (FAILED(factory->CreateFormatConverter(converter.put()))) {
        return false;
    }

    if (FAILED(converter->Initialize(
            frame.get(),
            GUID_WICPixelFormat32bppBGR,
            WICBitmapDitherTypeNone,
            nullptr,
            0.0,
            WICBitmapPaletteTypeCustom))) {
        return false;
    }

    UINT width = 0;
    UINT height = 0;
    if (FAILED(converter->GetSize(&width, &height)) || width == 0 || height == 0) {
        return false;
    }

    if (width > (std::numeric_limits<UINT>::max() / 4)) {
        return false;
    }
    const UINT stride = width * 4;
    if (height > (kMaxDibBytes / stride)) {
        return false;
    }
    const size_t totalBytes = static_cast<size_t>(stride) * static_cast<size_t>(height);

    std::vector<uint8_t> pixels(totalBytes);
    if (FAILED(converter->CopyPixels(
            nullptr,
            stride,
            static_cast<UINT>(totalBytes),
            pixels.data()))) {
        return false;
    }

    // Release WIC COM objects before touching the clipboard.
    converter.reset();
    frame.reset();
    decoder.reset();
    factory.reset();

    return copy_bgra_to_clipboard(owner, pixels.data(), width, height, stride);
}

bool copy_file_drop_to_clipboard(HWND owner, const std::wstring& filePath) {
    if (filePath.empty()) {
        return false;
    }

    if (filePath.size() > (std::numeric_limits<size_t>::max() / sizeof(wchar_t)) - 2) {
        return false;
    }
    const size_t pathBytes = filePath.size() * sizeof(wchar_t);
    const size_t trailingNullBytes = 2u * sizeof(wchar_t);
    if (pathBytes > std::numeric_limits<size_t>::max() - sizeof(DROPFILES) - trailingNullBytes) {
        return false;
    }
    const size_t totalBytes = sizeof(DROPFILES) + pathBytes + trailingNullBytes;

    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, totalBytes);
    if (hMem == nullptr) {
        return false;
    }

    void* locked = GlobalLock(hMem);
    if (locked == nullptr) {
        GlobalFree(hMem);
        return false;
    }

    auto* df = static_cast<DROPFILES*>(locked);
    df->pFiles = sizeof(DROPFILES);
    df->pt.x = 0;
    df->pt.y = 0;
    df->fNC = FALSE;
    df->fWide = TRUE;

    auto* destPath = reinterpret_cast<uint8_t*>(locked) + sizeof(DROPFILES);
    std::memcpy(destPath, filePath.data(), pathBytes);

    GlobalUnlock(hMem);

    ScopedClipboard clipboard(owner);
    if (!clipboard.is_open()) {
        GlobalFree(hMem);
        return false;
    }

    if (!EmptyClipboard()) {
        GlobalFree(hMem);
        return false;
    }

    if (SetClipboardData(CF_HDROP, hMem) == nullptr) {
        GlobalFree(hMem);
        return false;
    }

    return true;
}

} // namespace kacha
