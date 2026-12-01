#include "pch.h"

#include "core/Log.h"
#include "core/MathUtil.h"
#include "render/BackdropEffects.h"
#include "render/CompositionHost.h"
#include "render/GraphicsDevice.h"
#include "render/LiquidGlass.h"
#include "ui/ContextMenuWindow.h"

#ifndef DWMWA_USE_HOSTBACKDROPBRUSH
#define DWMWA_USE_HOSTBACKDROPBRUSH 17
#endif

namespace {

constexpr wchar_t kMenuClass[] = L"MacDockContextMenu";
constexpr float kCornerRadiusDip = 14.0f;
constexpr float kPadYDip = 5.0f;
constexpr float kPadXDip = 5.0f;
constexpr float kRowHeightDip = 27.0f;
constexpr float kSepHeightDip = 9.0f;
constexpr float kCheckColDip = 18.0f;

}  // namespace

ContextMenuWindow::~ContextMenuWindow() {
    if (m_hwnd) DestroyWindow(m_hwnd);
}

void ContextMenuWindow::Initialize(HINSTANCE hInst, CompositionHost& host, GraphicsDevice& gfx,
                                    bool noActivate) {
    m_hInst = hInst;
    m_host = &host;
    m_gfx = &gfx;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpfnWndProc = &ContextMenuWindow::WndProc;
    wc.lpszClassName = kMenuClass;
    RegisterClassExW(&wc);

    const DWORD exStyle = WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOOLWINDOW | WS_EX_TOPMOST |
                          (noActivate ? WS_EX_NOACTIVATE : 0);
    m_hwnd = CreateWindowExW(exStyle, kMenuClass, L"MacDockMenu", WS_POPUP, 0, 0, 100, 100, nullptr,
                             nullptr, hInst, this);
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

void ContextMenuWindow::RebuildBackdropBrush() {
    if (!m_host || !m_backdrop) return;
    const bool glass = m_backdropSupported && m_theme.transparency && m_hostBackdrop;
    m_backdrop.IsVisible(glass);
    if (glass) {
        try {
            m_backdrop.Brush(RenderFx::CreateFrostedBackdropBrush(
                m_host->GetCompositor(), m_hostBackdrop, 28.0f * m_dpiScale, 1.94f));
        } catch (const winrt::hresult_error&) {
            m_backdrop.IsVisible(false);
        }
    }

    const RgbaColor tint = m_theme.dark
                               ? (glass ? RgbaColor{20, 24, 34, 118} : RgbaColor{34, 36, 44, 242})
                               : (glass ? RgbaColor{246, 250, 255, 142} : RgbaColor{246, 248, 252, 246});
    m_tintBrush.Color(tint.ToWinRT());
}

void ContextMenuWindow::Show(int anchorScreenX, int anchorScreenY,
                             const std::vector<ContextMenuItem>& items, const Theme& theme,
                             float dpiScale, SelectCallback onSelect) {
    if (!m_hwnd || !m_gfx || items.empty()) return;

    m_items = items;
    m_theme = theme;
    m_dpiScale = std::max(1.0f, dpiScale);
    m_onSelect = std::move(onSelect);
    m_hoverIndex = -1;

    // 创建与当前 DPI 匹配的文字排版格式（支持超长标题省略号裁剪）
    m_textFormat = nullptr;
    m_gfx->DWriteFactory()->CreateTextFormat(
        L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL, 12.5f * m_dpiScale, L"", m_textFormat.put());
    if (m_textFormat) {
        m_textFormat->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        m_textFormat->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        m_textFormat->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);

        winrt::com_ptr<IDWriteInlineObject> ellipsis;
        if (SUCCEEDED(m_gfx->DWriteFactory()->CreateEllipsisTrimmingSign(m_textFormat.get(), ellipsis.put()))) {
            DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            m_textFormat->SetTrimming(&trim, ellipsis.get());
        }
    }

    // 测量最宽文本与总高度
    float maxTextDip = 110.0f;
    float yDip = kPadYDip;
    m_itemRects.resize(m_items.size());

    for (size_t i = 0; i < m_items.size(); ++i) {
        const auto& it = m_items[i];
        const float h = it.separator ? kSepHeightDip : kRowHeightDip;
        m_itemRects[i] = {yDip, yDip + h};
        yDip += h;

        if (!it.separator && m_textFormat && !it.label.empty()) {
            winrt::com_ptr<IDWriteTextLayout> layout;
            if (SUCCEEDED(m_gfx->DWriteFactory()->CreateTextLayout(
                    it.label.c_str(), static_cast<UINT32>(it.label.size()), m_textFormat.get(),
                    280.0f * m_dpiScale, kRowHeightDip * m_dpiScale, layout.put())) &&
                layout) {
                DWRITE_TEXT_METRICS tm{};
                layout->GetMetrics(&tm);
                maxTextDip = std::max(maxTextDip, tm.width / m_dpiScale);
            }
        }
    }

    m_menuWidthDip = mathx::Clamp(std::ceil(maxTextDip + kPadXDip * 2.0f + kCheckColDip + 22.0f),
                                  168.0f, 270.0f);
    m_menuHeightDip = std::ceil(yDip + kPadYDip);

    const float padPx = std::round(m_shadowPadDip * m_dpiScale);
    const float wPx = std::round(m_menuWidthDip * m_dpiScale);
    const float hPx = std::round(m_menuHeightDip * m_dpiScale);
    const int winW = static_cast<int>(wPx + padPx * 2.0f);
    const int winH = static_cast<int>(hPx + padPx * 2.0f);

    // 定位：优先锚定在点击点上方并居中，同时确保不溢出显示器可视范围
    HMONITOR mon = MonitorFromPoint(POINT{anchorScreenX, anchorScreenY}, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(mon, &mi);

    int left = anchorScreenX - winW / 2;
    int top = anchorScreenY - static_cast<int>(hPx + padPx) - static_cast<int>(8.0f * m_dpiScale);
    const int marginPx = static_cast<int>(6.0f * m_dpiScale);

    if (top + static_cast<int>(padPx) < mi.rcMonitor.top + marginPx) {
        top = anchorScreenY - static_cast<int>(padPx) + static_cast<int>(8.0f * m_dpiScale);
    }
    left = std::clamp(left, static_cast<int>(mi.rcMonitor.left + marginPx - padPx),
                      static_cast<int>(mi.rcMonitor.right - marginPx - wPx - padPx));
    top = std::clamp(top, static_cast<int>(mi.rcMonitor.top + marginPx - padPx),
                     static_cast<int>(mi.rcMonitor.bottom - marginPx - hPx - padPx));

    const float rPx = std::round(kCornerRadiusDip * m_dpiScale);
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

void ContextMenuWindow::Hide() {
    if (!m_visible) {
        // 即使主菜单已隐藏，也要确保子菜单关闭（避免悬停遗留）。
        if (m_submenu && m_submenu->IsVisible()) m_submenu->Hide();
        m_openSubmenuIndex = -1;
        return;
    }
    m_visible = false;
    m_hoverIndex = -1;
    CloseSubmenu();
    ShowWindow(m_hwnd, SW_HIDE);
}

void ContextMenuWindow::RedrawShadow() {
    const float padPx = std::round(m_shadowPadDip * m_dpiScale);
    const float wPx = std::round(m_menuWidthDip * m_dpiScale);
    const float hPx = std::round(m_menuHeightDip * m_dpiScale);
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

    const float rPx = std::round(kCornerRadiusDip * m_dpiScale);
    winrt::com_ptr<ID2D1CommandList> cmd;
    if (auto* resCtx = m_gfx->ResourceContext()) {
        if (SUCCEEDED(resCtx->CreateCommandList(cmd.put())) && cmd) {
            resCtx->SetTarget(cmd.get());
            resCtx->BeginDraw();
            resCtx->Clear(D2D1::ColorF(0, 0, 0, 0));
            winrt::com_ptr<ID2D1SolidColorBrush> black;
            resCtx->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, 1), black.put());
            resCtx->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(padPx, padPx, padPx + wPx, padPx + hPx), rPx, rPx),
                black.get());
            resCtx->EndDraw();
            resCtx->SetTarget(nullptr);
            cmd->Close();
        }
    }

    const float alpha = m_theme.dark ? 0.50f : 0.24f;
    m_host->Draw(m_shadowSurface, winW, winH, [&](ID2D1DeviceContext* ctx) {
        if (!cmd) return;
        winrt::com_ptr<ID2D1Effect> fx;
        if (SUCCEEDED(ctx->CreateEffect(CLSID_D2D1Shadow, fx.put())) && fx) {
            fx->SetInput(0, cmd.get());
            fx->SetValue(D2D1_SHADOW_PROP_BLUR_STANDARD_DEVIATION, 4.5f * m_dpiScale);
            fx->SetValue(D2D1_SHADOW_PROP_COLOR, D2D1::Vector4F(0.0f, 0.0f, 0.0f, alpha));
            fx->SetValue(D2D1_SHADOW_PROP_OPTIMIZATION, D2D1_SHADOW_OPTIMIZATION_BALANCED);
            ctx->DrawImage(fx.get(), D2D1::Point2F(0.0f, 2.0f * m_dpiScale));
        }
    });
}

void ContextMenuWindow::RedrawContent() {
    const int wPx = std::max(1, static_cast<int>(std::round(m_menuWidthDip * m_dpiScale)));
    const int hPx = std::max(1, static_cast<int>(std::round(m_menuHeightDip * m_dpiScale)));

    if (!m_contentSurface) {
        m_contentSurface = m_host->CreateDrawingSurface(wPx, hPx);
        auto b = m_host->GetCompositor().CreateSurfaceBrush(m_contentSurface);
        b.Stretch(wuc::CompositionStretch::Fill);
        m_content.Brush(b);
    } else {
        m_contentSurface.Resize({wPx, hPx});
    }

    const float s = m_dpiScale;
    const float line = std::max(1.0f, std::round(1.0f * s));
    const float rPx = std::round(kCornerRadiusDip * s);

    m_host->Draw(m_contentSurface, wPx, hPx, [&](ID2D1DeviceContext* ctx) {
        ctx->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);

        // iOS 26 液态玻璃菜单外壳（无生硬黑线外框）
        LiquidGlass::DrawGlassShell(ctx, D2D1::RectF(0.0f, 0.0f, static_cast<float>(wPx),
                                                     static_cast<float>(hPx)),
                                    rPx, m_theme.dark, s);

        winrt::com_ptr<ID2D1SolidColorBrush> sepBrush, textBrush, disabledBrush, whiteBrush;
        winrt::com_ptr<ID2D1SolidColorBrush> accentBrush, dangerBrush, dangerTextBrush;
        ctx->CreateSolidColorBrush(m_theme.separator.ToD2D(), sepBrush.put());
        ctx->CreateSolidColorBrush(m_theme.tooltipText.ToD2D(), textBrush.put());
        D2D1_COLOR_F disCol = m_theme.tooltipText.ToD2D();
        disCol.a *= 0.38f;
        ctx->CreateSolidColorBrush(disCol, disabledBrush.put());
        ctx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f), whiteBrush.put());
        ctx->CreateSolidColorBrush(D2D1::ColorF(10 / 255.0f, 132 / 255.0f, 1.0f, 0.88f), accentBrush.put());
        ctx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 69 / 255.0f, 58 / 255.0f, 0.88f), dangerBrush.put());
        ctx->CreateSolidColorBrush(
            m_theme.dark ? D2D1::ColorF(1.0f, 105 / 255.0f, 97 / 255.0f, 1.0f)
                         : D2D1::ColorF(215 / 255.0f, 45 / 255.0f, 38 / 255.0f, 1.0f),
            dangerTextBrush.put());

        for (size_t i = 0; i < m_items.size(); ++i) {
            const auto& it = m_items[i];
            const auto& rc = m_itemRects[i];
            const float top = rc.topDip * s;
            const float bottom = rc.bottomDip * s;

            if (it.separator) {
                const float midY = std::round((top + bottom) * 0.5f) + 0.5f;
                ctx->DrawLine(D2D1::Point2F(12.0f * s, midY), D2D1::Point2F(wPx - 12.0f * s, midY),
                              sepBrush.get(), line);
                continue;
            }

            const bool hovered = (static_cast<int>(i) == m_hoverIndex) && it.enabled;
            if (hovered) {
                const float padX = kPadXDip * s;
                const float hlR = 6.0f * s;
                ctx->FillRoundedRectangle(
                    D2D1::RoundedRect(D2D1::RectF(padX, top + 1.0f * s, wPx - padX, bottom - 1.0f * s), hlR,
                                      hlR),
                    it.destructive ? dangerBrush.get() : accentBrush.get());
            }

            ID2D1SolidColorBrush* fg = !it.enabled ? disabledBrush.get()
                                                   : (hovered ? whiteBrush.get()
                                                              : (it.destructive ? dangerTextBrush.get()
                                                                                : textBrush.get()));

            if (it.checked) {
                const float cx = (kPadXDip + 8.0f) * s;
                const float cy = (top + bottom) * 0.5f;
                ctx->DrawLine(D2D1::Point2F(cx - 3.5f * s, cy + 0.2f * s),
                              D2D1::Point2F(cx - 0.8f * s, cy + 3.0f * s), fg, 1.6f * s);
                ctx->DrawLine(D2D1::Point2F(cx - 0.8f * s, cy + 3.0f * s),
                              D2D1::Point2F(cx + 4.2f * s, cy - 3.2f * s), fg, 1.6f * s);
            }

            if (m_textFormat && !it.label.empty()) {
                const bool hasSub = !it.children.empty();
                const float arrowW = hasSub ? 18.0f * s : 0.0f;
                const float textLeft = (kPadXDip + kCheckColDip + 4.0f) * s;
                const float textW = std::max(10.0f, wPx - textLeft - arrowW - 6.0f * s);
                winrt::com_ptr<IDWriteTextLayout> layout;
                if (SUCCEEDED(m_gfx->DWriteFactory()->CreateTextLayout(
                        it.label.c_str(), static_cast<UINT32>(it.label.size()), m_textFormat.get(), textW,
                        bottom - top, layout.put())) &&
                    layout) {
                    ctx->DrawTextLayout(D2D1::Point2F(textLeft, top - 0.5f * s), layout.get(), fg,
                                        D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
                }
                // 父项右侧绘制向右箭头 ▸
                if (hasSub) {
                    const float ax = wPx - kPadXDip * s - 10.0f * s;
                    const float ay = (top + bottom) * 0.5f;
                    ctx->DrawLine(D2D1::Point2F(ax, ay - 4.0f * s), D2D1::Point2F(ax + 4.0f * s, ay),
                                  fg, 1.5f * s);
                    ctx->DrawLine(D2D1::Point2F(ax + 4.0f * s, ay), D2D1::Point2F(ax, ay + 4.0f * s),
                                  fg, 1.5f * s);
                }
            }
        }
    });
}

int ContextMenuWindow::HitTestItem(float dipX, float dipY) const {
    const float lx = dipX - m_shadowPadDip;
    const float ly = dipY - m_shadowPadDip;
    if (lx < 0.0f || lx > m_menuWidthDip || ly < 0.0f || ly > m_menuHeightDip) return -1;
    for (size_t i = 0; i < m_itemRects.size(); ++i) {
        if (ly >= m_itemRects[i].topDip && ly <= m_itemRects[i].bottomDip) {
            return (m_items[i].separator || !m_items[i].enabled) ? -1 : static_cast<int>(i);
        }
    }
    return -1;
}

void ContextMenuWindow::ActivateItem(int index) {
    if (index < 0 || static_cast<size_t>(index) >= m_items.size()) return;
    if (m_items[index].separator || !m_items[index].enabled) return;
    if (!m_items[index].children.empty()) {
        // 父项：点击等同于展开子菜单（悬停已展开，这里兜底）。
        OpenSubmenu(index);
        return;
    }
    const int id = m_items[index].id;
    auto cb = std::move(m_onSelect);
    Hide();
    if (cb) cb(id);
}

void ContextMenuWindow::OpenSubmenu(int index) {
    if (index < 0 || static_cast<size_t>(index) >= m_items.size()) return;
    const auto& parent = m_items[index];
    if (parent.children.empty()) return;

    if (!m_submenu) {
        m_submenu = std::make_unique<ContextMenuWindow>();
        if (m_hInst && m_host && m_gfx) {
            m_submenu->Initialize(m_hInst, *m_host, *m_gfx, /*noActivate=*/true);
        }
    }
    if (!m_submenu) return;

    // 锚点：父项右侧、垂直居中对齐。
    const float rowTop = m_itemRects[index].topDip;
    const float rowBottom = m_itemRects[index].bottomDip;
    const float padPx = std::round(m_shadowPadDip * m_dpiScale);

    RECT rc{};
    GetWindowRect(m_hwnd, &rc);
    const int anchorX = rc.right - static_cast<int>(padPx);
    const int anchorY = rc.top + static_cast<int>(padPx) +
                        static_cast<int>(std::round((rowTop + rowBottom) * 0.5f * m_dpiScale));

    m_openSubmenuIndex = index;
    // 子菜单项被选中后，同时关闭主菜单（级联）。
    m_submenu->Show(anchorX, anchorY, parent.children, m_theme, m_dpiScale, [this](int id) {
        Hide();
        if (m_onSelect) m_onSelect(id);
    });
}

void ContextMenuWindow::CloseSubmenu() {
    if (m_submenu) m_submenu->Hide();
    m_openSubmenuIndex = -1;
}

LRESULT CALLBACK ContextMenuWindow::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    ContextMenuWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<ContextMenuWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<ContextMenuWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    return self ? self->HandleMessage(hwnd, msg, wParam, lParam) : DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT ContextMenuWindow::HandleMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_ACTIVATE:
            if (LOWORD(wParam) == WA_INACTIVE) {
                // 若焦点转移到子菜单窗口，则不隐藏主菜单。
                HWND fg = GetForegroundWindow();
                const bool focusOnSubmenu = m_submenu && fg == m_submenu->m_hwnd;
                if (!focusOnSubmenu) Hide();
            }
            return 0;

        case WM_MOUSEMOVE: {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tme);
            const float dipX = static_cast<float>(GET_X_LPARAM(lParam)) / m_dpiScale;
            const float dipY = static_cast<float>(GET_Y_LPARAM(lParam)) / m_dpiScale;
            const int hit = HitTestItem(dipX, dipY);
            if (hit != m_hoverIndex) {
                m_hoverIndex = hit;
                RedrawContent();
            }
            // 悬停父项展开子菜单；移到其它项则关闭。
            if (hit >= 0 && static_cast<size_t>(hit) < m_items.size() &&
                !m_items[hit].children.empty() && m_items[hit].enabled) {
                if (m_openSubmenuIndex != hit) OpenSubmenu(hit);
            } else if (m_openSubmenuIndex >= 0 && hit != m_openSubmenuIndex) {
                CloseSubmenu();
            }
            return 0;
        }

        case WM_MOUSELEAVE:
            if (m_hoverIndex != -1) {
                m_hoverIndex = -1;
                RedrawContent();
            }
            return 0;

        case WM_LBUTTONUP: {
            const float dipX = static_cast<float>(GET_X_LPARAM(lParam)) / m_dpiScale;
            const float dipY = static_cast<float>(GET_Y_LPARAM(lParam)) / m_dpiScale;
            const int hit = HitTestItem(dipX, dipY);
            if (hit >= 0) {
                ActivateItem(hit);
            } else {
                Hide();
            }
            return 0;
        }

        case WM_KEYDOWN:
            if (wParam == VK_ESCAPE) {
                Hide();
                return 0;
            }
            if (wParam == VK_DOWN || wParam == VK_UP) {
                const int dir = (wParam == VK_DOWN) ? 1 : -1;
                const int n = static_cast<int>(m_items.size());
                int cur = (m_hoverIndex < 0) ? (dir > 0 ? -1 : n) : m_hoverIndex;
                for (int step = 0; step < n; ++step) {
                    cur = (cur + dir + n) % n;
                    if (!m_items[cur].separator && m_items[cur].enabled) {
                        m_hoverIndex = cur;
                        RedrawContent();
                        break;
                    }
                }
                return 0;
            }
            if (wParam == VK_RETURN && m_hoverIndex >= 0) {
                ActivateItem(m_hoverIndex);
                return 0;
            }
            break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}
