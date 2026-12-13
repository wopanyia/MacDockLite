#include "pch.h"

#include <cwchar>

#include "core/Log.h"
#include "core/MathUtil.h"
#include "core/StringUtil.h"
#include "dock/DockWindow.h"
#include "resource.h"
#include "shell/Launcher.h"
#include "shell/SystemControls.h"
#include "ui/MacAppIcons.h"

#ifndef DWMWA_USE_HOSTBACKDROPBRUSH
#define DWMWA_USE_HOSTBACKDROPBRUSH 17
#endif

namespace {

constexpr wchar_t kRenderClass[] = L"MacDockRenderWindow";
constexpr wchar_t kInputClass[] = L"MacDockInputWindow";

constexpr UINT kTrayMessage = WM_APP + 1;
constexpr UINT kRecycleMessage = WM_APP + 2;
constexpr UINT kWindowEventMessage = WM_APP + 3;
constexpr UINT kRecycleQueryDone = WM_APP + 4;
constexpr UINT kDesktopDoubleClickMessage = WM_APP + 5;
constexpr UINT kTrayId = 1001;

constexpr UINT_PTR kTimerWindowSync = 1;
constexpr UINT_PTR kTimerOcclusion = 2;
constexpr UINT_PTR kTimerEdgeProbe = 3;   // 触边探测（光标轮询，不受 Z 序遮挡影响）
constexpr UINT_PTR kTimerZFallback = DockZOrder::FallbackTimer;  // DockZOrder 事件钩子缺失时的兜底

constexpr int kMenuCmdOpen = 100;
constexpr int kMenuCmdPinToggle = 101;
constexpr int kMenuCmdOpenLocation = 102;
constexpr int kMenuCmdCloseApp = 103;
constexpr int kMenuCmdForceQuit = 104;
constexpr int kMenuCmdEmptyTrash = 105;
constexpr int kMenuCmdChooseIcon = 106;
constexpr int kMenuCmdResetIcon = 107;
constexpr int kMenuCmdUninstall = 109;
constexpr int kMenuCmdWindowBase = 1000;

constexpr int kGlobalCmdAddItem = 2000;
constexpr int kGlobalCmdMagnify = 2001;
constexpr int kGlobalCmdMacIcons = 2002;
constexpr int kGlobalCmdFollowMouse = 2003;
constexpr int kGlobalCmdSmartHide = 2004;
constexpr int kGlobalCmdTaskbarBase = 2010;   // +0 keep / +1 appbar / +2 hide
constexpr int kGlobalCmdThemeBase = 2020;     // +0..+4 五套皮肤
constexpr int kGlobalCmdIndicatorBase = 2030; // +0 dot / +1 pill / +2 none
constexpr int kGlobalCmdIndColorBase = 2035;  // +0 white / +1 blue / +2 green / +3 red / +4 orange
constexpr int kGlobalCmdReload = 2040;
constexpr int kGlobalCmdExit = 2041;
constexpr int kGlobalCmdLockDock = 2050;
constexpr int kGlobalCmdAutoStart = 2051;
constexpr int kGlobalCmdReset = 2052;
constexpr int kGlobalCmdAutoHideDock = 2053;
constexpr int kGlobalCmdRecordHotkey = 2054;
constexpr int kGlobalCmdToggleHotkey = 2055;
constexpr int kGlobalCmdDockMoveMode = 2056;
constexpr int kGlobalCmdDockOnTop = 2057;  // Dock 始终置顶（默认关：窗口可盖住 Dock）
// ---- 界面整合（启动台 / 控制中心 / 桌面图标 / 任务栏透明） ----
constexpr int kGlobalCmdLaunchpad = 2060;
constexpr int kGlobalCmdControlCenter = 2061;
constexpr int kGlobalCmdDesktopIcons = 2062;
constexpr int kGlobalCmdDesktopDoubleClick = 2063;
constexpr int kGlobalCmdTaskbarTransparent = 2064;
constexpr int kGlobalCmdToggleLaunchpadIcon = 2071;
constexpr int kGlobalCmdToggleControlCenterIcon = 2072;
constexpr int kGlobalCmdToggleDesktopIcon = 2075;   // 「显示桌面」图标常驻开关
constexpr int kGlobalCmdTaskbarRestoreAll = 2074;   // 一键恢复任务栏默认外观

constexpr int kHotkeyIdBase = 1;

constexpr const wchar_t* kThemeIds[] = {L"sequoia_glass", L"obsidian_noir", L"pearl_frost", L"aurora_neon",
                                        L"minimal_float"};
constexpr const wchar_t* kThemeNames[] = {L"冰晶玻璃", L"黑曜石", L"凝霜白", L"赛博极光", L"无底托悬浮"};
constexpr const wchar_t* kIndicatorIds[] = {L"dot", L"pill", L"none"};
constexpr const wchar_t* kIndicatorNames[] = {L"圆点", L"流光胶囊", L"不显示"};
constexpr const wchar_t* kIndicatorColorIds[] = {L"white", L"blue", L"green", L"red", L"orange"};
constexpr const wchar_t* kIndicatorColorNames[] = {L"白色", L"蓝色", L"绿色", L"红色", L"橙色"};

float ComputeContainerThicknessDip(const DockConfig& cfg) {
    // 容器高度需要容纳鱼眼放大后的图标，额外 116 DIP 留给跳动与投影余量。
    return cfg.bottomMargin + cfg.paddingY * 2.0f + cfg.iconSize * cfg.magnification + 116.0f;
}

// 检测位图非透明内容边界（透明边裁剪），返回内容矩形 [left, top, right, bottom]（含）。
// 用于统一不同来源图标的内容占比，避免微信/WorkBuddy 等无留白图标显得偏大。
bool ComputeContentBounds(const IconBitmap& bmp, int& left, int& top, int& right, int& bottom) {
    left = top = 100000000;
    right = bottom = -1;
    const int w = bmp.width;
    const int h = bmp.height;
    const uint8_t* px = bmp.bgra.data();
    constexpr uint8_t kAlphaThresh = 8;  // alpha 大于此值视为不透明
    for (int y = 0; y < h; ++y) {
        const uint8_t* row = px + static_cast<size_t>(y) * w * 4;
        for (int x = 0; x < w; ++x) {
            if (row[x * 4 + 3] > kAlphaThresh) {
                if (x < left) left = x;
                if (x > right) right = x;
                if (y < top) top = y;
                if (y > bottom) bottom = y;
            }
        }
    }
    return right >= left && bottom >= top;
}

// 将位图内容（裁剪透明边后）缩放并居中绘制到 targetPx×targetPx，内容占 contentRatio 比例。
// 使所有图标（无论源图留白多少）视觉大小统一。
IconBitmap NormalizeIconBitmap(const IconBitmap& src, int targetPx, float contentRatio) {
    IconBitmap out;
    if (src.Empty() || targetPx <= 0) return out;
    int left, top, right, bottom;
    if (!ComputeContentBounds(src, left, top, right, bottom)) return src;  // 全透明，原样返回

    const int cw = right - left + 1;
    const int ch = bottom - top + 1;
    if (cw <= 0 || ch <= 0) return src;

    // 内容目标尺寸：占 targetPx 的 contentRatio，且保持长宽比。
    const float contentPx = targetPx * contentRatio;
    const float scale = std::min(contentPx / cw, contentPx / ch);
    const int dstW = std::max(1, static_cast<int>(std::lround(cw * scale)));
    const int dstH = std::max(1, static_cast<int>(std::lround(ch * scale)));
    const int offX = (targetPx - dstW) / 2;
    const int offY = (targetPx - dstH) / 2;

    out.width = targetPx;
    out.height = targetPx;
    out.bgra.assign(static_cast<size_t>(targetPx) * targetPx * 4, 0);

    // 最近邻采样（内容已接近目标尺寸，简单缩放即可，避免边缘发虚）。
    const uint8_t* s = src.bgra.data();
    for (int dy = 0; dy < dstH; ++dy) {
        const int sy = top + static_cast<int>(dy / scale);
        if (sy < 0 || sy >= src.height) continue;
        const int oy = offY + dy;
        if (oy < 0 || oy >= targetPx) continue;
        for (int dx = 0; dx < dstW; ++dx) {
            const int sx = left + static_cast<int>(dx / scale);
            if (sx < 0 || sx >= src.width) continue;
            const int ox = offX + dx;
            if (ox < 0 || ox >= targetPx) continue;
            const size_t si = (static_cast<size_t>(sy) * src.width + sx) * 4;
            const size_t di = (static_cast<size_t>(oy) * targetPx + ox) * 4;
            out.bgra[di + 0] = s[si + 0];
            out.bgra[di + 1] = s[si + 1];
            out.bgra[di + 2] = s[si + 2];
            out.bgra[di + 3] = s[si + 3];
        }
    }
    return out;
}


TaskbarMode ParseTaskbarMode(const std::wstring& s) {
    if (s == L"hide") return TaskbarMode::Hide;
    if (s == L"appbar") return TaskbarMode::AppBar;
    return TaskbarMode::Keep;
}

bool IsExistingDirectoryPath(const std::wstring& target) {
    const std::wstring expanded = Str::ExpandEnv(target);
    if (expanded.size() < 2 || expanded[1] != L':') return false;
    const DWORD attr = GetFileAttributesW(expanded.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

// 将虚拟键码转为可读名称（用于快捷键显示）。
std::wstring VkName(unsigned int key) {
    switch (key) {
        case VK_SPACE: return L"空格";
        case VK_RETURN: return L"回车";
        case VK_TAB: return L"Tab";
        case VK_ESCAPE: return L"Esc";
        case VK_BACK: return L"退格";
        case VK_DELETE: return L"Delete";
        case VK_LEFT: return L"←";
        case VK_RIGHT: return L"→";
        case VK_UP: return L"↑";
        case VK_DOWN: return L"↓";
        case VK_HOME: return L"Home";
        case VK_END: return L"End";
        case VK_PRIOR: return L"PgUp";
        case VK_NEXT: return L"PgDn";
        case VK_INSERT: return L"Insert";
        default: break;
    }
    if (key >= 'A' && key <= 'Z') return std::wstring(1, static_cast<wchar_t>(key));
    if (key >= '0' && key <= '9') return std::wstring(1, static_cast<wchar_t>(key));
    if (key >= VK_F1 && key <= VK_F24) return L"F" + std::to_wstring(key - VK_F1 + 1);
    return L"键" + std::to_wstring(key);
}

std::wstring HotkeyName(unsigned int modifiers, unsigned int key) {
    std::wstring s;
    if (modifiers & MOD_CONTROL) s += L"Ctrl+";
    if (modifiers & MOD_ALT) s += L"Alt+";
    if (modifiers & MOD_SHIFT) s += L"Shift+";
    if (modifiers & MOD_WIN) s += L"Win+";
    s += VkName(key);
    return s;
}

}  // namespace

DockWindow::~DockWindow() {
    m_windowTracker.Stop();
    m_recycleBin.Unregister();
    m_desktopTap.Stop();
    m_taskbar.RestoreAll();
    m_taskbarAppearance.Restore();
    RevokeExternalDropTarget();
    RemoveTrayIcon();
    UnregisterHotKey();
    // 先停控制中心的后台线程，避免它在 WMI 对象被释放后还在用。
    m_controlCenter.Shutdown();
    // 必须在 CoUninitialize 之前释放缓存的 WMI COM 对象（否则退出时静态析构会踩空）。
    SystemControls::Shutdown();
    if (m_inputHwnd) DestroyWindow(m_inputHwnd);
    if (m_renderHwnd) DestroyWindow(m_renderHwnd);
}

void DockWindow::Create(HINSTANCE hInst, const DockConfig& config, WakeCallback onWake) {
    m_hInst = hInst;
    m_config = config;
    m_onWake = std::move(onWake);
    m_theme = Theme::Detect();
    LOG(L"[Create] enter");

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpfnWndProc = &DockWindow::RenderWndProc;
    wc.lpszClassName = kRenderClass;
    RegisterClassExW(&wc);

    wc.lpfnWndProc = &DockWindow::InputWndProc;
    wc.lpszClassName = kInputClass;
    RegisterClassExW(&wc);

    m_renderHwnd = CreateWindowExW(
        WS_EX_NOREDIRECTIONBITMAP | WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        kRenderClass, L"MacDock Lite", WS_POPUP, 0, 0, 100, 100, nullptr, nullptr, hInst, this);
    if (!m_renderHwnd) winrt::throw_last_error();

    m_inputHwnd = CreateWindowExW(
        WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kInputClass,
        L"MacDock Lite Input", WS_POPUP, 0, 0, 100, 100, nullptr, nullptr, hInst, this);
    if (!m_inputHwnd) winrt::throw_last_error();
    LOG(L"[Create] windows created");

    const BOOL enableHostBackdrop = TRUE;
    DwmSetWindowAttribute(m_renderHwnd, DWMWA_USE_HOSTBACKDROPBRUSH, &enableHostBackdrop,
                          sizeof(enableHostBackdrop));

    UpdateMonitorMetrics();
    LOG(L"[Create] monitor metrics: win=(%d,%d) %dx%d dpi=%.2f containerDip=%.1fx%.1f", m_windowLeftPx,
        m_windowTopPx, m_windowWidthPx, m_windowHeightPx, m_dpiScale, m_containerDipW, m_containerDipH);

    m_gfx.Create();
    m_comp.Initialize(m_renderHwnd, m_gfx);
    LOG(L"[Create] comp initialized");

    const auto& c = m_comp.GetCompositor();
    m_dockStage = c.CreateContainerVisual();
    m_plate.Initialize(m_comp);
    LOG(L"[Create] plate initialized");
    m_itemsLayer = c.CreateContainerVisual();
    m_dragLayer = c.CreateContainerVisual();
    m_effects.Initialize(m_comp, m_dpiScale, m_theme);
    m_effects.SetIndicatorStyle(m_config.indicatorStyle);
    m_effects.SetIndicatorColor(m_config.indicatorColor);
    LOG(L"[Create] effects initialized");
    m_tooltip.Initialize(m_comp, m_gfx, m_plate.HostBackdrop(), m_plate.BackdropSupported());
    LOG(L"[Create] tooltip initialized");
    m_contextMenu.Initialize(hInst, m_comp, m_gfx);
    LOG(L"[Create] contextMenu initialized");
    m_launchpad.Initialize(hInst, m_comp, m_gfx);
    LOG(L"[Create] launchpad initialized");
    m_controlCenter.Initialize(hInst, m_comp, m_gfx);
    LOG(L"[Create] controlCenter initialized");
    m_taskbarAppearance.Initialize();
    LOG(L"[Create] taskbarAppearance initialized (supported=%d)", m_taskbarAppearance.Supported() ? 1 : 0);

    m_dockStage.Children().InsertAtTop(m_plate.Root());
    m_dockStage.Children().InsertAtTop(m_itemsLayer);
    m_dockStage.Children().InsertAtTop(m_dragLayer);

    m_comp.Root().Children().InsertAtTop(m_dockStage);
    m_comp.Root().Children().InsertAtTop(m_effects.Root());
    m_comp.Root().Children().InsertAtTop(m_tooltip.Root());
    LOG(L"[Create] visual tree attached");

    m_taskbar.Initialize(hInst, m_inputHwnd);
    LOG(L"[Create] taskbar initialized");
    m_recycleBin.Register(m_renderHwnd, kRecycleMessage, kRecycleQueryDone);
    LOG(L"[Create] recycleBin registered (async query)");
    RegisterExternalDropTarget();
    LOG(L"[Create] drop target registered");

    ShowWindow(m_renderHwnd, SW_SHOWNOACTIVATE);
    ShowWindow(m_inputHwnd, SW_SHOWNOACTIVATE);
    // Z 序交给 DockZOrder 管理：普通状态插在应用窗口之下（窗口能盖住 Dock），
    // 只有触边/悬停/弹窗时才临时置顶。旧的「常驻 WS_EX_TOPMOST」就是「置顶压不下去」的根因。
    m_zorder.Start(m_renderHwnd, m_inputHwnd);
    LOG(L"[Create] zorder started");

    RebuildVisuals();
    LOG(L"[Create] visuals rebuilt: items=%zu plate=(%.1f,%.1f %.1fx%.1f)", m_items.size(), m_layout.plateX,
        m_layout.plateY, m_layout.plateWidth, m_layout.plateHeight);
    ApplyTaskbarMode();
    LOG(L"[Create] taskbar mode applied");

    m_windowTracker.Start(m_renderHwnd, kWindowEventMessage);
    SyncRunningApps();
    LOG(L"[Create] window tracker started, items=%zu", m_items.size());

    SetTimer(m_renderHwnd, kTimerOcclusion, 260, nullptr);
    // 触边探测：90ms 轮询光标。Dock 在普通层时触边条可能被窗口盖住，
    // 收不到 WM_MOUSEMOVE，必须靠光标位置判定（Lume 用全局鼠标钩子，这里用更轻的轮询）。
    SetTimer(m_renderHwnd, kTimerEdgeProbe, 90, nullptr);
    CreateTrayIcon();
    RegisterHotKey();
    ApplyTaskbarAppearance();
    if (m_config.doubleClickDesktopToggles) {
        m_desktopTap.Start(m_renderHwnd, kDesktopDoubleClickMessage);
    }
    LOG(L"[Create] done");
    Wake();
}

void DockWindow::ReloadConfig(const DockConfig& config) {
    CancelDrag();
    m_contextMenu.Hide();
    m_tooltip.HideImmediately();
    m_config = config;
    UpdateMonitorMetrics(m_monitor);
    RebuildPlate();
    RebuildVisuals();
    ApplyTaskbarMode();
    ApplyTaskbarAppearance();
    SyncRunningApps();
    CheckOcclusion();
    RegisterHotKey();
    SyncZOrderState();

    if (m_config.doubleClickDesktopToggles) {
        if (!m_desktopTap.IsRunning()) m_desktopTap.Start(m_renderHwnd, kDesktopDoubleClickMessage);
    } else {
        m_desktopTap.Stop();
    }
    Wake();
}

void DockWindow::HandleDeviceLost() {
    LOG(L"Handling D3D11/D2D device lost...");
    m_comp.ClearDeviceLost();
    m_gfx.Create();
    m_comp.SetRenderingDevice(m_gfx);
    m_plate.Redraw();
    m_effects.RebuildResources(m_dpiScale, m_theme);
    m_tooltip.RebuildResources(m_dpiScale, m_theme, m_plate.HostBackdrop(), m_plate.BackdropSupported());
    for (auto& item : m_items) {
        if (item->kind != DockSlotKind::Separator) UploadItemSurface(*item);
    }
    if (m_draggedItem) UploadItemSurface(*m_draggedItem);
    Wake();
}

void DockWindow::UpdateMonitorMetrics(HMONITOR preferredMonitor) {
    POINT anchor{0, 0};
    m_monitor = preferredMonitor ? preferredMonitor : MonitorFromPoint(anchor, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(m_monitor, &mi);

    UINT dpiX = 96;
    UINT dpiY = 96;
    if (FAILED(GetDpiForMonitor(m_monitor, MDT_EFFECTIVE_DPI, &dpiX, &dpiY))) {
        dpiX = GetDpiForWindow(m_renderHwnd);
        if (dpiX == 0) dpiX = 96;
    }
    m_dpiScale = static_cast<float>(dpiX) / 96.0f;

    m_monitorLeftPx = mi.rcMonitor.left;
    m_monitorTopPx = mi.rcMonitor.top;
    m_monitorRightPx = mi.rcMonitor.right;
    m_monitorBottomPx = mi.rcMonitor.bottom;
    const int monW = std::max(320, m_monitorRightPx - m_monitorLeftPx);
    const int monH = std::max(240, m_monitorBottomPx - m_monitorTopPx);

    const DockOrientation ori = DockLayout::ParseOrientation(m_config.dockPosition);
    const float thickDip = ComputeContainerThicknessDip(m_config);
    const int thickPx = std::max(120, static_cast<int>(std::ceil(thickDip * m_dpiScale)));

    if (ori == DockOrientation::Bottom) {
        m_windowLeftPx = m_monitorLeftPx;
        m_windowWidthPx = monW;
        m_windowHeightPx = std::min(monH, thickPx);
        m_windowTopPx = m_monitorBottomPx - m_windowHeightPx;
    } else if (ori == DockOrientation::Left) {
        m_windowLeftPx = m_monitorLeftPx;
        m_windowTopPx = m_monitorTopPx;
        m_windowWidthPx = std::min(monW, thickPx);
        m_windowHeightPx = monH;
    } else {
        m_windowWidthPx = std::min(monW, thickPx);
        m_windowLeftPx = m_monitorRightPx - m_windowWidthPx;
        m_windowTopPx = m_monitorTopPx;
        m_windowHeightPx = monH;
    }

    m_containerDipW = static_cast<float>(m_windowWidthPx) / m_dpiScale;
    m_containerDipH = static_cast<float>(m_windowHeightPx) / m_dpiScale;

    SetWindowPos(m_renderHwnd, nullptr, m_windowLeftPx, m_windowTopPx, m_windowWidthPx,
                 m_windowHeightPx, SWP_NOACTIVATE);
    m_lastInputRectPx = {};
}

void DockWindow::ClampDockOffsets() {
    // 保证底托（plate）始终有至少一部分留在屏幕可视范围内，防止整栏拖动后消失无法找回。
    const DockOrientation ori = DockLayout::ParseOrientation(m_config.dockPosition);
    const bool vertical = (ori != DockOrientation::Bottom);

    const float plateThick = m_config.iconSize + m_config.paddingY * 2.0f;
    // plate 的主轴长度（拖动过程中尺寸不变，用当前布局结果即可）。
    const float plateLen = vertical ? m_layout.plateHeight : m_layout.plateWidth;
    const float cw = std::max(1.0f, m_containerDipW);
    const float ch = std::max(1.0f, m_containerDipH);

    if (!vertical) {
        // 底部：主轴水平（dockOffsetX），副轴竖直（dockOffsetY 向上）。
        const float halfRangeX = std::max(0.0f, (cw - plateLen) * 0.5f);
        const float minX = -halfRangeX;
        const float maxX = halfRangeX;
        m_config.dockOffsetX = std::clamp(m_config.dockOffsetX, minX, maxX);

        // 竖直方向：plateBottom = ch - bottomMargin，plate 顶部 = plateBottom - plateThick - dockOffsetY。
        // dockOffsetY=0 时贴底；最大可向上移动到 plate 顶部贴容器顶（即屏幕可视区顶部）。
        const float maxY = std::max(0.0f, ch - m_config.bottomMargin - plateThick);
        m_config.dockOffsetY = std::clamp(m_config.dockOffsetY, 0.0f, maxY);
    } else {
        // 主轴竖直（dockOffsetX），副轴水平（dockOffsetY）。
        const float halfRangeY = std::max(0.0f, (ch - plateLen) * 0.5f);
        m_config.dockOffsetX = std::clamp(m_config.dockOffsetX, -halfRangeY, halfRangeY);

        // 副轴：plateX = bottomMargin + dockOffsetY（左）或 containerWidth - bottomMargin - plateThick - dockOffsetY（右）。
        const float minPerp = -m_config.bottomMargin;
        const float maxPerp = std::max(minPerp, cw - m_config.bottomMargin - plateThick);
        m_config.dockOffsetY = std::clamp(m_config.dockOffsetY, minPerp, maxPerp);
    }
}

void DockWindow::NudgeDockPosition(int dir) {
    // dir: 0=左 1=右 2=上 3=下。按方向键一次移动固定步长（DIP），实时钳制在可视范围内。
    constexpr float kStep = 6.0f;
    const DockOrientation ori = DockLayout::ParseOrientation(m_config.dockPosition);
    if (ori == DockOrientation::Bottom) {
        if (dir == 0) m_config.dockOffsetX -= kStep;
        else if (dir == 1) m_config.dockOffsetX += kStep;
        else if (dir == 2) m_config.dockOffsetY += kStep;  // 上：远离屏幕底边
        else m_config.dockOffsetY -= kStep;
    } else {
        // 竖排：主轴是竖直方向（dockOffsetX 向下为正），副轴是水平方向。
        if (dir == 2) m_config.dockOffsetX -= kStep;
        else if (dir == 3) m_config.dockOffsetX += kStep;
        else if (ori == DockOrientation::Left) {
            if (dir == 1) m_config.dockOffsetY += kStep;  // 右：远离左边
            else m_config.dockOffsetY -= kStep;
        } else {
            if (dir == 0) m_config.dockOffsetY += kStep;  // 左：远离右边
            else m_config.dockOffsetY -= kStep;
        }
    }
    ClampDockOffsets();
}

void DockWindow::ApplyTaskbarMode() {
    const int reservePx = static_cast<int>(std::ceil(
        (m_config.iconSize + m_config.paddingY * 2.0f + m_config.bottomMargin + 4.0f) * m_dpiScale));
    const DockOrientation ori = DockLayout::ParseOrientation(m_config.dockPosition);
    UINT edge = ABE_BOTTOM;
    if (ori == DockOrientation::Left) edge = ABE_LEFT;
    else if (ori == DockOrientation::Right) edge = ABE_RIGHT;
    m_taskbar.Apply(ParseTaskbarMode(m_config.taskbarMode), m_renderHwnd, m_monitor, reservePx, edge);
}

void DockWindow::RebuildPlate() {
    const DockOrientation ori = DockLayout::ParseOrientation(m_config.dockPosition);
    PlateMetrics pm;
    pm.vertical = (ori != DockOrientation::Bottom);
    pm.thickness = static_cast<int>(std::lround((m_config.iconSize + m_config.paddingY * 2.0f) * m_dpiScale));
    pm.radius = std::round(m_config.cornerRadius * m_dpiScale);
    pm.blurSigma = m_config.blurRadius * m_dpiScale;
    pm.shadowSigma = std::max(3.0f, 7.2f * m_dpiScale);
    pm.shadowOffsetY = std::round(3.0f * m_dpiScale);
    pm.hairline = std::max(1, static_cast<int>(std::lround(1.0f * m_dpiScale)));
    pm.maxLength = pm.vertical ? m_windowHeightPx : m_windowWidthPx;
    pm.stylePreset = m_config.dockTheme;
    m_plate.Rebuild(pm, m_theme.WithGlassOpacity(m_config.glassOpacity));
    m_effects.SetIndicatorStyle(m_config.indicatorStyle);
    m_effects.SetIndicatorColor(m_config.indicatorColor);
}

IconBitmap DockWindow::ExtractItemIcon(const DockItemConfig& cfg, int extractPx) {
    if (!cfg.customIcon.empty()) {
        if (IconBitmap custom = IconExtractor::ExtractFileImage(cfg.customIcon, extractPx); !custom.Empty()) {
            return custom;
        }
    }
    if (m_config.useMacSystemIcons) {
        const bool isFolder = IsExistingDirectoryPath(cfg.target);
        if (IconBitmap macBmp = MacAppIcons::TryRenderForTarget(cfg.target, cfg.name, extractPx, isFolder);
            !macBmp.Empty()) {
            return macBmp;
        }
    }
    return IconExtractor::Extract(cfg.target, extractPx);
}

std::unique_ptr<DockWindow::ItemEntry> DockWindow::CreateIconEntry(DockSlotKind kind,
                                                                  const DockItemConfig& cfg,
                                                                  IconBitmap bmp) {
    const auto& c = m_comp.GetCompositor();
    auto entry = std::make_unique<ItemEntry>();
    entry->kind = kind;
    entry->config = cfg;
    if (kind == DockSlotKind::Pinned) {
        entry->identity = AppResolver::ResolveConfigTarget(cfg.target, cfg.name);
    }
    entry->bitmap = std::move(bmp);

    entry->visual = c.CreateSpriteVisual();
    entry->brush = c.CreateSurfaceBrush();
    entry->brush.Stretch(wuc::CompositionStretch::Fill);
    entry->brush.BitmapInterpolationMode(wuc::CompositionBitmapInterpolationMode::Linear);
    entry->visual.Brush(entry->brush);
    UploadItemSurface(*entry);

    entry->indicatorVisual = c.CreateSpriteVisual();
    entry->indicatorVisual.Brush(m_effects.IndicatorBrush());
    entry->indicatorVisual.Size(
        {m_effects.IndicatorWidthDip() * m_dpiScale, m_effects.IndicatorHeightDip() * m_dpiScale});
    entry->indicatorVisual.Opacity(0.0f);
    entry->indicatorVisual.IsVisible(false);
    return entry;
}

std::unique_ptr<DockWindow::ItemEntry> DockWindow::CreateSeparatorEntry() {
    const auto& c = m_comp.GetCompositor();
    auto entry = std::make_unique<ItemEntry>();
    entry->kind = DockSlotKind::Separator;
    entry->visual = c.CreateSpriteVisual();
    entry->separatorBrush = c.CreateColorBrush(m_theme.separator.ToWinRT());
    entry->visual.Brush(entry->separatorBrush);
    return entry;
}

void DockWindow::EnsureSeparator() {
    // 分组：[系统] 启动台等系统项 | [自定义] 固定应用 | [运行中] 未固定窗口。
    // 区间之间各插一根细线（不放文字标签）。位置都按「不含分隔线」的序号计算，
    // 这样反复调用是幂等的，不会因为分隔线自己占位而错位。
    const size_t cleanCount = [&]() {
        size_t n = 0;
        for (const auto& item : m_items) {
            if (item->kind != DockSlotKind::Separator) ++n;
        }
        return n;
    }();

    const size_t launchpadRun = [&]() {
        size_t n = 0;
        for (const auto& item : m_items) {
            const auto k = item->kind;
            if (k == DockSlotKind::Separator) continue;
            if (k == DockSlotKind::Launchpad) ++n;
            else break;
        }
        return n;
    }();

    size_t fixedRun = 0;
    bool hasRecent = false;
    for (const auto& item : m_items) {
        const auto k = item->kind;
        if (k == DockSlotKind::Separator) continue;
        if (hasRecent) continue;
        if (IsFixedKind(k)) ++fixedRun;
        else hasRecent = true;
    }

    std::vector<size_t> want;
    if (launchpadRun > 0 && launchpadRun < cleanCount) want.push_back(launchpadRun);
    if (hasRecent && fixedRun > 0 && fixedRun < cleanCount) {
        if (want.empty() || want.back() != fixedRun) want.push_back(fixedRun);
    }

    std::vector<size_t> have;
    {
        size_t cleanIdx = 0;
        for (const auto& item : m_items) {
            if (item->kind == DockSlotKind::Separator) have.push_back(cleanIdx);
            else ++cleanIdx;
        }
    }
    if (have == want) return;

    // 重建：先摘掉旧线，再按目标位置插回去。
    for (auto it = m_items.begin(); it != m_items.end();) {
        if ((*it)->kind == DockSlotKind::Separator) {
            m_itemsLayer.Children().Remove((*it)->visual);
            it = m_items.erase(it);
        } else {
            ++it;
        }
    }
    size_t inserted = 0;
    for (size_t pos : want) {
        auto sep = CreateSeparatorEntry();
        m_itemsLayer.Children().InsertAtTop(sep->visual);
        m_items.insert(m_items.begin() + static_cast<ptrdiff_t>(pos + inserted), std::move(sep));
        ++inserted;
    }
}

void DockWindow::RebuildVisuals() {
    m_itemsLayer.Children().RemoveAll();
    m_dragLayer.Children().RemoveAll();
    m_items.clear();

    RebuildPlate();
    m_effects.RebuildResources(m_dpiScale, m_theme);
    m_tooltip.RebuildResources(m_dpiScale, m_theme, m_plate.HostBackdrop(), m_plate.BackdropSupported());

    const int extractPx = mathx::Clamp(
        static_cast<int>(std::ceil(m_config.iconSize * m_config.magnification * m_dpiScale)), 128, 256);

    // 1. 固定图标（按 slotOrder 顺序构建：固定应用 + 设置 + 桌面 + 回收站）
    //    每个固定项用一个标记槽位标识。pinned 通过 target 查找配置；settings/desktop/trash 为常驻项。
    std::unordered_map<std::wstring, DockItemConfig> pinnedByTarget;
    for (const auto& p : m_config.pinned) pinnedByTarget[p.target] = p;

    // 构建顺序：优先使用 slotOrder；为空则按默认顺序（启动台 + pinned + 控制中心 + settings + desktop + trash）。
    std::vector<std::wstring> order;
    if (!m_config.slotOrder.empty()) {
        order = m_config.slotOrder;
    } else {
        if (m_config.showLaunchpad) order.push_back(L"launchpad");
        for (const auto& p : m_config.pinned) order.push_back(L"p:" + p.target);
        if (m_config.showControlCenter) order.push_back(L"controlcenter");
        order.push_back(L"settings");
        order.push_back(L"desktop");
        if (m_config.showRecycleBin) order.push_back(L"trash");
    }

    auto makeLaunchpad = [&]() {
        DockItemConfig cfg{L"启动台", L"", L"", L""};
        IconBitmap bmp = MacAppIcons::Render(MacSystemIconKind::Launchpad, extractPx);
        return CreateIconEntry(DockSlotKind::Launchpad, cfg, std::move(bmp));
    };
    auto makeControlCenter = [&]() {
        DockItemConfig cfg{L"控制中心", L"", L"", L""};
        IconBitmap bmp = MacAppIcons::Render(MacSystemIconKind::ControlCenter, extractPx);
        return CreateIconEntry(DockSlotKind::ControlCenter, cfg, std::move(bmp));
    };
    auto makeSettings = [&]() {
        DockItemConfig settingsCfg{L"设置", L"", L"", L""};
        IconBitmap settingsBmp = MacAppIcons::Render(MacSystemIconKind::DockSettings, extractPx);
        return CreateIconEntry(DockSlotKind::Settings, settingsCfg, std::move(settingsBmp));
    };
    auto makeDesktop = [&]() {
        DockItemConfig desktopCfg{L"显示桌面", L"", L"", L""};
        IconBitmap desktopBmp = MacAppIcons::Render(MacSystemIconKind::Desktop, extractPx);
        return CreateIconEntry(DockSlotKind::ShowDesktop, desktopCfg, std::move(desktopBmp));
    };
    auto makeTrash = [&]() {
        const bool hasTrash = m_recycleBin.HasItems();
        DockItemConfig trashCfg{L"废纸篓", L"shell:RecycleBinFolder", L"", L""};
        IconBitmap trashBmp = m_config.useMacSystemIcons
                                  ? MacAppIcons::Render(hasTrash ? MacSystemIconKind::TrashFull
                                                                 : MacSystemIconKind::TrashEmpty,
                                                        extractPx)
                                  : IconExtractor::ExtractStock(hasTrash ? SIID_RECYCLERFULL : SIID_RECYCLER,
                                                                extractPx);
        return CreateIconEntry(DockSlotKind::Trash, trashCfg, std::move(trashBmp));
    };

    std::unordered_set<std::wstring> placedTargets;
    bool placedSettings = false, placedDesktop = false, placedTrash = false;
    bool placedLaunchpad = false, placedControlCenter = false;

    auto appendEntry = [&](std::unique_ptr<ItemEntry> entry) {
        m_itemsLayer.Children().InsertAtTop(entry->visual);
        m_itemsLayer.Children().InsertAtTop(entry->indicatorVisual);
        m_items.push_back(std::move(entry));
    };

    for (const auto& token : order) {
        if (token == L"launchpad") {
            if (m_config.showLaunchpad && !placedLaunchpad) { placedLaunchpad = true; appendEntry(makeLaunchpad()); }
        } else if (token == L"controlcenter") {
            if (m_config.showControlCenter && !placedControlCenter) {
                placedControlCenter = true;
                appendEntry(makeControlCenter());
            }
        } else if (token == L"settings") {
            if (!placedSettings) { placedSettings = true; appendEntry(makeSettings()); }
        } else if (token == L"desktop") {
            if (m_config.showDesktopIcon && !placedDesktop) { placedDesktop = true; appendEntry(makeDesktop()); }
        } else if (token == L"trash") {
            if (m_config.showRecycleBin && !placedTrash) { placedTrash = true; appendEntry(makeTrash()); }
        } else if (token.rfind(L"p:", 0) == 0) {
            const std::wstring target = token.substr(2);
            auto it = pinnedByTarget.find(target);
            if (it != pinnedByTarget.end() && placedTargets.insert(target).second) {
                appendEntry(CreateIconEntry(DockSlotKind::Pinned, it->second, ExtractItemIcon(it->second, extractPx)));
            }
        }
    }

    // 兜底：追加尚未放入的固定应用（slotOrder 缺失的 pinned，例如新建/导入的）。
    for (const auto& p : m_config.pinned) {
        if (placedTargets.count(p.target) == 0) {
            placedTargets.insert(p.target);
            appendEntry(CreateIconEntry(DockSlotKind::Pinned, p, ExtractItemIcon(p, extractPx)));
        }
    }
    // 兜底：确保启动台/控制中心/设置/桌面/回收站常驻（slotOrder 缺失时）。
    if (m_config.showLaunchpad && !placedLaunchpad) {
        auto entry = makeLaunchpad();
        m_itemsLayer.Children().InsertAtTop(entry->visual);
        m_itemsLayer.Children().InsertAtTop(entry->indicatorVisual);
        m_items.insert(m_items.begin(), std::move(entry));  // 启动台按 macOS 惯例放最左
    }
    if (m_config.showControlCenter && !placedControlCenter) appendEntry(makeControlCenter());
    if (!placedSettings) appendEntry(makeSettings());
    if (m_config.showDesktopIcon && !placedDesktop) appendEntry(makeDesktop());
    if (m_config.showRecycleBin && !placedTrash) appendEntry(makeTrash());

    // 控制中心固定在最右端：无论怎么拖拽排序、添加应用，都把它排到最后。
    {
        size_t ccAt = m_items.size();
        for (size_t i = 0; i < m_items.size(); ++i) {
            if (m_items[i]->kind == DockSlotKind::ControlCenter) {
                ccAt = i;
                break;
            }
        }
        if (ccAt < m_items.size() && ccAt + 1 < m_items.size()) {
            std::unique_ptr<ItemEntry> cc = std::move(m_items[ccAt]);
            m_items.erase(m_items.begin() + static_cast<int>(ccAt));
            m_items.push_back(std::move(cc));
        }
    }

    EnsureSeparator();

    std::vector<DockSlotInput> inputs(m_items.size());
    for (size_t i = 0; i < m_items.size(); ++i) inputs[i].kind = m_items[i]->kind;
    // 首次布局前钳制持久化的偏移，防止历史坏值导致底托在屏幕外消失。
    ClampDockOffsets();
    m_layout = DockLayout::Compute(inputs, m_containerDipW, m_containerDipH, m_config);
    for (size_t i = 0; i < m_items.size() && i < m_layout.items.size(); ++i) {
        m_items[i]->prevLayoutX = m_layout.items[i].baseX;
        m_items[i]->hasPrevLayoutX = true;
    }
    ApplyLayout(m_layout);
    SyncInputWindowBounds(m_layout);

    CoFreeUnusedLibraries();
    SetProcessWorkingSetSize(GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1));
}

void DockWindow::UploadItemSurface(ItemEntry& item) {
    if (item.bitmap.Empty()) return;

    const int targetPx = mathx::Clamp(
        static_cast<int>(std::ceil(m_config.iconSize * m_config.magnification * m_dpiScale)), 64, 256);

    // 统一图标内容占比：裁剪透明边后按 88% 居中缩放，避免无留白图标（微信/WorkBuddy 等）显得偏大。
    IconBitmap normalized = NormalizeIconBitmap(item.bitmap, targetPx, 0.88f);
    const IconBitmap& src = normalized.Empty() ? item.bitmap : normalized;

    if (!item.surface) {
        item.surface = m_comp.CreateDrawingSurface(src.width, src.height);
    } else {
        item.surface.Resize({src.width, src.height});
    }
    m_comp.Upload(item.surface, src.width, src.height, src.bgra.data());
    item.brush.Surface(item.surface);
}

void DockWindow::RefreshTrashIcon(bool hasItems) {
    const int extractPx = mathx::Clamp(
        static_cast<int>(std::ceil(m_config.iconSize * m_config.magnification * m_dpiScale)), 128, 256);

    for (auto& item : m_items) {
        if (item->kind == DockSlotKind::Trash) {
            item->bitmap =
                m_config.useMacSystemIcons
                    ? MacAppIcons::Render(hasItems ? MacSystemIconKind::TrashFull : MacSystemIconKind::TrashEmpty,
                                          extractPx)
                    : IconExtractor::ExtractStock(hasItems ? SIID_RECYCLERFULL : SIID_RECYCLER, extractPx);
            UploadItemSurface(*item);
            Wake();
            break;
        }
    }
}

void DockWindow::SyncRunningApps() {
    const auto& tracked = m_windowTracker.Apps();

    std::vector<bool> claimed(tracked.size(), false);
    bool changed = false;

    auto matchPinned = [&](ItemEntry& item) {
        const bool wasRunning = item.running;
        item.windows.clear();
        item.pids.clear();

        for (size_t t = 0; t < tracked.size(); ++t) {
            const auto& app = tracked[t];
            if (AppResolver::Matches(item.identity, app.exePathLower, app.aumidLower)) {
                claimed[t] = true;
                item.windows.insert(item.windows.end(), app.windows.begin(), app.windows.end());
                for (DWORD pid : app.pids) {
                    if (std::find(item.pids.begin(), item.pids.end(), pid) == item.pids.end()) {
                        item.pids.push_back(pid);
                    }
                }
            }
        }

        item.running = !item.windows.empty();
        if (!wasRunning && item.running) {
            if (item.bouncesRemaining > 1) item.bouncesRemaining = 1;
            changed = true;
        } else if (wasRunning != item.running) {
            changed = true;
        }
    };

    for (auto& item : m_items) {
        if (item->kind == DockSlotKind::Pinned) matchPinned(*item);
    }
    if (m_draggedItem && m_draggedItem->kind == DockSlotKind::Pinned) {
        matchPinned(*m_draggedItem);
    }

    // 右侧未固定运行应用区（Recent）
    std::unordered_map<std::wstring, const TrackedApp*> activeUnpinned;
    std::vector<const TrackedApp*> orderedUnpinned;
    if (m_config.showRunningUnpinned) {
        constexpr size_t kMaxRecent = 6;
        for (size_t t = 0; t < tracked.size() && orderedUnpinned.size() < kMaxRecent; ++t) {
            if (!claimed[t]) {
                activeUnpinned.emplace(tracked[t].key, &tracked[t]);
                orderedUnpinned.push_back(&tracked[t]);
            }
        }
    }

    std::unordered_set<std::wstring> existingKeys;
    for (size_t i = m_items.size(); i > 0; --i) {
        auto& item = m_items[i - 1];
        if (item->kind != DockSlotKind::Recent) continue;

        auto it = activeUnpinned.find(item->recentKey);
        if (it == activeUnpinned.end()) {
            m_itemsLayer.Children().Remove(item->visual);
            m_itemsLayer.Children().Remove(item->indicatorVisual);
            m_items.erase(m_items.begin() + static_cast<ptrdiff_t>(i - 1));
            changed = true;
        } else {
            item->windows = it->second->windows;
            item->pids = it->second->pids;
            item->running = true;
            existingKeys.insert(item->recentKey);
        }
    }

    const int extractPx = mathx::Clamp(
        static_cast<int>(std::ceil(m_config.iconSize * m_config.magnification * m_dpiScale)), 128, 256);

    for (const TrackedApp* app : orderedUnpinned) {
        if (existingKeys.count(app->key) > 0) continue;

        DockItemConfig cfg;
        cfg.name = app->displayName;
        cfg.target = !app->aumid.empty() ? (L"shell:AppsFolder\\" + app->aumid) : app->exePath;

        IconBitmap bmp;
        if (m_config.useMacSystemIcons) {
            bmp = MacAppIcons::TryRenderForTarget(cfg.target, cfg.name, extractPx);
        }
        if (bmp.Empty()) {
            bmp = IconExtractor::ExtractForWindow(app->PrimaryHwnd(), app->exePath, app->aumid, extractPx);
        }
        auto entry = CreateIconEntry(DockSlotKind::Recent, cfg, std::move(bmp));
        entry->recentKey = app->key;
        entry->identity = AppResolver::ResolveConfigTarget(cfg.target, cfg.name);
        entry->windows = app->windows;
        entry->pids = app->pids;
        entry->running = true;
        entry->appearance.Snap(0.05f);
        entry->indicatorOpacity.Snap(0.0f);

        m_itemsLayer.Children().InsertAtTop(entry->visual);
        m_itemsLayer.Children().InsertAtTop(entry->indicatorVisual);

        // 动态运行项统一追加到列表末尾，分割线由 EnsureSeparator 维护在固定区与运行区之间。
        m_items.push_back(std::move(entry));
        changed = true;
    }

    EnsureSeparator();
    if (changed) {
        m_layoutStructureChanged = true;
        Wake();
    }
}

void DockWindow::CheckOcclusion() {
    // 自动隐藏也需要这份数据：没有窗口压住 Dock 时应当保持可见（空桌面上不该收起）。
    if (!m_config.smartHide && !m_config.hideOnFullscreen && !m_config.autoHideDock) {
        if (m_occludedHide || m_fullscreenActive || m_dockOverlapped) {
            m_occludedHide = false;
            m_fullscreenActive = false;
            m_dockOverlapped = false;
            m_revealActive = false;
            Wake();
        }
        return;
    }

    const int plateThick =
        static_cast<int>(std::ceil((m_config.iconSize + m_config.paddingY * 2.0f) * m_dpiScale));
    const int margin = static_cast<int>(std::ceil(m_config.bottomMargin * m_dpiScale));
    const DockOrientation ori = DockLayout::ParseOrientation(m_config.dockPosition);
    RECT dockRect{};
    if (ori == DockOrientation::Bottom) {
        const int l = m_windowLeftPx + static_cast<int>(std::floor(m_layout.plateX * m_dpiScale));
        const int r =
            m_windowLeftPx + static_cast<int>(std::ceil((m_layout.plateX + m_layout.plateWidth) * m_dpiScale));
        dockRect = {l, m_monitorBottomPx - margin - plateThick, r, m_monitorBottomPx};
    } else if (ori == DockOrientation::Left) {
        const int t = m_windowTopPx + static_cast<int>(std::floor(m_layout.plateY * m_dpiScale));
        const int b =
            m_windowTopPx + static_cast<int>(std::ceil((m_layout.plateY + m_layout.plateHeight) * m_dpiScale));
        dockRect = {m_monitorLeftPx, t, m_monitorLeftPx + margin + plateThick, b};
    } else {
        const int t = m_windowTopPx + static_cast<int>(std::floor(m_layout.plateY * m_dpiScale));
        const int b =
            m_windowTopPx + static_cast<int>(std::ceil((m_layout.plateY + m_layout.plateHeight) * m_dpiScale));
        dockRect = {m_monitorRightPx - margin - plateThick, t, m_monitorRightPx, b};
    }

    const OcclusionState st = FullscreenDetector::Detect(m_monitor, dockRect);
    m_taskbar.SetFullscreenPaused(st.fullscreen);

    const bool wantHide =
        (m_config.hideOnFullscreen && st.fullscreen) || (m_config.smartHide && st.occluded);

    // 自动隐藏专用：只记录「有没有窗口压住 Dock 区域」，与 smartHide 开关无关。
    if (st.occluded != m_dockOverlapped) {
        m_dockOverlapped = st.occluded;
        Wake();
    }

    if (wantHide != m_occludedHide || st.fullscreen != m_fullscreenActive) {
        m_occludedHide = wantHide;
        m_fullscreenActive = st.fullscreen;
        if (!wantHide) {
            m_revealActive = false;
            m_revealPending = false;
            m_revealHoldSec = 0.0f;
            m_hideCooldownSec = 0.0f;
        }
        Wake();
    }
}

void DockWindow::ProbeEdge() {
    POINT pt{};
    if (!GetCursorPos(&pt)) return;

    const DockOrientation ori = DockLayout::ParseOrientation(m_config.dockPosition);
    const bool insideMonitor = pt.x >= m_monitorLeftPx && pt.x < m_monitorRightPx &&
                               pt.y >= m_monitorTopPx && pt.y < m_monitorBottomPx;

    // 距停靠边的像素数。负值/超大值都表示「不在边缘」。
    int dist = 0x7fffffff;
    if (insideMonitor) {
        if (ori == DockOrientation::Bottom) {
            dist = m_monitorBottomPx - pt.y;
        } else if (ori == DockOrientation::Left) {
            dist = pt.x - m_monitorLeftPx;
        } else {
            dist = m_monitorRightPx - pt.x;
        }
    }

    // 关键防抖：进入 3px 才算触边，离开 10px 才解除。
    // Lume 用「上升沿」触发一次召唤；这里给一个区间，光标在边缘小幅抖动不会反复触发。
    if (dist <= 3) {
        m_edgeHeld = true;
    } else if (dist > 10) {
        m_edgeHeld = false;
    }

    // 光标是否落在「当前真正可见的面板」上（面板已滑走时不算，避免隐形区域吸附鼠标）。
    bool overPlate = false;
    if (m_hideProgress.value < 0.55f) {
        RECT r{};
        r.left = m_windowLeftPx + static_cast<LONG>(std::lround(m_layout.plateX * m_dpiScale));
        r.top = m_windowTopPx + static_cast<LONG>(std::lround(m_layout.plateY * m_dpiScale));
        r.right = m_windowLeftPx +
                  static_cast<LONG>(std::lround((m_layout.plateX + m_layout.plateWidth) * m_dpiScale));
        r.bottom = m_windowTopPx +
                   static_cast<LONG>(std::lround((m_layout.plateY + m_layout.plateHeight) * m_dpiScale));
        InflateRect(&r, 12, 12);
        overPlate = PtInRect(&r, pt) != FALSE;
    }
    m_cursorOverPlate = overPlate;

    SyncZOrderState();
}

void DockWindow::SyncZOrderState() {
    if (m_config.dockOnTop) {  // 用户显式选择「始终置顶」（老行为）
        m_zorder.SetSummoned(true);
        return;
    }
    const bool busy = m_dragPhase == DragPhase::Active || m_extDropActive || m_contextMenu.IsVisible();
    // 触边、悬停面板、交互中、快捷键呼出、智能隐藏的临时展开 → 临时置顶；
    // 其余时间回到普通层，任何应用窗口都能自然盖住 Dock。
    bool wantTop = m_edgeHeld || m_cursorOverPlate || busy || m_hotkeyRevealActive || m_revealActive;
    // 自动隐藏模式下，收起动画没走完之前保持置顶，否则会看到它「半路掉到窗口后面」。
    if (m_config.autoHideDock && m_hideProgress.value < 0.95f) wantTop = true;
    m_zorder.SetSummoned(wantTop);
}

void DockWindow::CheckMultiMonitorFollow() {
    if (!m_config.followMouseMonitor || m_dragPhase == DragPhase::Active || m_contextMenu.IsVisible()) {
        return;
    }
    POINT pt{};
    if (!GetCursorPos(&pt)) return;
    HMONITOR curMon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    if (curMon && curMon != m_monitor) {
        UpdateMonitorMetrics(curMon);
        RebuildPlate();
        ApplyTaskbarMode();
        Wake();
    }
}

bool DockWindow::IsFixedKind(DockSlotKind kind) {
    return kind == DockSlotKind::Pinned || kind == DockSlotKind::Settings ||
           kind == DockSlotKind::ShowDesktop || kind == DockSlotKind::Trash ||
           kind == DockSlotKind::Launchpad || kind == DockSlotKind::ControlCenter;
}

// 是否可拖动（含运行中未固定的 Recent 应用——拖动即固定）。
static bool IsDraggableKind(DockSlotKind kind) {
    return kind == DockSlotKind::Pinned || kind == DockSlotKind::Settings ||
           kind == DockSlotKind::ShowDesktop || kind == DockSlotKind::Trash ||
           kind == DockSlotKind::Launchpad || kind == DockSlotKind::ControlCenter ||
           kind == DockSlotKind::Recent;
}

// 返回「固定区末尾」在 m_items 中的下标（不是固定项个数）：分隔线跳过、不占固定位，
// 遇到第一个运行中动态项即停，并把落在末尾的分隔线排除在外。
// 所有调用点都是拿它当插入下标用，所以这里的返回值语义必须是下标。
size_t DockWindow::FixedCount() const {
    size_t end = m_items.size();
    for (size_t i = 0; i < m_items.size(); ++i) {
        const auto k = m_items[i]->kind;
        if (k == DockSlotKind::Separator) continue;
        if (!IsFixedKind(k)) {
            end = i;
            break;
        }
    }
    while (end > 0 && m_items[end - 1]->kind == DockSlotKind::Separator) --end;
    return end;
}

int DockWindow::FindTrashIndex() const {
    for (size_t i = 0; i < m_items.size(); ++i) {
        if (m_items[i]->kind == DockSlotKind::Trash) return static_cast<int>(i);
    }
    return -1;
}

void DockWindow::BeginDragFrom(size_t index, float dipX, float dipY) {
    if (m_config.lockDock) return;
    if (index >= m_items.size() || !IsDraggableKind(m_items[index]->kind)) return;
    if (index >= m_layout.items.size()) return;

    m_tooltip.HideImmediately();
    m_contextMenu.Hide();
    const auto& l = m_layout.items[index];

    m_draggedItem = std::move(m_items[index]);
    m_items.erase(m_items.begin() + static_cast<ptrdiff_t>(index));
    m_layoutStructureChanged = true;

    m_itemsLayer.Children().Remove(m_draggedItem->visual);
    m_itemsLayer.Children().Remove(m_draggedItem->indicatorVisual);
    m_draggedItem->indicatorVisual.IsVisible(false);
    m_dragLayer.Children().InsertAtTop(m_draggedItem->visual);

    m_dragOriginalSlot = static_cast<int>(index);
    m_insertGapSlot = static_cast<int>(index);
    m_dragDetached = false;
    m_dragDrawSizeDip = l.height;
    m_dragDrawWidthDip = l.width;
    m_dragDrawHeightDip = l.height;
    m_dragGrabOffsetX = dipX - l.centerX;
    m_dragGrabOffsetY = dipY - l.centerY;
    m_dragCurCenterDipX = l.centerX;
    m_dragCurCenterDipY = l.centerY;

    m_draggedItem->scale.Snap(l.scale * 1.05f);
    m_draggedItem->pressDim.Snap(1.0f);
    m_dragOpacity.Snap(0.96f);
    m_insertGapWidth.Snap(m_config.iconSize * l.scale + m_config.iconSpacing);

    m_dragPhase = DragPhase::Active;
    Wake();
}

void DockWindow::UpdateDrag(float dipX, float dipY) {
    if (m_dragPhase != DragPhase::Active || !m_draggedItem) return;

    m_dragCurCenterDipX = dipX - m_dragGrabOffsetX;
    m_dragCurCenterDipY = dipY - m_dragGrabOffsetY;

    const DockOrientation ori = DockLayout::ParseOrientation(m_config.dockPosition);
    const bool vertical = (ori != DockOrientation::Bottom);
    // 仅固定应用（Pinned）允许拖离 Dock 移除；设置/桌面/回收站/运行项不可移除。
    const bool removable = (m_draggedItem->kind == DockSlotKind::Pinned);
    bool detach = false;
    if (ori == DockOrientation::Bottom) {
        detach = removable && (m_dragCurCenterDipY < m_layout.plateY - 48.0f);
    } else if (ori == DockOrientation::Left) {
        detach = removable && (m_dragCurCenterDipX > m_layout.plateX + m_layout.plateWidth + 48.0f);
    } else {
        detach = removable && (m_dragCurCenterDipX < m_layout.plateX - 48.0f);
    }
    m_dragDetached = detach;

    if (detach) {
        m_insertGapWidth.target = 0.0f;
        m_dragOpacity.target = 0.72f;
        m_draggedItem->scale.target = 1.0f;
    } else {
        const float axisCoord = vertical ? m_dragCurCenterDipY : m_dragCurCenterDipX;
        m_insertGapSlot = DockLayout::ComputeDragInsertSlot(m_layout, axisCoord, FixedCount());
        m_insertGapWidth.target = m_config.iconSize + m_config.iconSpacing;
        m_dragOpacity.target = 0.96f;
        m_draggedItem->scale.target = std::max(1.12f, m_config.magnification * 0.80f);
    }
    Wake();
}

void DockWindow::FinishDrag(bool commit) {
    if (m_dragPhase != DragPhase::Active || !m_draggedItem) {
        m_dragPhase = DragPhase::None;
        return;
    }

    if (commit && m_dragDetached) {
        // 拖离 Dock 即移除固定项，并播放 macOS 烟雾消散。
        m_effects.SpawnPuff(m_dragCurCenterDipX, m_dragCurCenterDipY, m_dragDrawSizeDip,
                            m_draggedItem->brush);
        m_dragLayer.Children().Remove(m_draggedItem->visual);
        m_draggedItem.reset();
        m_layoutStructureChanged = true;
        SyncPinnedToConfig();
        EnsureSeparator();
        SyncRunningApps();
    } else {
        const bool wasRecent = (m_draggedItem->kind == DockSlotKind::Recent);
        // Recent 项拖动：提交时固定到「固定区」（0..FixedCount）；取消时回到原槽位（运行区）。
        const int minSlot = 0;
        const int maxSlot = static_cast<int>(FixedCount());
        int dst;
        if (commit) {
            dst = std::clamp(m_insertGapSlot, minSlot, maxSlot);
        } else {
            dst = wasRecent ? m_dragOriginalSlot
                            : std::clamp(m_dragOriginalSlot, minSlot, maxSlot);
        }

        m_dragLayer.Children().Remove(m_draggedItem->visual);
        m_itemsLayer.Children().InsertAtTop(m_draggedItem->visual);
        m_itemsLayer.Children().InsertAtTop(m_draggedItem->indicatorVisual);

        // 拖动的运行中未固定应用：落位后转为固定（保留在 Dock）。
        if (wasRecent && commit) {
            m_draggedItem->kind = DockSlotKind::Pinned;
            m_draggedItem->recentKey.clear();
            m_draggedItem->identity = AppResolver::ResolveConfigTarget(m_draggedItem->config.target,
                                                                        m_draggedItem->config.name);
        }

        const bool vertical = (DockLayout::ParseOrientation(m_config.dockPosition) != DockOrientation::Bottom);
        m_draggedItem->prevLayoutX =
            (vertical ? m_dragCurCenterDipY : m_dragCurCenterDipX) -
            (vertical ? m_dragDrawHeightDip : m_dragDrawWidthDip) * 0.5f;
        m_draggedItem->hasPrevLayoutX = true;
        m_draggedItem->visual.Opacity(1.0f);
        m_draggedItem->pressDim.Snap(1.0f);
        m_draggedItem->scale.target = 1.0f;

        m_items.insert(m_items.begin() + dst, std::move(m_draggedItem));
        m_layoutStructureChanged = true;
        if (commit && (dst != m_dragOriginalSlot || wasRecent)) SyncPinnedToConfig();
        if (commit) { EnsureSeparator(); SyncRunningApps(); }
    }

    m_dragPhase = DragPhase::None;
    m_dragOriginalSlot = -1;
    m_insertGapSlot = -1;
    m_dragDetached = false;
    m_insertGapWidth.Snap(0.0f);
    Wake();
}

void DockWindow::CancelDrag() {
    if (m_dragPhase == DragPhase::Active) {
        FinishDrag(false);
    } else {
        m_dragPhase = DragPhase::None;
    }
    m_pressedIndex = -1;
}

void DockWindow::SyncPinnedToConfig() {
    m_config.pinned.clear();
    m_config.slotOrder.clear();
    for (const auto& item : m_items) {
        if (item->kind == DockSlotKind::Pinned) {
            m_config.pinned.push_back(item->config);
            m_config.slotOrder.push_back(L"p:" + item->config.target);
        } else if (item->kind == DockSlotKind::Settings) {
            m_config.slotOrder.push_back(L"settings");
        } else if (item->kind == DockSlotKind::ShowDesktop) {
            m_config.slotOrder.push_back(L"desktop");
        } else if (item->kind == DockSlotKind::Trash) {
            m_config.slotOrder.push_back(L"trash");
        } else if (item->kind == DockSlotKind::Launchpad) {
            m_config.slotOrder.push_back(L"launchpad");
        } else if (item->kind == DockSlotKind::ControlCenter) {
            m_config.slotOrder.push_back(L"controlcenter");
        }
    }
    m_config.Save();
}

void DockWindow::RegisterExternalDropTarget() {
    if (!m_inputHwnd || m_dropTarget) return;
    DropCallbacks cbs;
    cbs.onDragOver = [this](POINT pt, const std::vector<std::wstring>& paths) {
        return HandleExternalDragOver(pt, paths);
    };
    cbs.onDragLeave = [this]() { HandleExternalDragLeave(); };
    cbs.onDrop = [this](POINT pt, const std::vector<std::wstring>& paths) {
        HandleExternalDrop(pt, paths);
    };
    m_dropTarget = new DockDropTarget(std::move(cbs));
    const HRESULT hr = RegisterDragDrop(m_inputHwnd, m_dropTarget);
    if (FAILED(hr)) {
        LOG(L"RegisterDragDrop failed (0x%08X)", static_cast<unsigned>(hr));
        m_dropTarget->Release();
        m_dropTarget = nullptr;
    }
}

void DockWindow::RevokeExternalDropTarget() {
    if (m_dropTarget) {
        if (m_inputHwnd) RevokeDragDrop(m_inputHwnd);
        m_dropTarget->Release();
        m_dropTarget = nullptr;
    }
}

DWORD DockWindow::HandleExternalDragOver(POINT screenPt, const std::vector<std::wstring>& paths) {
    if (m_config.lockDock) return DROPEFFECT_NONE;
    if (paths.empty()) return DROPEFFECT_NONE;

    const float dipX = static_cast<float>(screenPt.x - m_windowLeftPx) / m_dpiScale;
    const float dipY = static_cast<float>(screenPt.y - m_windowTopPx) / m_dpiScale;
    m_pointerDipX = dipX;
    m_pointerDipY = dipY;
    m_pointerInside = true;
    m_extDropActive = true;
    m_revealActive = true;
    m_tooltip.HideImmediately();

    const int hit = DockLayout::HitTest(m_layout, dipX, dipY);
    const int trashIdx = FindTrashIndex();
    if (trashIdx >= 0 && hit == trashIdx) {
        m_extDropOverTrash = true;
        m_insertGapSlot = -1;
        m_insertGapWidth.target = 0.0f;
        Wake();
        return DROPEFFECT_MOVE;
    }

    m_extDropOverTrash = false;
    const bool vertical = (DockLayout::ParseOrientation(m_config.dockPosition) != DockOrientation::Bottom);
    m_insertGapSlot = DockLayout::ComputeDragInsertSlot(m_layout, vertical ? dipY : dipX, FixedCount());
    m_insertGapWidth.target = m_config.iconSize + m_config.iconSpacing;
    Wake();
    return DROPEFFECT_COPY;
}

void DockWindow::HandleExternalDragLeave() {
    m_extDropActive = false;
    m_extDropOverTrash = false;
    m_pointerInside = false;
    m_insertGapWidth.target = 0.0f;
    m_insertGapSlot = -1;
    Wake();
}

void DockWindow::HandleExternalDrop(POINT, const std::vector<std::wstring>& paths) {
    if (m_config.lockDock) return;
    const bool dropToTrash = m_extDropOverTrash;
    const int firstPin = 0;
    const int maxPin = static_cast<int>(FixedCount());
    const int insertAt = std::clamp(m_insertGapSlot, firstPin, maxPin);
    HandleExternalDragLeave();

    if (paths.empty()) return;

    if (dropToTrash) {
        Launcher::MoveFilesToRecycleBin(paths, m_renderHwnd);
        return;
    }

    const int extractPx = mathx::Clamp(
        static_cast<int>(std::ceil(m_config.iconSize * m_config.magnification * m_dpiScale)), 128, 256);

    int offset = 0;
    bool added = false;
    for (const auto& p : paths) {
        if (IsTargetPinned(p)) continue;

        DockItemConfig cfg;
        cfg.name = AppResolver::FriendlyNameForPath(p);
        cfg.target = p;
        auto entry = CreateIconEntry(DockSlotKind::Pinned, cfg, ExtractItemIcon(cfg, extractPx));
        entry->appearance.Snap(0.05f);
        m_itemsLayer.Children().InsertAtTop(entry->visual);
        m_itemsLayer.Children().InsertAtTop(entry->indicatorVisual);
        m_items.insert(m_items.begin() + insertAt + offset, std::move(entry));
        ++offset;
        added = true;
    }

    if (added) {
        SyncPinnedToConfig();
        EnsureSeparator();
        SyncRunningApps();
        Wake();
    }
}

bool DockWindow::IsTargetPinned(const std::wstring& target) const {
    const std::wstring lower = AppResolver::NormalizeLower(target);
    for (const auto& item : m_items) {
        if (item->kind == DockSlotKind::Pinned &&
            AppResolver::NormalizeLower(item->config.target) == lower) {
            return true;
        }
    }
    return false;
}

void DockWindow::AddDockItem(const DockItemConfig& cfg) {
    if (IsTargetPinned(cfg.target)) return;

    const int extractPx = mathx::Clamp(
        static_cast<int>(std::ceil(m_config.iconSize * m_config.magnification * m_dpiScale)), 128, 256);
    auto entry = CreateIconEntry(DockSlotKind::Pinned, cfg, ExtractItemIcon(cfg, extractPx));
    entry->appearance.Snap(0.05f);
    m_itemsLayer.Children().InsertAtTop(entry->visual);
    m_itemsLayer.Children().InsertAtTop(entry->indicatorVisual);

    const size_t insertPos = FixedCount();
    m_items.insert(m_items.begin() + static_cast<ptrdiff_t>(insertPos), std::move(entry));
    SyncPinnedToConfig();
    EnsureSeparator();
    SyncRunningApps();
    Wake();
}

void DockWindow::ChooseAndAddDockItem() {
    wchar_t fileBuf[MAX_PATH * 2]{};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = m_renderHwnd;
    ofn.lpstrFilter =
        L"应用程序与快捷方式 (*.exe;*.lnk;*.url;*.bat)\0*.exe;*.lnk;*.url;*.bat\0所有文件 (*.*)\0*.*\0";
    ofn.lpstrFile = fileBuf;
    ofn.nMaxFile = ARRAYSIZE(fileBuf);
    ofn.lpstrTitle = L"选择要添加到 Dock 的应用或文件";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&ofn)) return;

    DockItemConfig cfg;
    cfg.name = AppResolver::FriendlyNameForPath(fileBuf);
    cfg.target = fileBuf;
    AddDockItem(cfg);
}

void DockWindow::PinRecentItem(size_t index) {
    if (index >= m_items.size() || m_items[index]->kind != DockSlotKind::Recent) return;

    auto item = std::move(m_items[index]);
    m_items.erase(m_items.begin() + static_cast<ptrdiff_t>(index));
    item->kind = DockSlotKind::Pinned;
    item->recentKey.clear();

    const size_t insertPos = FixedCount();
    m_items.insert(m_items.begin() + static_cast<ptrdiff_t>(insertPos), std::move(item));
    SyncPinnedToConfig();
    EnsureSeparator();
    Wake();
}

void DockWindow::UnpinItem(size_t index, bool withPuff) {
    if (index >= m_items.size() || m_items[index]->kind != DockSlotKind::Pinned) return;

    if (withPuff && index < m_layout.items.size()) {
        const auto& l = m_layout.items[index];
        m_effects.SpawnPuff(l.centerX, l.centerY, l.width, m_items[index]->brush);
    }

    m_itemsLayer.Children().Remove(m_items[index]->visual);
    m_itemsLayer.Children().Remove(m_items[index]->indicatorVisual);
    m_items.erase(m_items.begin() + static_cast<ptrdiff_t>(index));
    SyncPinnedToConfig();
    EnsureSeparator();
    SyncRunningApps();
    Wake();
}

void DockWindow::ChooseCustomIcon(const std::wstring& pinnedTarget) {
    wchar_t fileBuf[MAX_PATH * 2]{};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = m_renderHwnd;
    ofn.lpstrFilter =
        L"图标与图片 (*.png;*.ico;*.jpg;*.bmp)\0*.png;*.ico;*.jpg;*.jpeg;*.bmp\0所有文件 (*.*)\0*.*\0";
    ofn.lpstrFile = fileBuf;
    ofn.nMaxFile = ARRAYSIZE(fileBuf);
    ofn.lpstrTitle = L"选择自定义图标";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&ofn)) return;

    const int extractPx = mathx::Clamp(
        static_cast<int>(std::ceil(m_config.iconSize * m_config.magnification * m_dpiScale)), 128, 256);
    for (auto& item : m_items) {
        if (item->kind == DockSlotKind::Pinned && item->config.target == pinnedTarget) {
            item->config.customIcon = fileBuf;
            item->bitmap = ExtractItemIcon(item->config, extractPx);
            UploadItemSurface(*item);
            SyncPinnedToConfig();
            Wake();
            break;
        }
    }
}

void DockWindow::ClearCustomIcon(const std::wstring& pinnedTarget) {
    const int extractPx = mathx::Clamp(
        static_cast<int>(std::ceil(m_config.iconSize * m_config.magnification * m_dpiScale)), 128, 256);
    for (auto& item : m_items) {
        if (item->kind == DockSlotKind::Pinned && item->config.target == pinnedTarget) {
            item->config.customIcon.clear();
            item->bitmap = ExtractItemIcon(item->config, extractPx);
            UploadItemSurface(*item);
            SyncPinnedToConfig();
            Wake();
            break;
        }
    }
}

void DockWindow::SetDockTheme(const std::wstring& themeId) {
    m_config.dockTheme = themeId;
    m_config.Save();
    RebuildPlate();
    Wake();
}

void DockWindow::SetIndicatorStyle(const std::wstring& style) {
    m_config.indicatorStyle = style;
    m_config.Save();
    m_effects.SetIndicatorStyle(style);
    Wake();
}

void DockWindow::SetIndicatorColor(const std::wstring& color) {
    m_config.indicatorColor = color;
    m_config.Save();
    m_effects.SetIndicatorColor(color);
    Wake();
}

void DockWindow::SetTaskbarMode(const std::wstring& mode) {
    m_config.taskbarMode = mode;
    m_config.Save();
    ApplyTaskbarMode();
}

void DockWindow::ToggleSmartHide() {
    m_config.smartHide = !m_config.smartHide;
    m_config.Save();
    CheckOcclusion();
    Wake();
}

void DockWindow::ToggleLockDock() {
    m_config.lockDock = !m_config.lockDock;
    m_config.Save();
}

void DockWindow::ToggleDesktopIcons() {
    // 以实际状态为基准（用户可能在别处右键桌面切换过图标），保证点一下就是一次真实翻转。
    const bool currentlyHidden = DesktopIcons::IsHidden();
    DesktopIcons::SetHidden(!currentlyHidden);
    m_config.hideDesktopIcons = !currentlyHidden;
    m_config.Save();
    Wake();
}

void DockWindow::ToggleAutoStart() {
    m_config.autoStart = !m_config.autoStart;
    Launcher::SetAutoStart(m_config.autoStart);
    m_config.Save();
}

void DockWindow::ToggleAutoHideDock() {
    m_config.autoHideDock = !m_config.autoHideDock;
    m_config.Save();
    // 切模式时把触边/驻留状态清零，避免带着上一次的判定进入新模式。
    m_edgeHeld = false;
    m_autoHideLinger = 0.0f;
    m_inputBandShrunk = false;
    if (!m_config.autoHideDock) {
        m_hotkeyRevealActive = false;
        m_hotkeyRevealTimer = 0.0f;
    }
    CheckOcclusion();
    SyncZOrderState();
    Wake();
}

// ============================ 启动台 ============================

void DockWindow::ToggleLaunchpad() {
    if (m_launchpad.IsVisible()) {
        m_launchpad.Hide();
        return;
    }
    ShowLaunchpad();
}

void DockWindow::ShowLaunchpad() {
    m_contextMenu.Hide();
    m_controlCenter.Hide();
    m_tooltip.HideImmediately();

    const float dpi = m_dpiScale;
    m_launchpad.Show(m_monitor, m_theme, dpi, [this](const std::wstring& target) {
        Launcher::Launch(target);
        Wake();
    });

    // 启动台是全屏窗口：Dock 保持普通层（被它盖住，与 macOS 一致），
    // 不再显式抬到 topmost —— 否则关掉启动台后 Dock 会「卡」在最上层。
    m_lastInputRectPx = {};
    SyncInputWindowBounds(m_layout);
    Wake();
}

// ============================ 控制中心 ============================

void DockWindow::ShowControlCenter() {
    if (m_controlCenter.IsVisible()) {
        m_controlCenter.Hide();
        return;
    }
    m_contextMenu.Hide();
    m_tooltip.HideImmediately();

    // 锚点：控制中心图标的屏幕坐标（面板底部贴在该图标上方）
    int anchorX = m_windowLeftPx + static_cast<int>(m_containerDipW * m_dpiScale * 0.5f);
    int anchorY = m_windowTopPx + static_cast<int>(m_layout.plateY * m_dpiScale);
    for (size_t i = 0; i < m_items.size() && i < m_layout.items.size(); ++i) {
        if (m_items[i]->kind != DockSlotKind::ControlCenter) continue;
        const auto& l = m_layout.items[i];
        anchorX = m_windowLeftPx + static_cast<int>(std::lround(l.centerX * m_dpiScale));
        anchorY = m_windowTopPx + static_cast<int>(std::lround(l.y * m_dpiScale));
        break;
    }

    // 面板自己持有系统状态与后台线程，宿主不再下发快照。
    m_controlCenter.Show(anchorX, anchorY, m_theme, m_dpiScale);
    Wake();
}

// ============================ 桌面图标双击切换 ============================

void DockWindow::HandleDesktopDoubleClick(int screenX, int screenY) {
    if (!m_config.doubleClickDesktopToggles) return;

    const POINT pt{screenX, screenY};
    // 精确判定：该点必须是桌面空白（不含任何桌面图标/小工具），否则双击图标会误触发。
    if (!DesktopIcons::IsEmptyDesktopPoint(pt)) return;

    const bool hidden = DesktopIcons::IsHidden();
    DesktopIcons::SetHidden(!hidden);
    m_config.hideDesktopIcons = !hidden;
    m_config.Save();
    LOG(L"DesktopIcons: 双击桌面空白 -> %s", !hidden ? L"隐藏图标" : L"显示图标");
}

// ============================ 任务栏透明 ============================

void DockWindow::ApplyTaskbarAppearance() {
    // 透明走 Lume 的 Classic 着色路径（只对顶层 Shell_TrayWnd 施加 accent，带还原存档 + 熔断）。
    const bool visible = (m_config.taskbarMode != L"hide");
    if (!visible && m_config.taskbarTransparent) {
        static bool logged = false;
        if (!logged) {
            LOG(L"TaskbarAppearance: 任务栏处于「隐藏」模式，透明已跳过；"
                L"如需透明请先把任务栏模式改为「保留原生任务栏」");
            logged = true;
        }
    }
    m_taskbarAppearance.Configure(visible && m_config.taskbarTransparent);
}

void DockWindow::RegisterHotKey() {
    if (!m_renderHwnd) return;
    if (!m_config.hotkeyEnabled) return;
    UnregisterHotKey();
    const UINT mods = m_config.hotkeyModifiers | MOD_NOREPEAT;
    if (::RegisterHotKey(m_renderHwnd, kHotkeyIdBase, mods, m_config.hotkeyKey)) {
        m_hotkeyRegistered = true;
        LOG(L"Global hotkey registered: mods=0x%X key=0x%X", m_config.hotkeyModifiers, m_config.hotkeyKey);
    } else {
        LOG(L"RegisterHotKey failed (err=%d)", GetLastError());
    }
}

void DockWindow::UnregisterHotKey() {
    if (m_hotkeyRegistered) {
        ::UnregisterHotKey(m_renderHwnd, kHotkeyIdBase);
        m_hotkeyRegistered = false;
    }
}

void DockWindow::BeginHotkeyRecord() {
    m_recordingHotkey = true;
    // 先注销旧热键，避免录制期间按下旧组合键触发全局呼出干扰录制。
    UnregisterHotKey();
    // 提示用户按下新组合键。
    const float cx = m_containerDipW * 0.5f;
    const float ty = (m_layout.orientation == DockOrientation::Bottom) ? m_layout.plateY : 0.0f;
    m_tooltip.SetTarget(true, L"请按下新的快捷键组合（如 Ctrl+Alt+X）…", cx, ty, m_containerDipW, 0.0f);
    Wake();
}

void DockWindow::ApplyHotkeyRecord(unsigned int modifiers, unsigned int key) {
    m_recordingHotkey = false;
    m_config.hotkeyModifiers = modifiers;
    m_config.hotkeyKey = key;
    m_config.hotkeyEnabled = true;
    m_config.Save();
    RegisterHotKey();
    m_tooltip.HideImmediately();
    Wake();
}

void DockWindow::ResetDock() {
    CancelDrag();
    m_contextMenu.Hide();
    m_tooltip.HideImmediately();
    m_config = DockConfig::ResetToDefault();
    m_effects.SetIndicatorStyle(m_config.indicatorStyle);
    m_effects.SetIndicatorColor(m_config.indicatorColor);
    UpdateMonitorMetrics(m_monitor);
    RebuildPlate();
    RebuildVisuals();
    ApplyTaskbarMode();
    ApplyTaskbarAppearance();
    SyncRunningApps();
    CheckOcclusion();
    RegisterHotKey();
    SyncZOrderState();
    Wake();
}

void DockWindow::ShowItemContextMenu(size_t index, int anchorScreenX, int anchorScreenY) {
    if (index >= m_items.size()) return;
    const auto& item = *m_items[index];
    if (item.kind == DockSlotKind::Separator) return;
    if (item.kind == DockSlotKind::Settings || item.kind == DockSlotKind::ShowDesktop ||
        item.kind == DockSlotKind::Launchpad || item.kind == DockSlotKind::ControlCenter) {
        ShowGlobalContextMenu(anchorScreenX, anchorScreenY);
        return;
    }

    m_tooltip.HideImmediately();

    std::vector<ContextMenuItem> menu;
    if (item.kind == DockSlotKind::Trash) {
        menu.push_back({kMenuCmdOpen, L"打开废纸篓", true, false, false, false});
        menu.push_back({kMenuCmdEmptyTrash, L"倾倒废纸篓", m_recycleBin.HasItems(), false, true, false});
        m_contextMenu.Show(anchorScreenX, anchorScreenY, menu, m_theme, m_dpiScale, [this](int id) {
            if (id == kMenuCmdOpen) Launcher::Launch(L"shell:RecycleBinFolder");
            else if (id == kMenuCmdEmptyTrash) Launcher::EmptyRecycleBin(m_renderHwnd);
        });
        return;
    }

    const DockItemConfig cfgCopy = item.config;
    const DockSlotKind kindCopy = item.kind;
    const std::vector<TrackedWindow> winCopy = item.windows;
    const std::vector<DWORD> pidCopy = item.pids;
    const std::wstring recentKeyCopy = item.recentKey;

    if (!winCopy.empty()) {
        const size_t maxWins = std::min<size_t>(winCopy.size(), 6);
        for (size_t i = 0; i < maxWins; ++i) {
            menu.push_back({kMenuCmdWindowBase + static_cast<int>(i), winCopy[i].title, true,
                            winCopy[i].foreground, false, false});
        }
        menu.push_back(ContextMenuItem::Separator());
    }

    menu.push_back({kMenuCmdOpen, winCopy.empty() ? L"打开" : L"新建窗口 / 打开", true, false, false, false});
    menu.push_back({kMenuCmdOpenLocation, L"打开文件所在位置", true, false, false, false});
    menu.push_back({kMenuCmdPinToggle, kindCopy == DockSlotKind::Pinned ? L"从 Dock 中移除" : L"在 Dock 中保留",
                    !m_config.lockDock, false, false, false});

    if (kindCopy == DockSlotKind::Pinned) {
        menu.push_back({kMenuCmdChooseIcon, L"更改自定义图标…", !m_config.lockDock, false, false, false});
        if (!cfgCopy.customIcon.empty()) {
            menu.push_back({kMenuCmdResetIcon, L"恢复默认图标", true, false, false, false});
        }
    }

    menu.push_back(ContextMenuItem::Separator());
    menu.push_back({kMenuCmdUninstall, L"卸载此软件…", true, false, true, false});

    if (!winCopy.empty()) {
        menu.push_back({kMenuCmdCloseApp, L"关闭窗口", true, false, false, false});
        menu.push_back({kMenuCmdForceQuit, L"强制退出", !pidCopy.empty(), false, true, false});
    }

    m_contextMenu.Show(anchorScreenX, anchorScreenY, menu, m_theme, m_dpiScale,
                       [this, cfgCopy, kindCopy, winCopy, pidCopy, recentKeyCopy](int id) {
                           if (id >= kMenuCmdWindowBase &&
                               id < kMenuCmdWindowBase + static_cast<int>(winCopy.size())) {
                               Launcher::ActivateWindow(winCopy[id - kMenuCmdWindowBase].hwnd);
                               return;
                           }
                           if (id == kMenuCmdOpen) {
                               Launcher::Launch(cfgCopy.target, cfgCopy.args);
                           } else if (id == kMenuCmdOpenLocation) {
                               Launcher::OpenFileLocation(cfgCopy.target);
                           } else if (id == kMenuCmdPinToggle) {
                               if (m_config.lockDock) return;
                               if (kindCopy == DockSlotKind::Pinned) {
                                   for (size_t i = 0; i < m_items.size(); ++i) {
                                       if (m_items[i]->kind == DockSlotKind::Pinned &&
                                           m_items[i]->config.target == cfgCopy.target) {
                                           UnpinItem(i, true);
                                           break;
                                       }
                                   }
                               } else {
                                   for (size_t i = 0; i < m_items.size(); ++i) {
                                       if (m_items[i]->kind == DockSlotKind::Recent &&
                                           m_items[i]->recentKey == recentKeyCopy) {
                                           PinRecentItem(i);
                                           break;
                                       }
                                   }
                               }
                           } else if (id == kMenuCmdChooseIcon) {
                               ChooseCustomIcon(cfgCopy.target);
                           } else if (id == kMenuCmdResetIcon) {
                               ClearCustomIcon(cfgCopy.target);
                           } else if (id == kMenuCmdUninstall) {
                               Launcher::UninstallApp(cfgCopy.name, cfgCopy.target);
                           } else if (id == kMenuCmdCloseApp) {
                               std::vector<HWND> hs;
                               for (const auto& w : winCopy) hs.push_back(w.hwnd);
                               Launcher::CloseWindowsGracefully(hs);
                           } else if (id == kMenuCmdForceQuit) {
                               Launcher::ForceQuitProcesses(pidCopy);
                           }
                       });
}

void DockWindow::ShowGlobalContextMenu(int anchorScreenX, int anchorScreenY) {
    m_tooltip.HideImmediately();

    const TaskbarMode mode = ParseTaskbarMode(m_config.taskbarMode);

    // 二级菜单分组：外观 / 行为 / 任务栏
    ContextMenuItem appearance;
    appearance.label = L"外观设置";
    appearance.id = -1;
    for (int i = 0; i < 5; ++i) {
        appearance.children.push_back(
            {kGlobalCmdThemeBase + i, kThemeNames[i], true, m_config.dockTheme == kThemeIds[i], false, false});
    }
    appearance.children.push_back(ContextMenuItem::Separator());
    for (int i = 0; i < 3; ++i) {
        appearance.children.push_back({kGlobalCmdIndicatorBase + i, std::wstring(L"运行指示：") + kIndicatorNames[i],
                                       true, m_config.indicatorStyle == kIndicatorIds[i], false, false});
    }
    for (int i = 0; i < 5; ++i) {
        appearance.children.push_back({kGlobalCmdIndColorBase + i,
                                       std::wstring(L"运行指示颜色：") + kIndicatorColorNames[i], true,
                                       m_config.indicatorColor == kIndicatorColorIds[i], false, false});
    }
    appearance.children.push_back(ContextMenuItem::Separator());
    appearance.children.push_back(
        {kGlobalCmdMagnify, L"鱼眼放大动效", true, m_config.magnification > 1.0f, false, false});
    appearance.children.push_back(
        {kGlobalCmdMacIcons, L"macOS 原生图标美化", true, m_config.useMacSystemIcons, false, false});

    ContextMenuItem behavior;
    behavior.label = L"行为设置";
    behavior.id = -1;
    behavior.children = {
        {kGlobalCmdFollowMouse, L"跟随鼠标切换屏幕", true, m_config.followMouseMonitor, false, false},
        {kGlobalCmdSmartHide, L"智能自动隐藏", true, m_config.smartHide, false, false},
        {kGlobalCmdAutoHideDock, L"自动隐藏 Dock（触边/快捷键呼出）", true, m_config.autoHideDock, false, false},
        {kGlobalCmdDockOnTop, L"Dock 始终置顶（关=窗口可盖住 Dock）", true, m_config.dockOnTop, false, false},
        {kGlobalCmdToggleHotkey, L"启用快捷键呼出 Dock", true, m_config.hotkeyEnabled, false, false},
        {kGlobalCmdDockMoveMode, L"Dock 位置微调（方向键移动，用完请关闭）", true, m_config.dockMoveMode,
         false, false},
        {kGlobalCmdLockDock, L"锁定 Dock（禁止增删移动）", true, m_config.lockDock, false, false},
        {kGlobalCmdAutoStart, L"开机自动启动", true, m_config.autoStart, false, false},
    };

    ContextMenuItem taskbar;
    taskbar.label = L"任务栏";
    taskbar.id = -1;

    const bool keepMode = (mode == TaskbarMode::Keep);

    taskbar.children = {
        {kGlobalCmdTaskbarBase + 0, L"保留原生任务栏", true, keepMode, false, false},
        {kGlobalCmdTaskbarBase + 1, L"避让工作区 (AppBar)", true, mode == TaskbarMode::AppBar, false, false},
        {kGlobalCmdTaskbarBase + 2, L"隐藏（退出自动恢复）", true, mode == TaskbarMode::Hide, false, false},
        ContextMenuItem::Separator(),
        // 任务栏着色：只对顶层 Shell_TrayWnd 施加 accent（Lume 的 Classic 参数），带还原与熔断。
        {kGlobalCmdTaskbarTransparent, L"透明效果（任务栏着色）", keepMode, m_config.taskbarTransparent,
         false, false},
        {kGlobalCmdTaskbarRestoreAll, L"恢复任务栏默认外观", true, false, false, false},
    };

    const bool desktopHidden = DesktopIcons::IsHidden();

    ContextMenuItem interfaceItem;
    interfaceItem.label = L"界面元素";
    interfaceItem.id = -1;
    interfaceItem.children = {
        {kGlobalCmdLaunchpad, L"打开启动台", true, false, false, false},
        {kGlobalCmdControlCenter, L"打开控制中心", true, false, false, false},
        ContextMenuItem::Separator(),
        {kGlobalCmdDesktopIcons,
         desktopHidden ? L"桌面图标：已隐藏（点击显示）" : L"桌面图标：显示中（点击隐藏）", true, false, false,
         false},
        {kGlobalCmdDesktopDoubleClick, L"双击桌面空白处切换桌面图标", true, m_config.doubleClickDesktopToggles,
         false, false},
        ContextMenuItem::Separator(),
        {kGlobalCmdToggleLaunchpadIcon, L"启动台图标常驻 Dock", true, m_config.showLaunchpad, false, false},
        {kGlobalCmdToggleControlCenterIcon, L"控制中心图标常驻 Dock", true, m_config.showControlCenter, false,
         false},
        {kGlobalCmdToggleDesktopIcon, L"显示桌面图标常驻 Dock", true, m_config.showDesktopIcon, false, false},
    };

    std::vector<ContextMenuItem> menu = {
        {kGlobalCmdAddItem, L"+ 添加应用或文件到 Dock…", !m_config.lockDock, false, false, false},
        ContextMenuItem::Separator(),
        std::move(interfaceItem),
        std::move(appearance),
        std::move(behavior),
        std::move(taskbar),
        {kGlobalCmdRecordHotkey,
         L"呼出快捷键：" + HotkeyName(m_config.hotkeyModifiers, m_config.hotkeyKey) + L"（点击修改）", true,
         false, false, false},
        ContextMenuItem::Separator(),
        {kGlobalCmdReload, L"重新加载配置", true, false, false, false},
        {kGlobalCmdReset, L"重置 Dock（恢复默认）", true, false, false, false},
        {kGlobalCmdExit, L"退出 MacDock Lite", true, false, true, false},
    };

    m_contextMenu.Show(anchorScreenX, anchorScreenY, menu, m_theme, m_dpiScale, [this](int id) {
        if (id == kGlobalCmdAddItem) {
            if (!m_config.lockDock) ChooseAndAddDockItem();
        } else if (id >= kGlobalCmdThemeBase && id < kGlobalCmdThemeBase + 5) {
            SetDockTheme(kThemeIds[id - kGlobalCmdThemeBase]);
        } else if (id >= kGlobalCmdIndicatorBase && id < kGlobalCmdIndicatorBase + 3) {
            SetIndicatorStyle(kIndicatorIds[id - kGlobalCmdIndicatorBase]);
        } else if (id >= kGlobalCmdIndColorBase && id < kGlobalCmdIndColorBase + 5) {
            SetIndicatorColor(kIndicatorColorIds[id - kGlobalCmdIndColorBase]);
        } else if (id == kGlobalCmdMagnify) {
            m_config.magnification = (m_config.magnification > 1.0f) ? 1.0f : 1.65f;
            m_config.Save();
            UpdateMonitorMetrics(m_monitor);
            RebuildPlate();
            Wake();
        } else if (id == kGlobalCmdMacIcons) {
            m_config.useMacSystemIcons = !m_config.useMacSystemIcons;
            m_config.Save();
            ReloadConfig(m_config);
        } else if (id == kGlobalCmdFollowMouse) {
            m_config.followMouseMonitor = !m_config.followMouseMonitor;
            m_config.Save();
        } else if (id == kGlobalCmdSmartHide) {
            ToggleSmartHide();
        } else if (id == kGlobalCmdAutoHideDock) {
            ToggleAutoHideDock();
        } else if (id == kGlobalCmdDockOnTop) {
            m_config.dockOnTop = !m_config.dockOnTop;
            m_config.Save();
            SyncZOrderState();
            LOG(L"DockWindow: Dock 始终置顶 = %d", m_config.dockOnTop ? 1 : 0);
        } else if (id == kGlobalCmdToggleHotkey) {
            m_config.hotkeyEnabled = !m_config.hotkeyEnabled;
            m_config.Save();
            RegisterHotKey();
        } else if (id == kGlobalCmdRecordHotkey) {
            BeginHotkeyRecord();
        } else if (id == kGlobalCmdDockMoveMode) {
            m_config.dockMoveMode = !m_config.dockMoveMode;
            m_config.Save();
            for (int k = 0; k < 4; ++k) {
                m_moveKeyDown[k] = false;
                m_moveKeyHold[k] = 0.0f;
                m_moveKeyRepeat[k] = 0.0f;
            }
            Wake();
        } else if (id == kGlobalCmdLockDock) {
            ToggleLockDock();
        } else if (id == kGlobalCmdAutoStart) {
            ToggleAutoStart();
        } else if (id == kGlobalCmdTaskbarBase + 0) {
            SetTaskbarMode(L"keep");
        } else if (id == kGlobalCmdTaskbarBase + 1) {
            SetTaskbarMode(L"appbar");
        } else if (id == kGlobalCmdTaskbarBase + 2) {
            SetTaskbarMode(L"hide");
        } else if (id == kGlobalCmdLaunchpad) {
            ToggleLaunchpad();
        } else if (id == kGlobalCmdControlCenter) {
            ShowControlCenter();
        } else if (id == kGlobalCmdDesktopIcons) {
            ToggleDesktopIcons();
        } else if (id == kGlobalCmdDesktopDoubleClick) {
            m_config.doubleClickDesktopToggles = !m_config.doubleClickDesktopToggles;
            m_config.Save();
            if (m_config.doubleClickDesktopToggles) {
                m_desktopTap.Start(m_renderHwnd, kDesktopDoubleClickMessage);
            } else {
                m_desktopTap.Stop();
            }
        } else if (id == kGlobalCmdTaskbarTransparent) {
            m_config.taskbarTransparent = !m_config.taskbarTransparent;
            m_config.Save();
            ApplyTaskbarAppearance();
        } else if (id == kGlobalCmdTaskbarRestoreAll) {
            m_config.taskbarTransparent = false;
            m_config.Save();
            m_taskbarAppearance.HardRestore();
            LOG(L"DockWindow: 已恢复任务栏默认外观（系统透明效果恢复默认）");
        } else if (id == kGlobalCmdToggleLaunchpadIcon) {
            m_config.showLaunchpad = !m_config.showLaunchpad;
            auto& ord = m_config.slotOrder;
            ord.erase(std::remove(ord.begin(), ord.end(), L"launchpad"), ord.end());
            if (m_config.showLaunchpad) ord.insert(ord.begin(), L"launchpad");
            m_config.Save();
            RebuildVisuals();
            Wake();
        } else if (id == kGlobalCmdToggleControlCenterIcon) {
            m_config.showControlCenter = !m_config.showControlCenter;
            auto& ord = m_config.slotOrder;
            ord.erase(std::remove(ord.begin(), ord.end(), L"controlcenter"), ord.end());
            if (m_config.showControlCenter) {
                auto at = std::find(ord.begin(), ord.end(), L"settings");
                if (at == ord.end()) at = ord.end();
                ord.insert(at, L"controlcenter");
            }
            m_config.Save();
            RebuildVisuals();
            Wake();
        } else if (id == kGlobalCmdToggleDesktopIcon) {
            m_config.showDesktopIcon = !m_config.showDesktopIcon;
            auto& ord = m_config.slotOrder;
            ord.erase(std::remove(ord.begin(), ord.end(), L"desktop"), ord.end());
            if (m_config.showDesktopIcon) ord.push_back(L"desktop");
            m_config.Save();
            RebuildVisuals();
            Wake();
        } else if (id == kGlobalCmdReload) {
            ReloadConfig(DockConfig::LoadOrCreateDefault());
        } else if (id == kGlobalCmdReset) {
            ResetDock();
        } else if (id == kGlobalCmdExit) {
            m_taskbar.RestoreAll();
            PostQuitMessage(0);
        }
    });
}

bool DockWindow::Step(float dt) {
    if (m_comp.DeviceLost()) HandleDeviceLost();

    bool animating = false;

    // 把被节流/延后的 Z 序摆放补上（鼠标松开后才允许重排，见 DockZOrder::Place）。
    m_zorder.Tick();

    // 防止跨窗丢捕获或 WS_EX_NOACTIVATE 导致图标长期卡在半透明拖拽/按压状态。
    if (m_dragPhase == DragPhase::Active || m_pressedIndex >= 0) {
        if ((GetAsyncKeyState(VK_LBUTTON) & 0x8000) == 0) {
            // 不能一检测到「按键已抬起」就立刻清掉按压态：一次快速点击里
            // WM_LBUTTONUP 可能还在队列里没处理，这里抢先清空会把这次点击吞掉，
            // 表现就是「点几次才反应」。给它 150ms 的宽限。
            m_pressStaleSec += dt;
            if (m_pressStaleSec >= 0.15f) {
                if (m_dragPhase == DragPhase::Active) {
                    FinishDrag(false);
                } else {
                    m_dragPhase = DragPhase::None;
                }
                m_pressedIndex = -1;
                m_pressStaleSec = 0.0f;
            }
        } else {
            m_pressStaleSec = 0.0f;
        }
    } else {
        m_pressStaleSec = 0.0f;
    }

    // 兜底：若鼠标已实际离开 Dock 窗口区域（例如点击图标启动应用导致焦点切换、
    // WM_MOUSELEAVE 丢失），强制清除悬停态，避免鱼眼放大长期卡住。
    if (m_pointerInside && m_dragPhase != DragPhase::Active && !m_extDropActive) {
        POINT cur{};
        if (GetCursorPos(&cur)) {
            RECT r{};
            GetWindowRect(m_inputHwnd, &r);
            if (cur.x < r.left || cur.x > r.right || cur.y < r.top || cur.y > r.bottom) {
                m_pointerInside = false;
                m_pressedIndex = -1;
            }
        }
    }

    const DockOrientation ori = DockLayout::ParseOrientation(m_config.dockPosition);
    const bool vertical = (ori != DockOrientation::Bottom);

    // 快捷键录制：轮询检测用户按下的组合键（Dock 无焦点，故用 GetAsyncKeyState）。
    if (m_recordingHotkey) {
        unsigned int mods = 0;
        if (GetAsyncKeyState(VK_CONTROL) & 0x8000) mods |= MOD_CONTROL;
        if (GetAsyncKeyState(VK_MENU) & 0x8000) mods |= MOD_ALT;
        if (GetAsyncKeyState(VK_SHIFT) & 0x8000) mods |= MOD_SHIFT;
        if (GetAsyncKeyState(VK_LWIN) & 0x8000 || GetAsyncKeyState(VK_RWIN) & 0x8000) mods |= MOD_WIN;

        unsigned int key = 0;
        auto pressed = [](int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; };
        if (pressed(VK_SPACE)) key = VK_SPACE;
        else if (pressed(VK_RETURN)) key = VK_RETURN;
        else if (pressed(VK_TAB)) key = VK_TAB;
        else if (pressed(VK_BACK)) key = VK_BACK;
        else if (pressed(VK_DELETE)) key = VK_DELETE;
        else if (pressed(VK_HOME)) key = VK_HOME;
        else if (pressed(VK_END)) key = VK_END;
        else if (pressed(VK_PRIOR)) key = VK_PRIOR;
        else if (pressed(VK_NEXT)) key = VK_NEXT;
        else if (pressed(VK_LEFT)) key = VK_LEFT;
        else if (pressed(VK_RIGHT)) key = VK_RIGHT;
        else if (pressed(VK_UP)) key = VK_UP;
        else if (pressed(VK_DOWN)) key = VK_DOWN;
        else if (pressed(VK_ESCAPE)) { m_recordingHotkey = false; m_tooltip.HideImmediately(); Wake(); }
        else {
            for (int vk = 'A'; vk <= 'Z'; ++vk) { if (pressed(vk)) { key = vk; break; } }
            if (!key) for (int vk = '0'; vk <= '9'; ++vk) { if (pressed(vk)) { key = vk; break; } }
            if (!key) for (int vk = VK_F1; vk <= VK_F12; ++vk) { if (pressed(vk)) { key = vk; break; } }
        }

        if (key && key != VK_ESCAPE) {
            // 字母/数字键需搭配至少一个修饰键，避免误触发；功能键（F1~F12、空格、方向键等）可单独使用。
            const bool isCharKey = (key >= 'A' && key <= 'Z') || (key >= '0' && key <= '9');
            if (!isCharKey || mods != 0) {
                ApplyHotkeyRecord(mods, key);
                return animating;
            }
        }
    }

    // 1. 隐藏 / 唤出状态机（智能隐藏遮挡 + 自动隐藏模式 + 快捷键呼出）
    const bool interactiveBusy = m_dragPhase == DragPhase::Active || m_extDropActive || m_contextMenu.IsVisible();

    // 快捷键呼出：两阶段状态机（两种隐藏模式通用）。
    //   阶段一「等待鼠标」：hotkeyShowSeconds 秒内鼠标没到 Dock，自动收起；
    //   阶段二「已接管」：鼠标到过 Dock 后一直显示，鼠标离开才（短暂延迟）收起。
    if (m_hotkeyRevealActive) {
        if (m_pointerInside || interactiveBusy) {
            m_hotkeyRevealEngaged = true;
            m_hotkeyRevealLeaveSec = 0.0f;
            m_hotkeyRevealTimer = std::max(0.0f, m_config.hotkeyShowSeconds);
        } else if (m_hotkeyRevealEngaged) {
            m_hotkeyRevealLeaveSec += dt;
            if (m_hotkeyRevealLeaveSec >= 0.20f) {
                m_hotkeyRevealActive = false;
                m_hotkeyRevealEngaged = false;
                m_hotkeyRevealLeaveSec = 0.0f;
            } else {
                animating = true;
            }
        } else {
            m_hotkeyRevealTimer -= dt;
            if (m_hotkeyRevealTimer <= 0.0f) {
                m_hotkeyRevealTimer = 0.0f;
                m_hotkeyRevealActive = false;
            } else {
                animating = true;
            }
        }
    }

    // 方向键微调位置（设置里开启后生效）。
    if (m_config.dockMoveMode) {
        animating = true;  // 保持渲染循环，确保按键轮询持续进行
        const int vks[4] = {VK_LEFT, VK_RIGHT, VK_UP, VK_DOWN};
        bool moved = false;
        for (int k = 0; k < 4; ++k) {
            const bool down = (GetAsyncKeyState(vks[k]) & 0x8000) != 0;
            if (!down) {
                m_moveKeyDown[k] = false;
                m_moveKeyHold[k] = 0.0f;
                m_moveKeyRepeat[k] = 0.0f;
                continue;
            }
            bool fire = false;
            if (!m_moveKeyDown[k]) {
                m_moveKeyDown[k] = true;
                m_moveKeyHold[k] = 0.0f;
                m_moveKeyRepeat[k] = 0.0f;
                fire = true;
            } else {
                m_moveKeyHold[k] += dt;
                if (m_moveKeyHold[k] >= 0.34f) {  // 长按后连发
                    m_moveKeyRepeat[k] += dt;
                    if (m_moveKeyRepeat[k] >= 0.05f) {
                        m_moveKeyRepeat[k] = 0.0f;
                        fire = true;
                    }
                }
            }
            if (fire) {
                NudgeDockPosition(k);
                moved = true;
            }
        }
        if (moved) {
            m_moveSaveTimer = 0.5f;
            Wake();
        } else if (m_moveSaveTimer > 0.0f) {
            m_moveSaveTimer -= dt;
            if (m_moveSaveTimer <= 0.0f) {
                m_moveSaveTimer = 0.0f;
                m_config.Save();
            } else {
                animating = true;
            }
        }
    } else {
        for (int k = 0; k < 4; ++k) {
            m_moveKeyDown[k] = false;
            m_moveKeyHold[k] = 0.0f;
            m_moveKeyRepeat[k] = 0.0f;
        }
        if (m_moveSaveTimer > 0.0f) {
            m_moveSaveTimer -= dt;
            if (m_moveSaveTimer <= 0.0f) {
                m_moveSaveTimer = 0.0f;
                m_config.Save();
            }
        }
    }

    // 自动隐藏模式：Dock 贴边收起，鼠标触边或快捷键唤出。
    if (m_config.autoHideDock) {
        // 显隐判定完全改用「光标位置」（m_edgeHeld / m_cursorOverPlate），
        // 不再用窗口内的 mouse enter/leave。旧实现用 m_pointerInside：
        // 面板滑入时输入窗口跟着变，光标瞬间落到窗口外 → mouse leave → 收起 →
        // 光标又落到窗口内 → 再唤出，形成「一直闪跳」的自激回路。
        //
        // 另加一条：没有任何窗口压住 Dock 所在区域时（例如刚回到空桌面），
        // Dock 保持可见，不收起。只有真被窗口挡住时才需要让位。
        const bool wantShow = !m_dockOverlapped || m_edgeHeld || m_cursorOverPlate || m_hotkeyRevealActive ||
                              interactiveBusy;
        if (wantShow) {
            m_autoHideLinger = 0.0f;
            m_hideProgress.target = 0.0f;
        } else {
            // 收起前驻留 0.15 秒：光标擦过边缘不会立刻收，避免一来一回地抖。
            m_autoHideLinger += dt;
            if (m_autoHideLinger >= 0.15f) {
                m_hideProgress.target = 1.0f;
            } else {
                animating = true;
            }
        }
    } else {
        // 非自动隐藏：沿用智能隐藏 / 触边唤出状态机。
        // 触边唤出不再只依赖 WM_MOUSEMOVE：光标停在边缘不动时也要能唤出，
        // 否则「鼠标移过去但没抖」会一直不弹出来。
        if (m_occludedHide && !m_revealActive && m_edgeHeld) m_revealPending = true;

        // 光标算「在 Dock 上」的三种情况：真的在窗口里、贴着停靠边（3px 内）、
        // 落在已展开的底托上。把后两种也算进来，是修「鼠标移到 Dock 时反复
        // 消失/出现」的关键：面板滑出后底部那条 3px 触边条已经不在窗口内，
        // 旧逻辑会立刻判定「鼠标离开」→ 0.32s 后收起 → 又碰到边 → 再唤出。
        const bool pointerOnDock = m_pointerInside || m_edgeHeld || m_cursorOverPlate;
        const bool keepVisible =
            !m_occludedHide || m_revealActive || interactiveBusy || m_hotkeyRevealActive || pointerOnDock;

        if (m_occludedHide && !m_revealActive && m_revealPending) {
            m_revealHoldSec += dt;
            const float reqSec = std::max(0.0f, m_config.hideRevealDelayMs * 0.001f);
            if (m_revealHoldSec >= reqSec) {
                m_revealActive = true;
                m_revealPending = false;
                m_revealHoldSec = 0.0f;
            } else {
                animating = true;
            }
        }

        // 注意：快捷键呼出期间不要被「鼠标离开」冷却收回，否则鼠标还没走到 Dock 就消失了。
        if (m_occludedHide && m_revealActive && !pointerOnDock && !interactiveBusy &&
            !m_hotkeyRevealActive) {
            m_hideCooldownSec += dt;
            if (m_hideCooldownSec >= 0.32f) {
                m_revealActive = false;
                m_hideCooldownSec = 0.0f;
            } else {
                animating = true;
            }
        } else {
            m_hideCooldownSec = 0.0f;
        }

        m_hideProgress.target = keepVisible ? 0.0f : 1.0f;
    }

    const SpringParams hideParams = SpringParams::FromResponse(0.24f, 0.90f);
    animating |= m_hideProgress.Step(dt, hideParams, 0.002f);

    // 2. 鱼眼缩放与槽位物理
    const size_t n = m_items.size();
    const float halfAxis = (vertical ? m_containerDipH : m_containerDipW) * 0.5f;

    std::vector<DockSlotKind> kinds(n);
    std::vector<float> centers(n, 0.0f);
    for (size_t i = 0; i < n; ++i) {
        kinds[i] = m_items[i]->kind;
        if (m_layout.items.size() == n) {
            centers[i] = (vertical ? m_layout.items[i].centerY : m_layout.items[i].centerX) - halfAxis;
        }
    }
    if (m_layout.items.size() != n) centers = DockLayout::ComputeRestCenters(kinds, m_config);

    const bool dockVisibleForHover = m_hideProgress.value < 0.25f;
    const bool insideIcons =
        dockVisibleForHover && (m_dragPhase != DragPhase::Active) && !m_contextMenu.IsVisible() &&
        m_pointerInside && m_pointerDipY >= m_layout.interactiveTop - 16.0f &&
        m_pointerDipY <= m_layout.interactiveBottom + 16.0f &&
        m_pointerDipX >= m_layout.interactiveLeft - 16.0f &&
        m_pointerDipX <= m_layout.interactiveRight + 16.0f;

    const float pointerAxis = (vertical ? m_pointerDipY : m_pointerDipX) - halfAxis;
    auto targets = DockLayout::ComputeTargetScales(kinds, centers, pointerAxis, insideIcons, m_config);

    if (m_extDropOverTrash) {
        const int trashIdx = FindTrashIndex();
        if (trashIdx >= 0 && static_cast<size_t>(trashIdx) < targets.size()) {
            targets[trashIdx] = std::max(targets[trashIdx], std::min(1.8f, m_config.magnification));
        }
    }

    const SpringParams scaleParams =
        SpringParams::FromResponse(m_config.springResponse, m_config.springDamping);
    const SpringParams pressParams = SpringParams::FromResponse(0.10f, 1.0f);
    const SpringParams shiftParams = SpringParams::FromResponse(0.18f, 0.88f);
    const SpringParams fadeParams = SpringParams::FromResponse(0.16f, 0.95f);

    std::vector<DockSlotInput> inputs(n);
    constexpr float kBouncePeriod = 0.62f;

    for (size_t i = 0; i < n; ++i) {
        auto& item = *m_items[i];
        if (item.kind == DockSlotKind::Separator) {
            inputs[i].kind = DockSlotKind::Separator;
            continue;
        }

        item.scale.target = targets[i];
        animating |= item.scale.Step(dt, scaleParams, 0.0005f);

        item.pressDim.target =
            (m_dragPhase != DragPhase::Active && static_cast<int>(i) == m_pressedIndex) ? 0.68f : 1.0f;
        animating |= item.pressDim.Step(dt, pressParams, 0.002f);

        item.appearance.target = 1.0f;
        animating |= item.appearance.Step(dt, shiftParams, 0.001f);

        item.indicatorOpacity.target = item.running ? 1.0f : 0.0f;
        animating |= item.indicatorOpacity.Step(dt, fadeParams, 0.003f);

        BounceSample bounce{};
        if (item.bouncesRemaining > 0) {
            if (item.bounceElapsed < 0.0f) item.bounceElapsed = 0.0f;
            item.bounceElapsed += dt;
            if (item.bounceElapsed >= kBouncePeriod) {
                item.bounceElapsed -= kBouncePeriod;
                --item.bouncesRemaining;
            }
            if (item.bouncesRemaining > 0) {
                const float maxJump = std::max(18.0f, m_config.iconSize * 0.52f);
                bounce = DockLayout::SampleBounce(item.bounceElapsed, maxJump, kBouncePeriod);
                animating = true;
            } else {
                item.bounceElapsed = -1.0f;
            }
        }

        inputs[i].kind = item.kind;
        inputs[i].scale = std::max(0.5f, item.scale.value);
        inputs[i].appearance = item.appearance.value;
        inputs[i].shiftX = item.shiftX.value;
        inputs[i].jumpOffset = bounce.jumpY;
        inputs[i].squashX = bounce.scaleX;
        inputs[i].squashY = bounce.scaleY;
    }

    const bool gapActive = (m_dragPhase == DragPhase::Active) || (m_extDropActive && !m_extDropOverTrash);
    if (gapActive || m_insertGapWidth.value > 0.05f) {
        if (!gapActive) m_insertGapWidth.target = 0.0f;
        animating |= m_insertGapWidth.Step(dt, shiftParams, 0.05f);
    }
    if (m_dragPhase == DragPhase::Active) {
        animating |= m_dragOpacity.Step(dt, fadeParams, 0.004f);
        if (m_draggedItem) animating |= m_draggedItem->scale.Step(dt, scaleParams, 0.0005f);
    }

    const int gapSlot = (m_insertGapWidth.value > 0.05f) ? m_insertGapSlot : -1;
    const float gapWidth = (gapSlot >= 0) ? m_insertGapWidth.value : 0.0f;

    m_layout = DockLayout::Compute(inputs, m_containerDipW, m_containerDipH, m_config, gapSlot, gapWidth);
    bool shiftChanged = false;
    const bool allowJumpSpring = m_layoutStructureChanged;
    m_layoutStructureChanged = false;
    for (size_t i = 0; i < n && i < m_layout.items.size(); ++i) {
        auto& item = *m_items[i];
        const float newBase = m_layout.items[i].baseX;
        if (allowJumpSpring && item.hasPrevLayoutX) {
            const float jump = item.prevLayoutX - newBase;
            if (std::fabs(jump) > 14.0f) {
                item.shiftX.value += jump;
                shiftChanged = true;
            }
        }
        item.prevLayoutX = newBase;
        item.hasPrevLayoutX = true;

        animating |= item.shiftX.Step(dt, shiftParams, 0.05f);
        inputs[i].shiftX = item.shiftX.value;
    }

    if (shiftChanged || n > 0) {
        m_layout = DockLayout::Compute(inputs, m_containerDipW, m_containerDipH, m_config, gapSlot, gapWidth);
    }

    ApplyLayout(m_layout);
    SyncInputWindowBounds(m_layout);

    // 3. 悬停气泡提示
    int hoverIdx = -1;
    if (insideIcons && !m_extDropActive) hoverIdx = DockLayout::HitTest(m_layout, m_pointerDipX, m_pointerDipY);

    if (m_config.enableTooltip && hoverIdx >= 0 && static_cast<size_t>(hoverIdx) < m_items.size() &&
        static_cast<size_t>(hoverIdx) < m_layout.items.size()) {
        const auto& item = *m_items[hoverIdx];
        const auto& lay = m_layout.items[hoverIdx];
        m_tooltip.SetTarget(true, item.config.name, lay.centerX, lay.y, m_containerDipW,
                            m_config.tooltipDelayMs);
    } else {
        m_tooltip.SetTarget(false, L"", 0.0f, 0.0f, m_containerDipW, m_config.tooltipDelayMs);
    }

    animating |= m_tooltip.Step(dt);
    animating |= m_effects.Step(dt);
    // Z 序跟随显隐状态：只在状态翻转时真正动窗口（SetSummoned 内部去重）。
    SyncZOrderState();
    return animating;
}

void DockWindow::ApplyLayout(const DockLayoutResult& layout) {
    const float hideDistPx =
        (m_config.iconSize + m_config.paddingY * 2.0f + m_config.bottomMargin + 22.0f) * m_dpiScale;
    const float hideVal = m_hideProgress.value * hideDistPx;
    if (layout.orientation == DockOrientation::Bottom) {
        m_dockStage.Offset({0.0f, hideVal, 0.0f});
    } else if (layout.orientation == DockOrientation::Left) {
        m_dockStage.Offset({-hideVal, 0.0f, 0.0f});
    } else {
        m_dockStage.Offset({hideVal, 0.0f, 0.0f});
    }

    const float pxLeft = std::round(layout.plateX * m_dpiScale);
    const float pxTop = std::round(layout.plateY * m_dpiScale);
    const float pxRight = std::round((layout.plateX + layout.plateWidth) * m_dpiScale);
    const float pxBottom = std::round((layout.plateY + layout.plateHeight) * m_dpiScale);
    m_plate.SetBounds(pxLeft, pxTop, std::max(1.0f, pxRight - pxLeft), std::max(1.0f, pxBottom - pxTop));

    const float indHalfWPx = 0.5f * m_effects.IndicatorWidthDip() * m_dpiScale;
    const float indHalfHPx = 0.5f * m_effects.IndicatorHeightDip() * m_dpiScale;
    const bool indHidden = m_effects.IsIndicatorHidden();

    for (size_t i = 0; i < m_items.size() && i < layout.items.size(); ++i) {
        auto& item = *m_items[i];
        const auto& l = layout.items[i];
        item.visual.Offset({l.x * m_dpiScale, l.y * m_dpiScale, 0.0f});
        item.visual.Size({std::max(1.0f, l.width * m_dpiScale), std::max(1.0f, l.height * m_dpiScale)});

        if (item.kind == DockSlotKind::Separator) {
            item.visual.Opacity(1.0f);
        } else {
            item.visual.Opacity(item.pressDim.value);
            const bool showInd = !indHidden && (item.indicatorOpacity.value > 0.01f);
            item.indicatorVisual.IsVisible(showInd);
            if (showInd) {
                item.indicatorVisual.Opacity(mathx::Clamp(item.indicatorOpacity.value, 0.0f, 1.0f));
                item.indicatorVisual.Offset(
                    {l.indicatorX * m_dpiScale - indHalfWPx, l.indicatorY * m_dpiScale - indHalfHPx, 0.0f});
            }
        }
    }

    if (m_dragPhase == DragPhase::Active && m_draggedItem) {
        const float drawW = m_config.iconSize * m_draggedItem->scale.value;
        const float drawH = m_config.iconSize * m_draggedItem->scale.value;
        m_dragDrawWidthDip = drawW;
        m_dragDrawHeightDip = drawH;
        m_dragDrawSizeDip = drawH;
        m_draggedItem->visual.Size({drawW * m_dpiScale, drawH * m_dpiScale});
        m_draggedItem->visual.Offset({(m_dragCurCenterDipX - drawW * 0.5f) * m_dpiScale,
                                      (m_dragCurCenterDipY - drawH * 0.5f) * m_dpiScale, 0.0f});
        m_draggedItem->visual.Opacity(mathx::Clamp(m_dragOpacity.value, 0.0f, 1.0f));
    }
}

void DockWindow::SyncInputWindowBounds(const DockLayoutResult& layout) {
    LONG left = m_windowLeftPx + static_cast<LONG>(std::floor(layout.interactiveLeft * m_dpiScale));
    LONG top = m_windowTopPx + static_cast<LONG>(std::floor(layout.interactiveTop * m_dpiScale));
    LONG right = m_windowLeftPx + static_cast<LONG>(std::ceil(layout.interactiveRight * m_dpiScale));
    LONG bottom = m_windowTopPx + static_cast<LONG>(std::ceil(layout.interactiveBottom * m_dpiScale));

    // 输入窗口收缩成 3px 触边条时用滞回：收缩 0.97 / 展开 0.90。
    // 单阈值（旧实现的 0.80）会让窗口在弹簧震动时反复伸缩，每次伸缩都可能
    // 触发一次 enter/leave，是「一直闪跳」的第二个来源。
    if (m_inputBandShrunk) {
        if (m_hideProgress.value < 0.90f) m_inputBandShrunk = false;
    } else if (m_hideProgress.value > 0.97f && !m_revealActive) {
        m_inputBandShrunk = true;
    }

    if (m_inputBandShrunk && !m_revealActive) {
        // 隐藏状态下只留 3px 触边唤醒条。
        if (layout.orientation == DockOrientation::Bottom) {
            top = m_monitorBottomPx - 3;
            bottom = m_monitorBottomPx;
        } else if (layout.orientation == DockOrientation::Left) {
            left = m_monitorLeftPx;
            right = m_monitorLeftPx + 3;
        } else {
            left = m_monitorRightPx - 3;
            right = m_monitorRightPx;
        }
    }

    if (left == m_lastInputRectPx.left && top == m_lastInputRectPx.top && right == m_lastInputRectPx.right &&
        bottom == m_lastInputRectPx.bottom) {
        return;
    }
    m_lastInputRectPx = {left, top, right, bottom};
    // 不改 Z 序（nullptr）：Z 序统一由 DockZOrder 管理，这里只改位置尺寸。
    SetWindowPos(m_inputHwnd, nullptr, left, top, std::max<LONG>(1, right - left),
                 std::max<LONG>(1, bottom - top), SWP_NOACTIVATE);
}

void DockWindow::ApplyTheme(const Theme& theme) {
    m_theme = theme;
    m_plate.ApplyTheme(m_theme.WithGlassOpacity(m_config.glassOpacity));
    m_effects.ApplyTheme(m_theme);
    m_tooltip.ApplyTheme(m_theme);
    for (auto& item : m_items) {
        if (item->kind == DockSlotKind::Separator && item->separatorBrush) {
            item->separatorBrush.Color(m_theme.separator.ToWinRT());
        }
    }
    Wake();
}

void DockWindow::Wake() {
    if (m_onWake) m_onWake();
}

void DockWindow::CreateTrayIcon() {
    m_trayIcon.cbSize = sizeof(m_trayIcon);
    m_trayIcon.hWnd = m_renderHwnd;
    m_trayIcon.uID = kTrayId;
    m_trayIcon.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    m_trayIcon.uCallbackMessage = kTrayMessage;
    m_trayIcon.hIcon = static_cast<HICON>(LoadImageW(m_hInst, MAKEINTRESOURCEW(IDI_APPICON), IMAGE_ICON,
                                                    GetSystemMetrics(SM_CXSMICON),
                                                    GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR));
    if (!m_trayIcon.hIcon) m_trayIcon.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wcscpy_s(m_trayIcon.szTip, L"MacDock Lite - 右键打开 Dock 菜单");
    m_trayAdded = Shell_NotifyIconW(NIM_ADD, &m_trayIcon) != FALSE;
}

void DockWindow::ShowTrayBalloon(const wchar_t* title, const wchar_t* text) {
    if (!m_trayAdded || !title || !text) return;
    m_trayIcon.uFlags = NIF_INFO;
    m_trayIcon.dwInfoFlags = NIIF_WARNING;
    wcsncpy_s(m_trayIcon.szInfoTitle, ARRAYSIZE(m_trayIcon.szInfoTitle), title, _TRUNCATE);
    wcsncpy_s(m_trayIcon.szInfo, ARRAYSIZE(m_trayIcon.szInfo), text, _TRUNCATE);
    Shell_NotifyIconW(NIM_MODIFY, &m_trayIcon);
    // 复原，避免影响后续 NIM_MODIFY 的语义。
    m_trayIcon.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    m_trayIcon.dwInfoFlags = NIIF_NONE;
    m_trayIcon.szInfoTitle[0] = L'\0';
    m_trayIcon.szInfo[0] = L'\0';
}

void DockWindow::RemoveTrayIcon() {
    if (m_trayAdded) {
        Shell_NotifyIconW(NIM_DELETE, &m_trayIcon);
        if (m_trayIcon.hIcon) DestroyIcon(m_trayIcon.hIcon);
        m_trayIcon.hIcon = nullptr;
        m_trayAdded = false;
    }
}

LRESULT CALLBACK DockWindow::RenderWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    DockWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<DockWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<DockWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    return self ? self->HandleRenderMessage(hwnd, msg, wParam, lParam)
                : DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT CALLBACK DockWindow::InputWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    DockWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<DockWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<DockWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    return self ? self->HandleInputMessage(hwnd, msg, wParam, lParam)
                : DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT DockWindow::HandleRenderMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == m_taskbar.TaskbarCreatedMessage() && msg != 0) {
        // explorer 崩溃风暴看门狗：60 秒内重启 3 次就先把自己动过的东西全部还原。
        // 宁可少个功能，也不能让桌面反复黑闪。
        const ULONGLONG now = GetTickCount64();
        m_explorerStrikes = (m_lastExplorerRestartTick != 0 && now - m_lastExplorerRestartTick < 60000ULL)
                                ? m_explorerStrikes + 1
                                : 1;
        m_lastExplorerRestartTick = now;
        if (m_explorerStrikes >= 3 && !m_explorerPanic) {
            m_explorerPanic = true;
            LOG(L"DockWindow: [看门狗] explorer 在 60 秒内重启 %d 次，判定为崩溃风暴，"
                L"立即还原任务栏并停用桌面图标开关",
                m_explorerStrikes);
            m_taskbar.RestoreAll();
            m_desktopTap.Stop();
            m_config.hideDesktopIcons = false;
            m_config.taskbarTransparent = false;
            m_config.Save();
            if (m_config.doubleClickDesktopToggles) {
                m_config.doubleClickDesktopToggles = false;
                m_config.Save();
            }
            ShowTrayBalloon(L"检测到资源管理器反复重启",
                            L"已自动还原任务栏外观、关闭桌面图标监听。若仍反复重启，"
                            L"说明与 Dock 无关，请检查系统或第三方安全软件。");
        }
        m_taskbar.HandleTaskbarCreated();
        RemoveTrayIcon();
        CreateTrayIcon();
        // 任务栏重建后先判熔断：60 秒内重启 2 次说明任务栏被反复打崩，
        // 立刻停止着色并把开关写回配置（宁可没有透明，也不能黑闪）。
        if (m_taskbarAppearance.NoteExplorerRestart()) {
            if (m_config.taskbarTransparent) {
                m_config.taskbarTransparent = false;
                m_config.Save();
            }
            ShowTrayBalloon(L"任务栏透明已自动停用",
                            L"检测到资源管理器在 60 秒内反复重启，说明当前系统不接受任务栏着色。"
                            L"已停止着色并关闭开关，Dock 其他功能不受影响。");
        }
        m_taskbarAppearance.OnTaskbarCreated();
        return 0;
    }
    if (msg == DockZOrder::Message) {
        m_zorder.Place();
        return 0;
    }

    switch (msg) {
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
        case WM_DPICHANGED:
        case WM_DISPLAYCHANGE:
            UpdateMonitorMetrics(m_monitor);
            RebuildPlate();
            RebuildVisuals();
            ApplyTaskbarMode();
            SyncRunningApps();
            Wake();
            return 0;
        case WM_SETTINGCHANGE:
            ApplyTheme(Theme::Detect());
            return 0;
        case WM_HOTKEY:
            if (wParam == kHotkeyIdBase) {
                // 快捷键呼出 Dock：进入「等待鼠标」阶段，hotkeyShowSeconds 内鼠标到达即由鼠标接管。
                m_hotkeyRevealActive = true;
                m_hotkeyRevealEngaged = false;
                m_hotkeyRevealLeaveSec = 0.0f;
                m_hotkeyRevealTimer = std::max(1.0f, m_config.hotkeyShowSeconds);
                Wake();
                return 0;
            }
            break;
        case kRecycleMessage:
            m_recycleBin.HandleNotify(wParam, lParam);
            return 0;
        case kDesktopDoubleClickMessage:
            HandleDesktopDoubleClick(static_cast<int>(wParam), static_cast<int>(lParam));
            return 0;
        case kRecycleQueryDone:
            m_recycleBin.SetHasItems(wParam != 0);
            RefreshTrashIcon(wParam != 0);
            return 0;
        case kWindowEventMessage:
            SetTimer(hwnd, kTimerWindowSync, 45, nullptr);
            return 0;
        case WM_TIMER:
            if (wParam == kTimerWindowSync) {
                KillTimer(hwnd, kTimerWindowSync);
                m_windowTracker.Refresh();
                SyncRunningApps();
                CheckOcclusion();
            } else if (wParam == kTimerOcclusion) {
                CheckOcclusion();
                m_taskbar.EnforceHidden();
                CheckMultiMonitorFollow();
                // 任务栏透明低频补偿（4 秒一次，避免高频发未文档化消息）。
                m_zTickAccum += 0.26f;
                m_taskbarAppearance.Tick(0.26f);
            } else if (wParam == kTimerEdgeProbe) {
                ProbeEdge();
                // 定时器不受动画状态影响，用它保证「按下期间被推迟的 Z 序摆放」
                // 在松手后 90ms 内一定落地（空闲时渲染循环是阻塞的，Step 不会跑）。
                m_zorder.Tick();
            } else if (wParam == kTimerZFallback) {
                m_zorder.Place();
            }
            return 0;
        case kTrayMessage:
            if (LOWORD(lParam) == WM_RBUTTONUP || LOWORD(lParam) == WM_CONTEXTMENU) {
                POINT pt{};
                GetCursorPos(&pt);
                ShowGlobalContextMenu(pt.x, pt.y);
            }
            return 0;
        case WM_ENDSESSION:
            if (wParam) m_taskbar.RestoreAll();
            return 0;
        case WM_DESTROY:
            LOG(L"[Render] WM_DESTROY received");
            KillTimer(hwnd, kTimerWindowSync);
            KillTimer(hwnd, kTimerOcclusion);
            KillTimer(hwnd, kTimerEdgeProbe);
            m_zorder.Stop();
            m_windowTracker.Stop();
            m_recycleBin.Unregister();
            m_desktopTap.Stop();
            m_taskbar.RestoreAll();
            m_taskbarAppearance.Restore();
            RemoveTrayIcon();
            PostQuitMessage(0);
            return 0;
        default:
            if (msg == TaskbarController::AppBarCallbackMessage()) {
                m_taskbar.HandleAppBarCallback(wParam, lParam);
                return 0;
            }
            break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT DockWindow::HandleInputMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;

        case WM_MOUSEMOVE: {
            if (!m_trackingLeave && m_dragPhase != DragPhase::Active) {
                TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
                TrackMouseEvent(&tme);
                m_trackingLeave = true;
            }
            POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            ClientToScreen(hwnd, &pt);
            m_pointerDipX = static_cast<float>(pt.x - m_windowLeftPx) / m_dpiScale;
            m_pointerDipY = static_cast<float>(pt.y - m_windowTopPx) / m_dpiScale;
            m_pointerInside = true;

            if (m_occludedHide && !m_revealActive && !m_fullscreenActive) m_revealPending = true;

            if (m_dragPhase == DragPhase::Pending && m_pressedIndex >= 0 &&
                static_cast<size_t>(m_pressedIndex) < m_items.size() &&
                IsDraggableKind(m_items[m_pressedIndex]->kind)) {
                const float dx = m_pointerDipX - m_dragStartDipX;
                const float dy = m_pointerDipY - m_dragStartDipY;
                if (dx * dx + dy * dy >= 36.0f) {
                    BeginDragFrom(static_cast<size_t>(m_pressedIndex), m_pointerDipX, m_pointerDipY);
                }
            } else if (m_dragPhase == DragPhase::Active) {
                UpdateDrag(m_pointerDipX, m_pointerDipY);
            }

            Wake();
            return 0;
        }

        case WM_MOUSELEAVE:
            m_trackingLeave = false;
            m_revealPending = false;
            m_revealHoldSec = 0.0f;
            if (m_dragPhase != DragPhase::Active) {
                m_pointerInside = false;
                m_pressedIndex = -1;
            }
            Wake();
            return 0;

        case WM_LBUTTONDOWN: {
            m_contextMenu.Hide();
            SetCapture(hwnd);
            POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            ClientToScreen(hwnd, &pt);
            const float dipX = static_cast<float>(pt.x - m_windowLeftPx) / m_dpiScale;
            const float dipY = static_cast<float>(pt.y - m_windowTopPx) / m_dpiScale;
            m_pressedIndex = DockLayout::HitTest(m_layout, dipX, dipY);
            if (m_pressedIndex >= 0) {
                m_dragPhase = DragPhase::Pending;
                m_dragStartDipX = dipX;
                m_dragStartDipY = dipY;
            }
            Wake();
            return 0;
        }

        case WM_LBUTTONUP: {
            const DragPhase phase = m_dragPhase;
            const int pressedIdx = m_pressedIndex;
            m_releasingCapture = true;
            if (GetCapture() == hwnd) ReleaseCapture();
            m_releasingCapture = false;

            POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            ClientToScreen(hwnd, &pt);
            const float dipX = static_cast<float>(pt.x - m_windowLeftPx) / m_dpiScale;
            const float dipY = static_cast<float>(pt.y - m_windowTopPx) / m_dpiScale;

            if (phase == DragPhase::Active) {
                FinishDrag(true);
                m_pointerDipX = dipX;
                m_pointerDipY = dipY;
                m_pointerInside = (dipX >= m_layout.interactiveLeft && dipX <= m_layout.interactiveRight &&
                                   dipY >= m_layout.interactiveTop && dipY <= m_layout.interactiveBottom);
                m_trackingLeave = false;
            } else {
                const int hit = DockLayout::HitTest(m_layout, dipX, dipY);
                if (pressedIdx >= 0 && pressedIdx == hit && static_cast<size_t>(hit) < m_items.size()) {
                    auto& item = *m_items[hit];

                    // 启动台/控制中心打开时点击 Dock 上其它图标：先收掉浮层（Dock 窗口 NOACTIVATE 不会触发失活）。
                    if (item.kind != DockSlotKind::Launchpad && m_launchpad.IsVisible()) m_launchpad.Hide();
                    if (item.kind != DockSlotKind::ControlCenter && m_controlCenter.IsVisible()) {
                        m_controlCenter.Hide();
                    }

                    if (item.kind == DockSlotKind::Launchpad) {
                        ToggleLaunchpad();
                    } else if (item.kind == DockSlotKind::ControlCenter) {
                        ShowControlCenter();
                    } else if (item.kind == DockSlotKind::Settings) {
                        // 打开 Dock 设置菜单（锚定在该图标正上方）
                        if (static_cast<size_t>(hit) < m_layout.items.size()) {
                            const auto& l = m_layout.items[hit];
                            const int ax = m_windowLeftPx + static_cast<int>(std::lround(l.centerX * m_dpiScale));
                            const int ay = m_windowTopPx + static_cast<int>(std::lround(l.y * m_dpiScale));
                            ShowGlobalContextMenu(ax, ay);
                        }
                    } else if (item.kind == DockSlotKind::ShowDesktop) {
                        ToggleDesktopIcons();
                    } else if (item.kind == DockSlotKind::Trash) {
                        Launcher::Launch(L"shell:RecycleBinFolder");
                    } else if (!item.windows.empty()) {
                        std::vector<HWND> hwnds;
                        for (const auto& w : item.windows) {
                            if (w.hwnd && IsWindow(w.hwnd)) hwnds.push_back(w.hwnd);
                        }
                        if (hwnds.size() == 1 && hwnds[0] == GetForegroundWindow() && !IsIconic(hwnds[0])) {
                            Launcher::MinimizeWindow(hwnds[0]);
                        } else if (HWND minimized = Launcher::ActivateOrToggleApp(hwnds)) {
                            if (m_config.enableBounce) {
                                item.bouncesRemaining = 1;
                                item.bounceElapsed = 0.0f;
                            }
                            (void)minimized;
                        }
                    } else if (IsExistingDirectoryPath(item.config.target)) {
                        Launcher::Launch(Str::ExpandEnv(item.config.target));
                        if (m_config.enableBounce) {
                            item.bouncesRemaining = 2;
                            item.bounceElapsed = 0.0f;
                        }
                    } else if (Launcher::Launch(item.config.target, item.config.args)) {
                        if (m_config.enableBounce) {
                            item.bouncesRemaining = 4;
                            item.bounceElapsed = 0.0f;
                        }
                    }
                }
            }
            m_dragPhase = DragPhase::None;
            m_pressedIndex = -1;
            Wake();
            return 0;
        }

        case WM_CAPTURECHANGED:
            if (m_releasingCapture) return 0;
            m_rightButtonDown = false;
            if (m_dragPhase == DragPhase::Active) {
                CancelDrag();
                Wake();
            } else {
                m_dragPhase = DragPhase::None;
                m_pressedIndex = -1;
            }
            return 0;

        case WM_RBUTTONDOWN: {
            m_contextMenu.Hide();
            SetCapture(hwnd);
            POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            ClientToScreen(hwnd, &pt);
            m_rightButtonDown = true;
            m_rightStartDipX = static_cast<float>(pt.x - m_windowLeftPx) / m_dpiScale;
            m_rightStartDipY = static_cast<float>(pt.y - m_windowTopPx) / m_dpiScale;
            Wake();
            return 0;
        }

        case WM_RBUTTONUP: {
            const bool wasRightDown = m_rightButtonDown;
            m_rightButtonDown = false;
            m_releasingCapture = true;
            if (GetCapture() == hwnd) ReleaseCapture();
            m_releasingCapture = false;

            if (wasRightDown && m_dragPhase == DragPhase::None) {
                POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
                ClientToScreen(hwnd, &pt);
                const float dipX = static_cast<float>(pt.x - m_windowLeftPx) / m_dpiScale;
                const float dipY = static_cast<float>(pt.y - m_windowTopPx) / m_dpiScale;
                const int hit = DockLayout::HitTest(m_layout, dipX, dipY);
                if (hit >= 0 && static_cast<size_t>(hit) < m_items.size() &&
                    static_cast<size_t>(hit) < m_layout.items.size()) {
                    const auto& l = m_layout.items[hit];
                    const int anchorX = m_windowLeftPx + static_cast<int>(std::lround(l.centerX * m_dpiScale));
                    const int anchorY = m_windowTopPx + static_cast<int>(std::lround(l.y * m_dpiScale));
                    ShowItemContextMenu(static_cast<size_t>(hit), anchorX, anchorY);
                } else {
                    ShowGlobalContextMenu(pt.x, pt.y);
                }
            }
            return 0;
        }
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}
