#include "pch.h"

#include <oleacc.h>

#include "core/Log.h"
#include "shell/DesktopIcons.h"

namespace {

constexpr UINT kToggleDesktopIconsCommand = 0x7402;  // 桌面右键「显示桌面图标」的 WM_COMMAND
constexpr int kDoubleClickSlopPx = 6;                // 两次点击之间允许的像素漂移

// 低层鼠标钩子的回调没有实例指针，用文件级状态保存（钩子只在安装它的线程被回调，天然串行）。
std::atomic<DesktopDoubleClickWatcher*> g_watcher{nullptr};
DWORD g_lastDownTick = 0;
POINT g_lastDownPt{0, 0};

struct DesktopHandles {
    HWND progman = nullptr;
    HWND defView = nullptr;
    HWND listView = nullptr;
};

// 桌面图标承载窗口：正常情况下是 Progman -> SHELLDLL_DefView -> SysListView32，
// 但壁纸被 WorkerW 接管（动态壁纸 / 某些显卡驱动）后会挂在某个 WorkerW 下。
DesktopHandles LocateDesktop() {
    DesktopHandles h{};
    h.progman = FindWindowW(L"Progman", nullptr);

    if (h.progman) {
        h.defView = FindWindowExW(h.progman, nullptr, L"SHELLDLL_DefView", nullptr);
    }
    if (!h.defView) {
        HWND worker = nullptr;
        while ((worker = FindWindowExW(nullptr, worker, L"WorkerW", nullptr)) != nullptr) {
            h.defView = FindWindowExW(worker, nullptr, L"SHELLDLL_DefView", nullptr);
            if (h.defView) break;
        }
    }
    if (!h.defView) {
        h.defView = FindWindowW(L"SHELLDLL_DefView", nullptr);
    }
    if (h.defView) {
        h.listView = FindWindowExW(h.defView, nullptr, L"SysListView32", nullptr);
    }
    return h;
}

}  // namespace

bool DesktopIcons::IsHidden() {
    const DesktopHandles h = LocateDesktop();
    if (!h.listView) return false;  // 拿不到句柄时保守认为「未隐藏」
    return !IsWindowVisible(h.listView);
}

bool DesktopIcons::SetHidden(bool hidden) {
    if (IsHidden() == hidden) return true;

    const DesktopHandles h = LocateDesktop();
    if (!h.defView && !h.progman) {
        LOG(L"DesktopIcons: 找不到 SHELLDLL_DefView / Progman，无法切换桌面图标");
        return false;
    }

    // 0x7402 是「切换」语义，只能发一次：先发内容视图，未生效再发 Progman，
    // 两者都发会抵消回原状态。
    if (h.defView) SendMessageW(h.defView, WM_COMMAND, kToggleDesktopIconsCommand, 0);
    if (IsHidden() != hidden && h.progman) {
        SendMessageW(h.progman, WM_COMMAND, kToggleDesktopIconsCommand, 0);
    }

    const bool ok = (IsHidden() == hidden);
    LOG(L"DesktopIcons: 切换桌面图标 hidden=%d 结果=%d", hidden ? 1 : 0, ok ? 1 : 0);
    return ok;
}

bool DesktopIcons::IsDesktopWindowAt(POINT pt) {
    HWND hwnd = WindowFromPoint(pt);
    for (int depth = 0; hwnd && depth < 8; ++depth) {
        wchar_t cls[64]{};
        if (GetClassNameW(hwnd, cls, ARRAYSIZE(cls)) == 0) break;
        if (wcscmp(cls, L"Progman") == 0 || wcscmp(cls, L"WorkerW") == 0 ||
            wcscmp(cls, L"SHELLDLL_DefView") == 0 || wcscmp(cls, L"SysListView32") == 0) {
            return true;
        }
        hwnd = GetParent(hwnd);
    }
    return false;
}

bool DesktopIcons::IsEmptyDesktopPoint(POINT screenPt) {
    const DesktopHandles h = LocateDesktop();
    if (!h.listView) return false;

    // 桌面图标列表的命中测试必须跨进程问 explorer 要，本地算不出来：
    // 列表控件在 explorer.exe 里，LVM_HITTEST 传本地结构体指针是无效的（WM_USER 以上不封送）。
    // 微软推荐的做法是走 MSAA：列表控件实现了 IAccessible，accHitTest 由系统跨进程封送。
    winrt::com_ptr<IAccessible> acc;
    if (FAILED(AccessibleObjectFromWindow(h.listView, static_cast<DWORD>(OBJID_CLIENT), IID_IAccessible,
                                          reinterpret_cast<void**>(acc.put()))) ||
        !acc) {
        LOG(L"DesktopIcons: 取桌面 IAccessible 失败，本次双击不处理");
        return false;  // 判不了就保守不触发，避免误伤
    }

    VARIANT result;
    VariantInit(&result);
    const HRESULT hr = acc->accHitTest(screenPt.x, screenPt.y, &result);
    bool empty = false;
    if (hr == S_OK) {
        // VT_I4 + CHILDID_SELF：命中的是列表本体（空白区）；VT_DISPATCH：命中了某个图标项。
        if (result.vt == VT_I4) empty = (result.lVal == CHILDID_SELF);
    }
    VariantClear(&result);
    return empty;
}

DesktopDoubleClickWatcher::~DesktopDoubleClickWatcher() { Stop(); }

bool DesktopDoubleClickWatcher::Start(HWND notifyHwnd, UINT notifyMessage) {
    m_notifyHwnd = notifyHwnd;
    m_notifyMessage = notifyMessage;
    if (m_hook) return true;

    m_hook = SetWindowsHookExW(WH_MOUSE_LL, &DesktopDoubleClickWatcher::MouseProc,
                               GetModuleHandleW(nullptr), 0);
    if (!m_hook) {
        LOG(L"DesktopDoubleClickWatcher: 安装低层鼠标钩子失败 err=%d", GetLastError());
        return false;
    }
    g_watcher.store(this);
    g_lastDownTick = 0;
    LOG(L"DesktopDoubleClickWatcher: 已安装桌面双击监听");
    return true;
}

void DesktopDoubleClickWatcher::Stop() {
    if (m_hook) {
        UnhookWindowsHookEx(m_hook);
        m_hook = nullptr;
        g_watcher.store(nullptr);
        LOG(L"DesktopDoubleClickWatcher: 已卸载桌面双击监听");
    }
    g_lastDownTick = 0;
}

LRESULT CALLBACK DesktopDoubleClickWatcher::MouseProc(int code, WPARAM wParam, LPARAM lParam) {
    if (code != HC_ACTION) return CallNextHookEx(nullptr, code, wParam, lParam);
    if (wParam != WM_LBUTTONDOWN && wParam != WM_LBUTTONDBLCLK) {
        return CallNextHookEx(nullptr, code, wParam, lParam);
    }

    auto* info = reinterpret_cast<MSLLHOOKSTRUCT*>(lParam);
    if (!info) return CallNextHookEx(nullptr, code, wParam, lParam);

    DesktopDoubleClickWatcher* self = g_watcher.load();
    if (!self || !self->m_notifyHwnd || !self->m_notifyMessage) {
        return CallNextHookEx(nullptr, code, wParam, lParam);
    }

    const POINT pt = info->pt;
    // 便宜的先决条件：鼠标所在窗口链上有桌面类名，否则直接丢弃累计状态。
    if (!DesktopIcons::IsDesktopWindowAt(pt)) {
        g_lastDownTick = 0;
        return CallNextHookEx(nullptr, code, wParam, lParam);
    }

    if (wParam == WM_LBUTTONDBLCLK) {
        g_lastDownTick = 0;
        PostMessageW(self->m_notifyHwnd, self->m_notifyMessage, static_cast<WPARAM>(pt.x),
                     static_cast<LPARAM>(pt.y));
        return CallNextHookEx(nullptr, code, wParam, lParam);
    }

    const DWORD now = GetTickCount();
    const DWORD prev = g_lastDownTick;
    const POINT prevPt = g_lastDownPt;
    g_lastDownTick = now;
    g_lastDownPt = pt;

    if (prev == 0) return CallNextHookEx(nullptr, code, wParam, lParam);

    const bool inTime = (now - prev) <= GetDoubleClickTime();
    const bool inSlop = std::abs(pt.x - prevPt.x) <= kDoubleClickSlopPx &&
                        std::abs(pt.y - prevPt.y) <= kDoubleClickSlopPx;
    if (inTime && inSlop) {
        g_lastDownTick = 0;
        PostMessageW(self->m_notifyHwnd, self->m_notifyMessage, static_cast<WPARAM>(pt.x),
                     static_cast<LPARAM>(pt.y));
    }
    return CallNextHookEx(nullptr, code, wParam, lParam);
}
