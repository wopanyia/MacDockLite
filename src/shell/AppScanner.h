#pragma once

#include <string>
#include <vector>

#include "shell/IconExtractor.h"

// 启动台使用的一个「应用」条目。
struct LaunchAppEntry {
    std::wstring name;      // 显示名（本地化名称）
    std::wstring target;    // 启动目标：shell:AppsFolder\<AUMID> 或快捷方式绝对路径
    std::wstring iconHint;  // 图标提取目标（一般与 target 相同）
};

namespace AppScanner {

// 枚举 shell:AppsFolder（Windows「所有应用」列表）：UWP 应用 + 开始菜单中的 Win32 快捷方式。
// 该调用会做多次 Shell/COM 操作，耗时数百毫秒，务必在后台线程执行（线程需自行 CoInitialize）。
std::vector<LaunchAppEntry> ScanAll();

// 提取条目图标（PKEY 走 IconCache 磁盘缓存；首次冷启动较慢）。同样应在后台线程调用。
IconBitmap LoadIcon(const LaunchAppEntry& entry, int desiredPx = 128);

}  // namespace AppScanner
