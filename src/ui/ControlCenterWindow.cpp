#include "pch.h"

#include <cstdio>
#include <cwchar>

#include "core/Log.h"
#include "core/MathUtil.h"
#include "render/BackdropEffects.h"
#include "render/CompositionHost.h"
#include "render/GraphicsDevice.h"
#include "render/LiquidGlass.h"
#include "ui/ControlCenterWindow.h"
#include "ui/MacIcons.h"

#ifndef DWMWA_USE_HOSTBACKDROPBRUSH
#define DWMWA_USE_HOSTBACKDROPBRUSH 17
#endif

namespace {

constexpr wchar_t kCcClass[] = L"MacDockControlCenter";

// ---- 面板布局常量（单位：DIP，相对面板左上角） ----
constexpr float kPanelW = 320.0f;
constexpr float kPanelH = 428.0f;
constexpr float kPad = 14.0f;
constexpr float kInnerW = kPanelW - kPad * 2.0f;   // 292
constexpr float kTileH = 72.0f;
constexpr float kTileGap = 10.0f;
constexpr float kTileW = (kInnerW - kTileGap) * 0.5f;  // 141
constexpr float kSliderH = 58.0f;
constexpr float kMiniH = 54.0f;
constexpr float kMiniGap = 8.0f;
constexpr float kMiniW = (kInnerW - kMiniGap * 2.0f) / 3.0f;
constexpr float kSettingsH = 34.0f;

constexpr float kTileRow1Y = kPad;                        // 14
constexpr float kTileRow2Y = kTileRow1Y + kTileH + kTileGap;  // 96
constexpr float kSlider1Y = kTileRow2Y + kTileH + kTileGap;   // 178
constexpr float kSlider2Y = kSlider1Y + kSliderH + kTileGap;  // 246
constexpr float kMiniY = kSlider2Y + kSliderH + 12.0f;        // 316
constexpr float kSettingsY = kMiniY + kMiniH + kTileGap;      // 380

const D2D1_COLOR_F kAccentBlue = D2D1::ColorF(0.04f, 0.52f, 1.00f, 1.0f);
const D2D1_COLOR_F kAccentGray = D2D1::ColorF(0.36f, 0.40f, 0.48f, 1.0f);
const D2D1_COLOR_F kAccentCyan = D2D1::ColorF(0.10f, 0.72f, 0.92f, 1.0f);
const D2D1_COLOR_F kAccentGreen = D2D1::ColorF(0.18f, 0.74f, 0.38f, 1.0f);
const D2D1_COLOR_F kAccentPurple = D2D1::ColorF(0.52f, 0.34f, 0.96f, 1.0f);

struct RectDip {
    float l, t, r, b;
    float Width() const { return r - l; }
    float Height() const { return b - t; }
    float Cx() const { return (l + r) * 0.5f; }
    float Cy() const { return (t + b) * 0.5f; }
};

void DrawTextLine(GraphicsDevice* gfx, ID2D1DeviceContext* ctx, IDWriteTextFormat* fmt,
                  const std::wstring& text, float leftPx, float topPx, float maxWidthPx, float heightPx,
                  ID2D1Brush* brush) {
    if (!gfx || !fmt || text.empty()) return;
    winrt::com_ptr<IDWriteTextLayout> layout;
    if (FAILED(gfx->DWriteFactory()->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), fmt,
                                                      maxWidthPx, heightPx, layout.put())) ||
        !layout) {
        return;
    }
    ctx->DrawTextLayout(D2D1::Point2F(leftPx, topPx), layout.get(), brush,
                        D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
}

}  // namespace

ControlCenterWindow::~ControlCenterWindow() {
    if (m_hwnd) DestroyWindow(m_hwnd);
}

void ControlCenterWindow::Initialize(HINSTANCE hInst, CompositionHost& host, GraphicsDevice& gfx) {
    m_hInst = hInst;
    m_host = &host;
    m_gfx = &gfx;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpfnWndProc = &ControlCenterWindow::WndProc;
    wc.lpszClassName = kCcClass;
    RegisterClassExW(&wc);

    const DWORD exStyle = WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOOLWINDOW | WS_EX_TOPMOST;
    m_hwnd = CreateWindowExW(exStyle, kCcClass, L"MacDockControlCenter", WS_POPUP, 0, 0, 100, 100,
                             nullptr, nullptr, hInst, this);
    if (!m_hwnd) winrt::throw_last_error();

    const BOOL enableBackdrop = TRUE;
    DwmSetWindowAttribute(m_hwnd, DWMWA_USE_HOSTBACKDROPBRUSH, &enableBackdrop, sizeof(enableBackdrop));

    const auto& c = host.GetCompositor();
    const auto desktopInterop = c.as<ABI::Windows::UI::Composition::Desktop::ICompositorDesktopInterop>();
    winrt::check_hresult(desktopInterop->CreateDesktopWindowTarget(
        m_hwnd, TRUE,
        reinterpret_cast<ABI::Windows::UI::Composition::Desktop::IDesktopWindowTarget**>(
            winrt::put_abi(m_target))));

    m_root = c.CreateContainerVisual();
    m_root.RelativeSizeAdjustment({1.0f, 1.0f});
    m_target.Root(m_root);

    m_shadow = c.CreateSpriteVisual();
    m_plate = c.CreateContainerVisual();
    m_clipGeometry = c.CreateRoundedRectangleGeometry();
    m_plate.Clip(c.CreateGeometricClip(m_clipGeometry));

    m_backdrop = c.CreateSpriteVisual();
    m_backdrop.RelativeSizeAdjustment({1.0f, 1.0f});
    try {
        m_hostBackdrop = c.CreateHostBackdropBrush();
        m_backdropSupported = true;
    } catch (const winrt::hresult_error&) {
        m_backdropSupported = false;
    }

    m_tintBrush = c.CreateColorBrush();
    m_tint = c.CreateSpriteVisual();
    m_tint.RelativeSizeAdjustment({1.0f, 1.0f});
    m_tint.Brush(m_tintBrush);

    m_plate.Children().InsertAtTop(m_backdrop);
    m_plate.Children().InsertAtTop(m_tint);

    m_content = c.CreateSpriteVisual();

    m_root.Children().InsertAtTop(m_shadow);
    m_root.Children().InsertAtTop(m_plate);
    m_root.Children().InsertAtTop(m_content);
}

void ControlCenterWindow::Layout() {
    m_hits.clear();

    auto pushTile = [this](const RectDip& rc, int action, bool enabled) {
        HitRect h;
        h.left = rc.l;
        h.top = rc.t;
        h.right = rc.r;
        h.bottom = rc.b;
        h.kind = HitKind::Tile;
        h.action = action;
        h.enabled = enabled;
        m_hits.push_back(h);
    };
    auto pushSlider = [this](const RectDip& rc, int action, bool enabled) {
        HitRect h;
        h.left = rc.l;
        h.top = rc.t;
        h.right = rc.r;
        h.bottom = rc.b;
        h.kind = HitKind::Slider;
        h.action = action;
        h.enabled = enabled;
        m_hits.push_back(h);
    };

    // 2×2 连接磁贴：WiFi / 蓝牙 / 深色模式 / 夜览
    pushTile({kPad, kTileRow1Y, kPad + kTileW, kTileRow1Y + kTileH}, kCcToggleWifi,
             m_state.wifiAvailable);
    pushTile({kPad + kTileW + kTileGap, kTileRow1Y, kPad + kInnerW, kTileRow1Y + kTileH},
             kCcToggleBluetooth, m_state.bluetoothAvailable);
    pushTile({kPad, kTileRow2Y, kPad + kTileW, kTileRow2Y + kTileH}, kCcToggleDarkMode, true);
    pushTile({kPad + kTileW + kTileGap, kTileRow2Y, kPad + kInnerW, kTileRow2Y + kTileH},
             kCcOpenNightLight, true);

    pushSlider({kPad, kSlider1Y, kPad + kInnerW, kSlider1Y + kSliderH}, kCcSetBrightness,
               m_state.brightnessAvailable);
    pushSlider({kPad, kSlider2Y, kPad + kInnerW, kSlider2Y + kSliderH}, kCcSetVolume,
               m_state.volumeAvailable);

    for (int i = 0; i < 3; ++i) {
        const float left = kPad + static_cast<float>(i) * (kMiniW + kMiniGap);
        int action = kCcToggleTaskbarTransparent;
        if (i == 1) action = kCcToggleDesktopIcons;
        if (i == 2) action = kCcToggleAutoHideDock;
        pushTile({left, kMiniY, left + kMiniW, kMiniY + kMiniH}, action, true);
    }

    pushTile({kPad, kSettingsY, kPad + kInnerW, kSettingsY + kSettingsH}, kCcOpenSystemSettings, true);
}

void ControlCenterWindow::RebuildBackdropBrush() {
    if (!m_host || !m_backdrop) return;
    const bool glass = m_backdropSupported && m_theme.transparency && m_hostBackdrop;
    m_backdrop.IsVisible(glass);
    if (glass) {
        try {
            m_backdrop.Brush(
                RenderFx::CreateFrostedBackdropBrush(m_host->GetCompositor(), m_hostBackdrop, 30.0f * m_dpiScale,
                                                     1.96f));
        } catch (const winrt::hresult_error&) {
            m_backdrop.IsVisible(false);
        }
    }

    const RgbaColor tint = m_theme.dark ? (glass ? RgbaColor{18, 21, 30, 132} : RgbaColor{30, 32, 40, 244})
                                        : (glass ? RgbaColor{244, 248, 255, 150} : RgbaColor{245, 247, 251, 247});
    m_tintBrush.Color(tint.ToWinRT());
}

void ControlCenterWindow::Show(int anchorScreenX, int anchorScreenY, const Theme& theme, float dpiScale,
                               const ControlCenterState& state, ActionCallback onAction) {
    if (!m_hwnd || !m_gfx) return;

    m_theme = theme;
    m_dpiScale = std::max(1.0f, dpiScale);
    m_state = state;
    m_onAction = std::move(onAction);
    m_anchorX = anchorScreenX;
    m_anchorY = anchorScreenY;
    m_hoverIndex = -1;
    m_pressedIndex = -1;
    m_draggingSlider = -1;

    // 文字排版格式（每次 Show 按当前 DPI 重建）
    m_titleFormat = nullptr;
    m_subFormat = nullptr;
    m_gfx->DWriteFactory()->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                             DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                             11.5f * m_dpiScale, L"", m_titleFormat.put());
    m_gfx->DWriteFactory()->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                                             DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                             9.0f * m_dpiScale, L"", m_subFormat.put());
    for (auto* fmt : {m_titleFormat.get(), m_subFormat.get()}) {
        if (!fmt) continue;
        fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        winrt::com_ptr<IDWriteInlineObject> ellipsis;
        if (SUCCEEDED(m_gfx->DWriteFactory()->CreateEllipsisTrimmingSign(fmt, ellipsis.put()))) {
            DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            fmt->SetTrimming(&trim, ellipsis.get());
        }
    }

    Layout();

    const float padPx = std::round(m_shadowPadDip * m_dpiScale);
    const float wPx = std::round(kPanelW * m_dpiScale);
    const float hPx = std::round(kPanelH * m_dpiScale);
    const int winW = static_cast<int>(wPx + padPx * 2.0f);
    const int winH = static_cast<int>(hPx + padPx * 2.0f);

    HMONITOR mon = MonitorFromPoint(POINT{anchorScreenX, anchorScreenY}, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(mon, &mi);

    const int marginPx = static_cast<int>(6.0f * m_dpiScale);
    int left = anchorScreenX - winW / 2;
    int top = anchorScreenY - winH - static_cast<int>(8.0f * m_dpiScale);
    left = std::clamp(left, static_cast<int>(mi.rcMonitor.left + marginPx),
                      static_cast<int>(mi.rcMonitor.right - marginPx - winW));
    top = std::clamp(top, static_cast<int>(mi.rcMonitor.top + marginPx),
                     static_cast<int>(mi.rcMonitor.bottom - marginPx - winH));

    const float rPx = std::round(20.0f * m_dpiScale);
    m_clipGeometry.CornerRadius({rPx, rPx});
    m_clipGeometry.Size({wPx, hPx});
    m_plate.Offset({padPx, padPx, 0.0f});
    m_plate.Size({wPx, hPx});
    m_shadow.Offset({0.0f, 0.0f, 0.0f});
    m_shadow.Size({static_cast<float>(winW), static_cast<float>(winH)});
    m_content.Offset({padPx, padPx, 0.0f});
    m_content.Size({wPx, hPx});

    RebuildBackdropBrush();
    RedrawShadow();
    RedrawContent();

    SetWindowPos(m_hwnd, HWND_TOPMOST, left, top, winW, winH, SWP_SHOWWINDOW);
    SetForegroundWindow(m_hwnd);
    m_visible = true;
}

void ControlCenterWindow::Hide() {
    if (!m_visible) return;
    m_visible = false;
    m_hoverIndex = -1;
    m_pressedIndex = -1;
    m_draggingSlider = -1;
    if (GetCapture() == m_hwnd) ReleaseCapture();
    ShowWindow(m_hwnd, SW_HIDE);
}

void ControlCenterWindow::UpdateState(const ControlCenterState& state) {
    m_state = state;
    if (!m_visible) return;
    Layout();
    RedrawContent();
}

void ControlCenterWindow::RedrawShadow() {
    const float padPx = std::round(m_shadowPadDip * m_dpiScale);
    const float wPx = std::round(kPanelW * m_dpiScale);
    const float hPx = std::round(kPanelH * m_dpiScale);
    const int winW = static_cast<int>(wPx + padPx * 2.0f);
    const int winH = static_cast<int>(hPx + padPx * 2.0f);

    if (!m_shadowSurface) {
        m_shadowSurface = m_host->CreateDrawingSurface(winW, winH);
        auto b = m_host->GetCompositor().CreateSurfaceBrush(m_shadowSurface);
        b.Stretch(wuc::CompositionStretch::Fill);
        m_shadow.Brush(b);
    } else {
        m_shadowSurface.Resize({winW, winH});
    }

    const float rPx = std::round(20.0f * m_dpiScale);
    winrt::com_ptr<ID2D1CommandList> cmd;
    if (auto* resCtx = m_gfx->ResourceContext()) {
        if (SUCCEEDED(resCtx->CreateCommandList(cmd.put())) && cmd) {
            resCtx->SetTarget(cmd.get());
            resCtx->BeginDraw();
            resCtx->Clear(D2D1::ColorF(0, 0, 0, 0));
            winrt::com_ptr<ID2D1SolidColorBrush> black;
            resCtx->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, 1), black.put());
            resCtx->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(padPx, padPx, padPx + wPx, padPx + hPx), rPx, rPx), black.get());
            resCtx->EndDraw();
            resCtx->SetTarget(nullptr);
            cmd->Close();
        }
    }

    const float alpha = m_theme.dark ? 0.52f : 0.26f;
    m_host->Draw(m_shadowSurface, winW, winH, [&](ID2D1DeviceContext* ctx) {
        if (!cmd) return;
        winrt::com_ptr<ID2D1Effect> fx;
        if (SUCCEEDED(ctx->CreateEffect(CLSID_D2D1Shadow, fx.put())) && fx) {
            fx->SetInput(0, cmd.get());
            fx->SetValue(D2D1_SHADOW_PROP_BLUR_STANDARD_DEVIATION, 7.0f * m_dpiScale);
            fx->SetValue(D2D1_SHADOW_PROP_COLOR, D2D1::Vector4F(0.0f, 0.0f, 0.0f, alpha));
            fx->SetValue(D2D1_SHADOW_PROP_OPTIMIZATION, D2D1_SHADOW_OPTIMIZATION_BALANCED);
            ctx->DrawImage(fx.get(), D2D1::Point2F(0.0f, 3.0f * m_dpiScale));
        }
    });
}

void ControlCenterWindow::RedrawContent() {
    const int wPx = std::max(1, static_cast<int>(std::round(kPanelW * m_dpiScale)));
    const int hPx = std::max(1, static_cast<int>(std::round(kPanelH * m_dpiScale)));

    if (!m_contentSurface) {
        m_contentSurface = m_host->CreateDrawingSurface(wPx, hPx);
        auto b = m_host->GetCompositor().CreateSurfaceBrush(m_contentSurface);
        b.Stretch(wuc::CompositionStretch::Fill);
        m_content.Brush(b);
    } else {
        m_contentSurface.Resize({wPx, hPx});
    }

    const float s = m_dpiScale;
    const bool dark = m_theme.dark;
    const float rPx = std::round(20.0f * s);

    // 拷贝一份用于绘制，避免回调里改动结构
    const ControlCenterState st = m_state;
    const int hoverIndex = m_hoverIndex;
    const std::vector<HitRect> hits = m_hits;

    m_host->Draw(m_contentSurface, wPx, hPx, [&](ID2D1DeviceContext* ctx) {
        ctx->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        LiquidGlass::DrawGlassShell(ctx, D2D1::RectF(0.0f, 0.0f, static_cast<float>(wPx),
                                                     static_cast<float>(hPx)),
                                    rPx, dark, s);

        winrt::com_ptr<ID2D1SolidColorBrush> textBrush, dimBrush, whiteBrush, disabledBrush;
        ctx->CreateSolidColorBrush(m_theme.tooltipText.ToD2D(), textBrush.put());
        D2D1_COLOR_F dimCol = m_theme.tooltipText.ToD2D();
        dimCol.a *= 0.62f;
        ctx->CreateSolidColorBrush(dimCol, dimBrush.put());
        ctx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f), whiteBrush.put());
        D2D1_COLOR_F disCol = m_theme.tooltipText.ToD2D();
        disCol.a *= 0.32f;
        ctx->CreateSolidColorBrush(disCol, disabledBrush.put());

        auto findHit = [&](int idx, HitRect& out) {
            if (idx < 0 || static_cast<size_t>(idx) >= hits.size()) return false;
            out = hits[idx];
            return true;
        };
        (void)findHit;

        // ---------- 2×2 连接磁贴 ----------
        struct TileSpec {
            int action;
            const wchar_t* title;
            const wchar_t* subtitle;
            D2D1_COLOR_F accent;
            float iconSize;
        };
        const TileSpec tileSpecs[4] = {
            {kCcToggleWifi, L"Wi-Fi", st.wifiAvailable ? (st.wifiOn ? L"已连接" : L"已关闭") : L"不可用",
             kAccentBlue, 17.0f},
            {kCcToggleBluetooth, L"蓝牙", st.bluetoothAvailable ? (st.bluetoothOn ? L"已开启" : L"已关闭") : L"不可用",
             kAccentBlue, 16.0f},
            {kCcToggleDarkMode, L"深色模式", st.darkMode ? L"已开启" : L"已关闭", kAccentGray, 16.0f},
            {kCcOpenNightLight, L"夜览", L"打开设置", D2D1::ColorF(0.96f, 0.56f, 0.16f, 1.0f), 16.0f},
        };

        for (size_t i = 0; i < hits.size(); ++i) {
            const auto& hit = hits[i];
            if (hit.kind != HitKind::Tile) continue;
            // 只处理前 4 个大磁贴（mini 行在下面单独画）
            if (hit.action != kCcToggleWifi && hit.action != kCcToggleBluetooth &&
                hit.action != kCcToggleDarkMode && hit.action != kCcOpenNightLight) {
                continue;
            }
            const TileSpec* spec = nullptr;
            for (const auto& candidate : tileSpecs) {
                if (candidate.action == hit.action) spec = &candidate;
            }
            if (!spec) continue;

            bool on = false;
            if (hit.action == kCcToggleWifi) on = st.wifiOn;
            else if (hit.action == kCcToggleBluetooth) on = st.bluetoothOn;
            else if (hit.action == kCcToggleDarkMode) on = st.darkMode;

            const bool hovered = (static_cast<int>(i) == hoverIndex);
            const bool disabled = !hit.enabled;
            const RectDip rc{hit.left, hit.top, hit.right, hit.bottom};

            LiquidGlass::DrawGlassPill(
                ctx, D2D1::RectF(rc.l * s, rc.t * s, rc.r * s, rc.b * s), 16.0f * s,
                hovered && !disabled, on, spec->accent, dark, s);

            const float iconCx = (rc.l + 26.0f) * s;
            const float iconCy = rc.Cy() * s;
            const float orbR = 17.0f * s;
            LiquidGlass::DrawGlassOrb(ctx, iconCx, iconCy, orbR, hovered && !disabled, on, spec->accent, dark, s);

            ID2D1Brush* iconBrush = on ? whiteBrush.get() : (disabled ? disabledBrush.get() : textBrush.get());
            ID2D1Brush* iconDim = on ? dimBrush.get() : disabledBrush.get();
            switch (hit.action) {
                case kCcToggleWifi:
                    MacIcons::DrawWifi(ctx, iconCx, iconCy, spec->iconSize * s, iconBrush, iconDim, 3,
                                       disabled);
                    break;
                case kCcToggleBluetooth:
                    MacIcons::DrawBluetooth(ctx, iconCx, iconCy, spec->iconSize * s, iconBrush, disabled);
                    break;
                case kCcToggleDarkMode:
                    MacIcons::DrawDarkMode(ctx, iconCx, iconCy, spec->iconSize * s, iconBrush);
                    break;
                case kCcOpenNightLight:
                    MacIcons::DrawNightShift(ctx, iconCx, iconCy, spec->iconSize * s, iconBrush);
                    break;
                default:
                    break;
            }

            ID2D1Brush* titleBrush = disabled ? disabledBrush.get() : (on ? whiteBrush.get() : textBrush.get());
            ID2D1Brush* subBrush = on ? dimBrush.get() : (disabled ? disabledBrush.get() : dimBrush.get());
            DrawTextLine(m_gfx, ctx, m_titleFormat.get(), spec->title, (rc.l + 50.0f) * s,
                         (rc.t + 20.0f) * s, (rc.Width() - 54.0f) * s, 16.0f * s, titleBrush);
            DrawTextLine(m_gfx, ctx, m_subFormat.get(), spec->subtitle, (rc.l + 50.0f) * s,
                         (rc.t + 38.0f) * s, (rc.Width() - 54.0f) * s, 14.0f * s, subBrush);
        }

        // ---------- 亮度 / 音量滑杆 ----------
        struct SliderSpec {
            int action;
            const wchar_t* title;
            float value;
            const wchar_t* valueText;
        };
        wchar_t brightnessText[16] = {0};
        wchar_t volumeText[16] = {0};
        if (st.brightnessAvailable && st.brightness >= 0) {
            swprintf_s(brightnessText, L"%d%%", st.brightness);
        } else {
            wcscpy_s(brightnessText, L"--");
        }
        swprintf_s(volumeText, L"%d%%", static_cast<int>(std::lround(st.volume * 100.0f)));

        const SliderSpec sliderSpecs[2] = {
            {kCcSetBrightness, L"亮度", st.brightnessAvailable ? std::clamp(st.brightness, 0, 100) / 100.0f : 0.0f,
             brightnessText},
            {kCcSetVolume, L"音量", st.muted ? 0.0f : std::clamp(st.volume, 0.0f, 1.0f), volumeText},
        };

        for (size_t i = 0; i < hits.size(); ++i) {
            const auto& hit = hits[i];
            if (hit.kind != HitKind::Slider) continue;
            const SliderSpec* spec = nullptr;
            for (const auto& candidate : sliderSpecs) {
                if (candidate.action == hit.action) spec = &candidate;
            }
            if (!spec) continue;

            const bool hovered = (static_cast<int>(i) == hoverIndex) || (m_draggingSlider == static_cast<int>(i));
            const bool disabled = !hit.enabled;
            const RectDip rc{hit.left, hit.top, hit.right, hit.bottom};

            LiquidGlass::DrawGlassCard(ctx, D2D1::RectF(rc.l * s, rc.t * s, rc.r * s, rc.b * s), 14.0f * s,
                                       hovered && !disabled, dark, s);

            const float iconCx = (rc.l + 26.0f) * s;
            const float iconCy = rc.Cy() * s;
            ID2D1Brush* iconBrush = disabled ? disabledBrush.get() : textBrush.get();
            if (hit.action == kCcSetBrightness) {
                MacIcons::DrawSun(ctx, iconCx, iconCy, 15.0f * s, iconBrush);
            } else {
                MacIcons::DrawSpeaker(ctx, iconCx, iconCy, 17.0f * s, iconBrush,
                                      disabled ? disabledBrush.get() : dimBrush.get(), spec->value, st.muted);
            }

            // 标题与百分比
            DrawTextLine(m_gfx, ctx, m_subFormat.get(), spec->title, (rc.l + 46.0f) * s, (rc.t + 6.0f) * s,
                         (rc.Width() - 90.0f) * s, 14.0f * s, iconBrush);
            if (m_subFormat) {
                m_subFormat->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
            }
            DrawTextLine(m_gfx, ctx, m_subFormat.get(), spec->valueText, (rc.l + 46.0f) * s, (rc.t + 6.0f) * s,
                         (rc.Width() - 56.0f) * s, 14.0f * s, dimBrush.get());
            if (m_subFormat) {
                m_subFormat->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            }

            // 滑轨
            const float trackL = (rc.l + 46.0f) * s;
            const float trackR = (rc.r - 16.0f) * s;
            const float trackY = (rc.t + 38.0f) * s;
            const float trackH = 5.0f * s;
            const float trackR2 = trackH * 0.5f;
            winrt::com_ptr<ID2D1SolidColorBrush> trackBg;
            ctx->CreateSolidColorBrush(dark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.16f)
                                            : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.14f),
                                       trackBg.put());
            ctx->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(trackL, trackY, trackR, trackY + trackH), trackR2, trackR2),
                trackBg.get());

            const float t = disabled ? 0.0f : std::clamp(spec->value, 0.0f, 1.0f);
            const float fillR = trackL + (trackR - trackL) * t;
            if (fillR > trackL + 0.5f) {
                winrt::com_ptr<ID2D1SolidColorBrush> fill;
                ctx->CreateSolidColorBrush(D2D1::ColorF(hit.action == kCcSetBrightness ? 1.0f : 0.22f,
                                                        hit.action == kCcSetBrightness ? 0.78f : 0.62f,
                                                        hit.action == kCcSetBrightness ? 0.32f : 1.0f,
                                                        disabled ? 0.30f : 0.92f),
                                           fill.put());
                ctx->FillRoundedRectangle(
                    D2D1::RoundedRect(D2D1::RectF(trackL, trackY, fillR, trackY + trackH), trackR2, trackR2),
                    fill.get());
            }

            // 把手
            const float knobR = 7.0f * s;
            const float knobCx = disabled ? trackL : fillR;
            ctx->FillEllipse(D2D1::Ellipse(D2D1::Point2F(knobCx, trackY + trackR2), knobR, knobR),
                             whiteBrush.get());
        }

        // ---------- 三个小开关 ----------
        struct MiniSpec {
            int action;
            const wchar_t* title;
            bool on;
            D2D1_COLOR_F accent;
        };
        const MiniSpec miniSpecs[3] = {
            {kCcToggleTaskbarTransparent, L"任务栏透明", st.taskbarTransparent, kAccentCyan},
            {kCcToggleDesktopIcons, L"隐藏图标", st.desktopIconsHidden, kAccentGreen},
            {kCcToggleAutoHideDock, L"隐藏 Dock", st.autoHideDock, kAccentPurple},
        };

        for (size_t i = 0; i < hits.size(); ++i) {
            const auto& hit = hits[i];
            if (hit.kind != HitKind::Tile) continue;
            const MiniSpec* spec = nullptr;
            for (const auto& candidate : miniSpecs) {
                if (candidate.action == hit.action) spec = &candidate;
            }
            if (!spec) continue;

            const bool hovered = (static_cast<int>(i) == hoverIndex);
            const RectDip rc{hit.left, hit.top, hit.right, hit.bottom};

            LiquidGlass::DrawGlassPill(ctx, D2D1::RectF(rc.l * s, rc.t * s, rc.r * s, rc.b * s), 14.0f * s,
                                       hovered, spec->on, spec->accent, dark, s);

            const float iconCx = rc.Cx() * s;
            const float iconCy = (rc.t + 20.0f) * s;
            ID2D1Brush* iconBrush = spec->on ? whiteBrush.get() : textBrush.get();
            switch (hit.action) {
                case kCcToggleTaskbarTransparent:
                    MacIcons::DrawTaskbarGlyph(ctx, iconCx, iconCy, 16.0f * s, iconBrush);
                    break;
                case kCcToggleDesktopIcons:
                    MacIcons::DrawDisplay(ctx, iconCx, iconCy, 16.0f * s, iconBrush);
                    break;
                case kCcToggleAutoHideDock:
                    MacIcons::DrawStageManager(ctx, iconCx, iconCy, 16.0f * s, iconBrush);
                    break;
                default:
                    break;
            }

            if (m_subFormat) m_subFormat->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            DrawTextLine(m_gfx, ctx, m_subFormat.get(), spec->title, rc.l * s, (rc.t + 32.0f) * s,
                         rc.Width() * s, 18.0f * s,
                         spec->on ? whiteBrush.get() : textBrush.get());
            if (m_subFormat) m_subFormat->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        }

        // ---------- 底部「系统设置」按钮 ----------
        for (size_t i = 0; i < hits.size(); ++i) {
            const auto& hit = hits[i];
            if (hit.action != kCcOpenSystemSettings) continue;
            const bool hovered = (static_cast<int>(i) == hoverIndex);
            const RectDip rc{hit.left, hit.top, hit.right, hit.bottom};

            LiquidGlass::DrawGlassPill(ctx, D2D1::RectF(rc.l * s, rc.t * s, rc.r * s, rc.b * s), 12.0f * s,
                                       hovered, false, D2D1::ColorF(0, 0, 0, 0), dark, s);

            const float iconCx = (rc.l + 22.0f) * s;
            MacIcons::DrawChevron(ctx, iconCx, rc.Cy() * s, 10.0f * s, textBrush.get(), true);
            if (m_titleFormat) m_titleFormat->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            DrawTextLine(m_gfx, ctx, m_titleFormat.get(), L"打开系统设置", rc.l * s, rc.t * s, rc.Width() * s,
                         rc.Height() * s, textBrush.get());
            if (m_titleFormat) m_titleFormat->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        }
    });
}

int ControlCenterWindow::HitTest(float dipX, float dipY) const {
    const float lx = dipX - m_shadowPadDip;
    const float ly = dipY - m_shadowPadDip;
    if (lx < 0.0f || lx > kPanelW || ly < 0.0f || ly > kPanelH) return -1;
    for (size_t i = 0; i < m_hits.size(); ++i) {
        const auto& h = m_hits[i];
        if (lx >= h.left && lx <= h.right && ly >= h.top && ly <= h.bottom) return static_cast<int>(i);
    }
    return -1;
}

void ControlCenterWindow::ApplySliderValue(int hitIndex, float dipX) {
    if (hitIndex < 0 || static_cast<size_t>(hitIndex) >= m_hits.size()) return;
    const auto& hit = m_hits[hitIndex];
    if (hit.kind != HitKind::Slider || !hit.enabled) return;

    const float trackL = hit.left + 46.0f;
    const float trackR = hit.right - 16.0f;
    if (trackR <= trackL) return;
    const float value = std::clamp((dipX - trackL) / (trackR - trackL), 0.0f, 1.0f);

    if (hit.action == kCcSetVolume) {
        m_state.volume = value;
        m_state.muted = (value < 0.005f);
    } else if (hit.action == kCcSetBrightness) {
        m_state.brightness = static_cast<int>(std::lround(value * 100.0f));
    } else {
        return;
    }
    RedrawContent();
    if (m_onAction) m_onAction(hit.action, value);
}

void ControlCenterWindow::ActivateTile(int hitIndex) {
    if (hitIndex < 0 || static_cast<size_t>(hitIndex) >= m_hits.size()) return;
    const auto& hit = m_hits[hitIndex];
    if (hit.kind != HitKind::Tile) return;

    // 无线控制不可用时不要静默失败：交给宿主决定退回设置页。
    if (m_onAction) m_onAction(hit.action, 0.0f);
}

LRESULT CALLBACK ControlCenterWindow::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    ControlCenterWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<ControlCenterWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<ControlCenterWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    return self ? self->HandleMessage(hwnd, msg, wParam, lParam) : DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT ControlCenterWindow::HandleMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_ACTIVATE:
            if (LOWORD(wParam) == WA_INACTIVE && m_draggingSlider < 0) Hide();
            return 0;

        case WM_MOUSEMOVE: {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tme);
            const float dipX = static_cast<float>(GET_X_LPARAM(lParam)) / m_dpiScale;
            const float dipY = static_cast<float>(GET_Y_LPARAM(lParam)) / m_dpiScale;
            if (m_draggingSlider >= 0) {
                ApplySliderValue(m_draggingSlider, dipX);
                return 0;
            }
            const int hit = HitTest(dipX, dipY);
            if (hit != m_hoverIndex) {
                m_hoverIndex = hit;
                RedrawContent();
            }
            return 0;
        }

        case WM_MOUSELEAVE:
            if (m_draggingSlider < 0 && m_hoverIndex != -1) {
                m_hoverIndex = -1;
                RedrawContent();
            }
            return 0;

        case WM_LBUTTONDOWN: {
            const float dipX = static_cast<float>(GET_X_LPARAM(lParam)) / m_dpiScale;
            const float dipY = static_cast<float>(GET_Y_LPARAM(lParam)) / m_dpiScale;
            const int hit = HitTest(dipX, dipY);
            if (hit < 0) return 0;
            m_pressedIndex = hit;
            if (m_hits[hit].kind == HitKind::Slider) {
                m_draggingSlider = hit;
                SetCapture(hwnd);
                ApplySliderValue(hit, dipX);
            }
            return 0;
        }

        case WM_LBUTTONUP: {
            const int pressed = m_pressedIndex;
            m_pressedIndex = -1;
            const bool wasDragging = (m_draggingSlider >= 0);
            m_draggingSlider = -1;
            if (GetCapture() == hwnd) ReleaseCapture();

            if (wasDragging) return 0;

            const float dipX = static_cast<float>(GET_X_LPARAM(lParam)) / m_dpiScale;
            const float dipY = static_cast<float>(GET_Y_LPARAM(lParam)) / m_dpiScale;
            const int hit = HitTest(dipX, dipY);
            if (hit >= 0 && hit == pressed) ActivateTile(hit);
            return 0;
        }

        case WM_KEYDOWN:
            if (wParam == VK_ESCAPE) {
                Hide();
                return 0;
            }
            break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}
