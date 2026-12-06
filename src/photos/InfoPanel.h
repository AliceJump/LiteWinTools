#pragma once

#include "core/D2DContext.h"
#include "core/Win11Theme.h"
#include "core/ImageCodec.h"

namespace lite {

class InfoPanel {
public:
    static void Render(
        D2DContext& ctx,
        const RectF& panelRect,
        const ImageMetadata& meta,
        const ImageHistogram& hist,
        const ThemePalette& pal,
        float dpiScale);
};

} // namespace lite
