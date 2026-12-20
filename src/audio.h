#pragma once

#include <windows.h>
#include <cstdint>
#include <string>

namespace kacha {

bool play_shutter_sound(const std::wstring& wavPath, int volumePercent, bool enabled);
bool copy_png_file_to_clipboard(HWND owner, const std::wstring& pngPath);
bool copy_file_drop_to_clipboard(HWND owner, const std::wstring& filePath);
bool copy_bgra_to_clipboard(HWND owner, const uint8_t* bgra, UINT width, UINT height, UINT rowPitch);

} // namespace kacha
