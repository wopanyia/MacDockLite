#pragma once

enum class TaskbarMode {
    Keep,    // 保留原生任务栏共存
    Hide,    // 彻底隐藏原生任务栏并禁止鼠标触底唤起（退出/崩溃自动恢复）
    AppBar,  // 注册系统 AppBar，在屏幕边缘为 Dock 预留工作区避免最大化窗口遮挡
};

// 隐藏原生任务栏。实现只用 layered 透明 + ShowWindowAsync，
// 绝不 disable 窗口、不改 z 序、不改系统「自动隐藏」设置。
class TaskbarController {
public:
    TaskbarController() = default;
    TaskbarController(const TaskbarController&) = delete;
    TaskbarController& operator=(const TaskbarController&) = delete;
    ~TaskbarController();

    void Initialize(HINSTANCE hInst, HWND dockInputHwnd);
    void Apply(TaskbarMode mode, HWND ownerHwnd, HMONITOR monitor, int reserveExtentPx,
               UINT edge = ABE_BOTTOM);
    // 幂等维护：仅在任务栏又冒出来时补一次隐藏（内部 1.2s 节流）。
    void EnforceHidden();
    void SetFullscreenPaused(bool fullscreen);
    void RestoreAll();
    void HandleTaskbarCreated();
    void HandleAppBarCallback(WPARAM wParam, LPARAM lParam);

    // 临时切换系统原生任务栏显示/隐藏（随时可一键恢复或重新隐藏）。
    bool IsSystemTaskbarHidden() const { return m_hiddenByUs; }
    void SetSystemTaskbarTemporaryVisible(bool visible);

    TaskbarMode Mode() const { return m_mode; }
    UINT TaskbarCreatedMessage() const { return m_taskbarCreatedMsg; }
    static UINT AppBarCallbackMessage() { return WM_APP + 20; }

    // 紧急静态恢复入口（供未处理异常过滤器调用，确保任务栏绝不永久消失）。
    static void EmergencyRestoreTaskbar();

private:
    static LRESULT CALLBACK GuardWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    void SetSystemTaskbarsVisible(bool visible);
    void UpdateEdgeGuard();
    void RegisterAppBar();
    void UnregisterAppBar();

    HINSTANCE m_hInst = nullptr;
    HWND m_dockInputHwnd = nullptr;
    HWND m_guardHwnd = nullptr;

    TaskbarMode m_mode = TaskbarMode::Keep;
    HWND m_ownerHwnd = nullptr;
    HMONITOR m_monitor = nullptr;
    int m_reserveExtentPx = 76;
    UINT m_edge = ABE_BOTTOM;
    bool m_appBarRegistered = false;
    bool m_hiddenByUs = false;
    bool m_fullscreenPaused = false;
    ULONGLONG m_lastEnforceTick = 0;
    UINT m_taskbarCreatedMsg = RegisterWindowMessageW(L"TaskbarCreated");
};
