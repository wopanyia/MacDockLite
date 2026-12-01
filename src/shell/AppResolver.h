#pragma once

#include <string>

struct ResolvedAppIdentity {
    std::wstring displayName;   // 友好显示名称（用于 Tooltip / 拖入固定）
    std::wstring targetPath;    // 规范化的启动目标或真实 exe 路径
    std::wstring exePathLower;  // 小写规范完整 exe 路径（如适用）
    std::wstring exeNameLower;  // 小写文件名（如 "msedge.exe"）
    std::wstring aumidLower;    // 小写 UWP AUMID（如适用）
};

namespace AppResolver {

// 规范化路径（展开环境变量、小写化）。
std::wstring NormalizeLower(const std::wstring& s);

// 解析 .lnk 快捷方式，返回指向的目标路径（非 .lnk 或失败返回空）。
std::wstring ResolveShortcutTarget(const std::wstring& lnkPath);

// 解析 WindowsApps App Execution Alias（IO_REPARSE_TAG_APPEXECLINK），得到 AUMID 与真实 exe 路径。
bool ResolveAppExecAlias(const std::wstring& path, std::wstring& outAumid, std::wstring& outRealExe);

// 从配置目标（.exe / .lnk / shell:AppsFolder\... / ms-settings:）构建匹配身份。
ResolvedAppIdentity ResolveConfigTarget(const std::wstring& target, const std::wstring& fallbackName = L"");

// 从拖入的文件路径（.exe / .lnk / 文件夹）提取友好显示名。
std::wstring FriendlyNameForPath(const std::wstring& path);

// 判断两个身份是否属于同一个应用程序。
bool Matches(const ResolvedAppIdentity& pinned, const std::wstring& winExeLower,
             const std::wstring& winAumidLower);

}  // namespace AppResolver
