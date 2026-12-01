#include "pch.h"

#include "core/Log.h"
#include "core/MathUtil.h"
#include "dock/DockTooltip.h"
#include "render/BackdropEffects.h"
#include "render/CompositionHost.h"
#include "render/GraphicsDevice.h"

namespace {

winrt::com_ptr<ID2D1PathGeometry> BuildBubbleGeometry(ID2D1Factory* factory, float w, float h,
                                                      float radius, float arrowCenterX,
                                                      float arrowHalfW, float arrowH) {
    winrt::com_ptr<ID2D1PathGeometry> path;
    if (FAILED(factory->CreatePathGeometry(path.put())) || !path) return nullptr;

    winrt::com_ptr<ID2D1GeometrySink> sink;
    if (FAILED(path->Open(sink.put())) || !sink) return nullptr;

    const float r = std::min(radius, std::min(w * 0.45f, h * 0.45f));
    const float ax = mathx::Clamp(arrowCenterX, r + arrowHalfW + 2.0f, w - r - arrowHalfW - 2.0f);
    const float tipPad = std::min(1.8f, arrowHalfW * 0.25f);

    sink->BeginFigure(D2D1::Point2F(r, 0.0f), D2D1_FIGURE_BEGIN_FILLED);
    // 顶边 -> 右上圆角 -> 右边 -> 右下圆角
    sink->AddLine(D2D1::Point2F(w - r, 0.0f));
    sink->AddArc(D2D1::ArcSegment(D2D1::Point2F(w, r), D2D1::SizeF(r, r), 0.0f,
                                  D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
    sink->AddLine(D2D1::Point2F(w, h - r));
    sink->AddArc(D2D1::ArcSegment(D2D1::Point2F(w - r, h), D2D1::SizeF(r, r), 0.0f,
                                  D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));

    // 底边右段 -> 底部圆润小箭头 -> 底边左段
    sink->AddLine(D2D1::Point2F(ax + arrowHalfW, h));
    sink->AddLine(D2D1::Point2F(ax + tipPad, h + arrowH - tipPad));
    sink->AddQuadraticBezier(D2D1::QuadraticBezierSegment(
        D2D1::Point2F(ax, h + arrowH + tipPad * 0.35f), D2D1::Point2F(ax - tipPad, h + arrowH - tipPad)));
    sink->AddLine(D2D1::Point2F(ax - arrowHalfW, h));

    // 左下圆角 -> 左边 -> 左上圆角
    sink->AddLine(D2D1::Point2F(r, h));
    sink->AddArc(D2D1::ArcSegment(D2D1::Point2F(0.0f, h - r), D2D1::SizeF(r, r), 0.0f,
                                  D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
    sink->AddLine(D2D1::Point2F(0.0f, r));
    sink->AddArc(D2D1::ArcSegment(D2D1::Point2F(r, 0.0f), D2D1::SizeF(r, r), 0.0f,
                                  D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));

    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    sink->Close();
    return path;
}

}  // namespace

void DockTooltip::Initialize(CompositionHost& host, GraphicsDevice& gfx,
                             const wuc::CompositionBackdropBrush& hostBackdrop, bool backdropSupported) {
    m_host = &host;
    m_gfx = &gfx;
    const auto& c = host.GetCompositor();

    m_root = c.CreateContainerVisual();
    m_root.IsVisible(false);
    m_root.Opacity(0.0f);

    m_shadow = c.CreateSpriteVisual();
    m_backdropContainer = c.CreateContainerVisual();
    m_clipGeometry = c.CreatePathGeometry();
    m_backdropContainer.Clip(c.CreateGeometricClip(m_clipGeometry));

    m_backdrop = c.CreateSpriteVisual();
    m_backdrop.RelativeSizeAdjustment({1.0f, 1.0f});

    m_tintBrush = c.CreateColorBrush();
    m_tint = c.CreateSpriteVisual();
    m_tint.RelativeSizeAdjustment({1.0f, 1.0f});
    m_tint.Brush(m_tintBrush);

    m_backdropContainer.Children().InsertAtTop(m_backdrop);
    m_backdropContainer.Children().InsertAtTop(m_tint);

    m_foreground = c.CreateSpriteVisual();

    m_root.Children().InsertAtTop(m_shadow);
    m_root.Children().InsertAtTop(m_backdropContainer);
    m_root.Children().InsertAtTop(m_foreground);

    RebuildResources(1.0f, Theme::Detect(), hostBackdrop, backdropSupported);
}

void DockTooltip::RebuildResources(float dpiScale, const Theme& theme,
                                   const wuc::CompositionBackdropBrush& hostBackdrop,
                                   bool backdropSupported) {
    m_dpiScale = dpiScale;
    m_theme = theme;
    m_hostBackdrop = hostBackdrop;
    m_backdropSupported = backdropSupported;

    m_textFormat = nullptr;
    if (m_gfx && m_gfx->DWriteFactory()) {
        m_gfx->DWriteFactory()->CreateTextFormat(
            L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL,
            DWRITE_FONT_STRETCH_NORMAL, 12.5f * m_dpiScale, L"", m_textFormat.put());
        if (m_textFormat) {
            m_textFormat->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            m_textFormat->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            m_textFormat->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        }
    }

    if (m_host && m_backdropSupported && m_hostBackdrop) {
        try {
            m_backdrop.Brush(RenderFx::CreateFrostedBackdropBrush(
                m_host->GetCompositor(), m_hostBackdrop, 24.0f * m_dpiScale, 1.92f));
        } catch (const winrt::hresult_error& e) {
            LOG(L"DockTooltip: blur brush failed (0x%08X)", static_cast<unsigned>(e.code().value));
            m_backdropSupported = false;
        }
    }

    UpdateBackdropAppearance();
    if (!m_builtText.empty()) {
        const std::wstring text = m_builtText;
        m_builtText.clear();
        RebuildContent(text, m_builtArrowOffset);
    }
}

void DockTooltip::ApplyTheme(const Theme& theme) {
    m_theme = theme;
    UpdateBackdropAppearance();
    if (!m_builtText.empty()) {
        const std::wstring text = m_builtText;
        m_builtText.clear();
        RebuildContent(text, m_builtArrowOffset);
    }
}

void DockTooltip::UpdateBackdropAppearance() {
    if (!m_backdrop || !m_tintBrush) return;
    const bool glass = m_backdropSupported && m_theme.transparency;
    m_backdrop.IsVisible(glass);
    m_tintBrush.Color((glass ? m_theme.tooltipTint : m_theme.tooltipSolidTint).ToWinRT());
}

void DockTooltip::SetTarget(bool wantShow, const std::wstring& text, float iconCenterDipX,
                            float iconTopDipY, float containerDipW, float delayMs) {
    m_wantShow = wantShow && !text.empty();
    m_delaySec = std::max(0.0f, delayMs * 0.001f);
    m_containerDipW = containerDipW;

    if (!m_wantShow) {
        m_hoverHoldSec = 0.0f;
        return;
    }

    m_targetText = text;
    m_targetCenterDipX = iconCenterDipX;
    m_targetTopDipY = iconTopDipY;
}

void DockTooltip::HideImmediately() {
    m_wantShow = false;
    m_active = false;
    m_hoverHoldSec = 0.0f;
    m_cooldownSec = 0.0f;
    m_opacity.Snap(0.0f);
    m_scale.Snap(0.88f);
    if (m_root) {
        m_root.Opacity(0.0f);
        m_root.IsVisible(false);
    }
}

void DockTooltip::RebuildContent(const std::wstring& text, float arrowOffsetDip) {
    if (!m_host || !m_gfx || !m_textFormat) return;

    winrt::com_ptr<IDWriteTextLayout> layout;
    if (FAILED(m_gfx->DWriteFactory()->CreateTextLayout(
            text.c_str(), static_cast<UINT32>(text.size()), m_textFormat.get(), 640.0f * m_dpiScale,
            40.0f * m_dpiScale, layout.put())) ||
        !layout) {
        return;
    }

    DWRITE_TEXT_METRICS metrics{};
    layout->GetMetrics(&metrics);

    const float padX = 12.0f * m_dpiScale;
    const float padY = 6.0f * m_dpiScale;
    const float arrowHalfW = 6.5f * m_dpiScale;
    const float arrowHPx = 6.0f * m_dpiScale;
    const float radiusPx = 8.0f * m_dpiScale;

    const float bubbleWPx = std::max(44.0f * m_dpiScale, std::ceil(metrics.width + padX * 2.0f));
    const float bubbleHPx = std::max(24.0f * m_dpiScale, std::ceil(metrics.height + padY * 2.0f));
    const float totalHPx = bubbleHPx + arrowHPx;
    const float shadowPadPx = std::ceil(8.0f * m_dpiScale);

    m_bubbleW = bubbleWPx / m_dpiScale;
    m_bubbleH = bubbleHPx / m_dpiScale;
    m_arrowH = arrowHPx / m_dpiScale;
    m_shadowPad = shadowPadPx / m_dpiScale;

    const float arrowPx = mathx::Clamp(arrowOffsetDip * m_dpiScale, radiusPx + arrowHalfW + 2.0f,
                                       bubbleWPx - radiusPx - arrowHalfW - 2.0f);
    m_builtArrowOffset = arrowPx / m_dpiScale;
    m_builtText = text;

    auto d2dGeom = BuildBubbleGeometry(m_gfx->D2DFactory(), bubbleWPx, bubbleHPx, radiusPx, arrowPx,
                                       arrowHalfW, arrowHPx);
    if (!d2dGeom) return;

    // 1. 更新 CompositionPathGeometry 裁切毛玻璃层
    auto geomSource = winrt::make<RenderFx::D2DGeometrySource>(d2dGeom);
    m_clipGeometry.Path(wuc::CompositionPath(geomSource));

    m_backdropContainer.Offset({shadowPadPx, shadowPadPx, 0.0f});
    m_backdropContainer.Size({bubbleWPx, totalHPx});

    // 2. 用 CommandList + CLSID_D2D1Shadow 绘制含小箭头轮廓的高斯投影
    const int surfW = static_cast<int>(std::ceil(bubbleWPx + shadowPadPx * 2.0f));
    const int surfH = static_cast<int>(std::ceil(totalHPx + shadowPadPx * 2.0f));

    if (!m_shadowSurface) {
        m_shadowSurface = m_host->CreateDrawingSurface(surfW, surfH);
        auto b = m_host->GetCompositor().CreateSurfaceBrush(m_shadowSurface);
        b.Stretch(wuc::CompositionStretch::Fill);
        m_shadow.Brush(b);
    } else {
        m_shadowSurface.Resize({surfW, surfH});
    }

    winrt::com_ptr<ID2D1CommandList> shadowCmd;
    if (auto* resCtx = m_gfx->ResourceContext()) {
        if (SUCCEEDED(resCtx->CreateCommandList(shadowCmd.put())) && shadowCmd) {
            resCtx->SetTarget(shadowCmd.get());
            resCtx->BeginDraw();
            resCtx->Clear(D2D1::ColorF(0, 0, 0, 0));
            resCtx->SetTransform(D2D1::Matrix3x2F::Translation(shadowPadPx, shadowPadPx));
            winrt::com_ptr<ID2D1SolidColorBrush> blackBrush;
            resCtx->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, 1), blackBrush.put());
            resCtx->FillGeometry(d2dGeom.get(), blackBrush.get());
            resCtx->EndDraw();
            resCtx->SetTransform(D2D1::Matrix3x2F::Identity());
            resCtx->SetTarget(nullptr);
            shadowCmd->Close();
        }
    }

    const float shadowOpacity = m_theme.dark ? 0.45f : 0.22f;
    m_host->Draw(m_shadowSurface, surfW, surfH, [&](ID2D1DeviceContext* ctx) {
        if (shadowCmd) {
            winrt::com_ptr<ID2D1Effect> shadowFx;
            if (SUCCEEDED(ctx->CreateEffect(CLSID_D2D1Shadow, shadowFx.put())) && shadowFx) {
                shadowFx->SetInput(0, shadowCmd.get());
                shadowFx->SetValue(D2D1_SHADOW_PROP_BLUR_STANDARD_DEVIATION, 3.6f * m_dpiScale);
                shadowFx->SetValue(D2D1_SHADOW_PROP_COLOR, D2D1::Vector4F(0.0f, 0.0f, 0.0f, shadowOpacity));
                shadowFx->SetValue(D2D1_SHADOW_PROP_OPTIMIZATION, D2D1_SHADOW_OPTIMIZATION_BALANCED);
                ctx->DrawImage(shadowFx.get(), D2D1::Point2F(0.0f, 1.5f * m_dpiScale));
            }
        }
    });
    m_shadow.Size({static_cast<float>(surfW), static_cast<float>(surfH)});

    // 3. 前景层：1px 描边 + DirectWrite 文本
    const int fgW = static_cast<int>(std::ceil(bubbleWPx + 2.0f));
    const int fgH = static_cast<int>(std::ceil(totalHPx + 2.0f));
    if (!m_fgSurface) {
        m_fgSurface = m_host->CreateDrawingSurface(fgW, fgH);
        auto b = m_host->GetCompositor().CreateSurfaceBrush(m_fgSurface);
        b.Stretch(wuc::CompositionStretch::Fill);
        m_foreground.Brush(b);
    } else {
        m_fgSurface.Resize({fgW, fgH});
    }

    const Theme theme = m_theme;
    const float line = std::max(1.0f, std::round(1.0f * m_dpiScale));
    m_host->Draw(m_fgSurface, fgW, fgH, [&](ID2D1DeviceContext* ctx) {
        D2D1_MATRIX_3X2_F baseTransform{};
        ctx->GetTransform(&baseTransform);
        ctx->SetTransform(D2D1::Matrix3x2F::Translation(1.0f, 1.0f) * baseTransform);
        winrt::com_ptr<ID2D1SolidColorBrush> borderBrush;
        ctx->CreateSolidColorBrush(theme.tooltipBorder.ToD2D(), borderBrush.put());
        ctx->DrawGeometry(d2dGeom.get(), borderBrush.get(), line);

        winrt::com_ptr<ID2D1SolidColorBrush> textBrush;
        ctx->CreateSolidColorBrush(theme.tooltipText.ToD2D(), textBrush.put());
        ctx->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        winrt::com_ptr<IDWriteTextLayout> boxLayout;
        if (SUCCEEDED(m_gfx->DWriteFactory()->CreateTextLayout(
                text.c_str(), static_cast<UINT32>(text.size()), m_textFormat.get(), bubbleWPx, bubbleHPx,
                boxLayout.put())) &&
            boxLayout) {
            ctx->DrawTextLayout(D2D1::Point2F(0.0f, -0.5f * m_dpiScale), boxLayout.get(), textBrush.get(),
                                D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
        }
    });
    m_foreground.Offset({shadowPadPx - 1.0f, shadowPadPx - 1.0f, 0.0f});
    m_foreground.Size({static_cast<float>(fgW), static_cast<float>(fgH)});
}

bool DockTooltip::Step(float dt) {
    bool animating = false;

    if (m_wantShow) {
        m_cooldownSec = 0.28f;
        const bool skipDelay = m_active || (m_opacity.value > 0.05f);
        if (!skipDelay && m_hoverHoldSec < m_delaySec) {
            m_hoverHoldSec += dt;
            animating = true;
        } else {
            const bool justAppeared = !m_active && m_opacity.value < 0.02f;
            m_active = true;

            const float margin = 8.0f;
            const float desiredLeft =
                mathx::Clamp(m_targetCenterDipX - m_bubbleW * 0.5f, margin,
                             std::max(margin, m_containerDipW - margin - m_bubbleW));
            const float desiredArrow = m_targetCenterDipX - desiredLeft;

            if (m_targetText != m_builtText || std::fabs(desiredArrow - m_builtArrowOffset) > 1.5f) {
                RebuildContent(m_targetText, desiredArrow);
                // RebuildContent 可能会因测量宽度更新 m_bubbleW，重算期望左上角
            }

            const float finalLeft =
                mathx::Clamp(m_targetCenterDipX - m_bubbleW * 0.5f, margin,
                             std::max(margin, m_containerDipW - margin - m_bubbleW));
            const float finalTop = m_targetTopDipY - 9.0f - (m_bubbleH + m_arrowH);

            if (justAppeared) {
                m_posX.Snap(finalLeft);
                m_posY.Snap(finalTop);
            } else {
                m_posX.target = finalLeft;
                m_posY.target = finalTop;
            }
        }
    } else {
        m_hoverHoldSec = 0.0f;
        if (m_cooldownSec > 0.0f) {
            m_cooldownSec = std::max(0.0f, m_cooldownSec - dt);
            if (m_cooldownSec > 0.0f) animating = true;
        }
        m_active = false;
    }

    m_opacity.target = m_active ? 1.0f : 0.0f;
    m_scale.target = m_active ? 1.0f : 0.90f;

    const SpringParams fadeParams = SpringParams::FromResponse(0.14f, 0.95f);
    const SpringParams moveParams = SpringParams::FromResponse(0.14f, 0.92f);

    animating |= m_opacity.Step(dt, fadeParams, 0.004f);
    animating |= m_scale.Step(dt, fadeParams, 0.002f);
    animating |= m_posX.Step(dt, moveParams, 0.05f);
    animating |= m_posY.Step(dt, moveParams, 0.05f);

    if (m_root) {
        const bool visible = m_opacity.value > 0.005f;
        m_root.IsVisible(visible);
        if (visible) {
            const float ox = (m_posX.value - m_shadowPad) * m_dpiScale;
            const float oy = (m_posY.value - m_shadowPad) * m_dpiScale;
            const float pivotX = (m_shadowPad + m_builtArrowOffset) * m_dpiScale;
            const float pivotY = (m_shadowPad + m_bubbleH + m_arrowH) * m_dpiScale;

            m_root.Offset({ox, oy, 0.0f});
            m_root.CenterPoint({pivotX, pivotY, 0.0f});
            m_root.Scale({m_scale.value, m_scale.value, 1.0f});
            m_root.Opacity(mathx::Clamp(m_opacity.value, 0.0f, 1.0f));
        }
    }

    return animating;
}
