#include "pch.h"

#include <cwchar>

#include "core/Log.h"
#include "core/MathUtil.h"
#include "render/BackdropEffects.h"
#include "render/CompositionHost.h"
#include "render/GraphicsDevice.h"
#include "render/LiquidGlass.h"
#include "ui/LaunchpadWindow.h"
#include "ui/MacIcons.h"

#ifndef DWMWA_USE_HOSTBACKDROPBRUSH
#define DWMWA_USE_HOSTBACKDROPBRUSH 17
#endif

namespace {

constexpr wchar_t kLaunchpadClass[] = L"MacDockLaunchpad";
constexpr UINT kMsgLoadReady = WM_APP + 40;     // 扫描完成 / 全部图标完成
constexpr UINT kMsgLoadProgress = WM_APP + 41;  // 新一批图标到位

std::wstring LowerCopy(const std::wstring& s) {
    std::wstring out = s;
    for (auto& ch : out) {
        if (ch >= L'A' && ch <= L'Z') ch = static_cast<wchar_t>(ch - L'A' + L'a');
    }
    return out;
}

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

LaunchpadWindow::~LaunchpadWindow() {
    StopBackgroundLoad();
    if (m_hwnd) DestroyWindow(m_hwnd);
}

void LaunchpadWindow::Initialize(HINSTANCE hInst, CompositionHost& host, GraphicsDevice& gfx) {
    m_hInst = hInst;
    m_host = &host;
    m_gfx = &gfx;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpfnWndProc = &LaunchpadWindow::WndProc;
    wc.lpszClassName = kLaunchpadClass;
    RegisterClassExW(&wc);

    const DWORD exStyle = WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOOLWINDOW | WS_EX_TOPMOST;
    m_hwnd = CreateWindowExW(exStyle, kLaunchpadClass, L"MacDockLaunchpad", WS_POPUP, 0, 0, 100, 100,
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

    m_backdrop = c.CreateSpriteVisual();
    try {
        m_hostBackdrop = c.CreateHostBackdropBrush();
        m_backdropSupported = true;
    } catch (const winrt::hresult_error&) {
        m_backdropSupported = false;
    }

    m_panel = c.CreateSpriteVisual();

    m_highlightLayer = c.CreateContainerVisual();
    m_highlightBrush = c.CreateColorBrush();
    m_highlight = c.CreateSpriteVisual();
    m_highlight.Brush(m_highlightBrush);
    m_highlight.IsVisible(false);
    m_highlightLayer.Children().InsertAtTop(m_highlight);

    m_iconsLayer = c.CreateContainerVisual();

    m_gridText = c.CreateSpriteVisual();
    m_search = c.CreateSpriteVisual();
    m_dots = c.CreateSpriteVisual();

    m_slots.resize(static_cast<size_t>(kPerPage));
    for (auto& slot : m_slots) {
        slot.visual = c.CreateSpriteVisual();
        slot.brush = c.CreateSurfaceBrush();
        slot.brush.Stretch(wuc::CompositionStretch::Uniform);
        slot.visual.Brush(slot.brush);
        slot.visual.IsVisible(false);
        m_iconsLayer.Children().InsertAtTop(slot.visual);
    }

    m_root.Children().InsertAtTop(m_backdrop);
    m_root.Children().InsertAtTop(m_panel);
    m_root.Children().InsertAtTop(m_highlightLayer);
    m_root.Children().InsertAtTop(m_iconsLayer);
    m_root.Children().InsertAtTop(m_gridText);
    m_root.Children().InsertAtTop(m_search);
    m_root.Children().InsertAtTop(m_dots);
}

void LaunchpadWindow::ComputeLayout() {
    const float s = m_dpiScale;

    // 面板尺寸：默认 900x540，按屏幕收缩到最多 92% 宽 / 80% 高。
    m_panelW = std::min(kPreferredW, m_dipW * 0.92f);
    m_panelH = std::min(kPreferredH, m_dipH * 0.80f);
    // 水平居中，垂直略偏上（macOS 启动台也在视觉中心上方一点）。
    m_panelX = std::round((m_dipW - m_panelW) * 0.5f);
    m_panelY = std::max(16.0f, std::round((m_dipH - m_panelH) * 0.5f - 30.0f));

    m_searchW = std::min(560.0f, m_panelW - 96.0f);
    m_searchH = 36.0f;
    m_searchX = m_panelX + (m_panelW - m_searchW) * 0.5f;
    m_searchY = m_panelY + 22.0f;

    m_gridX = m_panelX + 28.0f;
    m_gridY = m_searchY + m_searchH + 20.0f;
    m_gridW = m_panelW - 56.0f;
    m_gridH = std::max(120.0f, (m_panelY + m_panelH) - m_gridY - 58.0f);

    m_cellW = m_gridW / static_cast<float>(kCols);
    m_cellH = m_gridH / static_cast<float>(kRows);
    m_iconSize = mathx::Clamp(std::min(m_cellW * 0.60f, m_cellH * 0.58f), 44.0f, 84.0f);
    m_pageY = m_panelY + m_panelH - 40.0f;

    // ---- 面板底图 ----
    const int pw = std::max(1, static_cast<int>(std::round(m_panelW * s)));
    const int ph = std::max(1, static_cast<int>(std::round(m_panelH * s)));
    if (!m_panelSurface) {
        m_panelSurface = m_host->CreateDrawingSurface(pw, ph);
        auto brush = m_host->GetCompositor().CreateSurfaceBrush(m_panelSurface);
        brush.Stretch(wuc::CompositionStretch::Fill);
        m_panel.Brush(brush);
    } else {
        m_panelSurface.Resize({pw, ph});
    }
    m_panel.Offset({m_panelX * s, m_panelY * s, 0.0f});
    m_panel.Size({static_cast<float>(pw), static_cast<float>(ph)});

    // 背景模糊只铺面板区域，面板以外保持完全透明（桌面照常可见）。
    m_backdrop.Offset({m_panelX * s, m_panelY * s, 0.0f});
    m_backdrop.Size({static_cast<float>(pw), static_cast<float>(ph)});
    UpdatePanelClip();

    // ---- 网格文字 ----
    const int gw = std::max(1, static_cast<int>(std::round(m_gridW * s)));
    const int gh = std::max(1, static_cast<int>(std::round(m_gridH * s)));
    if (!m_gridTextSurface) {
        m_gridTextSurface = m_host->CreateDrawingSurface(gw, gh);
        auto brush = m_host->GetCompositor().CreateSurfaceBrush(m_gridTextSurface);
        brush.Stretch(wuc::CompositionStretch::Fill);
        m_gridText.Brush(brush);
    } else {
        m_gridTextSurface.Resize({gw, gh});
    }
    m_gridText.Offset({m_gridX * s, m_gridY * s, 0.0f});
    m_gridText.Size({static_cast<float>(gw), static_cast<float>(gh)});

    // ---- 搜索框 ----
    const int sw = std::max(1, static_cast<int>(std::round(m_searchW * s)));
    const int sh = std::max(1, static_cast<int>(std::round(m_searchH * s)));
    if (!m_searchSurface) {
        m_searchSurface = m_host->CreateDrawingSurface(sw, sh);
        auto brush = m_host->GetCompositor().CreateSurfaceBrush(m_searchSurface);
        brush.Stretch(wuc::CompositionStretch::Fill);
        m_search.Brush(brush);
    } else {
        m_searchSurface.Resize({sw, sh});
    }
    m_search.Offset({m_searchX * s, m_searchY * s, 0.0f});
    m_search.Size({static_cast<float>(sw), static_cast<float>(sh)});

    // ---- 底部圆点 / 箭头 ----
    const int dw = std::max(1, static_cast<int>(std::round(300.0f * s)));
    const int dh = std::max(1, static_cast<int>(std::round(34.0f * s)));
    if (!m_dotsSurface) {
        m_dotsSurface = m_host->CreateDrawingSurface(dw, dh);
        auto brush = m_host->GetCompositor().CreateSurfaceBrush(m_dotsSurface);
        brush.Stretch(wuc::CompositionStretch::Fill);
        m_dots.Brush(brush);
    } else {
        m_dotsSurface.Resize({dw, dh});
    }
    m_dots.Offset({(m_panelX + m_panelW * 0.5f - 150.0f) * s, (m_panelY + m_panelH - 50.0f) * s, 0.0f});
    m_dots.Size({static_cast<float>(dw), static_cast<float>(dh)});

    // hover 高亮：预先画一次圆角矩形贴图，悬停时只移动 sprite。
    const float hlW = m_cellW - 8.0f;
    const float hlH = std::min(m_cellH - 8.0f, m_iconSize + 34.0f);
    const int hlWpx = static_cast<int>(std::round(hlW * s));
    const int hlHpx = static_cast<int>(std::round(hlH * s));
    if (hlWpx > 0 && hlHpx > 0) {
        auto surface = m_host->CreateDrawingSurface(hlWpx, hlHpx);
        const float radius = 16.0f * s;
        m_host->Draw(surface, hlWpx, hlHpx, [&](ID2D1DeviceContext* ctx) {
            winrt::com_ptr<ID2D1SolidColorBrush> brush;
            ctx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.12f), brush.put());
            ctx->FillRoundedRectangle(
                D2D1::RoundedRect(
                    D2D1::RectF(0.0f, 0.0f, static_cast<float>(hlWpx), static_cast<float>(hlHpx)), radius,
                    radius),
                brush.get());
        });
        auto brush = m_host->GetCompositor().CreateSurfaceBrush(surface);
        brush.Stretch(wuc::CompositionStretch::Fill);
        m_highlight.Brush(brush);
        m_highlight.Size({static_cast<float>(hlWpx), static_cast<float>(hlHpx)});
    }
}

void LaunchpadWindow::UpdatePanelClip() {
    // 面板圆角：用几何裁剪把模糊背景裁成圆角矩形（Win10 1809+ 支持）。
    // 不支持时退化为直角面板，不影响功能。
    if (!m_host || !m_backdrop) return;
    try {
        const auto& c = m_host->GetCompositor();
        auto geo = c.CreateRoundedRectangleGeometry();
        geo.Size(wfn::Vector2{m_panelW * m_dpiScale, m_panelH * m_dpiScale});
        geo.CornerRadius(wfn::Vector2{kCorner * m_dpiScale, kCorner * m_dpiScale});
        auto clip = c.CreateGeometricClip();
        clip.Geometry(geo);
        m_backdrop.Clip(clip);
    } catch (const winrt::hresult_error&) {
        // 老系统没有 CompositionGeometricClip：不裁剪，面板四角会是直角。
    }
}

void LaunchpadWindow::RedrawPanel() {
    if (!m_host || !m_panelSurface) return;
    const int pw = std::max(1, static_cast<int>(std::round(m_panelW * m_dpiScale)));
    const int ph = std::max(1, static_cast<int>(std::round(m_panelH * m_dpiScale)));
    const float s = m_dpiScale;
    const float radius = kCorner * s;

    m_host->Draw(m_panelSurface, pw, ph, [&](ID2D1DeviceContext* ctx) {
        const D2D1_RECT_F rect = D2D1::RectF(0.0f, 0.0f, static_cast<float>(pw), static_cast<float>(ph));
        const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(rect, radius, radius);

        // 底色：深色半透明，保证任意壁纸下文字/图标都有足够对比度。
        winrt::com_ptr<ID2D1SolidColorBrush> base;
        ctx->CreateSolidColorBrush(D2D1::ColorF(0.070f, 0.078f, 0.105f, 0.72f), base.put());
        ctx->FillRoundedRectangle(rr, base.get());

        LiquidGlass::DrawGlassShell(ctx, rect, radius, true, s);
    });
}

void LaunchpadWindow::RebuildBackdrop() {
    if (!m_host || !m_backdrop) return;
    const bool glass = m_backdropSupported && m_theme.transparency && m_hostBackdrop;
    m_backdrop.IsVisible(glass);
    if (glass) {
        try {
            m_backdrop.Brush(RenderFx::CreateFrostedBackdropBrush(m_host->GetCompositor(), m_hostBackdrop,
                                                                40.0f * m_dpiScale, 2.4f));
        } catch (const winrt::hresult_error&) {
            m_backdrop.IsVisible(false);
        }
    }
    // 没有模糊可用时把底色加厚一点，面板仍然清晰可读。
    if (!glass && m_panelSurface) {
        const int pw = std::max(1, static_cast<int>(std::round(m_panelW * m_dpiScale)));
        const int ph = std::max(1, static_cast<int>(std::round(m_panelH * m_dpiScale)));
        const float s = m_dpiScale;
        m_host->Draw(m_panelSurface, pw, ph, [&](ID2D1DeviceContext* ctx) {
            const D2D1_RECT_F rect = D2D1::RectF(0.0f, 0.0f, static_cast<float>(pw), static_cast<float>(ph));
            winrt::com_ptr<ID2D1SolidColorBrush> base;
            ctx->CreateSolidColorBrush(D2D1::ColorF(0.055f, 0.062f, 0.086f, 0.94f), base.put());
            ctx->FillRoundedRectangle(D2D1::RoundedRect(rect, kCorner * s, kCorner * s), base.get());
            LiquidGlass::DrawGlassShell(ctx, rect, kCorner * s, true, s);
        });
    } else {
        RedrawPanel();
    }
}

int LaunchpadWindow::PageCount() const {
    const int count = static_cast<int>(m_filtered.size());
    return std::max(1, (count + kPerPage - 1) / kPerPage);
}

void LaunchpadWindow::RebuildFilter() {
    std::vector<size_t> out;
    {
        std::lock_guard<std::mutex> lock(m_load->mtx);
        const std::wstring query = LowerCopy(m_query);
        out.reserve(m_load->entries.size());
        for (size_t i = 0; i < m_load->entries.size(); ++i) {
            if (query.empty() || LowerCopy(m_load->entries[i].name).find(query) != std::wstring::npos) {
                out.push_back(i);
            }
        }
    }
    m_filtered = std::move(out);
    m_page = std::clamp(m_page, 0, PageCount() - 1);
}

void LaunchpadWindow::BuildIconSlots() {
    const int base = m_page * kPerPage;
    for (int i = 0; i < kPerPage; ++i) {
        auto& slot = m_slots[static_cast<size_t>(i)];
        const int idx = (base + i < static_cast<int>(m_filtered.size())) ? static_cast<int>(m_filtered[base + i]) : -1;

        if (idx < 0) {
            slot.appIndex = -1;
            slot.hasIcon = false;
            slot.visual.IsVisible(false);
            continue;
        }

        const int col = i % kCols;
        const int row = i / kCols;
        const float cellLeft = m_gridX + static_cast<float>(col) * m_cellW;
        const float cellTop = m_gridY + static_cast<float>(row) * m_cellH;
        const float iconX = cellLeft + (m_cellW - m_iconSize) * 0.5f;
        const float iconY = cellTop + (m_cellH - m_iconSize - 20.0f) * 0.5f;
        slot.visual.Offset({iconX * m_dpiScale, iconY * m_dpiScale, 0.0f});
        slot.visual.Size({m_iconSize * m_dpiScale, m_iconSize * m_dpiScale});

        if (slot.appIndex == idx && slot.hasIcon) {
            slot.visual.IsVisible(true);
            continue;
        }

        IconBitmap icon;
        {
            std::lock_guard<std::mutex> lock(m_load->mtx);
            if (idx < static_cast<int>(m_load->icons.size())) icon = m_load->icons[static_cast<size_t>(idx)];
        }

        slot.appIndex = idx;
        if (icon.Empty()) {
            slot.hasIcon = false;
            slot.visual.IsVisible(false);
            continue;
        }

        if (!slot.surface) {
            slot.surface = m_host->CreateDrawingSurface(icon.width, icon.height);
        } else {
            slot.surface.Resize({icon.width, icon.height});
        }
        m_host->Upload(slot.surface, icon.width, icon.height, icon.bgra.data());
        slot.brush.Surface(slot.surface);
        slot.visual.Brush(slot.brush);
        slot.visual.Opacity(1.0f);
        slot.visual.IsVisible(true);
        slot.hasIcon = true;
    }
    UpdateHighlight(m_hoverSlot);
}

void LaunchpadWindow::UpdateHighlight(int hoverSlot) {
    const int onPage = static_cast<int>(m_filtered.size()) - m_page * kPerPage;
    if (hoverSlot < 0 || hoverSlot >= kPerPage || hoverSlot >= onPage) {
        m_highlight.IsVisible(false);
        return;
    }
    const int col = hoverSlot % kCols;
    const int row = hoverSlot / kCols;
    const float cellLeft = m_gridX + static_cast<float>(col) * m_cellW;
    const float cellTop = m_gridY + static_cast<float>(row) * m_cellH;
    const float hlW = (m_cellW - 8.0f) * m_dpiScale;
    const float hlH = std::min(m_cellH - 8.0f, m_iconSize + 34.0f) * m_dpiScale;
    m_highlight.Offset({cellLeft * m_dpiScale + (m_cellW * m_dpiScale - hlW) * 0.5f,
                        cellTop * m_dpiScale + (m_cellH * m_dpiScale - hlH) * 0.5f, 0.0f});
    m_highlight.Size({hlW, hlH});
    m_highlight.IsVisible(true);
}

void LaunchpadWindow::RedrawGridText() {
    const int wPx = std::max(1, static_cast<int>(std::round(m_gridW * m_dpiScale)));
    const int hPx = std::max(1, static_cast<int>(std::round(m_gridH * m_dpiScale)));
    if (!m_gridTextSurface) return;

    const float s = m_dpiScale;
    const int base = m_page * kPerPage;

    std::vector<std::wstring> names(static_cast<size_t>(kPerPage));
    bool scanned = false;
    {
        std::lock_guard<std::mutex> lock(m_load->mtx);
        scanned = m_load->scanned;
        for (int i = 0; i < kPerPage; ++i) {
            const int idx = base + i;
            if (idx < static_cast<int>(m_filtered.size()) &&
                m_filtered[static_cast<size_t>(idx)] < m_load->entries.size()) {
                names[static_cast<size_t>(i)] = m_load->entries[m_filtered[static_cast<size_t>(idx)]].name;
            }
        }
    }

    const bool noResult = scanned && m_filtered.empty();

    m_host->Draw(m_gridTextSurface, wPx, hPx, [&](ID2D1DeviceContext* ctx) {
        ctx->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);

        winrt::com_ptr<ID2D1SolidColorBrush> textBrush, shadowBrush, dimBrush;
        ctx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.96f), textBrush.put());
        ctx->CreateSolidColorBrush(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.55f), shadowBrush.put());
        ctx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.55f), dimBrush.put());

        if (!scanned || noResult) {
            if (m_hintFormat) {
                m_hintFormat->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                DrawTextLine(m_gfx, ctx, m_hintFormat.get(),
                             scanned ? L"桌面上还没有可显示的内容" : L"正在读取桌面…", 0.0f, hPx * 0.40f,
                             static_cast<float>(wPx), 24.0f * s, dimBrush.get());
                m_hintFormat->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            }
            return;
        }

        for (int i = 0; i < kPerPage; ++i) {
            if (names[static_cast<size_t>(i)].empty()) continue;
            const int col = i % kCols;
            const int row = i / kCols;
            const float cellLeft = (static_cast<float>(col) * m_cellW) * s;
            const float iconTop = (static_cast<float>(row) * m_cellH + (m_cellH - m_iconSize - 20.0f) * 0.5f) * s;
            const float textTop = iconTop + (m_iconSize + 4.0f) * s;
            const float textW = m_cellW * s;
            const float textH = 17.0f * s;
            if (m_nameFormat) m_nameFormat->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            DrawTextLine(m_gfx, ctx, m_nameFormat.get(), names[static_cast<size_t>(i)], cellLeft,
                         textTop + 1.0f * s, textW, textH, shadowBrush.get());
            DrawTextLine(m_gfx, ctx, m_nameFormat.get(), names[static_cast<size_t>(i)], cellLeft, textTop,
                         textW, textH, textBrush.get());
            if (m_nameFormat) m_nameFormat->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        }
    });
}

void LaunchpadWindow::RedrawSearch() {
    const int wPx = std::max(1, static_cast<int>(std::round(m_searchW * m_dpiScale)));
    const int hPx = std::max(1, static_cast<int>(std::round(m_searchH * m_dpiScale)));
    if (!m_searchSurface) return;

    const float s = m_dpiScale;
    const std::wstring query = m_query;

    m_host->Draw(m_searchSurface, wPx, hPx, [&](ID2D1DeviceContext* ctx) {
        ctx->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        const float r = std::round(hPx * 0.5f);
        LiquidGlass::DrawGlassShell(ctx, D2D1::RectF(0.0f, 0.0f, static_cast<float>(wPx), static_cast<float>(hPx)),
                                    r, true, s);

        winrt::com_ptr<ID2D1SolidColorBrush> iconBrush, textBrush, hintBrush;
        ctx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.72f), iconBrush.put());
        ctx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.98f), textBrush.put());
        ctx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.38f), hintBrush.put());

        MacIcons::DrawSearch(ctx, 20.0f * s, hPx * 0.5f, 14.0f * s, iconBrush.get());

        const float textLeft = 42.0f * s;
        const float textW = static_cast<float>(wPx) - textLeft - 16.0f * s;
        if (query.empty()) {
            DrawTextLine(m_gfx, ctx, m_searchFormat.get(), L"搜索", textLeft, 0.0f, textW, static_cast<float>(hPx),
                         hintBrush.get());
        } else {
            DrawTextLine(m_gfx, ctx, m_searchFormat.get(), query, textLeft, 0.0f, textW,
                         static_cast<float>(hPx), textBrush.get());
            winrt::com_ptr<IDWriteTextLayout> layout;
            float caretX = textLeft;
            if (m_gfx->DWriteFactory()->CreateTextLayout(query.c_str(), static_cast<UINT32>(query.size()),
                                                        m_searchFormat.get(), textW, static_cast<float>(hPx),
                                                        layout.put()) &&
                layout) {
                DWRITE_TEXT_METRICS tm{};
                if (SUCCEEDED(layout->GetMetrics(&tm))) caretX = textLeft + tm.width;
            }
            ctx->DrawLine(D2D1::Point2F(caretX + 1.0f * s, hPx * 0.30f),
                          D2D1::Point2F(caretX + 1.0f * s, hPx * 0.70f), iconBrush.get(),
                          std::max(1.0f, 1.2f * s));
        }
    });
}

void LaunchpadWindow::RedrawDots() {
    const int wPx = std::max(1, static_cast<int>(std::round(300.0f * m_dpiScale)));
    const int hPx = std::max(1, static_cast<int>(std::round(34.0f * m_dpiScale)));
    if (!m_dotsSurface) return;

    const float s = m_dpiScale;
    const int pages = PageCount();
    const int page = m_page;

    m_host->Draw(m_dotsSurface, wPx, hPx, [&](ID2D1DeviceContext* ctx) {
        winrt::com_ptr<ID2D1SolidColorBrush> on, off, arrow;
        ctx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.92f), on.put());
        ctx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.28f), off.put());
        ctx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.62f), arrow.put());

        const float cy = hPx * 0.5f;
        const float cx = wPx * 0.5f;
        const float dotR = 3.4f * s;
        const float gap = 15.0f * s;
        const float totalW = static_cast<float>(std::max(1, pages - 1)) * gap;
        const float startX = cx - totalW * 0.5f;
        for (int i = 0; i < pages; ++i) {
            ctx->FillEllipse(D2D1::Ellipse(D2D1::Point2F(startX + static_cast<float>(i) * gap, cy), dotR, dotR),
                             i == page ? on.get() : off.get());
        }

        // 翻页箭头：单页时整块画布只留圆点。
        if (pages <= 1) return;
        const float stroke = std::max(1.2f, 1.6f * s);
        const float arm = 6.0f * s;
        const float leftX = cx - 62.0f * s;
        const float rightX = cx + 62.0f * s;
        if (page > 0) {
            ctx->DrawLine(D2D1::Point2F(leftX + arm, cy - arm), D2D1::Point2F(leftX, cy), arrow.get(), stroke);
            ctx->DrawLine(D2D1::Point2F(leftX, cy), D2D1::Point2F(leftX + arm, cy + arm), arrow.get(), stroke);
        }
        if (page + 1 < pages) {
            ctx->DrawLine(D2D1::Point2F(rightX - arm, cy - arm), D2D1::Point2F(rightX, cy), arrow.get(), stroke);
            ctx->DrawLine(D2D1::Point2F(rightX, cy), D2D1::Point2F(rightX - arm, cy + arm), arrow.get(), stroke);
        }
    });
}

void LaunchpadWindow::StartBackgroundLoad() {
    if (!m_load) m_load = std::make_shared<LoadState>();
    if (m_load->running) return;
    m_load->running = true;
    m_stopLoad.store(false);

    if (m_loader.joinable()) m_loader.join();
    m_loader = std::thread([this, state = m_load]() {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);

        auto entries = AppScanner::ScanAll();
        {
            std::lock_guard<std::mutex> lock(state->mtx);
            state->entries = std::move(entries);
            state->icons.assign(state->entries.size(), IconBitmap{});
            state->scanned = true;
        }
        if (m_hwnd) PostMessageW(m_hwnd, kMsgLoadReady, 0, 0);

        size_t counter = 0;
        for (size_t i = 0; i < state->entries.size(); ++i) {
            if (m_stopLoad.load()) break;
            IconBitmap icon = AppScanner::LoadIcon(state->entries[i], 160);
            {
                std::lock_guard<std::mutex> lock(state->mtx);
                state->icons[i] = std::move(icon);
            }
            if (++counter % 4 == 0 && m_hwnd) PostMessageW(m_hwnd, kMsgLoadProgress, 0, 0);
        }
        {
            std::lock_guard<std::mutex> lock(state->mtx);
            state->finished = true;
        }
        if (m_hwnd) PostMessageW(m_hwnd, kMsgLoadReady, 0, 0);

        CoUninitialize();
    });
}

void LaunchpadWindow::StopBackgroundLoad() {
    m_stopLoad.store(true);
    if (m_loader.joinable()) m_loader.join();
    if (m_load) m_load->running = false;
}

void LaunchpadWindow::Show(HMONITOR monitor, const Theme& theme, float dpiScale, LaunchCallback onLaunch) {
    if (!m_hwnd || !m_gfx) return;

    m_theme = theme;
    m_dpiScale = std::max(1.0f, dpiScale);
    m_onLaunch = std::move(onLaunch);
    m_query.clear();
    m_page = 0;
    m_hoverSlot = -1;

    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (!monitor || !GetMonitorInfoW(monitor, &mi)) {
        monitor = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
        GetMonitorInfoW(monitor, &mi);
    }
    m_winWidthPx = std::max(320, static_cast<int>(mi.rcMonitor.right - mi.rcMonitor.left));
    m_winHeightPx = std::max(240, static_cast<int>(mi.rcMonitor.bottom - mi.rcMonitor.top));
    m_dipW = static_cast<float>(m_winWidthPx) / m_dpiScale;
    m_dipH = static_cast<float>(m_winHeightPx) / m_dpiScale;

    m_nameFormat = nullptr;
    m_searchFormat = nullptr;
    m_hintFormat = nullptr;
    m_gfx->DWriteFactory()->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                                             DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                             12.0f * m_dpiScale, L"", m_nameFormat.put());
    m_gfx->DWriteFactory()->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                                             DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                             13.5f * m_dpiScale, L"", m_searchFormat.put());
    m_gfx->DWriteFactory()->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                                             DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                             13.5f * m_dpiScale, L"", m_hintFormat.put());
    for (auto* fmt : {m_nameFormat.get(), m_searchFormat.get(), m_hintFormat.get()}) {
        if (!fmt) continue;
        fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        winrt::com_ptr<IDWriteInlineObject> ellipsis;
        if (SUCCEEDED(m_gfx->DWriteFactory()->CreateEllipsisTrimmingSign(fmt, ellipsis.put()))) {
            DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            fmt->SetTrimming(&trim, ellipsis.get());
        }
    }

    if (!m_load) m_load = std::make_shared<LoadState>();
    RebuildFilter();

    ComputeLayout();
    RebuildBackdrop();
    BuildIconSlots();
    RedrawGridText();
    RedrawSearch();
    RedrawDots();

    SetWindowPos(m_hwnd, HWND_TOPMOST, mi.rcMonitor.left, mi.rcMonitor.top, m_winWidthPx, m_winHeightPx,
                 SWP_SHOWWINDOW);
    SetForegroundWindow(m_hwnd);
    SetFocus(m_hwnd);
    m_visible = true;

    if (!m_load->scanned) StartBackgroundLoad();
}

void LaunchpadWindow::Hide() {
    if (!m_visible) return;
    m_visible = false;
    m_hoverSlot = -1;
    m_highlight.IsVisible(false);
    ShowWindow(m_hwnd, SW_HIDE);
}

int LaunchpadWindow::HitTestSlot(float dipX, float dipY) const {
    if (dipY < m_gridY || dipY > m_gridY + m_cellH * kRows) return -1;
    if (dipX < m_gridX || dipX > m_gridX + m_cellW * kCols) return -1;
    const int col = static_cast<int>((dipX - m_gridX) / m_cellW);
    const int row = static_cast<int>((dipY - m_gridY) / m_cellH);
    if (col < 0 || col >= kCols || row < 0 || row >= kRows) return -1;

    const int slot = row * kCols + col;
    const size_t absIdx = static_cast<size_t>(m_page * kPerPage + slot);
    if (absIdx >= m_filtered.size()) return -1;

    // 只有图标 + 名称这块实心区域算命中，格子四周的留白不算。
    const float cellLeft = m_gridX + static_cast<float>(col) * m_cellW;
    const float cellTop = m_gridY + static_cast<float>(row) * m_cellH;
    if (dipX < cellLeft + 6.0f || dipX > cellLeft + m_cellW - 6.0f) return -1;
    if (dipY < cellTop + 4.0f || dipY > cellTop + m_cellH - 4.0f) return -1;
    return slot;
}

bool LaunchpadWindow::InsideSearch(float dipX, float dipY) const {
    return dipX >= m_searchX && dipX <= m_searchX + m_searchW && dipY >= m_searchY &&
           dipY <= m_searchY + m_searchH;
}

bool LaunchpadWindow::InsidePrev(float dipX, float dipY) const {
    if (PageCount() <= 1 || m_page <= 0) return false;
    const float cx = m_panelX + m_panelW * 0.5f - 62.0f;
    return std::fabs(dipX - cx) <= 18.0f && std::fabs(dipY - m_pageY) <= 18.0f;
}

bool LaunchpadWindow::InsideNext(float dipX, float dipY) const {
    if (PageCount() <= 1 || m_page + 1 >= PageCount()) return false;
    const float cx = m_panelX + m_panelW * 0.5f + 62.0f;
    return std::fabs(dipX - cx) <= 18.0f && std::fabs(dipY - m_pageY) <= 18.0f;
}

void LaunchpadWindow::TurnPage(int delta) {
    const int next = std::clamp(m_page + delta, 0, PageCount() - 1);
    if (next == m_page) return;
    m_page = next;
    m_hoverSlot = -1;
    BuildIconSlots();
    RedrawGridText();
    RedrawDots();
}

LRESULT CALLBACK LaunchpadWindow::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    LaunchpadWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<LaunchpadWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<LaunchpadWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    return self ? self->HandleMessage(hwnd, msg, wParam, lParam) : DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT LaunchpadWindow::HandleMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case kMsgLoadReady:
            if (m_load) {
                RebuildFilter();
                BuildIconSlots();
                RedrawGridText();
                RedrawDots();
            }
            return 0;

        case kMsgLoadProgress:
            if (m_visible) BuildIconSlots();
            return 0;

        case WM_ACTIVATE:
            if (LOWORD(wParam) == WA_INACTIVE) Hide();
            return 0;

        case WM_MOUSEMOVE: {
            const float dipX = static_cast<float>(GET_X_LPARAM(lParam)) / m_dpiScale;
            const float dipY = static_cast<float>(GET_Y_LPARAM(lParam)) / m_dpiScale;
            const int hover = HitTestSlot(dipX, dipY);
            if (hover != m_hoverSlot) {
                m_hoverSlot = hover;
                UpdateHighlight(hover);
            }
            return 0;
        }

        case WM_LBUTTONUP: {
            const float dipX = static_cast<float>(GET_X_LPARAM(lParam)) / m_dpiScale;
            const float dipY = static_cast<float>(GET_Y_LPARAM(lParam)) / m_dpiScale;

            if (InsidePrev(dipX, dipY)) {
                TurnPage(-1);
                return 0;
            }
            if (InsideNext(dipX, dipY)) {
                TurnPage(1);
                return 0;
            }

            const int slot = HitTestSlot(dipX, dipY);
            if (slot >= 0) {
                std::wstring target;
                {
                    std::lock_guard<std::mutex> lock(m_load->mtx);
                    const size_t absIdx = static_cast<size_t>(m_page * kPerPage + slot);
                    if (absIdx < m_filtered.size()) {
                        const size_t appIdx = m_filtered[absIdx];
                        if (appIdx < m_load->entries.size()) target = m_load->entries[appIdx].target;
                    }
                }
                if (!target.empty()) {
                    Hide();
                    if (m_onLaunch) m_onLaunch(target);
                }
                return 0;
            }

            // 点面板外的任意位置（搜索框以外）关闭启动台。
            if (!InsideSearch(dipX, dipY)) Hide();
            return 0;
        }

        case WM_MOUSEWHEEL: {
            const int delta = GET_WHEEL_DELTA_WPARAM(wParam);
            TurnPage(delta < 0 ? 1 : -1);
            return 0;
        }

        case WM_CHAR: {
            const wchar_t ch = static_cast<wchar_t>(wParam);
            if (ch == L'\b') {
                if (!m_query.empty()) {
                    m_query.pop_back();
                    RebuildFilter();
                    m_page = 0;
                    m_hoverSlot = -1;
                    BuildIconSlots();
                    RedrawGridText();
                    RedrawDots();
                    RedrawSearch();
                }
                return 0;
            }
            if (ch >= 0x20 && ch != 0x7F) {
                m_query.push_back(ch);
                RebuildFilter();
                m_page = 0;
                m_hoverSlot = -1;
                BuildIconSlots();
                RedrawGridText();
                RedrawDots();
                RedrawSearch();
                return 0;
            }
            return 0;
        }

        case WM_KEYDOWN: {
            if (wParam == VK_ESCAPE) {
                if (!m_query.empty()) {
                    m_query.clear();
                    RebuildFilter();
                    m_page = 0;
                    BuildIconSlots();
                    RedrawGridText();
                    RedrawDots();
                    RedrawSearch();
                } else {
                    Hide();
                }
                return 0;
            }
            if (wParam == VK_LEFT || wParam == VK_RIGHT || wParam == VK_PRIOR || wParam == VK_NEXT) {
                TurnPage((wParam == VK_LEFT || wParam == VK_PRIOR) ? -1 : 1);
                return 0;
            }
            if (wParam == VK_RETURN) {
                if (!m_filtered.empty()) {
                    std::wstring target;
                    {
                        std::lock_guard<std::mutex> lock(m_load->mtx);
                        const size_t appIdx = m_filtered.front();
                        if (appIdx < m_load->entries.size()) target = m_load->entries[appIdx].target;
                    }
                    if (!target.empty()) {
                        Hide();
                        if (m_onLaunch) m_onLaunch(target);
                    }
                }
                return 0;
            }
            break;
        }
        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}
