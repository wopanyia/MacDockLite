#pragma once

#include <functional>

// 任务栏观感控制。两条完全独立的路径，互不叠加。
//
// ══ 安全路径（默认）══ Win10 原生「透明效果」
//   只写 HKCU\...\Themes\Personalize\EnableTransparency 并广播 WM_SETTINGCHANGE，
//   由 explorer 自己优雅地应用半透明磨砂。**从不直接触碰任务栏窗口**，零崩溃风险。
//   代价：系统只有开关，没有透明度档位。
//
// ══ 实验路径（默认关闭）══ SetWindowCompositionAttribute(WCA_ACCENT_POLICY)
//   可做出任意透明度的着色，但实测在 Win10 19041 + GTX 750 上会打崩 explorer：
//   右键任务栏 / 打开「任务栏设置」时 explorer 在 ucrtbase.dll __fastfail(0xC0000409)，
//   然后 TaskbarCreated → 我们重新施加 → 再崩，3 小时 314 次，用户看到整屏黑闪。
//   根因在 explorer 内部（已着色任务栏的 popup / XAML 分支状态不一致），外部无法规避，
//   所以这条路径必须由用户显式开启，且强制带「熔断器」保护。
class TaskbarAppearance {
public:
    enum class Mode {
        Safe,    // 系统原生透明效果
        Accent,  // WCA 深度着色（有崩溃风险）
    };

    TaskbarAppearance() = default;
    TaskbarAppearance(const TaskbarAppearance&) = delete;
    TaskbarAppearance& operator=(const TaskbarAppearance&) = delete;
    ~TaskbarAppearance();

    // 探测可用性。必须在有消息循环的 UI 线程调用。
    bool Initialize();

    // enabled = 是否启用；transparencyPercent 0=不透明 100=完全透明（仅 Accent 有效）；
    // acrylic 仅 Win11 生效（Win10 的 ACRYLIC 路径有已知缺陷，强制降级）；
    // accentMode = true 走实验路径，false 走安全路径。
    void Configure(bool enabled, int transparencyPercent, bool acrylic, bool accentMode);

    void Apply();

    // 退出时调用。安全路径**故意不还原**：那是用户自己的系统偏好，程序不该擅自改回去。
    void Restore();

    // explorer 重启（TaskbarCreated）。Accent 路径下这里是熔断器的入口。
    void HandleExplorerRestart();

    // 一次性补施加（仅用于「施加时任务栏不可见 / 菜单活跃」的延迟场景），内部有次数上限。
    void Tick(float dt, bool systemTaskbarHidden);

    // 熔断后用户再次显式开启时，允许重试（重置计数）。
    void ResetCircuit();
    // 「恢复任务栏默认外观」：清掉 accent 并恢复系统默认透明效果。
    void HardRestore();

    bool Supported() const { return m_supported; }
    bool AccentSupported() const { return m_accentSupported; }
    bool Enabled() const { return m_enabled; }
    bool CircuitBroken() const { return m_circuitBroken; }
    Mode CurrentMode() const { return m_mode; }

    // 熔断回调：宿主应把 config 写回 false 并提示用户。在 UI 线程同步调用。
    void SetCircuitBreakCallback(std::function<void()> cb) { m_circuitBreakCb = cb; }

private:
    static void ApplyToAllWindows(bool enabled, int transparencyPercent, bool acrylic);

    bool m_initialized = false;
    bool m_supported = false;
    bool m_accentSupported = false;
    bool m_configured = false;
    bool m_enabled = false;
    int m_transparency = 60;
    bool m_acrylic = false;
    Mode m_mode = Mode::Safe;

    bool m_everApplied = false;      // 是否真的给任务栏窗口施加过 accent（决定退出时是否需要清理）
    bool m_nativeTouched = false;    // 是否由我们改过系统的 EnableTransparency（关闭时才需要恢复默认）
    bool m_pendingReapply = false;
    int m_pendingAttempts = 0;
    float m_reapplyCooldown = 0.0f;

    // ---- 熔断器状态 ----
    bool m_circuitBroken = false;
    int m_crashStrikes = 0;
    unsigned long long m_lastRestartTick = 0;
    std::function<void()> m_circuitBreakCb;
};
