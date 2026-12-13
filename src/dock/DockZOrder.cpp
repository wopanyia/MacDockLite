#include "pch.h"

#include "core/Log.h"
#include "dock/DockZOrder.h"

#include <dwmapi.h>

namespace {

constexpr UINT kPlaceFlags = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER;

// 自己进程的窗口（渲染窗、输入窗、右键菜单、启动台、控制中心…）都不算「应用窗口」，
// 否则会把 Dock 插到自己某个弹窗下面，造成闪烁。
bool OwnWindow(HWND w) {
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    return pid == GetCurrentProcessId();
}

// 桌面本体（Progman / WorkerW）——永远在普通层的底部，不能当作「天花板」。
bool ShellDesktopWindow(HWND w, DWORD shellPid) {
    if (!shellPid) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    if (pid != shellPid) return false;
    wchar_t name[32]{};
    if (!GetClassNameW(w, name, 32)) return false;
    return wcscmp(name, L"WorkerW") == 0 || wcscmp(name, L"Progman") == 0;
}

// ApplicationCeiling：EnumWindows 从上往下走，最后一个「普通可见应用窗口」就是严格的天花板。
// Dock 插在它下面 —— 于是它之后出现的任何最大化窗口都能盖住 Dock。
HWND FindCeiling(HWND self) {
    struct Search {
        HWND self;
        HWND last;
        DWORD shellPid;
    } search{self, nullptr, 0};
    GetWindowThreadProcessId(GetShellWindow(), &search.shellPid);
    EnumWindows(
        [](HWND w, LPARAM data) -> BOOL {
            auto& s = *reinterpret_cast<Search*>(data);
            if (w == s.self) return TRUE;
            if (!IsWindowVisible(w) || IsIconic(w)) return TRUE;
            if (GetWindowLongPtrW(w, GWL_EXSTYLE) & WS_EX_TOPMOST) return TRUE;
            if (OwnWindow(w) || ShellDesktopWindow(w, s.shellPid)) return TRUE;
            RECT bounds{};
            if (!GetWindowRect(w, &bounds) || IsRectEmpty(&bounds)) return TRUE;
            DWORD cloaked = 0;
            if (SUCCEEDED(DwmGetWindowAttribute(w, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked) {
                return TRUE;
            }
            // 还要求它确实盖在我们的位置上，否则一个停在上半屏的小工具窗口
            // 会把 Dock 顶到的位置抬高到「什么都盖不住」。
            s.last = w;
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&search));
    return search.last;
}

// WinEvent 回调是全局的，用线程局部指针映射回实例（单实例，足够）。
thread_local DockZOrder* g_watcher = nullptr;

}  // namespace

void DockZOrder::Start(HWND render, HWND input) {
    Stop();
    m_render = render;
    m_input = input;
    g_watcher = this;
    constexpr DWORD ranges[4][2] = {
        {EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND},
        {EVENT_SYSTEM_MINIMIZESTART, EVENT_SYSTEM_MINIMIZEEND},
        {EVENT_OBJECT_DESTROY, EVENT_OBJECT_REORDER},
        {EVENT_OBJECT_CLOAKED, EVENT_OBJECT_UNCLOAKED},
    };
    for (int i = 0; i < 4; ++i) {
        m_hooks[i] = SetWinEventHook(ranges[i][0], ranges[i][1], nullptr, &DockZOrder::EventProc, 0, 0,
                                     WINEVENT_OUTOFCONTEXT);
    }
    bool missing = false;
    for (auto hook : m_hooks) {
        if (!hook) missing = true;
    }
    m_fallback = missing;
    if (m_fallback && m_render) SetTimer(m_render, FallbackTimer, 1500, nullptr);
    LOG(L"[ZOrder] started (hooks ok=%d)", missing ? 0 : 1);
    Place();
}

void DockZOrder::Stop() {
    for (auto& hook : m_hooks) {
        if (hook) UnhookWinEvent(hook);
        hook = nullptr;
    }
    if (m_render) KillTimer(m_render, FallbackTimer);
    if (g_watcher == this) g_watcher = nullptr;
    m_render = m_input = nullptr;
    m_pending = false;
    m_fallback = false;
}

void DockZOrder::SetSummoned(bool on) {
    if (m_summoned == on) return;
    m_summoned = on;
    m_force = true;  // 召唤/收回必须立即生效，用户能直接看到
    Place();
}

void DockZOrder::Request() {
    m_refresh = true;
    if (m_pending || !m_render) return;
    m_pending = PostMessageW(m_render, Message, 0, 0) != FALSE;
}

void DockZOrder::Tick() {
    if (!m_refresh) return;
    Place();
}

// 只要「input 紧贴在 render 上面」且置顶状态一致，就不需要再动 Z 序。
// 这一步很关键：EVENT_OBJECT_REORDER 在正常操作时每秒会来几十次，
// 每次 EnumWindows 全窗口枚举 + 两次 SetWindowPos 会把 UI 线程拖慢，
// 而且改 Z 序会让系统重算鼠标所在窗口，可能吞掉正在进行的点击。
bool DockZOrder::PlacementStillValid() const {
    if (!m_render || !m_input || !IsWindow(m_render) || !IsWindow(m_input)) return false;
    const bool inputTop = (GetWindowLongPtrW(m_input, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
    const bool renderTop = (GetWindowLongPtrW(m_render, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
    if (m_summoned != (inputTop && renderTop)) return false;
    return GetWindow(m_input, GW_HWNDNEXT) == m_render;
}

void DockZOrder::Place() {
    if (!m_render || !m_input || !IsWindow(m_render) || !IsWindow(m_input)) return;
    m_pending = false;

    const ULONGLONG now = GetTickCount64();
    if (!m_force) {
        // 事件驱动的重排节流到 200ms：事件风暴里合并成一次。
        if (now < m_nextPlaceTick) return;
        // 鼠标按下期间改 Z 序，命中窗口会在 DOWN 与 UP 之间被换掉，
        // 表现为「点几次才有反应」。等松手后由 Tick() 补上。
        if ((GetAsyncKeyState(VK_LBUTTON) & 0x8000) || (GetAsyncKeyState(VK_RBUTTON) & 0x8000)) return;
    }
    m_force = false;
    m_refresh = false;
    m_nextPlaceTick = now + 200;

    if (PlacementStillValid()) return;

    if (m_summoned) {
        // 召唤态：临时置顶（输入窗在上，渲染窗紧随其后），保证盖住一切普通窗口。
        SetWindowPos(m_input, HWND_TOPMOST, 0, 0, 0, 0, kPlaceFlags);
        SetWindowPos(m_render, m_input, 0, 0, 0, 0, kPlaceFlags);
        return;
    }

    const HWND ceiling = FindCeiling(m_render);
    if (ceiling) {
        // 插到最上层普通应用窗口的下面：后续任何应用都能自然盖住 Dock。
        SetWindowPos(m_input, ceiling, 0, 0, 0, 0, kPlaceFlags);
        SetWindowPos(m_render, m_input, 0, 0, 0, 0, kPlaceFlags);
    } else {
        // 没有应用窗口时待在普通层顶部（桌面之上），不要掉到 Progman 下面。
        SetWindowPos(m_render, HWND_TOP, 0, 0, 0, 0, kPlaceFlags);
        SetWindowPos(m_input, m_render, 0, 0, 0, 0, kPlaceFlags);
    }
}

void CALLBACK DockZOrder::EventProc(HWINEVENTHOOK, DWORD event, HWND w, LONG object, LONG child, DWORD,
                                    DWORD) {
    if (!g_watcher) return;
    if (event >= EVENT_OBJECT_CREATE) {
        if (object != OBJID_WINDOW || child != CHILDID_SELF) return;
        if (IsWindow(w) && w != GetDesktopWindow() && GetAncestor(w, GA_ROOT) != w) return;
        if (OwnWindow(w)) return;  // 自己的窗口变化不再反馈，避免自激循环
    } else if (event == EVENT_SYSTEM_FOREGROUND && w && OwnWindow(w)) {
        // 自己的弹窗（右键菜单/启动台）取前台不代表任何应用窗口动了。
        return;
    }
    g_watcher->Request();
}
