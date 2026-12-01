#pragma once

#include <cstdint>
#include <string>
#include <vector>

struct IconBitmap {
    int width = 0;
    int height = 0;
    // 预乘 Alpha 的 BGRA 像素数据（每像素 4 字节，行对齐紧凑）。
    std::vector<uint8_t> bgra;

    bool Empty() const { return width <= 0 || height <= 0 || bgra.empty(); }
};

namespace IconExtractor {
// 从 .exe / .lnk / UWP (shell:AppsFolder\...) / ms-settings: 等目标提取高分辨率透明通道图标。
// 返回像素已转换为 Premultiplied BGRA，直接匹配 Direct2D / CompositionDrawingSurface。
IconBitmap Extract(const std::wstring& target, int desiredSizePx = 256);

// 提取系统内置 Stock 图标（如回收站空/满 SIID_RECYCLER / SIID_RECYCLERFULL），优先 256px。
IconBitmap ExtractStock(SHSTOCKICONID siid, int desiredSizePx = 256);

// 将 HICON 转换为预乘 BGRA 位图。
IconBitmap FromHIcon(HICON hIcon, int targetSize = 256);

// 为运行中窗口提取图标（优先通过 exe/AUMID 提取高清图标，失败回退到窗口 HICON）。
IconBitmap ExtractForWindow(HWND hwnd, const std::wstring& exePath, const std::wstring& aumid,
                            int desiredSizePx = 256);

// 直接解码自定义图标图片（.png / .ico / .jpg / .bmp）。
IconBitmap ExtractFileImage(const std::wstring& imagePath, int desiredSizePx = 256);
}  // namespace IconExtractor
