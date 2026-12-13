#pragma once

#include "core/D2DContext.h"

namespace lite {

enum class IconId {
    None,
    // Common
    Copy, Save, Close, Check, Undo, Redo, Delete, Folder, OpenFile, More, Settings,
    // Snip capture modes & actions
    RegionSelect, WindowSelect, LassoSelect, Fullscreen, MonitorScreen, DelayClock, RecordVideo, StopRecord, Pause, Play,
    // Annotation tools
    CursorSelect, RectShape, EllipseShape, LineTool, ArrowTool, PenTool, HighlighterTool,
    TextTool, MosaicTool, MosaicBrush, BlurTool, StepNumber, CropTool, BeautifyShadow,
    PinScreen, GhostLock, OcrText, ColorPicker, RedactBlack,
    // Photos viewer & edit tools
    ZoomIn, ZoomOut, ZoomFit, ZoomActual,
    RotateLeft, RotateRight, FlipH, FlipV,
    AdjustSliders, InfoCircle, Filmstrip, Slideshow, FullscreenExpand,
    CompareSplit, CompareWipe, PrevArrow, NextArrow, Wallpaper, Checkerboard, ExportFrame,
    EditMode, Heart, Reset
};

void DrawVectorIcon(
    D2DContext& ctx,
    IconId icon,
    const RectF& bounds,
    const ColorF& color,
    float strokeScale = 1.0f);

} // namespace lite
