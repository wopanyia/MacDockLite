#pragma once

#include <functional>
#include <string>

// Windows 桌面图标（SHELLDLL_DefView 内的 SysListView32）显示状态管理与双击空白处切换。
namespace DesktopIcons {

// 读实际状态：true = 桌面图标当前已隐藏。
// 图标隐藏时资源管理器会把 SysListView32 置为不可见，据此判断而不是依赖配置记忆值。
bool IsHidden();

// 幂等设置：目标状态与当前一致时什么也不做。返回操作后状态是否符合预期。
bool SetHidden(bool hidden);

// 判断屏幕上某点是否为桌面空白（不含任何桌面项目）。用于双击桌面空白处的判定。
bool IsEmptyDesktopPoint(POINT screenPt);

// 该点是否落在「桌面本身」上：顶层必须是 Progman / WorkerW，且祖先链里不能有资源管理器窗口。
// 资源管理器文件夹 / 文件对话框内部也有 SHELLDLL_DefView + SysListView32，
// 只按类名判断会让「在文件夹里双击」被误判成桌面双击。
bool IsDesktopWindowAt(POINT screenPt);

}  // namespace DesktopIcons

// 全局低层鼠标钩子：检测「在桌面空白处双击」，只在判定成立时回调。
// 钩子回调里只做轻量窗口命中判断，真正的 shell 判定与切换动作交给宿主窗口消息处理，
// 避免跨进程 COM 调用拖慢钩子触发系统的 LowLevelHooksTimeout 而被自动摘钩。
class DesktopDoubleClickWatcher {
public:
    using Callback = std::function<void(int screenX, int screenY)>;

    DesktopDoubleClickWatcher() = default;
    DesktopDoubleClickWatcher(const DesktopDoubleClickWatcher&) = delete;
    DesktopDoubleClickWatcher& operator=(const DesktopDoubleClickWatcher&) = delete;
    ~DesktopDoubleClickWatcher();

    // notifyHwnd / notifyMessage：双击满足条件时 PostMessage 到该窗口（wParam=x, lParam=y）。
    // 这样回调发生在宿主线程的消息循环中，不受钩子超时限制。
    bool Start(HWND notifyHwnd, UINT notifyMessage);
    void Stop();
    bool IsRunning() const { return m_hook != nullptr; }

private:
    static LRESULT CALLBACK MouseProc(int code, WPARAM wParam, LPARAM lParam);

    HHOOK m_hook = nullptr;
    HWND m_notifyHwnd = nullptr;
    UINT m_notifyMessage = 0;
    POINT m_lastDownPt{0, 0};
    DWORD m_lastDownTick = 0;
};
