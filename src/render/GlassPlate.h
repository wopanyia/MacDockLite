#pragma once

#include <string>

#include "app/Theme.h"

class CompositionHost;

struct PlateMetrics {
    int thickness = 68;                     // 底托短边厚度（px：底部 Dock 为高，左侧/右侧 Dock 为宽）
    float radius = 18.0f;                   // 圆角半径（px，整数）
    float blurSigma = 22.0f;                // 背景高斯模糊半径（px）
    float shadowSigma = 5.0f;               // 投影高斯 σ（px）
    float shadowOffsetY = 2.0f;
    int hairline = 1;                       // 描边线宽（px）
    int maxLength = 1920;                   // 底托长边最大尺寸（噪点纹理长度）
    bool vertical = false;                  // true 表示左侧/右侧竖排 Dock
    std::wstring stylePreset = L"sequoia_glass";  // sequoia_glass | obsidian_noir | pearl_frost | aurora_neon | minimal_float
};

// macOS 风格毛玻璃底托（支持 5 种外观美化预设）：
//   Shadow(NineGrid) → Plate[RoundedClip]{ HostBackdrop(系统模糊) → Tint → Noise } → Border(NineGrid)
// 长度变化只改 Visual 的 Offset/Size，不重绘任何像素。
class GlassPlate {
public:
    void Initialize(CompositionHost& host);
    wuc::Visual Root() const { return m_root; }

    void Rebuild(const PlateMetrics& metrics, const Theme& theme);
    void ApplyTheme(const Theme& theme);
    void Redraw();
    void SetBounds(float x, float y, float width, float height);
    const wuc::CompositionBackdropBrush& HostBackdrop() const { return m_hostBackdrop; }
    bool BackdropSupported() const { return m_backdropSupported; }

private:
    Theme EffectivePresetTheme() const;
    void RenderShadow();
    void RenderBorder();
    void RenderNoise();
    void RebuildBackdropBrush();
    void ApplyColors();

    CompositionHost* m_host = nullptr;
    PlateMetrics m_metrics{};
    Theme m_theme{};
    bool m_backdropSupported = false;
    wuc::CompositionBackdropBrush m_hostBackdrop{nullptr};

    wuc::ContainerVisual m_root{nullptr};
    wuc::SpriteVisual m_shadow{nullptr};
    wuc::ContainerVisual m_plate{nullptr};
    wuc::CompositionRoundedRectangleGeometry m_clipGeometry{nullptr};
    wuc::SpriteVisual m_backdrop{nullptr};
    wuc::SpriteVisual m_tint{nullptr};
    wuc::CompositionColorBrush m_tintBrush{nullptr};
    wuc::SpriteVisual m_noise{nullptr};
    wuc::SpriteVisual m_border{nullptr};

    wuc::CompositionDrawingSurface m_shadowSurface{nullptr};
    wuc::CompositionDrawingSurface m_borderSurface{nullptr};
    wuc::CompositionDrawingSurface m_noiseSurface{nullptr};
    float m_shadowExtent = 0.0f;
    int m_shadowSide = 0;
    int m_borderW = 0;
    int m_borderH = 0;
};
