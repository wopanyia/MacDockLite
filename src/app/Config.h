#pragma once

// MacDock Lite —— 仅保留程序坞（Dock）的精简配置。
// 所有字段均可在 %APPDATA%\MacDock\config.json 中手工编辑，或右键 Dock 空白处切换。

#include <string>
#include <vector>

struct DockItemConfig {
    std::wstring name;
    std::wstring target;      // .exe / .lnk / shell:AppsFolder\... / 文件夹 / ms-settings: 等
    std::wstring args;
    std::wstring customIcon;  // 可选自定义 .png / .ico 图标路径
};

struct DockConfig {
    int configVersion = 1;

    // ---- 外观与缩放 ----
    float iconSize = 48.0f;           // 基础图标尺寸（DIP）
    float magnification = 1.65f;      // 鱼眼最大放大倍率（1.0 ~ 2.4）
    float sigmaIcons = 1.45f;         // 高斯影响半径（单位：图标槽位）
    float iconSpacing = 8.0f;         // 图标间距（DIP）
    float paddingX = 12.0f;           // 底托左右内边距（DIP）
    float paddingY = 7.0f;            // 底托上下内边距（DIP）
    float bottomMargin = 10.0f;       // 距屏幕边缘距离（DIP）
    float cornerRadius = 17.0f;       // 底托圆角（DIP）
    float blurRadius = 28.0f;         // 毛玻璃高斯模糊半径（DIP）
    float glassOpacity = 0.34f;       // 毛玻璃着底透明度（0.15 ~ 0.90）
    float springResponse = 0.20f;     // 弹簧响应周期（秒）
    float springDamping = 0.82f;      // 弹簧阻尼比
    float separatorWidth = 14.0f;     // 分割线占位宽度（DIP）
    float tooltipDelayMs = 110.0f;    // 悬停气泡弹出延迟（毫秒）
    float hideRevealDelayMs = 120.0f; // 智能隐藏触底唤出延迟（毫秒）

    // "sequoia_glass" | "obsidian_noir" | "pearl_frost" | "aurora_neon" | "minimal_float"
    std::wstring dockTheme = L"sequoia_glass";
    std::wstring indicatorStyle = L"dot";  // "dot" | "pill" | "none"
    // "white" | "blue" | "green" | "red" | "orange"（运行指示点/胶囊颜色）
    std::wstring indicatorColor = L"white";
    bool useMacSystemIcons = true;         // 系统内置图标自动替换为 1:1 macOS 原生高清图标

    // ---- 位置与原生任务栏联动 ----
    std::wstring dockPosition = L"bottom";  // "bottom" | "left" | "right"
    float dockOffsetX = 0.0f;               // 底托主轴偏移（DIP，整栏拖动后持久化）
    float dockOffsetY = 0.0f;               // 底托副轴偏移（DIP，远离停靠边缘方向，整栏拖动后持久化）
    bool followMouseMonitor = false;        // 多显示器随鼠标切换显示屏幕
    std::wstring taskbarMode = L"hide";     // "keep" | "hide" | "appbar"

    // ---- 行为开关 ----
    bool showRecycleBin = true;       // 右侧显示系统回收站
    bool showRunningUnpinned = true;  // 分割线右侧显示未固定运行中的应用
    bool enableBounce = true;         // 点击启动弹性跳动动画
    bool enableTooltip = true;        // 悬停毛玻璃气泡提示
    bool smartHide = false;           // 智能隐藏（有窗口遮挡边缘时自动滑出）
    bool hideOnFullscreen = true;     // 全屏游戏/视频自动隐藏
    bool lockDock = false;            // 锁定 Dock：禁止添加/删除/移动图标
    bool hideDesktopIcons = false;    // 桌面图标是否已隐藏（由桌面按钮切换）
    bool autoStart = false;           // 开机自动启动
    bool autoHideDock = false;        // 自动隐藏 Dock：平时贴边收起，触边/快捷键呼出
    bool dockMoveMode = false;        // 位置微调模式：开启后用方向键移动整个 Dock（替代鼠标拖动）

    // ---- 启动台 / 控制中心 / 桌面图标 ----
    bool showLaunchpad = true;              // Dock 常驻「启动台」图标（全屏应用网格）
    bool showControlCenter = true;          // Dock 常驻「控制中心」图标（快捷开关面板）
    bool doubleClickDesktopToggles = true;  // 双击桌面空白处切换桌面图标显隐

    // ---- 任务栏透明 ----
    // 默认走 Win10「系统原生透明效果」（改 HKCU 的 EnableTransparency + 广播），
    // 从不直接触碰任务栏窗口，零崩溃风险；代价是没有透明度档位。
    bool taskbarTransparent = false;
    int taskbarTransparency = 60;  // 仅深度透明生效：0=不透明，100=完全透明
    bool taskbarAcrylic = false;   // 亚克力磨砂（仅 Win11 生效，Win10 强制降级为模糊）
    // ⚠ 实验性「深度透明」：用未文档化 API(WCA_ACCENT_POLICY) 给任务栏施加任意透明度着色。
    // 实测在 Win10 19041 上会打崩 explorer —— 右键任务栏 / 打开「任务栏设置」时 explorer
    // 在 ucrtbase.dll __fastfail(0xC0000409)，崩溃→重启→再施加→再崩，整屏黑闪。
    // 因此默认关闭；开启后由熔断器兜底（explorer 60 秒内连续重启 2 次即自动停用并写回 false）。
    bool taskbarAccentMode = false;

    // ---- 全局快捷键呼出 ----
    // 组合键：modifiers 用 RegisterHotKey 的 MOD_* 位（MOD_ALT=0x1, MOD_CONTROL=0x2, MOD_SHIFT=0x4, MOD_WIN=0x8），
    // key 为虚拟键码（VK_SPACE 等）。默认 Alt+空格。
    unsigned int hotkeyModifiers = 0x1;   // MOD_ALT
    unsigned int hotkeyKey = VK_SPACE;    // 空格
    bool hotkeyEnabled = true;            // 是否启用快捷键呼出
    float hotkeyShowSeconds = 3.0f;       // 呼出后等待鼠标的时长（秒），鼠标到达后一直显示，离开才收起

    std::vector<DockItemConfig> pinned;

    // 固定图标顺序（含固定应用、启动台、控制中心、设置、桌面、回收站）。每项取值：
    //   "p:<target>"  固定应用（target 与 pinned[].target 对应）
    //   "launchpad"   启动台（全屏应用网格）
    //   "controlcenter" 控制中心（快捷开关面板）
    //   "settings"    常驻设置按钮
    //   "desktop"     常驻桌面按钮
    //   "trash"       回收站
    // 为空时按默认顺序（launchpad + pinned 顺序 + controlcenter + settings + desktop + trash）构建。
    std::vector<std::wstring> slotOrder;

    static std::wstring ConfigPath();
    static DockConfig LoadOrCreateDefault();
    bool Save() const;
    // 删除现有配置并重新生成默认配置（用于"重置 Dock"）。
    static DockConfig ResetToDefault();
};
