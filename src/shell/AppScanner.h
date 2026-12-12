#pragma once

#include <string>
#include <vector>

#include "shell/IconExtractor.h"

// 启动台使用的一个条目 —— 就是桌面上的东西：文件夹 / 文件 / 快捷方式 / 程序。
// 与 macOS 的 Launchpad 不同，这里的语义是「桌面的另一种视图」，
// 所以数据源只认桌面 + 公共桌面两个真实目录（和 Lume Desktop 一致）。
struct LaunchAppEntry {
    std::wstring name;      // 显示名（资源管理器的显示名，文件不含扩展名）
    std::wstring target;    // 启动目标：完整的文件系统路径（.lnk 保留 .lnk，由 shell 处理）
    std::wstring iconHint;  // 图标提取目标（同一路径）
    bool isFolder = false;
};

namespace AppScanner {

// 枚举「桌面」+「公共桌面」。跳过隐藏/系统项（desktop.ini 之类）。
// 该调用会做 Shell/COM 操作，耗时几十到几百毫秒，务必在后台线程执行（线程需自行 CoInitialize）。
std::vector<LaunchAppEntry> ScanAll();

// 提取条目图标（走 IconCache 磁盘缓存）。同样应在后台线程调用。
IconBitmap LoadIcon(const LaunchAppEntry& entry, int desiredPx = 128);

}  // namespace AppScanner
