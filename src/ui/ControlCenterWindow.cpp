#include "pch.h"

#include <chrono>
#include <cstdio>
#include <cwchar>

#include "core/Log.h"
#include "core/MathUtil.h"
#include "render/BackdropEffects.h"
#include "render/CompositionHost.h"
#include "render/GraphicsDevice.h"
#include "render/LiquidGlass.h"
#include "ui/ControlCenterWindow.h"

#ifndef DWMWA_USE_HOSTBACKDROPBRUSH
#define DWMWA_USE_HOSTBACKDROPBRUSH 17
#endif

namespace {

constexpr wchar_t kCcClass[] = L"MacDockControlCenter";
constexpr wchar_t kPwdClass[] = L"MacDockWifiPassword";

constexpr UINT kCcRefreshMessage = WM_APP + 41;

// ---- 面板布局（DIP，相对面板左上角）----
constexpr float kPanelW = 372.0f;
constexpr float kPanelH = 432.0f;
constexpr float kPad = 16.0f;
constexpr float kInnerW = kPanelW - kPad * 2.0f;  // 340

constexpr float kTileW = 165.0f;
constexpr float kTileH = 72.0f;
constexpr float kTileRightX = 191.0f;
constexpr float kTileRow1Y = 60.0f;
constexpr float kTileRow2Y = 142.0f;

constexpr float kSlider1Y = 226.0f;
constexpr float kSlider2Y = 278.0f;
constexpr float kSliderH = 40.0f;
constexpr float kSliderTrackX = 64.0f;    // 轨道左端
constexpr float kSliderTrackW = 225.0f;   // 轨道长度
constexpr float kSliderValueX = 296.0f;   // 百分比文字左端

constexpr float kPickerY = 330.0f;
constexpr float kPickerH = 34.0f;
constexpr float kPickerW = 165.0f;

constexpr float kTrayY = 376.0f;
constexpr float kTrayH = 40.0f;

// 图标 id：详情页磁贴里那个「›」箭头
constexpr int kGlyphRight = 9001;

// ---- 详情页 ----
constexpr float kHeaderY = 16.0f;
constexpr float kListTop = 54.0f;
constexpr float kListRowH = 48.0f;
constexpr float kListRowVisual = 44.0f;
constexpr float kFooterY = 382.0f;
constexpr float kFooterH = 34.0f;
constexpr int kVisibleRows = 6;

D2D1_COLOR_F AccentFill(bool dark) {
    return dark ? D2D1::ColorF(0.04f, 0.52f, 1.00f, 0.92f) : D2D1::ColorF(0.00f, 0.45f, 1.00f, 0.94f);
}

D2D1_COLOR_F SurfaceFill(bool dark, float alpha) {
    return dark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, alpha) : D2D1::ColorF(0.0f, 0.0f, 0.0f, alpha * 0.62f);
}

struct RectDip {
    float l, t, r, b;
    float Width() const { return r - l; }
    float Height() const { return b - t; }
};

void DrawText(ID2D1DeviceContext* ctx, IDWriteTextFormat* fmt, const std::wstring& text, float left,
              float top, float width, float height, ID2D1Brush* brush) {
    if (!ctx || !fmt || text.empty() || width <= 0.0f) return;
    ctx->DrawText(text.c_str(), static_cast<UINT32>(text.size()), fmt,
                  D2D1::RectF(left, top, left + width, top + height), brush,
                  D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT, DWRITE_MEASURING_MODE_NATURAL);
}

// 画一段圆角矩形的填充。
void FillRound(ID2D1DeviceContext* ctx, const RectDip& rc, float radius, ID2D1Brush* brush) {
    if (rc.Width() <= 0.0f || rc.Height() <= 0.0f) return;
    ctx->FillRoundedRectangle(
        D2D1::RoundedRect(D2D1::RectF(rc.l, rc.t, rc.r, rc.b), radius, radius), brush);
}

}  // namespace

// ============================ 生命周期 ============================

ControlCenterWindow::~ControlCenterWindow() {
    StopWorker();
    if (m_pwdHwnd) DestroyWindow(m_pwdHwnd);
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
    DwmSetWindowAttribute(m_hwnd, DWMWA_USE_HOSTBACKDROPBRUSH, &enableBackdrop,
                          sizeof(enableBackdrop));

    const auto& c = host.GetCompositor();
    const auto desktopInterop =
        c.as<ABI::Windows::UI::Composition::Desktop::ICompositorDesktopInterop>();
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

    StartWorker();
}

void ControlCenterWindow::Shutdown() { StopWorker(); }

// ============================ 后台线程 ============================

void ControlCenterWindow::StartWorker() {
    if (m_workerRunning) return;
    m_stop = false;
    m_workerRunning = true;
    m_thread = std::thread([this] { WorkerLoop(); });
}

void ControlCenterWindow::StopWorker() {
    if (!m_workerRunning) return;
    {
        std::lock_guard<std::mutex> lock(m_jobMtx);
        m_stop = true;
        m_jobs.clear();
    }
    m_jobCv.notify_all();
    if (m_thread.joinable()) m_thread.join();
    m_workerRunning = false;
}

void ControlCenterWindow::WorkerLoop() {
    // 后台线程自己初始化 COM（多线程套间）：WASAPI / WMI / WLAN / WinRT 都要用。
    const HRESULT apartment = CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    for (;;) {
        std::function<void()> job;
        {
            std::unique_lock<std::mutex> lock(m_jobMtx);
            m_jobCv.wait(lock, [this] { return m_stop.load() || !m_jobs.empty(); });
            if (m_stop.load()) break;
            job = std::move(m_jobs.front());
            m_jobs.pop_front();
        }
        if (job) {
            try {
                job();
            } catch (const winrt::hresult_error& e) {
                LOG(L"ControlCenter[worker]: WinRT 异常 hr=0x%08X",
                    static_cast<unsigned>(e.code().value));
            } catch (...) {
                LOG(L"ControlCenter[worker]: 未知异常");
            }
        }
        if (m_hwnd && IsWindow(m_hwnd)) PostMessageW(m_hwnd, kCcRefreshMessage, 0, 0);
    }

    if (SUCCEEDED(apartment)) CoUninitialize();
}

void ControlCenterWindow::PostJob(std::function<void()> job) {
    if (!m_workerRunning) return;
    {
        std::lock_guard<std::mutex> lock(m_jobMtx);
        if (m_stop.load()) return;
        // 刷新类任务互相覆盖，避免排队越拖越久。
        m_jobs.push_back(std::move(job));
    }
    m_jobCv.notify_one();
}

void ControlCenterWindow::RequestRefresh(bool refreshBrightness) {
    PostJob([this, refreshBrightness] {
        std::wstring display;
        {
            std::lock_guard<std::mutex> lock(m_dataMtx);
            display = m_selectedDisplay;
        }
        auto state = SystemControls::Read(display, refreshBrightness);
        std::lock_guard<std::mutex> lock(m_dataMtx);
        // 记住本次实际选中的显示器，后续调亮度用同一个。
        if (!state.display.empty()) m_selectedDisplay = state.display;
        m_sys = std::move(state);
        m_sysFresh = true;
        m_loading = false;
    });
}

void ControlCenterWindow::RequestNetworks(bool rescan) {
    PostJob([this, rescan] {
        if (rescan) {
            // WlanScan 只是「请网卡扫一下」，结果要几秒后才回来。
            NetworkControls::ScanNetworks();
            std::this_thread::sleep_for(std::chrono::seconds(3));
        }
        auto networks = NetworkControls::Networks();
        std::lock_guard<std::mutex> lock(m_dataMtx);
        m_networks = std::move(networks);
        m_networksFresh = true;
        m_loading = false;
        m_scanRequested = false;
    });
}

void ControlCenterWindow::RequestDevices() {
    PostJob([this] {
        auto devices = NetworkControls::BluetoothDevices();
        std::lock_guard<std::mutex> lock(m_dataMtx);
        m_devices = std::move(devices);
        m_devicesFresh = true;
        m_loading = false;
    });
}

// ============================ 显示 / 隐藏 ============================

void ControlCenterWindow::Show(int anchorScreenX, int anchorScreenY, const Theme& theme,
                               float dpiScale) {
    if (!m_hwnd || !m_gfx) return;

    m_theme = theme;
    m_dpiScale = std::max(1.0f, dpiScale);
    m_anchorX = anchorScreenX;
    m_anchorY = anchorScreenY;
    m_hoverIndex = -1;
    m_pressedIndex = -1;
    m_draggingSlider = -1;
    m_page = 0;
    m_scroll = 0;

    // 文字排版格式（每次 Show 按当前 DPI 重建）
    m_titleFormat = nullptr;
    m_bodyFormat = nullptr;
    m_smallFormat = nullptr;
    m_glyphFormat = nullptr;
    auto factory = m_gfx->DWriteFactory();
    factory->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                              DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                              13.5f * m_dpiScale, L"", m_titleFormat.put());
    factory->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                              DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                              11.5f * m_dpiScale, L"", m_bodyFormat.put());
    factory->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                              DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                              10.0f * m_dpiScale, L"", m_smallFormat.put());
    factory->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                              DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                              11.5f * m_dpiScale, L"", m_glyphFormat.put());
    for (auto* fmt : {m_titleFormat.get(), m_bodyFormat.get(), m_smallFormat.get()}) {
        if (!fmt) continue;
        fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        winrt::com_ptr<IDWriteInlineObject> ellipsis;
        if (SUCCEEDED(factory->CreateEllipsisTrimmingSign(fmt, ellipsis.put()))) {
            DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            fmt->SetTrimming(&trim, ellipsis.get());
        }
    }
    if (m_glyphFormat) {
        m_glyphFormat->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
        m_glyphFormat->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        m_glyphFormat->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    }

    { std::lock_guard<std::mutex> lock(m_dataMtx); m_loading = true; }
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

    RequestRefresh(true);
}

void ControlCenterWindow::Hide() {
    if (!m_visible) return;
    m_visible = false;
    m_hoverIndex = -1;
    m_pressedIndex = -1;
    m_draggingSlider = -1;
    if (m_pwdHwnd) {
        DestroyWindow(m_pwdHwnd);
        m_pwdHwnd = nullptr;
        m_pwdEdit = nullptr;
    }
    if (GetCapture() == m_hwnd) ReleaseCapture();
    ShowWindow(m_hwnd, SW_HIDE);
}

// ============================ 布局 ============================

void ControlCenterWindow::Layout() {
    m_hits.clear();

    auto push = [this](const RectDip& rc, HitKind kind, int action, bool enabled, int index = -1) {
        HitRect h;
        h.left = rc.l;
        h.top = rc.t;
        h.right = rc.r;
        h.bottom = rc.b;
        h.kind = kind;
        h.action = action;
        h.enabled = enabled;
        h.index = index;
        m_hits.push_back(h);
    };

    SystemControls::State sys;
    std::vector<NetworkControls::Network> networks;
    std::vector<NetworkControls::Device> devices;
    {
        std::lock_guard<std::mutex> lock(m_dataMtx);
        sys = m_sys;
        networks = m_networks;
        devices = m_devices;
    }

    if (m_page == 0) {
        const float tileTop1 = kTileRow1Y;
        const float tileTop2 = kTileRow2Y;
        push({kPad, tileTop1, kPad + kTileW, tileTop1 + kTileH}, HitKind::Tile, kCcToggleWifi,
             sys.wifi.available);
        push({kTileRightX, tileTop1, kTileRightX + kTileW, tileTop1 + kTileH}, HitKind::Tile,
             kCcToggleBluetooth, sys.bluetooth.available);
        push({kPad, tileTop2, kPad + kTileW, tileTop2 + kTileH}, HitKind::Tile, kCcToggleHotspot,
             sys.hotspotAvailable);
        push({kTileRightX, tileTop2, kTileRightX + kTileW, tileTop2 + kTileH}, HitKind::Tile,
             kCcToggleAirplane, sys.airplaneAvailable);

        // 磁贴右侧的「›」进入详情页（Wi-Fi / 蓝牙）
        push({kPad + kTileW - 38.0f, tileTop1, kPad + kTileW, tileTop1 + kTileH}, HitKind::Button,
             kCcOpenWifiPage, sys.wifi.available);
        push({kTileRightX + kTileW - 38.0f, tileTop1, kTileRightX + kTileW, tileTop1 + kTileH},
             HitKind::Button, kCcOpenBluetoothPage, sys.bluetooth.available);

        push({kPad, kSlider1Y, kPad + kInnerW, kSlider1Y + kSliderH}, HitKind::Slider, kCcSetVolume,
             sys.audioAvailable);
        push({kPad, kSlider2Y, kPad + kInnerW, kSlider2Y + kSliderH}, HitKind::Slider,
             kCcSetBrightness, sys.brightnessAvailable);
        // 音量条左侧的静音按钮
        push({kPad + 4.0f, kSlider1Y + 4.0f, kPad + 36.0f, kSlider1Y + 36.0f}, HitKind::Button,
             kCcToggleMute, sys.audioAvailable);

        push({kPad, kPickerY, kPad + kPickerW, kPickerY + kPickerH}, HitKind::Button, kCcCycleOutput,
             !sys.outputs.empty());
        push({kTileRightX, kPickerY, kTileRightX + kPickerW, kPickerY + kPickerH}, HitKind::Button,
             kCcCycleDisplay, !sys.displays.empty());

        push({kPad, kTrayY, kPad + kInnerW, kTrayY + kTrayH}, HitKind::Button, kCcOpenTray,
             sys.trayAvailable);
        push({kPanelW - kPad - 34.0f, kHeaderY, kPanelW - kPad, kHeaderY + 32.0f}, HitKind::Button,
             kCcOpenSettings, true);
        return;
    }

    // ---- 详情页 ----
    push({kPad, kHeaderY, kPad + 32.0f, kHeaderY + 32.0f}, HitKind::Button, kCcBack, true);
    const int toggleAction = m_page == 1 ? kCcToggleWifi : kCcToggleBluetooth;
    const bool toggleEnabled = m_page == 1 ? sys.wifi.available : sys.bluetooth.available;
    push({kPanelW - kPad - 54.0f, kHeaderY + 4.0f, kPanelW - kPad, kHeaderY + 30.0f}, HitKind::Button,
         toggleAction, toggleEnabled);

    if (m_page == 1) {
        push({kPad, kFooterY, kPad + 248.0f, kFooterY + kFooterH}, HitKind::Button,
             kCcWifiMoreSettings, true);
        push({kPanelW - kPad - 86.0f, kFooterY, kPanelW - kPad, kFooterY + kFooterH},
             HitKind::Button, kCcWifiScan, sys.wifi.available);
    } else {
        push({kPad, kFooterY, kPad + kInnerW, kFooterY + kFooterH}, HitKind::Button,
             kCcBluetoothMoreSettings, true);
    }

    const int total = m_page == 1 ? static_cast<int>(networks.size())
                                 : static_cast<int>(devices.size());
    m_scroll = std::clamp(m_scroll, 0, std::max(0, total - kVisibleRows));
    for (int i = 0; i < kVisibleRows && i + m_scroll < total; ++i) {
        const float y = kListTop + static_cast<float>(i) * kListRowH;
        push({kPad, y, kPad + kInnerW, y + kListRowVisual}, HitKind::ListRow,
             m_page == 1 ? kCcWifiConnect : kCcBluetoothPair, true, i + m_scroll);
        // 行右侧的操作按钮
        push({kPanelW - kPad - 76.0f, y + 6.0f, kPanelW - kPad, y + 6.0f + 32.0f}, HitKind::Button,
             m_page == 1 ? kCcWifiConnect : kCcBluetoothPair, true, i + m_scroll);
    }
}

void ControlCenterWindow::ChangePage(int page) {
    if (m_page == page) return;
    m_page = page;
    m_scroll = 0;
    m_hoverIndex = -1;
    {
        std::lock_guard<std::mutex> lock(m_dataMtx);
        m_loading = true;
        m_networksFresh = false;
        m_devicesFresh = false;
    }
    Layout();
    RedrawContent();
    if (page == 1) {
        RequestNetworks(false);
    } else if (page == 2) {
        RequestDevices();
    }
}

// ============================ 绘制 ============================

void ControlCenterWindow::RebuildBackdropBrush() {
    if (!m_host || !m_backdrop) return;
    const bool glass = m_backdropSupported && m_theme.transparency && m_hostBackdrop;
    m_backdrop.IsVisible(glass);
    if (glass) {
        try {
            m_backdrop.Brush(RenderFx::CreateFrostedBackdropBrush(m_host->GetCompositor(),
                                                                  m_hostBackdrop, 30.0f * m_dpiScale,
                                                                  1.96f));
        } catch (const winrt::hresult_error&) {
            m_backdrop.IsVisible(false);
        }
    }

    const RgbaColor tint =
        m_theme.dark ? (glass ? RgbaColor{18, 21, 30, 132} : RgbaColor{30, 32, 40, 244})
                     : (glass ? RgbaColor{244, 248, 255, 150} : RgbaColor{245, 247, 251, 247});
    m_tintBrush.Color(tint.ToWinRT());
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
                D2D1::RoundedRect(D2D1::RectF(padPx, padPx, padPx + wPx, padPx + hPx), rPx, rPx),
                black.get());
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
    const int page = m_page;

    m_host->Draw(m_contentSurface, wPx, hPx, [&](ID2D1DeviceContext* ctx) {
        ctx->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        LiquidGlass::DrawGlassShell(
            ctx, D2D1::RectF(0.0f, 0.0f, static_cast<float>(wPx), static_cast<float>(hPx)), rPx,
            dark, s);
        if (page == 0) {
            RedrawHome(ctx, s);
        } else {
            RedrawDetails(ctx, s);
        }
    });
}

void ControlCenterWindow::RedrawHome(ID2D1DeviceContext* ctx, float s) {
    const bool dark = m_theme.dark;
    SystemControls::State sys;
    {
        std::lock_guard<std::mutex> lock(m_dataMtx);
        sys = m_sys;
    }

    winrt::com_ptr<ID2D1SolidColorBrush> text, dim, tileOff, accent, track, fill, white, hover;
    ctx->CreateSolidColorBrush(m_theme.tooltipText.ToD2D(), text.put());
    D2D1_COLOR_F dimCol = m_theme.tooltipText.ToD2D();
    dimCol.a *= 0.62f;
    ctx->CreateSolidColorBrush(dimCol, dim.put());
    ctx->CreateSolidColorBrush(SurfaceFill(dark, 0.08f), tileOff.put());
    ctx->CreateSolidColorBrush(AccentFill(dark), accent.put());
    ctx->CreateSolidColorBrush(SurfaceFill(dark, 0.18f), track.put());
    ctx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.95f), fill.put());
    ctx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f), white.put());
    ctx->CreateSolidColorBrush(SurfaceFill(dark, 0.10f), hover.put());

    // ---- 标题 ----
    DrawText(ctx, m_titleFormat.get(), L"控制中心", kPad * s, kHeaderY * s, 92.0f * s, 32.0f * s,
             text.get());

    // ---- 连接状态胶囊 ----
    {
        const RectDip pill{115.0f, 17.0f, 260.0f, 47.0f};
        FillRound(ctx, {pill.l * s, pill.t * s, pill.r * s, pill.b * s}, 15.0f * s, tileOff.get());
        std::wstring label = L"未连接";
        if (sys.ethernet) {
            label = L"以太网";
        } else if (!sys.ssid.empty()) {
            label = sys.ssid;
        } else if (!sys.wifi.available) {
            label = L"无 Wi-Fi";
        }
        DrawText(ctx, m_bodyFormat.get(), label, (pill.l + 9.0f) * s, pill.t * s,
                 (pill.Width() - 18.0f) * s, pill.Height() * s, dim.get());
    }

    // ---- 电池 ----
    if (sys.batteryAvailable) {
        wchar_t buf[32]{};
        swprintf_s(buf, L"%d%%", sys.battery);
        DrawText(ctx, m_glyphFormat.get(), buf, (kPanelW - kPad - 34.0f - 70.0f) * s, kHeaderY * s,
                 70.0f * s, 32.0f * s, dim.get());
    }

    // ---- 齿轮 ----
    {
        const float cx = (kPanelW - kPad - 17.0f) * s;
        const float cy = (kHeaderY + 16.0f) * s;
        DrawGlyph(ctx, m_hoverIndex >= 0 &&
                                m_hoverIndex < static_cast<int>(m_hits.size()) &&
                                m_hits[m_hoverIndex].action == kCcOpenSettings
                            ? white.get()
                            : dim.get(),
                   kCcOpenSettings, cx, cy, 15.0f * s);
    }

    // ---- 2×2 磁贴 ----
    const auto drawTile = [&](float x, float y, int action, const std::wstring& title,
                              const std::wstring& subtitle, bool available, bool on, bool detail) {
        const RectDip rc{x, y, x + kTileW, y + kTileH};
        const float alpha = available ? 1.0f : 0.45f;
        FillRound(ctx, {rc.l * s, rc.t * s, rc.r * s, rc.b * s}, 18.0f * s,
                  (on && available) ? accent.get() : tileOff.get());
        // 图标底圆
        D2D1_COLOR_F iconBg = D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.10f * alpha);
        winrt::com_ptr<ID2D1SolidColorBrush> iconBrush;
        ctx->CreateSolidColorBrush(iconBg, iconBrush.put());
        ctx->FillEllipse(D2D1::Ellipse(D2D1::Point2F((rc.l + 30.0f) * s, (rc.t + 36.0f) * s),
                                       17.0f * s, 17.0f * s),
                         iconBrush.get());
        DrawGlyph(ctx, on && available ? white.get() : text.get(), action,
                  (rc.l + 30.0f) * s, (rc.t + 36.0f) * s, 14.0f * s);

        const float textWidth = (detail ? 74.0f : 100.0f) * s;
        DrawText(ctx, m_bodyFormat.get(), title, (rc.l + 56.0f) * s, (rc.t + 12.0f) * s, textWidth,
                 24.0f * s, on && available ? white.get() : text.get());
        DrawText(ctx, m_smallFormat.get(), subtitle, (rc.l + 56.0f) * s, (rc.t + 40.0f) * s,
                 textWidth, 18.0f * s, dim.get());
        if (detail) {
            winrt::com_ptr<ID2D1SolidColorBrush> sep;
            ctx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.12f), sep.put());
            ctx->DrawLine(D2D1::Point2F((rc.r - 38.0f) * s, (rc.t + 1.0f) * s),
                          D2D1::Point2F((rc.r - 38.0f) * s, (rc.b - 1.0f) * s), sep.get(), 1.0f * s);
            DrawGlyph(ctx, dim.get(), kGlyphRight, (rc.r - 19.0f) * s, (rc.t + 36.0f) * s,
                      10.0f * s);
        }
    };

    const std::wstring onOff = [](bool available, bool on) -> std::wstring {
        return !available ? L"不可用" : (on ? L"已开启" : L"已关闭");
    }(sys.wifi.available, sys.wifi.on);

    drawTile(kPad, kTileRow1Y, kCcToggleWifi, L"Wi-Fi",
             sys.ssid.empty() ? onOff : sys.ssid, sys.wifi.available, sys.wifi.on, true);
    drawTile(kTileRightX, kTileRow1Y, kCcToggleBluetooth, L"蓝牙",
             sys.bluetooth.available ? (sys.bluetooth.on ? L"已开启" : L"已关闭") : L"不可用",
             sys.bluetooth.available, sys.bluetooth.on, true);

    std::wstring hotspotText;
    if (!sys.hotspotAvailable) {
        hotspotText = sys.hotspotReason == L"no-network"    ? L"未连接网络"
                      : sys.hotspotReason == L"policy"      ? L"已被策略禁用"
                      : sys.hotspotReason == L"hardware"    ? L"网卡不支持"
                                                            : L"不可用";
    } else {
        hotspotText = sys.hotspotOn ? L"已开启" : L"已关闭";
    }
    drawTile(kPad, kTileRow2Y, kCcToggleHotspot, L"移动热点", hotspotText, sys.hotspotAvailable,
             sys.hotspotOn, false);
    drawTile(kTileRightX, kTileRow2Y, kCcToggleAirplane, L"飞行模式",
             sys.airplaneAvailable ? (sys.airplaneOn ? L"已开启" : L"已关闭") : L"不可用",
             sys.airplaneAvailable, sys.airplaneOn, false);

    // ---- 滑杆 ----
    const auto drawSlider = [&](float y, int action, int value, bool available, bool muted,
                                const std::wstring& emptyHint) {
        const RectDip rc{kPad, y, kPad + kInnerW, y + kSliderH};
        FillRound(ctx, {rc.l * s, rc.t * s, rc.r * s, rc.b * s}, 14.0f * s, tileOff.get());
        DrawGlyph(ctx, available ? (muted ? dim.get() : text.get()) : dim.get(), action,
                  (kPad + 28.0f) * s, (y + 20.0f) * s, 13.0f * s);
        if (!available) {
            DrawText(ctx, m_bodyFormat.get(), emptyHint, (kPad + 62.0f) * s, y * s,
                     (kInnerW - 70.0f) * s, kSliderH * s, dim.get());
            return;
        }
        // 轨道
        const float trackY = (y + 17.0f) * s;
        const float trackLeft = kSliderTrackX * s;
        FillRound(ctx, {trackLeft, trackY, trackLeft + kSliderTrackW * s, trackY + 6.0f * s},
                  3.0f * s, track.get());
        const float ratio = std::clamp(value / 100.0f, 0.0f, 1.0f);
        FillRound(ctx, {trackLeft, trackY, trackLeft + kSliderTrackW * s * ratio, trackY + 6.0f * s},
                  3.0f * s, muted ? dim.get() : accent.get());
        // 手柄（圆心跟着填充端点走）
        ctx->FillEllipse(
            D2D1::Ellipse(D2D1::Point2F(trackLeft + kSliderTrackW * s * ratio, (y + 20.0f) * s),
                          9.0f * s, 9.0f * s),
            white.get());
        wchar_t buf[16]{};
        swprintf_s(buf, L"%d%%", value);
        DrawText(ctx, m_glyphFormat.get(), buf, kSliderValueX * s, y * s, 56.0f * s, kSliderH * s,
                 dim.get());
    };

    drawSlider(kSlider1Y, kCcSetVolume, sys.audioAvailable ? sys.volume : 0, sys.audioAvailable,
               sys.muted, L"没有可用的音频输出");
    drawSlider(kSlider2Y, kCcSetBrightness, sys.brightnessAvailable ? sys.brightness : 0,
               sys.brightnessAvailable, false, L"当前显示器不支持调节亮度");

    // ---- 选择器按钮（点一下切到下一个设备）----
    const auto drawPicker = [&](float x, float y, const std::wstring& label, bool enabled) {
        const RectDip rc{x, y, x + kPickerW, y + kPickerH};
        FillRound(ctx, {rc.l * s, rc.t * s, rc.r * s, rc.b * s}, 10.0f * s, tileOff.get());
        DrawText(ctx, m_smallFormat.get(), label, (rc.l + 8.0f) * s, rc.t * s, (rc.Width() - 16.0f) * s,
                 rc.Height() * s, enabled ? text.get() : dim.get());
    };

    std::wstring outputName = L"音频输出";
    for (const auto& item : sys.outputs) {
        if (item.id == sys.output && !item.name.empty()) {
            outputName = item.name;
            break;
        }
    }
    std::wstring displayName = L"显示器";
    for (const auto& item : sys.displays) {
        if (item.id == sys.display && !item.name.empty()) {
            displayName = item.name;
            break;
        }
    }
    drawPicker(kPad, kPickerY, outputName, !sys.outputs.empty());
    drawPicker(kTileRightX, kPickerY, displayName, !sys.displays.empty());

    // ---- 托盘 ----
    if (sys.trayAvailable) {
        const RectDip rc{kPad, kTrayY, kPad + kInnerW, kTrayY + kTrayH};
        FillRound(ctx, {rc.l * s, rc.t * s, rc.r * s, rc.b * s}, 12.0f * s, tileOff.get());
        DrawGlyph(ctx, text.get(), kCcOpenTray, (kPad + 28.0f) * s, (kTrayY + 20.0f) * s, 13.0f * s);
        DrawText(ctx, m_bodyFormat.get(), L"系统托盘图标", (kPad + 54.0f) * s, kTrayY * s,
                 (kInnerW - 62.0f) * s, kTrayH * s, text.get());
    }

    // ---- hover 高亮（只提亮按钮类，磁贴本体不叠层，避免盖住文字）----
    if (m_hoverIndex >= 0 && m_hoverIndex < static_cast<int>(m_hits.size())) {
        const auto& h = m_hits[m_hoverIndex];
        if (h.kind == HitKind::Button) {
            const RectDip rc{h.left, h.top, h.right, h.bottom};
            FillRound(ctx, {rc.l * s, rc.t * s, rc.r * s, rc.b * s}, 10.0f * s, hover.get());
        }
    }
}

void ControlCenterWindow::RedrawDetails(ID2D1DeviceContext* ctx, float s) {
    const bool dark = m_theme.dark;
    const bool wifiPage = (m_page == 1);
    SystemControls::State sys;
    std::vector<NetworkControls::Network> networks;
    std::vector<NetworkControls::Device> devices;
    bool fresh = false;
    bool loading = false;
    std::wstring connectSsid;
    int connectStatus = 0;
    {
        std::lock_guard<std::mutex> lock(m_dataMtx);
        sys = m_sys;
        networks = m_networks;
        devices = m_devices;
        fresh = wifiPage ? m_networksFresh : m_devicesFresh;
        loading = m_loading;
        connectSsid = m_connectSsid;
        connectStatus = m_connectStatus;
    }

    winrt::com_ptr<ID2D1SolidColorBrush> text, dim, tileOff, accent, white, connectedBg;
    ctx->CreateSolidColorBrush(m_theme.tooltipText.ToD2D(), text.put());
    D2D1_COLOR_F dimCol = m_theme.tooltipText.ToD2D();
    dimCol.a *= 0.62f;
    ctx->CreateSolidColorBrush(dimCol, dim.put());
    ctx->CreateSolidColorBrush(SurfaceFill(dark, 0.08f), tileOff.put());
    ctx->CreateSolidColorBrush(AccentFill(dark), accent.put());
    ctx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.95f), white.put());
    ctx->CreateSolidColorBrush(SurfaceFill(dark, 0.13f), connectedBg.put());

    // 返回
    DrawGlyph(ctx, text.get(), kCcBack, (kPad + 14.0f) * s, (kHeaderY + 16.0f) * s, 10.0f * s);
    DrawText(ctx, m_titleFormat.get(), wifiPage ? L"Wi-Fi" : L"蓝牙", 60.0f * s, kHeaderY * s,
             200.0f * s, 32.0f * s, text.get());

    // 右上开关
    {
        const bool available = wifiPage ? sys.wifi.available : sys.bluetooth.available;
        const bool on = wifiPage ? sys.wifi.on : sys.bluetooth.on;
        const RectDip rc{kPanelW - kPad - 54.0f, kHeaderY + 4.0f, kPanelW - kPad, kHeaderY + 30.0f};
        FillRound(ctx, {rc.l * s, rc.t * s, rc.r * s, rc.b * s}, 13.0f * s,
                  on ? accent.get() : tileOff.get());
        DrawText(ctx, m_smallFormat.get(), on ? L"开" : L"关", rc.l * s, rc.t * s, rc.Width() * s,
                 rc.Height() * s, available ? text.get() : dim.get());
    }

    // 底部按钮
    const auto drawFooterButton = [&](float x, float w, const std::wstring& label, bool enabled,
                                      bool highlighted) {
        const RectDip rc{x, kFooterY, x + w, kFooterY + kFooterH};
        FillRound(ctx, {rc.l * s, rc.t * s, rc.r * s, rc.b * s}, 10.0f * s,
                  highlighted ? accent.get() : tileOff.get());
        DrawText(ctx, m_smallFormat.get(), label, (rc.l + 8.0f) * s, rc.t * s, (rc.Width() - 16.0f) * s,
                 rc.Height() * s, enabled ? text.get() : dim.get());
    };
    if (wifiPage) {
        drawFooterButton(kPad, 248.0f, L"更多 Wi-Fi 设置", true, false);
        drawFooterButton(kPanelW - kPad - 86.0f, 86.0f, L"刷新", sys.wifi.available, m_scanRequested);
    } else {
        drawFooterButton(kPad, kInnerW, L"更多蓝牙设置", true, false);
    }

    // 列表
    const int total = wifiPage ? static_cast<int>(networks.size()) : static_cast<int>(devices.size());
    const bool on = wifiPage ? sys.wifi.on : sys.bluetooth.on;
    const bool available = wifiPage ? sys.wifi.available : sys.bluetooth.available;

    std::wstring message;
    if (loading || !fresh) {
        message = L"正在读取…";
    } else if (!available) {
        message = L"当前不可用";
    } else if (!on) {
        message = L"已关闭";
    } else if (total == 0) {
        message = wifiPage ? L"附近没有找到网络" : L"没有找到已配对的设备";
    }
    if (!message.empty()) {
        DrawText(ctx, m_bodyFormat.get(), message, kPad * s, kListTop * s, kInnerW * s,
                 (kFooterY - kListTop) * s, dim.get());
        return;
    }

    for (int i = 0; i < kVisibleRows && i + m_scroll < total; ++i) {
        const float y = kListTop + static_cast<float>(i) * kListRowH;
        const RectDip rc{kPad, y, kPad + kInnerW, y + kListRowVisual};
        bool connected = false;
        std::wstring name, subtitle;
        int signal = 0;
        if (wifiPage) {
            const auto& net = networks[static_cast<std::size_t>(i + m_scroll)];
            connected = net.connected;
            name = net.ssid;
            signal = net.signal;
            if (connected) {
                subtitle = L"已连接";
            } else if (connectSsid == net.ssid && connectStatus == 1) {
                subtitle = L"正在连接…";
            } else if (connectSsid == net.ssid && connectStatus == 2) {
                subtitle = L"连接失败，请重试";
            } else if (connectSsid == net.ssid && connectStatus == 3) {
                subtitle = L"请在 Windows 设置中连接";
            } else {
                subtitle = net.secured ? L"安全" : L"开放网络";
            }
        } else {
            const auto& dev = devices[static_cast<std::size_t>(i + m_scroll)];
            connected = dev.connected;
            name = dev.name;
            subtitle = dev.connected ? L"已连接" : (dev.paired ? L"已配对 · 未连接" : L"未配对");
        }
        FillRound(ctx, {rc.l * s, rc.t * s, rc.r * s, rc.b * s}, 8.0f * s,
                  connected ? connectedBg.get() : tileOff.get());
        // 左侧信号图标
        DrawGlyph(ctx, text.get(), wifiPage ? kCcToggleWifi : kCcToggleBluetooth,
                  (kPad + 14.0f) * s, (y + 22.0f) * s, 10.0f * s);
        (void)signal;
        DrawText(ctx, m_bodyFormat.get(), name, (kPad + 32.0f) * s, (y + 2.0f) * s,
                 (kInnerW - 120.0f) * s, 22.0f * s, text.get());
        DrawText(ctx, m_smallFormat.get(), subtitle, (kPad + 32.0f) * s, (y + 22.0f) * s,
                 (kInnerW - 120.0f) * s, 18.0f * s, dim.get());

        // 行右侧按钮
        const RectDip btn{kPanelW - kPad - 76.0f, y + 6.0f, kPanelW - kPad, y + 38.0f};
        const bool isAction = wifiPage ? true : !connected;
        if (isAction) {
            FillRound(ctx, {btn.l * s, btn.t * s, btn.r * s, btn.b * s}, 8.0f * s,
                      connected ? tileOff.get() : accent.get());
            const wchar_t* label = wifiPage ? (connected ? L"断开" : L"连接")
                                           : (connected ? L"已连接" : L"配对");
            DrawText(ctx, m_smallFormat.get(), label, btn.l * s, btn.t * s, btn.Width() * s,
                     btn.Height() * s, connected ? dim.get() : white.get());
        }
    }

    // hover
    if (m_hoverIndex >= 0 && m_hoverIndex < static_cast<int>(m_hits.size())) {
        const auto& h = m_hits[m_hoverIndex];
        if (h.kind == HitKind::Button) {
            winrt::com_ptr<ID2D1SolidColorBrush> hover;
            ctx->CreateSolidColorBrush(SurfaceFill(dark, 0.10f), hover.put());
            const RectDip rc{h.left, h.top, h.right, h.bottom};
            FillRound(ctx, {rc.l * s, rc.t * s, rc.r * s, rc.b * s}, 10.0f * s, hover.get());
        }
    }
}

// 简化的矢量图标：只用直线 + 圆，避免依赖字形在不同机器上的差异。
void ControlCenterWindow::DrawGlyph(ID2D1DeviceContext* ctx, ID2D1Brush* brush, int action,
                                    float cx, float cy, float size) {
    if (!ctx || !brush) return;
    const float s = size;
    winrt::com_ptr<ID2D1SolidColorBrush> stroke;
    ctx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f), stroke.put());
    // 借用调用方画笔的颜色，保证图标与文字同色
    winrt::com_ptr<ID2D1SolidColorBrush> solid;
    if (SUCCEEDED(brush->QueryInterface(IID_PPV_ARGS(solid.put()))) && solid) {
        stroke->SetColor(solid->GetColor());
    }
    const float w = std::max(1.0f, s * 0.12f);
    auto line = [&](float x1, float y1, float x2, float y2) {
        ctx->DrawLine(D2D1::Point2F(cx + x1 * s, cy + y1 * s), D2D1::Point2F(cx + x2 * s, cy + y2 * s),
                      stroke.get(), w);
    };

    switch (action) {
        case kCcToggleWifi:
        case kCcOpenWifiPage: {
            // 三段同心圆 + 底部圆点
            for (int i = 0; i < 3; ++i) {
                const float radius = (0.28f + 0.24f * i) * s;
                ctx->DrawEllipse(
                    D2D1::Ellipse(D2D1::Point2F(cx, cy + 0.42f * s), radius, radius), stroke.get(), w);
            }
            ctx->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy + 0.42f * s), 0.07f * s, 0.07f * s),
                             stroke.get());
            break;
        }
        case kCcToggleBluetooth:
        case kCcOpenBluetoothPage: {
            line(0.0f, -0.55f, 0.0f, 0.55f);
            line(0.0f, -0.55f, 0.34f, -0.26f);
            line(0.34f, -0.26f, -0.20f, 0.22f);
            line(0.0f, 0.55f, 0.34f, 0.26f);
            line(0.34f, 0.26f, -0.20f, -0.22f);
            break;
        }
        case kCcToggleHotspot: {
            line(0.0f, -0.50f, 0.0f, 0.10f);
            ctx->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy + 0.30f * s), 0.26f * s, 0.26f * s),
                             stroke.get(), w);
            ctx->FillRectangle(
                D2D1::RectF(cx - 0.30f * s, cy + 0.24f * s, cx + 0.30f * s, cy + 0.40f * s),
                stroke.get());
            break;
        }
        case kCcToggleAirplane: {
            line(-0.50f, 0.10f, 0.50f, 0.10f);
            line(0.0f, -0.50f, 0.0f, 0.50f);
            line(-0.34f, 0.34f, 0.34f, 0.34f);
            line(0.0f, -0.50f, -0.22f, -0.10f);
            line(0.0f, -0.50f, 0.22f, -0.10f);
            break;
        }
        case kCcSetVolume:
        case kCcToggleMute: {
            ctx->FillRectangle(D2D1::RectF(cx - 0.48f * s, cy - 0.18f * s, cx - 0.26f * s, cy + 0.18f * s),
                               stroke.get());
            ctx->FillRectangle(D2D1::RectF(cx - 0.26f * s, cy - 0.38f * s, cx - 0.06f * s, cy + 0.38f * s),
                               stroke.get());
            // 声波
            ctx->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx - 0.06f * s, cy), 0.34f * s, 0.34f * s),
                             stroke.get(), w);
            ctx->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx - 0.06f * s, cy), 0.50f * s, 0.50f * s),
                             stroke.get(), w);
            break;
        }
        case kCcSetBrightness: {
            ctx->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 0.24f * s, 0.24f * s), stroke.get());
            for (int i = 0; i < 8; ++i) {
                const float angle = i * 3.14159265f / 4.0f;
                const float c = std::cos(angle), sn = std::sin(angle);
                line(0.34f * c, 0.34f * sn, 0.52f * c, 0.52f * sn);
            }
            break;
        }
        case kCcBack: {
            line(0.30f, -0.42f, -0.22f, 0.0f);
            line(-0.22f, 0.0f, 0.30f, 0.42f);
            break;
        }
        case kCcOpenTray: {
            ctx->DrawRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(cx - 0.44f * s, cy - 0.34f * s, cx + 0.44f * s,
                                              cy + 0.30f * s),
                                  0.12f * s, 0.12f * s),
                stroke.get(), w);
            for (int i = 0; i < 3; ++i) {
                ctx->FillEllipse(
                    D2D1::Ellipse(D2D1::Point2F(cx + (i - 1) * 0.20f * s, cy - 0.02f * s),
                                  0.06f * s, 0.06f * s),
                    stroke.get());
            }
            break;
        }
        case kCcOpenSettings: {
            ctx->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 0.40f * s, 0.40f * s), stroke.get(),
                             w);
            ctx->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 0.16f * s, 0.16f * s), stroke.get(),
                             w);
            for (int i = 0; i < 8; ++i) {
                const float angle = i * 3.14159265f / 4.0f;
                const float c = std::cos(angle), sn = std::sin(angle);
                line(0.40f * c, 0.40f * sn, 0.56f * c, 0.56f * sn);
            }
            break;
        }
        case kGlyphRight:
        default: {
            // 「›」箭头（磁贴里的详情入口）
            line(-0.10f, -0.32f, 0.22f, 0.0f);
            line(0.22f, 0.0f, -0.10f, 0.32f);
            break;
        }
    }
}

// ============================ 交互 ============================

int ControlCenterWindow::HitTest(float dipX, float dipY) const {
    // 后加入的优先（详情页的按钮覆盖在列表行之上）。
    for (int i = static_cast<int>(m_hits.size()) - 1; i >= 0; --i) {
        const auto& h = m_hits[static_cast<std::size_t>(i)];
        if (dipX >= h.left && dipX < h.right && dipY >= h.top && dipY < h.bottom) return i;
    }
    return -1;
}

void ControlCenterWindow::ApplySlider(int index, float dipX) {
    if (index < 0 || index >= static_cast<int>(m_hits.size())) return;
    const auto& h = m_hits[static_cast<std::size_t>(index)];
    if (h.kind != HitKind::Slider || !h.enabled) return;

    const float ratio = std::clamp((dipX - kSliderTrackX) / kSliderTrackW, 0.0f, 1.0f);
    const int value = static_cast<int>(std::lround(ratio * 100.0f));

    if (h.action == kCcSetVolume) {
        {
            std::lock_guard<std::mutex> lock(m_dataMtx);
            m_sys.volume = value;
            m_sys.muted = value == 0;
        }
        PostJob([this, value] { SystemControls::SetVolume(value); });
    } else if (h.action == kCcSetBrightness) {
        std::wstring display;
        {
            std::lock_guard<std::mutex> lock(m_dataMtx);
            m_sys.brightness = value;
            display = m_sys.display;
        }
        PostJob([this, display, value] { SystemControls::SetBrightness(display, value); });
    }
    RedrawContent();
}

void ControlCenterWindow::ActivateHit(int index) {
    if (index < 0 || index >= static_cast<int>(m_hits.size())) return;
    const auto& h = m_hits[static_cast<std::size_t>(index)];
    if (!h.enabled) return;

    SystemControls::State sys;
    std::vector<NetworkControls::Network> networks;
    std::vector<NetworkControls::Device> devices;
    {
        std::lock_guard<std::mutex> lock(m_dataMtx);
        sys = m_sys;
        networks = m_networks;
        devices = m_devices;
    }

    switch (h.action) {
        case kCcToggleWifi: {
            if (!sys.wifi.available) {
                SystemControls::OpenWifiSettings();
                break;
            }
            const bool next = !sys.wifi.on;
            {
                std::lock_guard<std::mutex> lock(m_dataMtx);
                m_sys.wifi.on = next;
            }
            RedrawContent();
            PostJob([this, next] {
                if (!SystemControls::SetRadio(true, next)) {
                    LOG(L"ControlCenter: Wi-Fi 切换被系统拒绝，打开设置页");
                    SystemControls::OpenWifiSettings();
                }
            });
            RequestRefresh(false);
            break;
        }
        case kCcToggleBluetooth: {
            if (!sys.bluetooth.available) {
                SystemControls::OpenBluetoothSettings();
                break;
            }
            const bool next = !sys.bluetooth.on;
            {
                std::lock_guard<std::mutex> lock(m_dataMtx);
                m_sys.bluetooth.on = next;
            }
            RedrawContent();
            PostJob([this, next] {
                if (!SystemControls::SetRadio(false, next)) {
                    SystemControls::OpenBluetoothSettings();
                }
            });
            RequestRefresh(false);
            break;
        }
        case kCcToggleHotspot: {
            if (!sys.hotspotAvailable) {
                SystemControls::OpenHotspotSettings();
                break;
            }
            const bool next = !sys.hotspotOn;
            {
                std::lock_guard<std::mutex> lock(m_dataMtx);
                m_sys.hotspotOn = next;
            }
            RedrawContent();
            PostJob([this, next] {
                if (!SystemControls::SetHotspot(next)) SystemControls::OpenHotspotSettings();
            });
            break;
        }
        case kCcToggleAirplane: {
            if (!sys.airplaneAvailable) {
                SystemControls::OpenAirplaneModeSettings();
                break;
            }
            const bool next = !sys.airplaneOn;
            {
                std::lock_guard<std::mutex> lock(m_dataMtx);
                m_sys.airplaneOn = next;
            }
            RedrawContent();
            PostJob([this, next] {
                if (!SystemControls::SetAirplane(next)) SystemControls::OpenAirplaneModeSettings();
            });
            RequestRefresh(false);
            break;
        }
        case kCcToggleMute: {
            const bool next = !sys.muted;
            {
                std::lock_guard<std::mutex> lock(m_dataMtx);
                m_sys.muted = next;
            }
            RedrawContent();
            PostJob([this, next] { SystemControls::SetMute(next); });
            break;
        }
        case kCcOpenWifiPage:
            ChangePage(1);
            break;
        case kCcOpenBluetoothPage:
            ChangePage(2);
            break;
        case kCcBack:
            ChangePage(0);
            break;
        case kCcCycleOutput: {
            if (sys.outputs.size() < 2) {
                SystemControls::OpenSoundSettings();
                break;
            }
            std::size_t current = 0;
            for (std::size_t i = 0; i < sys.outputs.size(); ++i) {
                if (sys.outputs[i].id == sys.output) current = i;
            }
            const auto& next = sys.outputs[(current + 1) % sys.outputs.size()];
            {
                std::lock_guard<std::mutex> lock(m_dataMtx);
                m_sys.output = next.id;
            }
            RedrawContent();
            const std::wstring id = next.id;
            PostJob([this, id] { SystemControls::SetOutput(id); });
            break;
        }
        case kCcCycleDisplay: {
            if (sys.displays.size() < 2) break;
            std::size_t current = 0;
            for (std::size_t i = 0; i < sys.displays.size(); ++i) {
                if (sys.displays[i].id == sys.display) current = i;
            }
            const auto& next = sys.displays[(current + 1) % sys.displays.size()];
            {
                std::lock_guard<std::mutex> lock(m_dataMtx);
                m_selectedDisplay = next.id;
                m_sys.display = next.id;
            }
            RedrawContent();
            RequestRefresh(true);
            break;
        }
        case kCcOpenTray: {
            const POINT anchor{m_anchorX, m_anchorY};
            Hide();
            PostJob([anchor] { SystemControls::OpenTrayOverflow(anchor); });
            break;
        }
        case kCcOpenSettings:
            SystemControls::OpenDisplaySettings();
            break;
        case kCcWifiScan: {
            {
                std::lock_guard<std::mutex> lock(m_dataMtx);
                m_scanRequested = true;
                m_networksFresh = false;
            }
            RedrawContent();
            RequestNetworks(true);
            break;
        }
        case kCcWifiMoreSettings:
            SystemControls::OpenWifiSettings();
            break;
        case kCcBluetoothMoreSettings:
            SystemControls::OpenBluetoothSettings();
            break;
        case kCcWifiConnect: {
            if (h.index < 0 || h.index >= static_cast<int>(networks.size())) break;
            const auto& net = networks[static_cast<std::size_t>(h.index)];
            if (net.connected) {
                PostJob([] { NetworkControls::Disconnect(); });
                {
                    std::lock_guard<std::mutex> lock(m_dataMtx);
                    for (auto& item : m_networks) {
                        if (item.ssid == net.ssid) item.connected = false;
                    }
                }
                RedrawContent();
                RequestNetworks(false);
                break;
            }
            if (net.known) {
                {
                    std::lock_guard<std::mutex> lock(m_dataMtx);
                    m_connectSsid = net.ssid;
                    m_connectStatus = 1;
                }
                RedrawContent();
                const std::wstring ssid = net.ssid;
                PostJob([this, ssid] {
                    const auto result = NetworkControls::Connect(ssid, {});
                    int status = 0;
                    if (result == NetworkControls::ConnectResult::NeedsPassword) {
                        status = 3;
                        SystemControls::OpenWifiSettings();
                    } else if (result == NetworkControls::ConnectResult::Started) {
                        status = 1;
                    } else if (result == NetworkControls::ConnectResult::Unsupported) {
                        status = 3;
                        SystemControls::OpenWifiSettings();
                    } else {
                        status = 2;
                    }
                    std::lock_guard<std::mutex> lock(m_dataMtx);
                    m_connectStatus = status;
                    m_connectSsid = ssid;
                });
                break;
            }
            if (!net.secured) {
                {
                    std::lock_guard<std::mutex> lock(m_dataMtx);
                    m_connectSsid = net.ssid;
                    m_connectStatus = 1;
                }
                RedrawContent();
                const std::wstring ssid = net.ssid;
                PostJob([this, ssid] {
                    const auto result = NetworkControls::Connect(ssid, {});
                    std::lock_guard<std::mutex> lock(m_dataMtx);
                    m_connectStatus =
                        result == NetworkControls::ConnectResult::Started ? 1 : 2;
                });
                break;
            }
            OpenPasswordPrompt(net.ssid);
            break;
        }
        case kCcBluetoothPair: {
            if (h.index < 0 || h.index >= static_cast<int>(devices.size())) break;
            const auto& dev = devices[static_cast<std::size_t>(h.index)];
            const std::wstring id = dev.id;
            PostJob([this, id] {
                if (!NetworkControls::PairDevice(id)) {
                    LOG(L"ControlCenter: 蓝牙配对失败，打开设置页");
                    SystemControls::OpenBluetoothSettings();
                }
            });
            break;
        }
        default:
            break;
    }
}

// ============================ 密码输入 ============================

void ControlCenterWindow::OpenPasswordPrompt(const std::wstring& ssid) {
    if (m_pwdHwnd) DestroyWindow(m_pwdHwnd);
    m_pendingPasswordSsid = ssid;

    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.hInstance = m_hInst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpfnWndProc = &ControlCenterWindow::WndProc;
        wc.lpszClassName = kPwdClass;
        wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
        RegisterClassExW(&wc);
        registered = true;
    }

    RECT panel{};
    GetWindowRect(m_hwnd, &panel);
    const int w = static_cast<int>(300.0f * m_dpiScale);
    const int h = static_cast<int>(104.0f * m_dpiScale);
    const int x = panel.left + (panel.right - panel.left - w) / 2;
    const int y = panel.top + (panel.bottom - panel.top - h) / 2;

    m_pwdHwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, kPwdClass, L"输入 Wi-Fi 密码",
                                WS_POPUP | WS_CAPTION | WS_SYSMENU, x, y, w, h, m_hwnd, nullptr,
                                m_hInst, this);
    if (!m_pwdHwnd) return;

    const int pad = static_cast<int>(10.0f * m_dpiScale);
    CreateWindowExW(0, L"STATIC", (L"密码：" + ssid).c_str(), WS_CHILD | WS_VISIBLE, pad, pad,
                    w - pad * 2, static_cast<int>(20.0f * m_dpiScale), m_pwdHwnd, nullptr, m_hInst,
                    nullptr);
    m_pwdEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                WS_CHILD | WS_VISIBLE | ES_PASSWORD | ES_AUTOHSCROLL, pad,
                                pad + static_cast<int>(24.0f * m_dpiScale), w - pad * 2,
                                static_cast<int>(24.0f * m_dpiScale), m_pwdHwnd,
                                reinterpret_cast<HMENU>(1), m_hInst, nullptr);
    CreateWindowExW(0, L"BUTTON", L"连接", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
                    w - pad - static_cast<int>(80.0f * m_dpiScale),
                    h - static_cast<int>(44.0f * m_dpiScale), static_cast<int>(80.0f * m_dpiScale),
                    static_cast<int>(28.0f * m_dpiScale), m_pwdHwnd,
                    reinterpret_cast<HMENU>(2), m_hInst, nullptr);

    ShowWindow(m_pwdHwnd, SW_SHOW);
    SetForegroundWindow(m_pwdHwnd);
    if (m_pwdEdit) SetFocus(m_pwdEdit);
}

// ============================ 窗口过程 ============================

LRESULT CALLBACK ControlCenterWindow::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    ControlCenterWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<ControlCenterWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<ControlCenterWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (!self) return DefWindowProcW(hwnd, msg, wParam, lParam);
    return self->HandleMessage(hwnd, msg, wParam, lParam);
}

LRESULT ControlCenterWindow::HandleMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    // 密码小窗的消息
    if (m_pwdHwnd && hwnd == m_pwdHwnd) {
        switch (msg) {
            case WM_COMMAND: {
                const int id = LOWORD(wParam);
                if (id == 2) {
                    wchar_t buf[128]{};
                    if (m_pwdEdit) GetWindowTextW(m_pwdEdit, buf, ARRAYSIZE(buf));
                    const std::wstring ssid = m_pendingPasswordSsid;
                    const std::wstring password = buf;
                    DestroyWindow(m_pwdHwnd);
                    m_pwdHwnd = nullptr;
                    m_pwdEdit = nullptr;
                    {
                        std::lock_guard<std::mutex> lock(m_dataMtx);
                        m_connectSsid = ssid;
                        m_connectStatus = 1;
                    }
                    RedrawContent();
                    PostJob([this, ssid, password] {
                        const auto result = NetworkControls::Connect(ssid, password);
                        int status = 2;
                        if (result == NetworkControls::ConnectResult::Started) {
                            status = 1;
                        } else if (result == NetworkControls::ConnectResult::Unsupported) {
                            status = 3;
                            SystemControls::OpenWifiSettings();
                        }
                        {
                            std::lock_guard<std::mutex> lock(m_dataMtx);
                            m_connectStatus = status;
                        }
                        NetworkControls::ForgetCreatedProfile(ssid);
                    });
                    return 0;
                }
                break;
            }
            case WM_CLOSE:
                DestroyWindow(m_pwdHwnd);
                m_pwdHwnd = nullptr;
                m_pwdEdit = nullptr;
                return 0;
            default:
                break;
        }
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }

    switch (msg) {
        case kCcRefreshMessage: {
            if (!m_visible) return 0;
            Layout();
            RedrawContent();
            return 0;
        }

        case WM_MOUSEMOVE: {
            const float dipX = static_cast<float>(GET_X_LPARAM(lParam)) / m_dpiScale;
            const float dipY = static_cast<float>(GET_Y_LPARAM(lParam)) / m_dpiScale;
            if (m_draggingSlider >= 0) {
                ApplySlider(m_draggingSlider, dipX);
                return 0;
            }
            const int hit = HitTest(dipX, dipY);
            if (hit != m_hoverIndex) {
                m_hoverIndex = hit;
                RedrawContent();
            }
            // 悬停在可点项上时变成手型
            const bool clickable =
                hit >= 0 && m_hits[static_cast<std::size_t>(hit)].enabled &&
                m_hits[static_cast<std::size_t>(hit)].kind != HitKind::None;
            SetCursor(LoadCursorW(nullptr, clickable ? IDC_HAND : IDC_ARROW));
            return 0;
        }

        case WM_LBUTTONDOWN: {
            const float dipX = static_cast<float>(GET_X_LPARAM(lParam)) / m_dpiScale;
            const float dipY = static_cast<float>(GET_Y_LPARAM(lParam)) / m_dpiScale;
            const int hit = HitTest(dipX, dipY);
            m_pressedIndex = hit;
            if (hit >= 0) {
                const auto& h = m_hits[static_cast<std::size_t>(hit)];
                if (h.kind == HitKind::Slider && h.enabled) {
                    m_draggingSlider = hit;
                    SetCapture(m_hwnd);
                    ApplySlider(hit, dipX);
                }
            }
            return 0;
        }

        case WM_LBUTTONUP: {
            const int pressed = m_pressedIndex;
            m_pressedIndex = -1;
            if (m_draggingSlider >= 0) {
                m_draggingSlider = -1;
                if (GetCapture() == m_hwnd) ReleaseCapture();
                return 0;
            }
            const float dipX = static_cast<float>(GET_X_LPARAM(lParam)) / m_dpiScale;
            const float dipY = static_cast<float>(GET_Y_LPARAM(lParam)) / m_dpiScale;
            const int hit = HitTest(dipX, dipY);
            if (hit >= 0 && hit == pressed) ActivateHit(hit);
            return 0;
        }

        case WM_MOUSEWHEEL: {
            if (m_page == 0) return 0;
            const int delta = GET_WHEEL_DELTA_WPARAM(wParam);
            m_scroll = std::max(0, m_scroll + (delta < 0 ? 1 : -1));
            Layout();
            RedrawContent();
            return 0;
        }

        case WM_KEYDOWN: {
            if (wParam == VK_ESCAPE) {
                if (m_page != 0) {
                    ChangePage(0);
                } else {
                    Hide();
                }
                return 0;
            }
            if (wParam == VK_LEFT || wParam == VK_BACK) {
                if (m_page != 0) ChangePage(0);
                return 0;
            }
            return 0;
        }

        case WM_ACTIVATE: {
            // 点到别处就收起（与 macOS 控制中心一致）
            if (LOWORD(wParam) == WA_INACTIVE && m_visible && !m_pwdHwnd) Hide();
            return 0;
        }

        case WM_DESTROY:
            return 0;

        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}
