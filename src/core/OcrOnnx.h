#pragma once

#include "core/OcrEngine.h"

namespace lite {

class OcrOnnx {
public:
    static std::wstring ResolveModelDir(const std::wstring& configuredDir);
    static bool IsAvailable(const std::wstring& configuredDir = L"");
    static OcrResult Recognize(const PixelBuffer& img, const std::wstring& configuredDir = L"");
};

} // namespace lite
