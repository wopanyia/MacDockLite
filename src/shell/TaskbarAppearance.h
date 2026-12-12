#pragma once

// 任务栏观感控制 —— 只剩一条路径：Win10 原生「透明效果」。
//
// 只写 HKCU\...\Themes\Personalize\EnableTransparency 并广播 WM_SETTINGCHANGE，
// 由 explorer 自己优雅地应用半透明磨砂。**从不直接触碰任务栏窗口**，零崩溃风险。
// 代价：系统只有开/关，没有透明度档位。
//
// 历史：v1.0.21 ~ v1.0.26 曾用 SetWindowCompositionAttribute(WCA_ACCENT_POLICY)
// 直接给 Shell_TrayWnd 着色，实测在 Win10 19045 上会把 explorer 打崩
// （ucrtbase.dll __fastfail 0xC0000409，右键任务栏 / 打开「任务栏设置」必崩，
// 并形成 TaskbarCreated → 重新着色 → 再崩的自循环），已彻底删除该路径。
class TaskbarAppearance {
public:
    TaskbarAppearance() = default;
    TaskbarAppearance(const TaskbarAppearance&) = delete;
    TaskbarAppearance& operator=(const TaskbarAppearance&) = delete;
    ~TaskbarAppearance();

    bool Initialize();

    // enabled = 是否启用系统原生透明效果。
    void Configure(bool enabled);

    // 退出时**故意不还原**：那是用户自己的系统偏好，程序不该擅自改回去。
    void Restore();

    // 「恢复任务栏默认外观」：把系统透明效果恢复为开启（Win10 默认值）。
    void HardRestore();

    bool Supported() const { return m_supported; }
    bool Enabled() const { return m_enabled; }

private:
    bool m_initialized = false;
    bool m_supported = false;
    bool m_enabled = false;
    bool m_nativeTouched = false;  // 是否由我们改过系统开关
};
