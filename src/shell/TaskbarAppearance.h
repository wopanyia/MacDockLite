#pragma once

// 原生任务栏透明 / 磨砂着色。
//
// 实现原理：调用未文档化 API SetWindowCompositionAttribute(WCA_ACCENT_POLICY)
// 给 Shell_TrayWnd / Shell_SecondaryTrayWnd 顶层任务栏叠加一层带 Alpha 的 ACCENT_POLICY。
//
// ⚠️ 只碰这两个顶层窗口。**绝不**对 TrayNotifyWnd（托盘通知区子窗口）施加强色：
//    实测会让 explorer.exe 在 ucrtbase 里 __fastfail 崩溃，任务栏反复重建 = 整屏黑闪。
//    目标窗口还必须确认属于 explorer.exe（防句柄复用误伤）。
//
// 与 TaskbarController 的分工：
//   TaskbarController 负责「隐藏 / 避让工作区」，本模块只负责「保留任务栏但改观感」，
//   两者互不干扰（隐藏模式下应用透明不会报错，恢复任务栏时样式自然生效）。
class TaskbarAppearance {
public:
    TaskbarAppearance() = default;
    TaskbarAppearance(const TaskbarAppearance&) = delete;
    TaskbarAppearance& operator=(const TaskbarAppearance&) = delete;
    ~TaskbarAppearance();

    // 首次初始化：探测 API 可用性并安装任务栏重绘监听（explorer 重启、自动隐藏滑入滑出后
    // 系统会重置着色，需要重新施加）。必须在有消息循环的 UI 线程调用。
    bool Initialize();

    // 开关与样式：transparencyPercent 0=不透明 100=完全透明；acrylic=true 使用亚克力磨砂。
    void Configure(bool enabled, int transparencyPercent, bool acrylic);

    // 立即把当前配置施加到所有任务栏窗口（enabled=false 时恢复系统默认外观）。
    void Apply();
    void Restore();

    // explorer 重启（TaskbarCreated）后重新施加。
    void HandleExplorerRestart();

    // 事件驱动补偿：定时器里调用，若期间任务栏被系统重置则自动重新施加（内部有节流）。
    void Tick(float dt, bool systemTaskbarHidden);

    bool Supported() const { return m_supported; }
    bool Enabled() const { return m_enabled; }

private:
    static void CALLBACK TaskbarEventProc(HWINEVENTHOOK hook, DWORD event, HWND hwnd, LONG idObject,
                                          LONG idChild, DWORD thread, DWORD time);
    static void ApplyToAllWindows(bool enabled, int transparencyPercent, bool acrylic);

    bool m_initialized = false;
    bool m_supported = false;
    bool m_enabled = false;
    int m_transparency = 60;
    bool m_acrylic = false;

    HWINEVENTHOOK m_hook = nullptr;
    float m_reapplyCooldown = 0.0f;
    bool m_pendingReapply = false;
    bool m_everApplied = false;  // 是否真的给任务栏施加过着色（决定是否需要 Restore）
};
