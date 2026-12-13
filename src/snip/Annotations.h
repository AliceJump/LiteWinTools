#pragma once

#include "core/D2DContext.h"
#include <vector>
#include <string>

namespace lite {

enum class AnnotationTool {
    None,
    Select,
    Rect,
    Ellipse,
    Line,
    Arrow,
    Pen,
    Highlighter,
    Mosaic,
    MosaicBrush,
    Blur,
    Redact,
    Text,
    Step
};

struct AnnotationItem {
    AnnotationTool type = AnnotationTool::Rect;
    PointF p0{};
    PointF p1{};
    std::vector<PointF> points; // Pen / Highlighter stroke points in image coordinates
    ColorF color = ColorF::FromHex(0xFF3B30, 1.0f);
    float strokeWidth = 3.0f;
    float fontSize = 20.0f;
    float measuredW = 0.0f;
    float measuredH = 0.0f;
    int stepNumber = 1;
    bool filled = false;
    std::wstring text;

    RectF BoundingBox() const;
    void Translate(float dx, float dy);
};

class AnnotationStore {
public:
    void PushUndoSnapshot();
    void Add(AnnotationItem item);
    bool Undo();
    bool Redo();
    bool CanUndo() const noexcept { return !undoHistory_.empty(); }
    bool CanRedo() const noexcept { return !redoHistory_.empty(); }
    void Clear();

    int NextStepNumber() const;
    int HitTest(PointF imgPt, float tolerance) const;
    bool DeleteAt(int index);

    std::vector<AnnotationItem>& Items() noexcept { return items_; }
    const std::vector<AnnotationItem>& Items() const noexcept { return items_; }

    // Render all annotations (plus optional in-progress preview item) onto current D2D context
    // Caller sets D2D transform to map image coordinates -> target coordinates
    static void RenderItem(
        D2DContext& ctx,
        const AnnotationItem& item,
        const PixelBuffer& sourcePixels,
        ID2D1Bitmap1* sourceBitmap,
        bool selected = false);

    // Bake cropped image + optional lasso polygon mask + annotations + optional rounded-shadow beautify into final BGRA straight-alpha PixelBuffer
    static bool BakeComposite(
        D2DContext& ctx,
        const PixelBuffer& sourcePixels,
        const RectF& cropRect,
        const std::vector<AnnotationItem>& items,
        const std::vector<PointF>& lassoPoly,
        bool beautifyShadow,
        PixelBuffer& outStraightAlpha);

private:
    std::vector<AnnotationItem> items_;
    std::vector<std::vector<AnnotationItem>> undoHistory_;
    std::vector<std::vector<AnnotationItem>> redoHistory_;
};

} // namespace lite
