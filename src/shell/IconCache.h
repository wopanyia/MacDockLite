#pragma once

#include <string>

#include "shell/IconExtractor.h"

namespace IconCache {

// 初始化磁盘缓存目录（通常为 %LOCALAPPDATA%\MacDock\cache）。
void Init(const std::wstring& cacheDir);

// 按键查询磁盘 PNG 缓存（返回预乘 BGRA IconBitmap；未命中返回空）。
IconBitmap Load(const std::wstring& cacheKey);

// 将预乘 BGRA IconBitmap 编码为透明 PNG 写入本地缓存。
void Save(const std::wstring& cacheKey, const IconBitmap& bmp);

// 基于规范化路径、文件最后修改时间（如适用）与尺寸生成稳定缓存键。
std::wstring MakeKey(const std::wstring& target, int desiredSizePx);

}  // namespace IconCache
