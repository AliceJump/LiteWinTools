#include "core/VectorIcons.h"
#include <cmath>

namespace lite {

void DrawVectorIcon(
    D2DContext& ctx,
    IconId icon,
    const RectF& bounds,
    const ColorF& color,
    float strokeScale) {
    if (icon == IconId::None || !ctx.DC()) return;
    auto* dc = ctx.DC();
    auto* brush = ctx.SolidBrush(color);
    if (!brush) return;

    float size = std::min(bounds.Width(), bounds.Height());
    float ox = bounds.left + (bounds.Width() - size) * 0.5f;
    float oy = bounds.top + (bounds.Height() - size) * 0.5f;
    float s = size / 24.0f;
    float sw = std::max(1.25f, 1.75f * s * strokeScale);

    auto P = [&](float x, float y) { return D2D1::Point2F(ox + x * s, oy + y * s); };
    auto R = [&](float l, float t, float r, float b) { return D2D1::RectF(ox + l * s, oy + t * s, ox + r * s, oy + b * s); };
    auto RR = [&](float l, float t, float r, float b, float rad) {
        return D2D1::RoundedRect(R(l, t, r, b), rad * s, rad * s);
    };

    auto* stroke = ctx.RoundSolidStroke();
    auto* dashed = ctx.RoundDashedStroke();
    auto line = [&](float x1, float y1, float x2, float y2, float w = -1.0f, ID2D1StrokeStyle* st = nullptr) {
        dc->DrawLine(P(x1, y1), P(x2, y2), brush, w > 0 ? w : sw, st ? st : stroke);
    };

    switch (icon) {
    case IconId::Copy:
        dc->DrawRoundedRectangle(RR(9, 8, 20, 20, 2), brush, sw, stroke);
        line(6, 16, 5, 16);
        line(4, 15, 4, 5);
        line(5, 4, 15, 4);
        line(16, 5, 16, 6);
        break;

    case IconId::Save:
        dc->DrawRoundedRectangle(RR(4, 4, 20, 20, 2), brush, sw, stroke);
        dc->DrawRectangle(R(8, 4, 16, 10), brush, sw * 0.9f, stroke);
        dc->DrawRoundedRectangle(RR(7, 13, 17, 20, 1), brush, sw * 0.9f, stroke);
        line(13.5f, 5.5f, 13.5f, 8.5f, sw * 0.9f);
        break;

    case IconId::Close:
        line(6, 6, 18, 18);
        line(18, 6, 6, 18);
        break;

    case IconId::Check:
        line(5, 12.5f, 10, 17.5f, sw * 1.15f);
        line(10, 17.5f, 19, 7, sw * 1.15f);
        break;

    case IconId::Undo:
        line(5, 9, 9.5f, 4.5f);
        line(5, 9, 9.5f, 13.5f);
        line(5.5f, 9, 15, 9);
        {
            ComPtr<ID2D1PathGeometry> pg;
            ComPtr<ID2D1GeometrySink> sink;
            if (SUCCEEDED(ctx.D2DFactory()->CreatePathGeometry(pg.ReleaseAndGetAddressOf())) &&
                SUCCEEDED(pg->Open(sink.ReleaseAndGetAddressOf()))) {
                sink->BeginFigure(P(15, 9), D2D1_FIGURE_BEGIN_HOLLOW);
                sink->AddArc(D2D1::ArcSegment(P(15, 19), D2D1::SizeF(5 * s, 5 * s), 0, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
                sink->AddLine(P(8, 19));
                sink->EndFigure(D2D1_FIGURE_END_OPEN);
                sink->Close();
                dc->DrawGeometry(pg.Get(), brush, sw, stroke);
            }
        }
        break;

    case IconId::Redo:
        line(19, 9, 14.5f, 4.5f);
        line(19, 9, 14.5f, 13.5f);
        line(18.5f, 9, 9, 9);
        {
            ComPtr<ID2D1PathGeometry> pg;
            ComPtr<ID2D1GeometrySink> sink;
            if (SUCCEEDED(ctx.D2DFactory()->CreatePathGeometry(pg.ReleaseAndGetAddressOf())) &&
                SUCCEEDED(pg->Open(sink.ReleaseAndGetAddressOf()))) {
                sink->BeginFigure(P(9, 9), D2D1_FIGURE_BEGIN_HOLLOW);
                sink->AddArc(D2D1::ArcSegment(P(9, 19), D2D1::SizeF(5 * s, 5 * s), 0, D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
                sink->AddLine(P(16, 19));
                sink->EndFigure(D2D1_FIGURE_END_OPEN);
                sink->Close();
                dc->DrawGeometry(pg.Get(), brush, sw, stroke);
            }
        }
        break;

    case IconId::Delete:
        line(4, 7, 20, 7);
        line(9, 4, 15, 4);
        line(6.5f, 7, 7.5f, 19.5f);
        line(17.5f, 7, 16.5f, 19.5f);
        line(7.5f, 19.5f, 16.5f, 19.5f);
        line(10, 10.5f, 10, 16.5f, sw * 0.85f);
        line(14, 10.5f, 14, 16.5f, sw * 0.85f);
        break;

    case IconId::Folder:
    case IconId::OpenFile:
        {
            ComPtr<ID2D1PathGeometry> pg;
            ComPtr<ID2D1GeometrySink> sink;
            if (SUCCEEDED(ctx.D2DFactory()->CreatePathGeometry(pg.ReleaseAndGetAddressOf())) &&
                SUCCEEDED(pg->Open(sink.ReleaseAndGetAddressOf()))) {
                sink->BeginFigure(P(3.5f, 6), D2D1_FIGURE_BEGIN_HOLLOW);
                sink->AddLine(P(9.5f, 6));
                sink->AddLine(P(11.5f, 8.5f));
                sink->AddLine(P(20.5f, 8.5f));
                sink->AddLine(P(20.5f, 19));
                sink->AddLine(P(3.5f, 19));
                sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                sink->Close();
                dc->DrawGeometry(pg.Get(), brush, sw, stroke);
            }
        }
        break;

    case IconId::More:
        dc->FillEllipse(D2D1::Ellipse(P(6, 12), 1.5f * s, 1.5f * s), brush);
        dc->FillEllipse(D2D1::Ellipse(P(12, 12), 1.5f * s, 1.5f * s), brush);
        dc->FillEllipse(D2D1::Ellipse(P(18, 12), 1.5f * s, 1.5f * s), brush);
        break;

    case IconId::Settings:
        dc->DrawEllipse(D2D1::Ellipse(P(12, 12), 3.2f * s, 3.2f * s), brush, sw);
        dc->DrawEllipse(D2D1::Ellipse(P(12, 12), 7.5f * s, 7.5f * s), brush, sw, dashed);
        break;

    case IconId::RegionSelect:
        dc->DrawRoundedRectangle(RR(4, 4, 20, 20, 1.5f), brush, sw, dashed);
        line(12, 9, 12, 15, sw * 0.85f);
        line(9, 12, 15, 12, sw * 0.85f);
        break;

    case IconId::WindowSelect:
        dc->DrawRoundedRectangle(RR(3.5f, 4.5f, 20.5f, 19.5f, 2), brush, sw, stroke);
        line(3.5f, 9, 20.5f, 9, sw * 0.85f);
        dc->FillEllipse(D2D1::Ellipse(P(6.5f, 6.8f), 0.9f * s, 0.9f * s), brush);
        dc->FillEllipse(D2D1::Ellipse(P(9.3f, 6.8f), 0.9f * s, 0.9f * s), brush);
        break;

    case IconId::LassoSelect:
        dc->DrawEllipse(D2D1::Ellipse(P(12, 10.5f), 7.5f * s, 5.5f * s), brush, sw, dashed);
        dc->DrawEllipse(D2D1::Ellipse(P(15, 17.5f), 2.3f * s, 2.3f * s), brush, sw);
        break;

    case IconId::Fullscreen:
    case IconId::FullscreenExpand:
        line(4, 9, 4, 4); line(4, 4, 9, 4);
        line(15, 4, 20, 4); line(20, 4, 20, 9);
        line(4, 15, 4, 20); line(4, 20, 9, 20);
        line(15, 20, 20, 20); line(20, 20, 20, 15);
        break;

    case IconId::MonitorScreen:
        dc->DrawRoundedRectangle(RR(3.5f, 4.5f, 20.5f, 15.5f, 1.8f), brush, sw, stroke);
        line(12, 15.5f, 12, 19.5f);
        line(8, 19.5f, 16, 19.5f);
        line(6.5f, 7.5f, 9.2f, 7.5f, sw * 0.85f);
        line(6.5f, 7.5f, 6.5f, 10.2f, sw * 0.85f);
        line(17.5f, 12.5f, 14.8f, 12.5f, sw * 0.85f);
        line(17.5f, 12.5f, 17.5f, 9.8f, sw * 0.85f);
        break;

    case IconId::DelayClock:
        dc->DrawEllipse(D2D1::Ellipse(P(12, 13), 7.5f * s, 7.5f * s), brush, sw);
        line(9.5f, 3.5f, 14.5f, 3.5f);
        line(12, 13, 12, 8.5f);
        line(12, 13, 15.5f, 14.5f);
        break;

    case IconId::RecordVideo:
        dc->DrawEllipse(D2D1::Ellipse(P(12, 12), 8 * s, 8 * s), brush, sw);
        dc->FillEllipse(D2D1::Ellipse(P(12, 12), 4.2f * s, 4.2f * s), brush);
        break;

    case IconId::StopRecord:
        dc->FillRoundedRectangle(RR(6, 6, 18, 18, 2), brush);
        break;

    case IconId::Pause:
        dc->FillRoundedRectangle(RR(6.5f, 5, 10, 19, 1), brush);
        dc->FillRoundedRectangle(RR(14, 5, 17.5f, 19, 1), brush);
        break;

    case IconId::Play:
        {
            ComPtr<ID2D1PathGeometry> pg;
            ComPtr<ID2D1GeometrySink> sink;
            if (SUCCEEDED(ctx.D2DFactory()->CreatePathGeometry(pg.ReleaseAndGetAddressOf())) &&
                SUCCEEDED(pg->Open(sink.ReleaseAndGetAddressOf()))) {
                sink->BeginFigure(P(7, 5), D2D1_FIGURE_BEGIN_FILLED);
                sink->AddLine(P(19, 12));
                sink->AddLine(P(7, 19));
                sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                sink->Close();
                dc->FillGeometry(pg.Get(), brush);
            }
        }
        break;

    case IconId::CursorSelect:
        {
            ComPtr<ID2D1PathGeometry> pg;
            ComPtr<ID2D1GeometrySink> sink;
            if (SUCCEEDED(ctx.D2DFactory()->CreatePathGeometry(pg.ReleaseAndGetAddressOf())) &&
                SUCCEEDED(pg->Open(sink.ReleaseAndGetAddressOf()))) {
                sink->BeginFigure(P(5.5f, 4), D2D1_FIGURE_BEGIN_HOLLOW);
                sink->AddLine(P(5.5f, 18.5f));
                sink->AddLine(P(9.5f, 14.8f));
                sink->AddLine(P(12.8f, 20));
                sink->AddLine(P(15, 18.8f));
                sink->AddLine(P(12, 13.8f));
                sink->AddLine(P(17.5f, 13.8f));
                sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                sink->Close();
                dc->DrawGeometry(pg.Get(), brush, sw, stroke);
            }
        }
        break;

    case IconId::RectShape:
        dc->DrawRoundedRectangle(RR(4, 5.5f, 20, 18.5f, 1.5f), brush, sw, stroke);
        break;

    case IconId::EllipseShape:
        dc->DrawEllipse(D2D1::Ellipse(P(12, 12), 8 * s, 6.2f * s), brush, sw);
        break;

    case IconId::LineTool:
        line(5, 19, 19, 5, sw * 1.1f);
        break;

    case IconId::ArrowTool:
        line(5, 19, 19, 5, sw * 1.1f);
        line(11, 5, 19, 5, sw * 1.1f);
        line(19, 5, 19, 13, sw * 1.1f);
        break;

    case IconId::PenTool:
    case IconId::EditMode:
        line(5, 19, 7, 13.5f);
        line(7, 13.5f, 16.5f, 4);
        line(16.5f, 4, 20, 7.5f);
        line(20, 7.5f, 10.5f, 17);
        line(10.5f, 17, 5, 19);
        line(14, 6.5f, 17.5f, 10, sw * 0.85f);
        break;

    case IconId::HighlighterTool:
        line(4, 19, 19, 19, sw * 1.4f);
        line(7, 15, 14.5f, 5, sw * 1.3f);
        line(11.5f, 15, 18, 7.5f, sw * 1.1f);
        break;

    case IconId::TextTool:
        line(5, 5.5f, 19, 5.5f, sw * 1.15f);
        line(12, 5.5f, 12, 19, sw * 1.15f);
        line(9, 19, 15, 19, sw * 1.0f);
        break;

    case IconId::MosaicTool:
    case IconId::Checkerboard:
        for (int r = 0; r < 3; ++r) {
            for (int c = 0; c < 3; ++c) {
                if ((r + c) % 2 == 0) {
                    dc->FillRectangle(R(4.5f + c * 5.0f, 4.5f + r * 5.0f, 9.2f + c * 5.0f, 9.2f + r * 5.0f), brush);
                }
            }
        }
        dc->DrawRectangle(R(4.5f, 4.5f, 19.5f, 19.5f), brush, sw * 0.8f);
        break;

    case IconId::MosaicBrush:
        for (int r = 0; r < 2; ++r) {
            for (int c = 0; c < 3; ++c) {
                if ((r + c) % 2 == 0) {
                    dc->FillRectangle(R(3.5f + c * 3.4f, 13.0f + r * 3.4f, 6.6f + c * 3.4f, 16.1f + r * 3.4f), brush);
                }
            }
        }
        line(12.5f, 11.5f, 18.2f, 4.5f);
        line(15.2f, 13.8f, 20.5f, 6.8f);
        line(18.2f, 4.5f, 20.5f, 6.8f);
        line(12.5f, 11.5f, 15.2f, 13.8f);
        break;

    case IconId::BlurTool:
        dc->DrawEllipse(D2D1::Ellipse(P(12, 12), 7.5f * s, 7.5f * s), brush, sw, dashed);
        dc->DrawEllipse(D2D1::Ellipse(P(12, 12), 4.2f * s, 4.2f * s), brush, sw * 0.85f);
        dc->FillEllipse(D2D1::Ellipse(P(12, 12), 1.6f * s, 1.6f * s), brush);
        break;

    case IconId::StepNumber:
        dc->DrawEllipse(D2D1::Ellipse(P(12, 12), 8 * s, 8 * s), brush, sw);
        line(10.5f, 9.5f, 12.2f, 8);
        line(12.2f, 8, 12.2f, 16);
        line(10, 16, 14.5f, 16);
        break;

    case IconId::CropTool:
        line(7, 3.5f, 7, 17);
        line(7, 17, 20.5f, 17);
        line(3.5f, 7, 17, 7);
        line(17, 7, 17, 20.5f);
        break;

    case IconId::BeautifyShadow:
        dc->DrawRoundedRectangle(RR(4, 4, 16.5f, 16.5f, 2.5f), brush, sw, stroke);
        line(8.5f, 20, 19.5f, 20, sw * 1.1f);
        line(20, 8.5f, 20, 19.5f, sw * 1.1f);
        break;

    case IconId::PinScreen:
        line(9, 4.5f, 15, 4.5f);
        line(10, 4.5f, 9.5f, 11);
        line(14, 4.5f, 14.5f, 11);
        line(6.5f, 13, 17.5f, 13);
        line(9.5f, 11, 6.5f, 13);
        line(14.5f, 11, 17.5f, 13);
        line(12, 13, 12, 20.5f);
        break;

    case IconId::GhostLock:
        dc->DrawRoundedRectangle(RR(5.5f, 10.5f, 18.5f, 20.0f, 2.0f), brush, sw, dashed);
        line(8.5f, 10.5f, 8.5f, 7.0f);
        line(8.5f, 7.0f, 15.5f, 7.0f);
        line(15.5f, 7.0f, 15.5f, 10.5f);
        dc->FillEllipse(D2D1::Ellipse(P(12, 15.2f), 1.4f * s, 1.4f * s), brush);
        break;

    case IconId::OcrText:
        line(4, 8, 4, 4); line(4, 4, 8, 4);
        line(16, 4, 20, 4); line(20, 4, 20, 8);
        line(4, 16, 4, 20); line(4, 20, 8, 20);
        line(16, 20, 20, 20); line(20, 20, 20, 16);
        line(7.5f, 9, 16.5f, 9, sw * 0.9f);
        line(7.5f, 12.5f, 16.5f, 12.5f, sw * 0.9f);
        line(7.5f, 16, 13.5f, 16, sw * 0.9f);
        break;

    case IconId::ColorPicker:
        line(14.5f, 4.5f, 19.5f, 9.5f);
        line(13, 7, 17, 11);
        line(6, 18, 13.5f, 10.5f);
        line(6, 18, 13.5f, 14);
        break;

    case IconId::RedactBlack:
        dc->FillRoundedRectangle(RR(3.5f, 7.5f, 20.5f, 16.5f, 2), brush);
        break;

    case IconId::ZoomIn:
        dc->DrawEllipse(D2D1::Ellipse(P(10.5f, 10.5f), 6.2f * s, 6.2f * s), brush, sw);
        line(15.2f, 15.2f, 20, 20, sw * 1.1f);
        line(8, 10.5f, 13, 10.5f, sw * 0.9f);
        line(10.5f, 8, 10.5f, 13, sw * 0.9f);
        break;

    case IconId::ZoomOut:
        dc->DrawEllipse(D2D1::Ellipse(P(10.5f, 10.5f), 6.2f * s, 6.2f * s), brush, sw);
        line(15.2f, 15.2f, 20, 20, sw * 1.1f);
        line(8, 10.5f, 13, 10.5f, sw * 0.9f);
        break;

    case IconId::ZoomFit:
        dc->DrawRoundedRectangle(RR(4, 5, 20, 19, 1.5f), brush, sw, stroke);
        line(8, 9, 11, 9); line(8, 9, 8, 12);
        line(16, 15, 13, 15); line(16, 15, 16, 12);
        break;

    case IconId::ZoomActual:
        line(6, 8, 6, 16, sw * 1.1f);
        line(18, 8, 18, 16, sw * 1.1f);
        dc->FillEllipse(D2D1::Ellipse(P(12, 10), 1.1f * s, 1.1f * s), brush);
        dc->FillEllipse(D2D1::Ellipse(P(12, 14), 1.1f * s, 1.1f * s), brush);
        break;

    case IconId::RotateLeft:
        {
            ComPtr<ID2D1PathGeometry> pg;
            ComPtr<ID2D1GeometrySink> sink;
            if (SUCCEEDED(ctx.D2DFactory()->CreatePathGeometry(pg.ReleaseAndGetAddressOf())) &&
                SUCCEEDED(pg->Open(sink.ReleaseAndGetAddressOf()))) {
                sink->BeginFigure(P(6.5f, 8), D2D1_FIGURE_BEGIN_HOLLOW);
                sink->AddArc(D2D1::ArcSegment(P(6.5f, 16), D2D1::SizeF(7 * s, 7 * s), 0, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_LARGE));
                sink->EndFigure(D2D1_FIGURE_END_OPEN);
                sink->Close();
                dc->DrawGeometry(pg.Get(), brush, sw, stroke);
            }
            line(6.5f, 8, 6.5f, 4);
            line(6.5f, 8, 10.5f, 8);
        }
        break;

    case IconId::RotateRight:
        {
            ComPtr<ID2D1PathGeometry> pg;
            ComPtr<ID2D1GeometrySink> sink;
            if (SUCCEEDED(ctx.D2DFactory()->CreatePathGeometry(pg.ReleaseAndGetAddressOf())) &&
                SUCCEEDED(pg->Open(sink.ReleaseAndGetAddressOf()))) {
                sink->BeginFigure(P(17.5f, 8), D2D1_FIGURE_BEGIN_HOLLOW);
                sink->AddArc(D2D1::ArcSegment(P(17.5f, 16), D2D1::SizeF(7 * s, 7 * s), 0, D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE, D2D1_ARC_SIZE_LARGE));
                sink->EndFigure(D2D1_FIGURE_END_OPEN);
                sink->Close();
                dc->DrawGeometry(pg.Get(), brush, sw, stroke);
            }
            line(17.5f, 8, 17.5f, 4);
            line(17.5f, 8, 13.5f, 8);
        }
        break;

    case IconId::FlipH:
        line(12, 4, 12, 20, sw * 0.85f, dashed);
        line(4, 17, 9.5f, 7); line(9.5f, 7, 9.5f, 17); line(4, 17, 9.5f, 17);
        line(20, 17, 14.5f, 7); line(14.5f, 7, 14.5f, 17); line(20, 17, 14.5f, 17);
        break;

    case IconId::FlipV:
        line(4, 12, 20, 12, sw * 0.85f, dashed);
        line(7, 4, 17, 9.5f); line(7, 9.5f, 17, 9.5f); line(7, 4, 7, 9.5f);
        line(7, 20, 17, 14.5f); line(7, 14.5f, 17, 14.5f); line(7, 20, 7, 14.5f);
        break;

    case IconId::AdjustSliders:
        line(4, 7, 20, 7);
        dc->FillEllipse(D2D1::Ellipse(P(9, 7), 2.1f * s, 2.1f * s), brush);
        line(4, 12, 20, 12);
        dc->FillEllipse(D2D1::Ellipse(P(15.5f, 12), 2.1f * s, 2.1f * s), brush);
        line(4, 17, 20, 17);
        dc->FillEllipse(D2D1::Ellipse(P(10.5f, 17), 2.1f * s, 2.1f * s), brush);
        break;

    case IconId::InfoCircle:
        dc->DrawEllipse(D2D1::Ellipse(P(12, 12), 8 * s, 8 * s), brush, sw);
        dc->FillEllipse(D2D1::Ellipse(P(12, 8.2f), 1.1f * s, 1.1f * s), brush);
        line(12, 11.2f, 12, 16.5f, sw * 1.05f);
        break;

    case IconId::Filmstrip:
        dc->DrawRoundedRectangle(RR(3.5f, 5.5f, 20.5f, 18.5f, 1.5f), brush, sw, stroke);
        line(9, 5.5f, 9, 18.5f, sw * 0.85f);
        line(15, 5.5f, 15, 18.5f, sw * 0.85f);
        break;

    case IconId::Slideshow:
        dc->DrawRoundedRectangle(RR(3.5f, 4.5f, 20.5f, 16.5f, 1.5f), brush, sw, stroke);
        line(8.5f, 20, 15.5f, 20);
        line(12, 16.5f, 12, 20);
        line(10, 8, 15, 10.5f);
        line(15, 10.5f, 10, 13);
        line(10, 8, 10, 13);
        break;

    case IconId::CompareSplit:
        dc->DrawRoundedRectangle(RR(3.5f, 5, 20.5f, 19, 1.5f), brush, sw, stroke);
        line(12, 3.5f, 12, 20.5f, sw * 1.1f);
        break;

    case IconId::CompareWipe:
        dc->DrawRoundedRectangle(RR(3.5f, 5, 20.5f, 19, 1.5f), brush, sw, stroke);
        line(12, 3.5f, 12, 20.5f, sw * 1.15f);
        line(8.8f, 10.2f, 6.6f, 12.0f, sw * 0.9f);
        line(6.6f, 12.0f, 8.8f, 13.8f, sw * 0.9f);
        line(15.2f, 10.2f, 17.4f, 12.0f, sw * 0.9f);
        line(17.4f, 12.0f, 15.2f, 13.8f, sw * 0.9f);
        break;

    case IconId::PrevArrow:
        line(15, 5.5f, 8.5f, 12, sw * 1.15f);
        line(8.5f, 12, 15, 18.5f, sw * 1.15f);
        break;

    case IconId::NextArrow:
        line(9, 5.5f, 15.5f, 12, sw * 1.15f);
        line(15.5f, 12, 9, 18.5f, sw * 1.15f);
        break;

    case IconId::Wallpaper:
        dc->DrawRoundedRectangle(RR(3.5f, 4.5f, 20.5f, 16, 1.5f), brush, sw, stroke);
        line(8.5f, 19.5f, 15.5f, 19.5f);
        line(12, 16, 12, 19.5f);
        line(6, 14, 10, 10); line(10, 10, 13, 13); line(13, 13, 15.5f, 11); line(15.5f, 11, 18, 14);
        break;

    case IconId::ExportFrame:
        dc->DrawRoundedRectangle(RR(4, 9, 20, 20, 1.5f), brush, sw, stroke);
        line(12, 15, 12, 4);
        line(8.5f, 7.5f, 12, 4);
        line(15.5f, 7.5f, 12, 4);
        break;

    case IconId::Reset:
        line(6, 6, 10, 6); line(6, 6, 6, 10);
        dc->DrawEllipse(D2D1::Ellipse(P(12, 12), 7 * s, 7 * s), brush, sw, dashed);
        break;

    default:
        break;
    }
}

} // namespace lite
