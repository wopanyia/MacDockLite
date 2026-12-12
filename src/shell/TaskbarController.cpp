#include "pch.h"

#include "core/Log.h"
#include "shell/TaskbarController.h"

// ═══════════════════════════════════════════════════════════════════════════
// 安全隐藏原生任务栏
//
// 历史教训（v1.0.21 ~ v1.0.26，explorer.exe 4 小时崩 800+ 次、整屏黑闪）：
//   ❌ EnableWindow(Shell_TrayWnd, FALSE)  —— 把 shell 窗口置为禁用态，explorer 的
//      输入路由 / 激活逻辑随即在 ucrtbase 里 __fastfail（0xC0000409）。
//   ❌ SetWindowPos(..., HWND_BOTTOM, SWP_HIDEWINDOW) —— 对已注册为 AppBar 的窗口
//      强行改 z 序，appbar 重排时同样会崩。
//   ❌ SHAppBarMessage(ABM_SETSTATE, ABS_AUTOHIDE) —— 会把用户的「自动隐藏任务栏」
//      永久写进注册表，且触发全系统 appbar 重排，恢复成本高。
//   ❌ SetWinEventHook(EVENT_OBJECT_SHOW/LOCATIONCHANGE) 里同步再隐藏 —— 与 explorer
//      的自愈逻辑互相打架，形成「越隐藏越崩」的循环。
//
// 现在改为 Lume Desktop 的做法（线上产品验证过）：
//   WS_EX_LAYERED | WS_EX_TRANSPARENT + SetLayeredWindowAttributes(alpha=0)
//   + ShowWindowAsync(SW_HIDE)
// 不碰 enable 状态、不改 z 序、不改系统设置，explorer 完全按自己的节奏走。
// 窗口上打一个标记属性，进程崩溃后下次启动能把自己留下的「透明残留」修回来。
// ═══════════════════════════════════════════════════════════════════════════

namespace {

constexpr wchar_t kGuardClass[] = L"MacDockTaskbarGuard";
constexpr wchar_t kHiddenMark[] = L"MacDock.Taskbar.Hidden.v1";

std::atomic<bool> g_taskbarHidden{false};

struct HiddenRecord {
    HWND hwnd = nullptr;
    DWORD pid = 0;
    LONG_PTR exStyle = 0;
    bool visible = true;
    bool layered = false;
    COLORREF colorKey = 0;
    BYTE alpha = 255;
    DWORD layeredFlags = 0;
};

// 单线程（UI 线程）访问，无需加锁；异常恢复路径也读它。
std::vector<HiddenRecord> g_records;

bool IsSystemTaskbarClass(HWND hwnd) {
    if (!hwnd) return false;
    wchar_t cls[64]{};
    if (GetClassNameW(hwnd, cls, ARRAYSIZE(cls)) == 0) return false;
    return wcscmp(cls, L"Shell_TrayWnd") == 0 || wcscmp(cls, L"Shell_SecondaryTrayWnd") == 0;
}

bool OwnedByExplorer(HWND hwnd, DWORD* pidOut = nullptr) {
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pidOut) *pidOut = pid;
    if (!pid || pid == GetCurrentProcessId()) return false;
    return true;
}

bool LooksHidden(HWND hwnd) {
    if (!IsWindow(hwnd)) return false;
    const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if ((style & (WS_EX_LAYERED | WS_EX_TRANSPARENT)) != (WS_EX_LAYERED | WS_EX_TRANSPARENT)) return false;
    COLORREF key = 0;
    BYTE alpha = 255;
    DWORD flags = 0;
    return GetLayeredWindowAttributes(hwnd, &key, &alpha, &flags) != FALSE && (flags & LWA_ALPHA) && alpha == 0;
}

bool SetExStyle(HWND hwnd, LONG_PTR style) {
    SetLastError(ERROR_SUCCESS);
    return SetWindowLongPtrW(hwnd, GWL_EXSTYLE, style) != 0 || GetLastError() == ERROR_SUCCESS;
}

bool CaptureOriginal(HWND hwnd) {
    for (const auto& record : g_records) {
        if (record.hwnd == hwnd) return true;
    }
    if (!IsWindow(hwnd) || !IsSystemTaskbarClass(hwnd)) return false;

    HiddenRecord record;
    record.hwnd = hwnd;
    if (!OwnedByExplorer(hwnd, &record.pid)) return false;
    record.exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    record.visible = IsWindowVisible(hwnd) != FALSE;

    if (GetPropW(hwnd, kHiddenMark) && LooksHidden(hwnd)) {
        // 上次运行（可能是崩溃）留下的残留：绝不能把它当成"原始状态"记下来，
        // 否则恢复时会把任务栏永久留在不可见状态。
        record.exStyle &= ~static_cast<LONG_PTR>(WS_EX_LAYERED | WS_EX_TRANSPARENT);
        record.visible = true;
    } else if (record.exStyle & WS_EX_LAYERED) {
        COLORREF key = 0;
        BYTE alpha = 255;
        DWORD flags = 0;
        if (GetLayeredWindowAttributes(hwnd, &key, &alpha, &flags)) {
            record.layered = true;
            record.colorKey = key;
            record.alpha = alpha;
            record.layeredFlags = flags;
        }
    }
    g_records.push_back(record);
    return true;
}

// 只做两件事：置为透明（视觉上消失）+ 异步隐藏。不 disable、不改 z 序。
bool HideOne(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd) || !IsSystemTaskbarClass(hwnd)) return false;
    if (!CaptureOriginal(hwnd)) return false;

    if (!GetPropW(hwnd, kHiddenMark)) SetPropW(hwnd, kHiddenMark, reinterpret_cast<HANDLE>(1));

    const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    const LONG_PTR wanted = style | WS_EX_LAYERED | WS_EX_TRANSPARENT;
    if (style != wanted && !SetExStyle(hwnd, wanted)) return false;

    COLORREF key = 0;
    BYTE alpha = 255;
    DWORD flags = 0;
    if (!GetLayeredWindowAttributes(hwnd, &key, &alpha, &flags) || alpha != 0 || flags != LWA_ALPHA) {
        if (!SetLayeredWindowAttributes(hwnd, 0, 0, LWA_ALPHA)) return false;
    }
    if (!LooksHidden(hwnd)) return false;

    // 已经是隐藏态就不再重复发 ShowWindow，避免和 explorer 抢窗口状态。
    if (IsWindowVisible(hwnd)) {
        ShowWindowAsync(hwnd, SW_HIDE);
    }
    return true;
}

bool RestoreOne(const HiddenRecord& record) {
    HWND hwnd = record.hwnd;
    if (!hwnd || !IsWindow(hwnd)) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != record.pid) return false;  // 句柄被复用到了别的进程，别乱动

    constexpr LONG_PTR mask = WS_EX_LAYERED | WS_EX_TRANSPARENT;
    const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if (!SetExStyle(hwnd, (style & ~mask) | (record.exStyle & mask))) return false;

    if (record.layered) {
        SetLayeredWindowAttributes(hwnd, record.colorKey, record.alpha, record.layeredFlags);
    }
    RemovePropW(hwnd, kHiddenMark);
    ShowWindowAsync(hwnd, record.visible ? SW_SHOWNA : SW_HIDE);
    RedrawWindow(hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_FRAME);
    return true;
}

void RestoreAllHidden() {
    for (const auto& record : g_records) RestoreOne(record);
    g_records.clear();
}

// 上次运行崩溃后遗留的隐藏窗口：把它们还原成「可见 + 无 layered」。
// 只在启动时做一次，且仅处理带我们标记的窗口，绝不碰别的工具隐藏的任务栏。
int RepairOrphans() {
    struct State {
        int repaired = 0;
    } state;

    EnumWindows(
        [](HWND hwnd, LPARAM data) -> BOOL {
            if (!IsSystemTaskbarClass(hwnd) || !GetPropW(hwnd, kHiddenMark) || !LooksHidden(hwnd)) {
                return TRUE;
            }
            const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
            SetWindowLongPtrW(hwnd, GWL_EXSTYLE,
                              style & ~static_cast<LONG_PTR>(WS_EX_LAYERED | WS_EX_TRANSPARENT));
            RemovePropW(hwnd, kHiddenMark);
            ShowWindowAsync(hwnd, SW_SHOWNA);
            RedrawWindow(hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_FRAME);
            ++reinterpret_cast<State*>(data)->repaired;
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&state));
    return state.repaired;
}

}  // namespace

TaskbarController::~TaskbarController() {
    RestoreAll();
    if (m_guardHwnd) {
        DestroyWindow(m_guardHwnd);
        m_guardHwnd = nullptr;
    }
}

void TaskbarController::EmergencyRestoreTaskbar() {
    RestoreAllHidden();
    g_taskbarHidden.store(false);
}

void TaskbarController::Initialize(HINSTANCE hInst, HWND dockInputHwnd) {
    m_hInst = hInst;
    m_dockInputHwnd = dockInputHwnd;

    const int repaired = RepairOrphans();
    if (repaired > 0) {
        LOG(L"TaskbarController: 修复上次遗留的隐藏任务栏 %d 个", repaired);
    }

    if (m_guardHwnd || !hInst) return;

    // 底部 3px 隐形护盾：吞掉鼠标触底，避免 explorer 的边缘热区把任务栏弹起来。
    // 它只是一个空窗口，不参与任务栏自身的状态。
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpfnWndProc = &TaskbarController::GuardWndProc;
    wc.lpszClassName = kGuardClass;
    RegisterClassExW(&wc);

    m_guardHwnd = CreateWindowExW(
        WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE, kGuardClass,
        L"MacDockTaskbarGuard", WS_POPUP, 0, 0, 100, 3, nullptr, nullptr, hInst, nullptr);
}

void TaskbarController::Apply(TaskbarMode mode, HWND ownerHwnd, HMONITOR monitor, int reserveExtentPx,
                              UINT edge) {
    m_ownerHwnd = ownerHwnd;
    m_monitor = monitor;
    m_reserveExtentPx = std::max(32, reserveExtentPx);
    m_edge = edge;

    if (m_mode != mode) {
        if (m_appBarRegistered) UnregisterAppBar();
        if (m_hiddenByUs) SetSystemTaskbarsVisible(true);
        m_mode = mode;
    }

    switch (m_mode) {
        case TaskbarMode::Keep:
            UpdateEdgeGuard();
            break;
        case TaskbarMode::Hide:
            SetSystemTaskbarsVisible(false);
            UpdateEdgeGuard();
            break;
        case TaskbarMode::AppBar:
            UpdateEdgeGuard();
            RegisterAppBar();
            break;
    }
}

void TaskbarController::EnforceHidden() {
    if (!m_hiddenByUs) return;

    // 节流：explorer 自己有自愈节奏，我们只在它真的又冒出来时轻推一下，
    // 绝不在每个定时器 tick 上都去抢窗口状态（那正是旧版的崩溃诱因）。
    const ULONGLONG now = GetTickCount64();
    if (m_lastEnforceTick != 0 && now - m_lastEnforceTick < 1200) return;
    m_lastEnforceTick = now;

    if (HWND primary = FindWindowW(L"Shell_TrayWnd", nullptr)) {
        if (!LooksHidden(primary) || IsWindowVisible(primary)) HideOne(primary);
    }
    HWND secondary = nullptr;
    while ((secondary = FindWindowExW(nullptr, secondary, L"Shell_SecondaryTrayWnd", nullptr)) != nullptr) {
        if (!LooksHidden(secondary) || IsWindowVisible(secondary)) HideOne(secondary);
    }
    UpdateEdgeGuard();
}

void TaskbarController::SetFullscreenPaused(bool fullscreen) {
    if (m_fullscreenPaused == fullscreen) return;
    m_fullscreenPaused = fullscreen;
    UpdateEdgeGuard();
}

void TaskbarController::SetSystemTaskbarTemporaryVisible(bool visible) {
    SetSystemTaskbarsVisible(visible);
    UpdateEdgeGuard();
}

void TaskbarController::RestoreAll() {
    if (m_appBarRegistered) UnregisterAppBar();
    if (m_hiddenByUs) SetSystemTaskbarsVisible(true);
    m_mode = TaskbarMode::Keep;
    UpdateEdgeGuard();
}

void TaskbarController::HandleTaskbarCreated() {
    LOG(L"TaskbarController: Explorer restarted, reapplying mode %d", static_cast<int>(m_mode));
    // 旧的窗口句柄全部失效，记录清掉，免得恢复时对着复用句柄乱来。
    g_records.clear();

    if (m_mode == TaskbarMode::Hide) {
        // 新任务栏刚起来，给它一点时间完成初始化再隐藏，避免和 explorer 抢节奏。
        m_lastEnforceTick = 0;
        SetSystemTaskbarsVisible(false);
        UpdateEdgeGuard();
    } else if (m_mode == TaskbarMode::AppBar) {
        m_appBarRegistered = false;
        RegisterAppBar();
    }
}

void TaskbarController::HandleAppBarCallback(WPARAM wParam, LPARAM) {
    if (wParam == ABN_POSCHANGED && m_appBarRegistered) {
        RegisterAppBar();
    }
}

void TaskbarController::SetSystemTaskbarsVisible(bool visible) {
    m_hiddenByUs = !visible;
    g_taskbarHidden.store(!visible);

    if (!visible) {
        if (HWND primary = FindWindowW(L"Shell_TrayWnd", nullptr)) HideOne(primary);
        HWND secondary = nullptr;
        while ((secondary = FindWindowExW(nullptr, secondary, L"Shell_SecondaryTrayWnd", nullptr)) != nullptr) {
            HideOne(secondary);
        }
        m_lastEnforceTick = GetTickCount64();
        LOG(L"TaskbarController: 原生任务栏已隐藏（layered + alpha=0），记录 %zu 个窗口",
            g_records.size());
    } else {
        RestoreAllHidden();
        LOG(L"TaskbarController: 原生任务栏已恢复显示");
    }
}

void TaskbarController::UpdateEdgeGuard() {
    if (!m_guardHwnd) return;
    if (!m_hiddenByUs || m_fullscreenPaused) {
        ShowWindow(m_guardHwnd, SW_HIDE);
        return;
    }

    HMONITOR mon = m_monitor ? m_monitor : MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(mon, &mi)) return;

    const int width = std::max(320, static_cast<int>(mi.rcMonitor.right - mi.rcMonitor.left));
    constexpr int kGuardHeight = 3;
    const HWND insertAfter = (m_dockInputHwnd && IsWindow(m_dockInputHwnd)) ? m_dockInputHwnd : HWND_TOPMOST;
    SetWindowPos(m_guardHwnd, insertAfter, mi.rcMonitor.left, mi.rcMonitor.bottom - kGuardHeight, width,
                 kGuardHeight, SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

void TaskbarController::RegisterAppBar() {
    if (!m_ownerHwnd || !m_monitor) return;

    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(m_monitor, &mi)) return;

    APPBARDATA abd{};
    abd.cbSize = sizeof(abd);
    abd.hWnd = m_ownerHwnd;
    abd.uCallbackMessage = AppBarCallbackMessage();

    if (!m_appBarRegistered) {
        if (SHAppBarMessage(ABM_NEW, &abd)) {
            m_appBarRegistered = true;
        } else {
            LOG(L"TaskbarController: ABM_NEW failed");
            return;
        }
    }

    abd.uEdge = m_edge;
    abd.rc = mi.rcMonitor;
    auto clampEdge = [&]() {
        if (m_edge == ABE_LEFT) {
            abd.rc.right = abd.rc.left + m_reserveExtentPx;
        } else if (m_edge == ABE_RIGHT) {
            abd.rc.left = abd.rc.right - m_reserveExtentPx;
        } else if (m_edge == ABE_TOP) {
            abd.rc.bottom = abd.rc.top + m_reserveExtentPx;
        } else {
            abd.rc.top = abd.rc.bottom - m_reserveExtentPx;
        }
    };
    clampEdge();
    SHAppBarMessage(ABM_QUERYPOS, &abd);
    clampEdge();
    SHAppBarMessage(ABM_SETPOS, &abd);
}

void TaskbarController::UnregisterAppBar() {
    if (!m_appBarRegistered || !m_ownerHwnd) return;
    APPBARDATA abd{};
    abd.cbSize = sizeof(abd);
    abd.hWnd = m_ownerHwnd;
    SHAppBarMessage(ABM_REMOVE, &abd);
    m_appBarRegistered = false;
}

LRESULT CALLBACK TaskbarController::GuardWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    if (msg == WM_MOUSEMOVE || msg == WM_LBUTTONDOWN || msg == WM_LBUTTONUP || msg == WM_RBUTTONUP) {
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}
