#pragma once

// 任务栏透明 —— 移植自 Lume 的 Classic 路径（WindowsTaskbarPort::MakeTransparent）。
//
// 做法：对 **任务栏顶层窗口**（Shell_TrayWnd / Shell_SecondaryTrayWnd）调用
//   SetWindowCompositionAttribute(attribute=19, AccentPolicy{state=2, flags=2, color=0})
// 即 ACCENT_ENABLE_TRANSPARENTGRADIENT + flag 2 + 梯度色全 0 —— 与 TranslucentTB 同参数。
//
// 与历史上把 explorer 打崩的那版相比，三条硬性差异：
//   1. 只碰顶层任务栏窗口，**绝不碰 TrayNotifyWnd / ReBarWindow32 等子窗口**；
//   2. 施加前先把每个目标窗口的原始 AccentPolicy 读出来存档，退出/关闭时原样写回；
//   3. 施加频率受控：只在「开关变化 / explorer 重建任务栏 / 4 秒补偿」时施加，
//      不在每帧/每 260ms 里反复发未文档化消息。
//
// 另外保留熔断：explorer 在 60 秒内重启 2 次即自动还原并写回配置，绝不出现
// 「崩→重启→再施加→再崩」的黑闪自循环。
class TaskbarAppearance {
public:
    // 任务栏顶层窗口的原始观感（用于还原）。
    struct Original {
        HWND hwnd = nullptr;
        DWORD pid = 0;
        int state = 0;
        unsigned int flags = 0;
        unsigned int color = 0;
        unsigned int animation = 0;
    };

    TaskbarAppearance() = default;
    TaskbarAppearance(const TaskbarAppearance&) = delete;
    TaskbarAppearance& operator=(const TaskbarAppearance&) = delete;
    ~TaskbarAppearance();

    using CircuitBreakCallback = void (*)();

    bool Initialize();

    // enabled = 是否施加任务栏透明着色。重复调用同样参数是空操作。
    void Configure(bool enabled);

    // explorer 重建任务栏后调用：旧 HWND 已失效，重新枚举并施加。
    void OnTaskbarCreated();

    // 周期补偿（秒）：任务栏被系统重绘后着色可能丢失，低频补一次即可。
    void Tick(float dt);

    // 退出时把原始 AccentPolicy 原样写回（我们改过才写）。
    void Restore();

    // 「恢复任务栏默认外观」：还原并关闭。
    void HardRestore();

    bool Supported() const { return m_supported; }
    bool Enabled() const { return m_enabled; }
    bool CircuitBroken() const { return m_circuitBroken; }
    void SetCircuitBreakCallback(CircuitBreakCallback cb) { m_onCircuitBreak = cb; }

    // 由 DockWindow 的 explorer 看门狗调用：返回 true 表示已熔断（本次运行不再施加）。
    bool NoteExplorerRestart();

private:
    void ApplyAll();
    void RestoreAll();
    void RefreshTargets();

    bool m_initialized = false;
    bool m_supported = false;
    bool m_enabled = false;
    bool m_circuitBroken = false;
    float m_tickAccum = 0.0f;
    int m_lastApplied = -1;  // 上次成功施加的窗口数（只在变化时写日志，避免 4 秒一条刷屏）
    int m_strikes = 0;
    unsigned long long m_lastStrikeTick = 0;
    std::vector<Original> m_originals;
    CircuitBreakCallback m_onCircuitBreak = nullptr;
};
