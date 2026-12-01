#include "pch.h"

#include "shell/FullscreenDetector.h"

namespace {

bool IsDesktopOrShellClass(HWND hwnd) {
    wchar_t cls[96]{};
    GetClassNameW(hwnd, cls, ARRAYSIZE(cls));
    if (wcsncmp(cls, L"MacDock", 7) == 0) return true;
    return wcscmp(cls, L"Progman") == 0 || wcscmp(cls, L"WorkerW") == 0 ||
           wcscmp(cls, L"Shell_TrayWnd") == 0 || wcscmp(cls, L"Shell_SecondaryTrayWnd") == 0;
}

bool GetVisualWindowRect(HWND hwnd, RECT& outRc) {
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &outRc, sizeof(outRc)))) {
        return true;
    }
    return GetWindowRect(hwnd, &outRc) != FALSE;
}

struct OcclusionQuery {
    DWORD selfPid = 0;
    HMONITOR monitor = nullptr;
    RECT monitorRect{};
    RECT dockRect{};
    bool fullscreen = false;
    bool occluded = false;
};

BOOL CALLBACK CheckOcclusionProc(HWND hwnd, LPARAM lParam) {
    auto* q = reinterpret_cast<OcclusionQuery*>(lParam);
    if (!IsWindowVisible(hwnd) || IsIconic(hwnd)) return TRUE;

    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == 0 || pid == q->selfPid) return TRUE;

    const LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if ((ex & WS_EX_TOOLWINDOW) != 0 && (ex & WS_EX_APPWINDOW) == 0) return TRUE;

    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked != 0) {
        return TRUE;
    }

    if (IsDesktopOrShellClass(hwnd)) return TRUE;

    RECT rc{};
    if (!GetVisualWindowRect(hwnd, rc)) return TRUE;
    if (rc.right <= rc.left || rc.bottom <= rc.top) return TRUE;

    RECT inter{};
    if (IntersectRect(&inter, &rc, &q->dockRect)) {
        q->occluded = true;
        return FALSE;  // 已确认遮挡，提前结束枚举
    }
    return TRUE;
}

}  // namespace

OcclusionState FullscreenDetector::Detect(HMONITOR monitor, const RECT& dockScreenRectPx) {
    OcclusionState res{};

    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(monitor, &mi)) return res;

    // 1. 系统通知状态检测（捕获独占 Direct3D 全屏游戏 / 演示模式）
    QUERY_USER_NOTIFICATION_STATE quns{};
    if (SUCCEEDED(SHQueryUserNotificationState(&quns))) {
        if (quns == QUNS_RUNNING_D3D_FULL_SCREEN || quns == QUNS_PRESENTATION_MODE) {
            res.fullscreen = true;
            res.occluded = true;
            return res;
        }
    }

    // 2. 前台无边框全屏应用检测（覆盖视频全屏与无边框全屏游戏）
    if (HWND fg = GetForegroundWindow()) {
        DWORD fgPid = 0;
        GetWindowThreadProcessId(fg, &fgPid);
        if (fgPid != GetCurrentProcessId() && !IsIconic(fg) && !IsDesktopOrShellClass(fg)) {
            RECT fgRect{};
            if (GetWindowRect(fg, &fgRect)) {
                const bool coversMonitor =
                    fgRect.left <= mi.rcMonitor.left && fgRect.top <= mi.rcMonitor.top &&
                    fgRect.right >= mi.rcMonitor.right && fgRect.bottom >= mi.rcMonitor.bottom;
                if (coversMonitor && MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST) == monitor) {
                    res.fullscreen = true;
                    res.occluded = true;
                    return res;
                }
            }
        }
    }

    // 3. 普通窗口 / 最大化窗口遮挡 Dock 底部区域检测
    OcclusionQuery q;
    q.selfPid = GetCurrentProcessId();
    q.monitor = monitor;
    q.monitorRect = mi.rcMonitor;
    q.dockRect = dockScreenRectPx;
    EnumWindows(&CheckOcclusionProc, reinterpret_cast<LPARAM>(&q));
    res.occluded = q.occluded;
    return res;
}
