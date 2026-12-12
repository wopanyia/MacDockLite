#pragma once

#include <string>

#include "shell/IconExtractor.h"

enum class MacSystemIconKind {
    None = 0,
    Finder,           // 文件资源管理器 (explorer.exe)
    Terminal,         // Windows 终端 / CMD / PowerShell
    Notes,            // 记事本 (notepad.exe)
    ArtStudio,        // 画图 (mspaint.exe)
    Calculator,       // 计算器 (calc.exe / WindowsCalculator)
    SystemSettings,   // 系统设置 / 控制面板 (ms-settings: / control.exe)
    ActivityMonitor,  // 任务管理器 (Taskmgr.exe)
    DownloadsFolder,  // 下载文件夹堆栈
    GenericFolder,    // 普通文件夹堆栈
    TrashEmpty,       // 空废纸篓
    TrashFull,        // 满废纸篓
    Photos,           // 照片 (Microsoft.Photos)
    AppStore,         // 应用商店 (Microsoft.WindowsStore)
    Mail,             // 邮件 (Outlook / Mail)
    Camera,           // 相机 (WindowsCamera)
    Screenshot,       // 截图工具 (SnippingTool / ScreenClippingHost)
    Clock,            // 闹钟与时钟 (WindowsAlarms)
    DockSettings,     // Dock 设置（齿轮）
    Desktop,          // 桌面（显示器）
    Launchpad,        // 启动台（九宫格圆点）
    ControlCenter,    // 控制中心（两个滑杆开关）
};

// 1:1 macOS Sequoia 原生超椭圆（Squircle）高清系统图标生成器：
// 纯 Direct2D + WIC 离屏超采样矢量绘制，自动将生硬的 Windows 系统自带图标替换为精致的 macOS 原生图标。
namespace MacAppIcons {

MacSystemIconKind Identify(const std::wstring& target, const std::wstring& name = L"",
                           bool isFolderStack = false, bool isTrash = false, bool trashHasItems = false);

IconBitmap Render(MacSystemIconKind kind, int sizePx);

// 若匹配 Windows 内置系统应用则返回 macOS 原生图标，否则返回空 IconBitmap。
IconBitmap TryRenderForTarget(const std::wstring& target, const std::wstring& name, int sizePx,
                              bool isFolderStack = false, bool isTrash = false, bool trashHasItems = false);

}  // namespace MacAppIcons
