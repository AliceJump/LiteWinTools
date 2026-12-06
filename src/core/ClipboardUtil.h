#pragma once

#include "core/Common.h"
#include <string_view>

namespace lite {

class ClipboardUtil {
public:
    static bool CopyText(std::wstring_view text, HWND owner = nullptr);
    static bool CopyImage(const PixelBuffer& pb, HWND owner = nullptr);
    static bool GetImage(PixelBuffer& outPremul, HWND owner = nullptr);
};

} // namespace lite
