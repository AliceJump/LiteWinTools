#pragma once

#include "core/OcrEngine.h"

namespace lite {

class OcrVisionApi {
public:
    static OcrResult Recognize(const PixelBuffer& img, const OcrOptions& opts);
};

} // namespace lite
