#include "pch.h"

#include "core/Log.h"
#include "core/MathUtil.h"
#include "render/BackdropEffects.h"
#include "render/CompositionHost.h"
#include "render/GlassPlate.h"

void GlassPlate::Initialize(CompositionHost& host) {
    m_host = &host;
    const auto& c = host.GetCompositor();

    m_root = c.CreateContainerVisual();
    m_shadow = c.CreateSpriteVisual();

    m_plate = c.CreateContainerVisual();
    m_clipGeometry = c.CreateRoundedRectangleGeometry();
    m_plate.Clip(c.CreateGeometricClip(m_clipGeometry));

    m_backdrop = c.CreateSpriteVisual();
    m_backdrop.RelativeSizeAdjustment({1.0f, 1.0f});
    try {
        m_hostBackdrop = c.CreateHostBackdropBrush();
        m_backdropSupported = true;
    } catch (const winrt::hresult_error& e) {
        LOG(L"HostBackdropBrush unavailable (0x%08X), using solid plate", static_cast<unsigned>(e.code().value));
        m_backdropSupported = false;
    }

    m_tintBrush = c.CreateColorBrush();
    m_tint = c.CreateSpriteVisual();
    m_tint.RelativeSizeAdjustment({1.0f, 1.0f});
    m_tint.Brush(m_tintBrush);

    m_noise = c.CreateSpriteVisual();
    m_border = c.CreateSpriteVisual();

    m_plate.Children().InsertAtTop(m_backdrop);
    m_plate.Children().InsertAtTop(m_tint);
    m_plate.Children().InsertAtTop(m_noise);

    m_root.Children().InsertAtTop(m_shadow);
    m_root.Children().InsertAtTop(m_plate);
    m_root.Children().InsertAtTop(m_border);
}

Theme GlassPlate::EffectivePresetTheme() const {
    Theme t = m_theme;
    const std::wstring& p = m_metrics.stylePreset;
    if (p == L"obsidian_noir") {
        const uint8_t alpha = static_cast<uint8_t>(std::clamp(static_cast<int>(t.tint.a) + 34, 80, 242));
        t.dark = true;
        t.tint = {10, 12, 18, alpha};
        t.solidTint = {14, 16, 22, 246};
        t.outerBorder = {0, 0, 0, 185};
        t.innerTop = {175, 206, 255, 118};
        t.innerBottom = {120, 150, 220, 32};
        t.shadowOpacity = 0.56f;
    } else if (p == L"pearl_frost") {
        const uint8_t alpha = static_cast<uint8_t>(std::clamp(static_cast<int>(t.tint.a) + 22, 95, 236));
        t.dark = false;
        t.tint = {246, 249, 255, alpha};
        t.solidTint = {244, 247, 252, 246};
        t.outerBorder = {120, 140, 175, 68};
        t.innerTop = {255, 255, 255, 235};
        t.innerBottom = {255, 255, 255, 132};
        t.shadowOpacity = 0.28f;
    } else if (p == L"aurora_neon") {
        const uint8_t alpha = static_cast<uint8_t>(std::clamp(static_cast<int>(t.tint.a) + 18, 80, 232));
        t.dark = true;
        t.tint = {16, 18, 34, alpha};
        t.solidTint = {20, 22, 40, 244};
        t.outerBorder = {32, 210, 255, 160};
        t.innerTop = {88, 226, 255, 196};
        t.innerBottom = {236, 92, 255, 164};
        t.shadowOpacity = 0.50f;
    } else {
        // sequoia_glass (液态冰晶高光折射强化)
        t.innerTop.a = static_cast<uint8_t>(std::min(255, static_cast<int>(t.innerTop.a) + 46));
        t.innerBottom.a = static_cast<uint8_t>(std::min(255, static_cast<int>(t.innerBottom.a) + 22));
    }
    return t;
}

void GlassPlate::Rebuild(const PlateMetrics& metrics, const Theme& theme) {
    m_metrics = metrics;
    m_theme = theme;

    if (m_metrics.stylePreset == L"minimal_float") {
        m_root.IsVisible(false);
        return;
    }
    m_root.IsVisible(true);

    const auto& c = m_host->GetCompositor();
    const float radius = std::min(m_metrics.radius, m_metrics.thickness * 0.48f);
    m_metrics.radius = radius;
    m_clipGeometry.CornerRadius({radius, radius});

    // ---- 投影：九宫格拉伸，横竖方向均零重绘 ----
    m_shadowExtent = std::ceil(m_metrics.shadowSigma * 3.0f);
    const int corner = static_cast<int>(m_shadowExtent + radius);
    m_shadowSide = corner * 2 + 2;
    m_shadowSurface = m_host->CreateDrawingSurface(m_shadowSide, m_shadowSide);
    {
        auto surfaceBrush = c.CreateSurfaceBrush(m_shadowSurface);
        surfaceBrush.Stretch(wuc::CompositionStretch::Fill);
        auto nineGrid = c.CreateNineGridBrush();
        nineGrid.Source(surfaceBrush);
        nineGrid.SetInsets(static_cast<float>(corner));
        m_shadow.Brush(nineGrid);
    }

    // ---- 描边 + 液态玻璃折射内高光 ----
    const int capInset = static_cast<int>(radius) + 2;
    if (!m_metrics.vertical) {
        m_borderW = capInset * 2 + 2;
        m_borderH = std::max(8, m_metrics.thickness);
        m_borderSurface = m_host->CreateDrawingSurface(m_borderW, m_borderH);
        auto surfaceBrush = c.CreateSurfaceBrush(m_borderSurface);
        surfaceBrush.Stretch(wuc::CompositionStretch::Fill);
        auto nineGrid = c.CreateNineGridBrush();
        nineGrid.Source(surfaceBrush);
        const int top = m_borderH / 2;
        const int bottom = std::max(0, m_borderH - top - 1);
        nineGrid.SetInsets(static_cast<float>(capInset), static_cast<float>(top),
                           static_cast<float>(capInset), static_cast<float>(bottom));
        m_border.Brush(nineGrid);
    } else {
        m_borderW = std::max(8, m_metrics.thickness);
        m_borderH = capInset * 2 + 2;
        m_borderSurface = m_host->CreateDrawingSurface(m_borderW, m_borderH);
        auto surfaceBrush = c.CreateSurfaceBrush(m_borderSurface);
        surfaceBrush.Stretch(wuc::CompositionStretch::Fill);
        auto nineGrid = c.CreateNineGridBrush();
        nineGrid.Source(surfaceBrush);
        const int left = m_borderW / 2;
        const int right = std::max(0, m_borderW - left - 1);
        nineGrid.SetInsets(static_cast<float>(left), static_cast<float>(capInset),
                           static_cast<float>(right), static_cast<float>(capInset));
        m_border.Brush(nineGrid);
    }

    // ---- 噪点：消除模糊后的色带 ----
    const int noiseW = m_metrics.vertical ? std::max(8, m_metrics.thickness) : std::max(8, m_metrics.maxLength);
    const int noiseH = m_metrics.vertical ? std::max(8, m_metrics.maxLength) : std::max(8, m_metrics.thickness);
    m_noiseSurface = m_host->CreateDrawingSurface(noiseW, noiseH);
    {
        auto surfaceBrush = c.CreateSurfaceBrush(m_noiseSurface);
        surfaceBrush.Stretch(wuc::CompositionStretch::None);
        surfaceBrush.HorizontalAlignmentRatio(0.0f);
        surfaceBrush.VerticalAlignmentRatio(0.0f);
        m_noise.Brush(surfaceBrush);
        m_noise.Size({static_cast<float>(noiseW), static_cast<float>(noiseH)});
    }

    RebuildBackdropBrush();
    Redraw();
    ApplyColors();
}

void GlassPlate::RebuildBackdropBrush() {
    if (!m_backdropSupported || !m_hostBackdrop) return;
    const auto& c = m_host->GetCompositor();
    try {
        const float sat = (m_metrics.stylePreset == L"aurora_neon") ? 2.15f : 1.96f;
        const float sigma = std::max(m_metrics.blurSigma, 24.0f);
        m_backdrop.Brush(RenderFx::CreateFrostedBackdropBrush(c, m_hostBackdrop, sigma, sat));
    } catch (const winrt::hresult_error& e) {
        LOG(L"GlassPlate: CreateEffectFactory failed (0x%08X), using solid plate",
            static_cast<unsigned>(e.code().value));
        m_backdropSupported = false;
    }
}

void GlassPlate::ApplyTheme(const Theme& theme) {
    m_theme = theme;
    if (m_metrics.stylePreset == L"minimal_float" || !m_shadowSurface) return;
    RenderShadow();
    RenderBorder();
    ApplyColors();
}

void GlassPlate::Redraw() {
    if (m_metrics.stylePreset == L"minimal_float" || !m_shadowSurface) return;
    RenderShadow();
    RenderBorder();
    RenderNoise();
}

void GlassPlate::SetBounds(float x, float y, float width, float height) {
    m_plate.Offset({x, y, 0.0f});
    m_plate.Size({width, height});
    m_clipGeometry.Size({width, height});

    m_border.Offset({x, y, 0.0f});
    m_border.Size({width, height});

    const float e = m_shadowExtent;
    m_shadow.Offset({x - e, y - e + m_metrics.shadowOffsetY, 0.0f});
    m_shadow.Size({width + 2.0f * e, height + 2.0f * e});
}

void GlassPlate::RenderShadow() {
    const Theme eff = EffectivePresetTheme();
    const int side = m_shadowSide;
    const float half = side * 0.5f;
    const float halfSize = half - m_shadowExtent;
    const float radius = m_metrics.radius;
    const float sigma = std::max(0.5f, m_metrics.shadowSigma);
    const float opacity = eff.shadowOpacity;

    std::vector<uint8_t> pixels(static_cast<size_t>(side) * side * 4, 0);
    for (int y = 0; y < side; ++y) {
        for (int x = 0; x < side; ++x) {
            const float dx = std::fabs(x + 0.5f - half) - (halfSize - radius);
            const float dy = std::fabs(y + 0.5f - half) - (halfSize - radius);
            const float ox = std::max(dx, 0.0f);
            const float oy = std::max(dy, 0.0f);
            const float sdf = std::sqrt(ox * ox + oy * oy) + std::min(std::max(dx, dy), 0.0f) - radius;
            const float a = mathx::Clamp(opacity * 0.5f * std::erfc(sdf / (sigma * 1.41421356f)), 0.0f, 1.0f);
            pixels[(static_cast<size_t>(y) * side + x) * 4 + 3] = static_cast<uint8_t>(std::lround(a * 255.0f));
        }
    }
    m_host->Upload(m_shadowSurface, side, side, pixels.data());
}

void GlassPlate::RenderBorder() {
    const float w = static_cast<float>(m_borderW);
    const float h = static_cast<float>(m_borderH);
    const float radius = m_metrics.radius;
    const float line = static_cast<float>(m_metrics.hairline);
    const Theme theme = EffectivePresetTheme();
    const bool aurora = (m_metrics.stylePreset == L"aurora_neon");

    m_host->Draw(m_borderSurface, m_borderW, m_borderH, [&](ID2D1DeviceContext* ctx) {
        if (aurora) {
            const D2D1_GRADIENT_STOP aStops[3] = {
                {0.0f, D2D1::ColorF(0.16f, 0.90f, 1.0f, 0.88f)},
                {0.5f, D2D1::ColorF(0.45f, 0.42f, 1.0f, 0.80f)},
                {1.0f, D2D1::ColorF(0.98f, 0.34f, 0.86f, 0.88f)},
            };
            winrt::com_ptr<ID2D1GradientStopCollection> aCol;
            ctx->CreateGradientStopCollection(aStops, 3, aCol.put());
            winrt::com_ptr<ID2D1LinearGradientBrush> aGrad;
            ctx->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(D2D1::Point2F(0, 0), D2D1::Point2F(w, h)),
                                           aCol.get(), aGrad.put());
            const float o = line * 0.75f;
            ctx->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(o, o, w - o, h - o), radius - o, radius - o),
                                      aGrad.get(), line * 1.5f);
            return;
        }

        // iOS 26 / macOS Tahoe 液态玻璃折射表面：顶部弧面光带 + 底部柔光回弹 + 纯净菲涅耳高光边（无黑线外框！）
        const D2D1_ROUNDED_RECT fullRR = D2D1::RoundedRect(D2D1::RectF(0.0f, 0.0f, w, h), radius, radius);
        {
            const D2D1_GRADIENT_STOP sheenStops[3] = {
                {0.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, theme.dark ? 0.22f : 0.44f)},
                {0.38f, D2D1::ColorF(0.92f, 0.96f, 1.0f, theme.dark ? 0.04f : 0.10f)},
                {1.0f, D2D1::ColorF(0.86f, 0.93f, 1.0f, theme.dark ? 0.07f : 0.16f)},
            };
            winrt::com_ptr<ID2D1GradientStopCollection> sheenCol;
            ctx->CreateGradientStopCollection(sheenStops, 3, sheenCol.put());
            winrt::com_ptr<ID2D1LinearGradientBrush> sheenGrad;
            ctx->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties(D2D1::Point2F(0, 0),
                                                    m_metrics.vertical ? D2D1::Point2F(w, 0) : D2D1::Point2F(0, h)),
                sheenCol.get(), sheenGrad.put());
            ctx->FillRoundedRectangle(fullRR, sheenGrad.get());
        }

        const D2D1_GRADIENT_STOP stops[3] = {
            {0.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, theme.dark ? 0.64f : 0.92f)},
            {0.48f, D2D1::ColorF(0.88f, 0.94f, 1.0f, theme.dark ? 0.18f : 0.42f)},
            {1.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, theme.dark ? 0.40f : 0.74f)},
        };
        winrt::com_ptr<ID2D1GradientStopCollection> collection;
        ctx->CreateGradientStopCollection(stops, 3, collection.put());
        winrt::com_ptr<ID2D1LinearGradientBrush> gradient;
        ctx->CreateLinearGradientBrush(
            D2D1::LinearGradientBrushProperties(D2D1::Point2F(0, 0),
                                                m_metrics.vertical ? D2D1::Point2F(w, 0) : D2D1::Point2F(0, h)),
            collection.get(), gradient.put());
        const float rimW = std::max(1.15f, line * 1.25f);
        const float o = rimW * 0.5f;
        ctx->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(o, o, w - o, h - o),
                                                    std::max(1.0f, radius - o), std::max(1.0f, radius - o)),
                                  gradient.get(), rimW);
    });
}

void GlassPlate::RenderNoise() {
    const int w = m_metrics.vertical ? std::max(8, m_metrics.thickness) : std::max(8, m_metrics.maxLength);
    const int h = m_metrics.vertical ? std::max(8, m_metrics.maxLength) : std::max(8, m_metrics.thickness);
    std::vector<uint8_t> pixels(static_cast<size_t>(w) * h * 4);
    std::minstd_rand rng(0x5EED);
    std::uniform_int_distribution<int> dist(0, 255);
    for (size_t i = 0; i < pixels.size(); i += 4) {
        const auto a = static_cast<uint8_t>(dist(rng));
        const uint8_t v = (dist(rng) & 1) ? a : 0;
        pixels[i + 0] = v;
        pixels[i + 1] = v;
        pixels[i + 2] = v;
        pixels[i + 3] = a;
    }
    m_host->Upload(m_noiseSurface, w, h, pixels.data());
}

void GlassPlate::ApplyColors() {
    const Theme eff = EffectivePresetTheme();
    const bool glass = m_backdropSupported && eff.transparency;
    m_backdrop.IsVisible(glass);
    m_tintBrush.Color((glass ? eff.tint : eff.solidTint).ToWinRT());
    m_noise.Opacity(eff.noiseOpacity);
}
