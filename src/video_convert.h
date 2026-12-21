#pragma once

#include "common.h"

#include <functional>

struct VideoConversionRequest {
    std::wstring sourcePath;
    UINT32 width = 0;
    UINT32 height = 0;
    UINT32 fpsNum = 0;
    UINT32 fpsDen = 0;
};

enum class VideoConversionResult {
    Success,
    Failed,
    Cancelled,
};

// Returns ffmpeg.exe next to the exe or on PATH, or an empty string.
std::wstring FindFfmpeg();

// Converts the source to H.264 High 8-bit 4:2:0 (yuv420p), CFR, no audio.
// The output is written next to the source (falling back to media\converted next to the exe).
// A fresh, compatible, existing output is reused, and the source file is never modified.
// isCompatible is used to validate an existing output and may be empty.
VideoConversionResult ConvertVideoToCompatible(
    const VideoConversionRequest& request,
    const std::function<bool(const std::wstring&)>& isCompatible,
    std::wstring& outputPath,
    std::wstring& error);
