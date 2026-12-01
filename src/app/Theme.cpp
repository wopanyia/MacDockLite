#include "pch.h"

#include "app/Theme.h"

namespace {

bool ReadPersonalizeDword(const wchar_t* name, DWORD fallback) {
    DWORD val = fallback;
    DWORD size = sizeof(val);
    const LSTATUS st = RegGetValueW(
        HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
        name,
        RRF_RT_REG_DWORD,
        nullptr,
        &val,
        &size);
    if (st != ERROR_SUCCESS) return fallback != 0;
    return val != 0;
}

bool IsHighContrastActive() {
    HIGHCONTRASTW hc{};
    hc.cbSize = sizeof(hc);
    return SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0) &&
           (hc.dwFlags & HCF_HIGHCONTRASTON) != 0;
}

}  // namespace

Theme Theme::Dark(bool transparency) {
    Theme t;
    t.dark = true;
    t.transparency = transparency;
    // iOS 26 / macOS Tahoe 液态玻璃（暗色）：低浊度冰透着底 + 明亮折射高光，彻底摒弃死板黑线
    t.tint = {20, 24, 34, 82};
    t.solidTint = {28, 30, 38, 232};
    t.outerBorder = {255, 255, 255, 42};
    t.innerTop = {255, 255, 255, 132};
    t.innerBottom = {210, 228, 255, 58};
    t.separator = {255, 255, 255, 76};
    t.indicator = {255, 255, 255, 235};
    t.tooltipTint = {26, 30, 42, 132};
    t.tooltipSolidTint = {34, 38, 48, 238};
    t.tooltipBorder = {255, 255, 255, 86};
    t.tooltipText = {248, 250, 255, 255};
    t.noiseOpacity = transparency ? 0.012f : 0.008f;
    t.shadowOpacity = 0.34f;
    return t;
}

Theme Theme::Light(bool transparency) {
    Theme t;
    t.dark = false;
    t.transparency = transparency;
    // iOS 26 / macOS Tahoe 液态玻璃（浅色）：晶莹雪白光学着底 + 强折射白边
    t.tint = {244, 248, 255, 96};
    t.solidTint = {242, 246, 252, 236};
    t.outerBorder = {255, 255, 255, 138};
    t.innerTop = {255, 255, 255, 238};
    t.innerBottom = {235, 244, 255, 138};
    t.separator = {18, 24, 38, 52};
    t.indicator = {24, 28, 36, 220};
    t.tooltipTint = {248, 250, 255, 146};
    t.tooltipSolidTint = {244, 247, 252, 240};
    t.tooltipBorder = {255, 255, 255, 160};
    t.tooltipText = {20, 22, 28, 255};
    t.noiseOpacity = transparency ? 0.010f : 0.006f;
    t.shadowOpacity = 0.22f;
    return t;
}

Theme Theme::Detect() {
    const bool lightApps = ReadPersonalizeDword(L"AppsUseLightTheme", 1);
    bool transparency = ReadPersonalizeDword(L"EnableTransparency", 1);
    if (IsHighContrastActive()) transparency = false;
    return lightApps ? Light(transparency) : Dark(transparency);
}

Theme Theme::WithGlassOpacity(float opacity) const {
    Theme copy = *this;
    const float clamped = std::clamp(opacity, 0.14f, 0.92f);
    copy.tint.a = static_cast<uint8_t>(std::lround(clamped * 255.0f));
    return copy;
}
