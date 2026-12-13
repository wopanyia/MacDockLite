#include "pch.h"

#include "app/Config.h"
#include "core/Log.h"
#include "core/MathUtil.h"
#include "core/StringUtil.h"

using winrt::Windows::Data::Json::JsonArray;
using winrt::Windows::Data::Json::JsonObject;
using winrt::Windows::Data::Json::JsonValue;
using winrt::Windows::Data::Json::JsonValueType;

namespace {

// Dock 上"控制面板"固定项的目标。用绝对路径（带 %WINDIR% 变量），
// 这样 IconExtractor 能直接取到控制面板自身的图标，Launcher 也能直接 CreateProcess。
constexpr const wchar_t* kControlPanelTarget = L"%WINDIR%\\System32\\control.exe";
constexpr const wchar_t* kControlPanelName = L"控制面板";

std::wstring ReadStringOr(const JsonObject& obj, std::wstring_view key, const std::wstring& def) {
    if (!obj.HasKey(key)) return def;
    const auto val = obj.Lookup(key);
    if (val.ValueType() == JsonValueType::String) return std::wstring(val.GetString());
    return def;
}

float ReadFloatOr(const JsonObject& obj, std::wstring_view key, float def, float lo, float hi) {
    if (!obj.HasKey(key)) return def;
    const auto val = obj.Lookup(key);
    if (val.ValueType() == JsonValueType::Number) {
        return mathx::Clamp(static_cast<float>(val.GetNumber()), lo, hi);
    }
    return def;
}

bool ReadBoolOr(const JsonObject& obj, std::wstring_view key, bool def) {
    if (!obj.HasKey(key)) return def;
    const auto val = obj.Lookup(key);
    if (val.ValueType() == JsonValueType::Boolean) return val.GetBoolean();
    return def;
}

void AppendIfValid(std::vector<DockItemConfig>& list, const std::wstring& name, const std::wstring& target) {
    const std::wstring expanded = Str::ExpandEnv(target);
    const bool isProtocol = expanded.find(L':') != std::wstring::npos &&
                            (expanded.size() < 2 || expanded[1] != L':');
    if (isProtocol || GetFileAttributesW(expanded.c_str()) != INVALID_FILE_ATTRIBUTES) {
        list.push_back({name, target, L"", L""});
    }
}

DockConfig CreateDefaultConfig() {
    DockConfig cfg;
    AppendIfValid(cfg.pinned, L"访达 (资源管理器)", L"%WINDIR%\\explorer.exe");
    AppendIfValid(cfg.pinned, L"Microsoft Edge",
                  L"%ProgramFiles(x86)%\\Microsoft\\Edge\\Application\\msedge.exe");
    AppendIfValid(cfg.pinned, L"Google Chrome", L"%ProgramFiles%\\Google\\Chrome\\Application\\chrome.exe");
    AppendIfValid(cfg.pinned, L"终端", L"%LOCALAPPDATA%\\Microsoft\\WindowsApps\\wt.exe");
    AppendIfValid(cfg.pinned, L"备忘录 (记事本)", L"%WINDIR%\\System32\\notepad.exe");
    AppendIfValid(cfg.pinned, L"计算器", L"shell:AppsFolder\\Microsoft.WindowsCalculator_8wekyb3d8bbwe!App");
    // 控制面板 + 任务管理器作为默认固定项（删除后可通过"重置配置"恢复）。
    // Win10 上直接开控制面板比 ms-settings: 更直观，也和 macOS 的"系统设置"图标位置一致。
    AppendIfValid(cfg.pinned, L"控制面板", kControlPanelTarget);
    AppendIfValid(cfg.pinned, L"任务管理器", L"%WINDIR%\\System32\\Taskmgr.exe");

    if (cfg.pinned.empty()) {
        cfg.pinned.push_back({L"访达 (资源管理器)", L"%WINDIR%\\explorer.exe", L"", L""});
        cfg.pinned.push_back({L"备忘录 (记事本)", L"%WINDIR%\\System32\\notepad.exe", L"", L""});
    }
    return cfg;
}

}  // namespace

std::wstring DockConfig::ConfigPath() {
    return Str::RoamingDataDir() + L"\\config.json";
}

DockConfig DockConfig::ResetToDefault() {
    const std::wstring path = ConfigPath();
    std::error_code ec;
    std::filesystem::remove(path, ec);
    DockConfig cfg = CreateDefaultConfig();
    cfg.Save();
    return cfg;
}

DockConfig DockConfig::LoadOrCreateDefault() {
    const std::wstring path = ConfigPath();
    std::ifstream ifs(std::filesystem::path(path), std::ios::binary);
    if (!ifs.is_open()) {
        DockConfig cfg = CreateDefaultConfig();
        cfg.Save();
        return cfg;
    }

    std::string raw((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    ifs.close();
    if (raw.size() >= 3 && static_cast<uint8_t>(raw[0]) == 0xEF && static_cast<uint8_t>(raw[1]) == 0xBB &&
        static_cast<uint8_t>(raw[2]) == 0xBF) {
        raw.erase(0, 3);
    }

    JsonObject root{nullptr};
    if (!JsonObject::TryParse(Str::FromUtf8(raw), root)) {
        LOG(L"Config parse failed, falling back to default");
        return CreateDefaultConfig();
    }

    DockConfig cfg;
    cfg.configVersion = static_cast<int>(ReadFloatOr(root, L"configVersion", 1.0f, 1.0f, 100.0f));
    cfg.iconSize = ReadFloatOr(root, L"iconSize", cfg.iconSize, 28.0f, 96.0f);
    cfg.magnification = ReadFloatOr(root, L"magnification", cfg.magnification, 1.0f, 2.5f);
    cfg.sigmaIcons = ReadFloatOr(root, L"sigmaIcons", cfg.sigmaIcons, 0.8f, 3.0f);
    cfg.iconSpacing = ReadFloatOr(root, L"iconSpacing", cfg.iconSpacing, 2.0f, 24.0f);
    cfg.paddingX = ReadFloatOr(root, L"paddingX", cfg.paddingX, 4.0f, 32.0f);
    cfg.paddingY = ReadFloatOr(root, L"paddingY", cfg.paddingY, 4.0f, 24.0f);
    cfg.bottomMargin = ReadFloatOr(root, L"bottomMargin", cfg.bottomMargin, 0.0f, 64.0f);
    cfg.cornerRadius = ReadFloatOr(root, L"cornerRadius", cfg.cornerRadius, 4.0f, 36.0f);
    cfg.blurRadius = ReadFloatOr(root, L"blurRadius", cfg.blurRadius, 6.0f, 44.0f);
    cfg.glassOpacity = ReadFloatOr(root, L"glassOpacity", cfg.glassOpacity, 0.15f, 0.92f);
    cfg.springResponse = ReadFloatOr(root, L"springResponse", cfg.springResponse, 0.06f, 0.60f);
    cfg.springDamping = ReadFloatOr(root, L"springDamping", cfg.springDamping, 0.40f, 1.30f);
    cfg.separatorWidth = ReadFloatOr(root, L"separatorWidth", cfg.separatorWidth, 8.0f, 28.0f);
    cfg.tooltipDelayMs = ReadFloatOr(root, L"tooltipDelayMs", cfg.tooltipDelayMs, 0.0f, 800.0f);
    cfg.hideRevealDelayMs = ReadFloatOr(root, L"hideRevealDelayMs", cfg.hideRevealDelayMs, 0.0f, 1000.0f);

    cfg.dockTheme = ReadStringOr(root, L"dockTheme", cfg.dockTheme);
    if (cfg.dockTheme != L"sequoia_glass" && cfg.dockTheme != L"obsidian_noir" &&
        cfg.dockTheme != L"pearl_frost" && cfg.dockTheme != L"aurora_neon" &&
        cfg.dockTheme != L"minimal_float") {
        cfg.dockTheme = L"sequoia_glass";
    }
    cfg.indicatorStyle = ReadStringOr(root, L"indicatorStyle", cfg.indicatorStyle);
    if (cfg.indicatorStyle != L"dot" && cfg.indicatorStyle != L"pill" && cfg.indicatorStyle != L"none") {
        cfg.indicatorStyle = L"dot";
    }
    cfg.indicatorColor = ReadStringOr(root, L"indicatorColor", cfg.indicatorColor);
    if (cfg.indicatorColor != L"white" && cfg.indicatorColor != L"blue" &&
        cfg.indicatorColor != L"green" && cfg.indicatorColor != L"red" && cfg.indicatorColor != L"orange") {
        cfg.indicatorColor = L"white";
    }
    cfg.useMacSystemIcons = ReadBoolOr(root, L"useMacSystemIcons", cfg.useMacSystemIcons);

    cfg.dockPosition = ReadStringOr(root, L"dockPosition", cfg.dockPosition);
    if (cfg.dockPosition != L"bottom" && cfg.dockPosition != L"left" && cfg.dockPosition != L"right") {
        cfg.dockPosition = L"bottom";
    }
    cfg.dockOffsetX = ReadFloatOr(root, L"dockOffsetX", cfg.dockOffsetX, -2000.0f, 2000.0f);
    cfg.dockOffsetY = ReadFloatOr(root, L"dockOffsetY", cfg.dockOffsetY, -2000.0f, 2000.0f);
    cfg.followMouseMonitor = ReadBoolOr(root, L"followMouseMonitor", cfg.followMouseMonitor);
    cfg.taskbarMode = ReadStringOr(root, L"taskbarMode", cfg.taskbarMode);
    if (cfg.taskbarMode != L"keep" && cfg.taskbarMode != L"hide" && cfg.taskbarMode != L"appbar") {
        cfg.taskbarMode = L"hide";
    }

    cfg.showRecycleBin = ReadBoolOr(root, L"showRecycleBin", cfg.showRecycleBin);
    cfg.showRunningUnpinned = ReadBoolOr(root, L"showRunningUnpinned", cfg.showRunningUnpinned);
    cfg.enableBounce = ReadBoolOr(root, L"enableBounce", cfg.enableBounce);
    cfg.enableTooltip = ReadBoolOr(root, L"enableTooltip", cfg.enableTooltip);
    cfg.smartHide = ReadBoolOr(root, L"smartHide", cfg.smartHide);
    cfg.hideOnFullscreen = ReadBoolOr(root, L"hideOnFullscreen", cfg.hideOnFullscreen);
    cfg.lockDock = ReadBoolOr(root, L"lockDock", cfg.lockDock);
    cfg.hideDesktopIcons = ReadBoolOr(root, L"hideDesktopIcons", cfg.hideDesktopIcons);
    cfg.autoStart = ReadBoolOr(root, L"autoStart", cfg.autoStart);
    cfg.autoHideDock = ReadBoolOr(root, L"autoHideDock", cfg.autoHideDock);
    cfg.dockOnTop = ReadBoolOr(root, L"dockOnTop", cfg.dockOnTop);
    cfg.dockMoveMode = ReadBoolOr(root, L"dockMoveMode", cfg.dockMoveMode);

    cfg.showLaunchpad = ReadBoolOr(root, L"showLaunchpad", cfg.showLaunchpad);
    cfg.showControlCenter = ReadBoolOr(root, L"showControlCenter", cfg.showControlCenter);
    cfg.showDesktopIcon = ReadBoolOr(root, L"showDesktopIcon", cfg.showDesktopIcon);
    cfg.doubleClickDesktopToggles =
        ReadBoolOr(root, L"doubleClickDesktopToggles", cfg.doubleClickDesktopToggles);
    cfg.taskbarTransparent = ReadBoolOr(root, L"taskbarTransparent", cfg.taskbarTransparent);

    cfg.hotkeyModifiers = static_cast<unsigned int>(
        ReadFloatOr(root, L"hotkeyModifiers", static_cast<float>(cfg.hotkeyModifiers), 0.0f, 0xFFFF));
    cfg.hotkeyKey = static_cast<unsigned int>(
        ReadFloatOr(root, L"hotkeyKey", static_cast<float>(cfg.hotkeyKey), 0.0f, 0xFF));
    cfg.hotkeyEnabled = ReadBoolOr(root, L"hotkeyEnabled", cfg.hotkeyEnabled);
    cfg.hotkeyShowSeconds = ReadFloatOr(root, L"hotkeyShowSeconds", cfg.hotkeyShowSeconds, 1.0f, 60.0f);

    if (root.HasKey(L"pinned")) {
        const auto val = root.Lookup(L"pinned");
        if (val.ValueType() == JsonValueType::Array) {
            for (const auto& elem : val.GetArray()) {
                if (elem.ValueType() != JsonValueType::Object) continue;
                const JsonObject item = elem.GetObject();
                const std::wstring target = ReadStringOr(item, L"target", L"");
                if (target.empty()) continue;
                DockItemConfig entry;
                entry.name = ReadStringOr(item, L"name", target);
                entry.target = target;
                entry.args = ReadStringOr(item, L"args", L"");
                entry.customIcon = ReadStringOr(item, L"customIcon", L"");
                cfg.pinned.push_back(std::move(entry));
            }
        }
    }

    if (cfg.pinned.empty()) cfg.pinned = CreateDefaultConfig().pinned;

    // 旧版配置迁移：Dock 上原本固定的是"系统设置"(ms-settings:)，现在统一改成"控制面板"(control.exe)。
    // 只迁移由默认项生成的那一条（名字叫"系统设置"/"设置"且指向 ms-settings:），
    // 用户自己拖进来的 ms-settings 快捷方式不动。
    std::vector<std::wstring> replacedTargets;
    for (auto it = cfg.pinned.begin(); it != cfg.pinned.end();) {
        const bool isSettings = _wcsnicmp(it->target.c_str(), L"ms-settings:", 12) == 0;
        const bool isDefaultName = it->name == L"系统设置" || it->name == L"设置";
        if (!isSettings || !isDefaultName) {
            ++it;
            continue;
        }
        replacedTargets.push_back(it->target);
        // 已经另有控制面板固定项时，直接把这条重复的系统设置删掉。
        const bool already = std::any_of(cfg.pinned.begin(), cfg.pinned.end(), [](const DockItemConfig& p) {
            return _wcsicmp(p.target.c_str(), kControlPanelTarget) == 0;
        });
        if (already) {
            it = cfg.pinned.erase(it);
            continue;
        }
        it->name = kControlPanelName;
        it->target = kControlPanelTarget;
        it->customIcon.clear();
        ++it;
    }

    // 固定图标顺序（可选的 slotOrder 数组）
    if (root.HasKey(L"slotOrder")) {
        const auto val = root.Lookup(L"slotOrder");
        if (val.ValueType() == JsonValueType::Array) {
            for (const auto& elem : val.GetArray()) {
                if (elem.ValueType() == JsonValueType::String) {
                    cfg.slotOrder.push_back(std::wstring(elem.GetString()));
                }
            }
        }
    }

    // 承接上面的"系统设置 → 控制面板"迁移：slotOrder 里的标记也要一起换掉，
    // 否则旧的 p:ms-settings: 找不到对应 pinned，图标会被兜底逻辑甩到末尾。
    if (!replacedTargets.empty()) {
        for (auto& token : cfg.slotOrder) {
            for (const auto& oldTarget : replacedTargets) {
                if (token == L"p:" + oldTarget) token = L"p:" + std::wstring(kControlPanelTarget);
            }
        }
    }

    // 旧版配置迁移：老 slotOrder 里没有启动台/控制中心标记，按新版默认位置补进去，
    // 否则升级后用户在 Dock 上永远看不到这两个新图标。
    if (!cfg.slotOrder.empty()) {
        auto hasToken = [&cfg](const wchar_t* token) {
            for (const auto& t : cfg.slotOrder) {
                if (t == token) return true;
            }
            return false;
        };
        if (cfg.showLaunchpad && !hasToken(L"launchpad")) {
            cfg.slotOrder.insert(cfg.slotOrder.begin(), L"launchpad");
        }
        if (cfg.showControlCenter && !hasToken(L"controlcenter")) {
            auto at = std::find(cfg.slotOrder.begin(), cfg.slotOrder.end(), L"settings");
            if (at == cfg.slotOrder.end()) at = std::find(cfg.slotOrder.begin(), cfg.slotOrder.end(), L"desktop");
            if (at == cfg.slotOrder.end()) at = cfg.slotOrder.end();
            cfg.slotOrder.insert(at, L"controlcenter");
        }
        // 关闭了常驻图标则同步剔除，避免重新开启后残留重复项。
        if (!cfg.showLaunchpad) {
            cfg.slotOrder.erase(std::remove(cfg.slotOrder.begin(), cfg.slotOrder.end(), L"launchpad"),
                               cfg.slotOrder.end());
        }
        if (!cfg.showControlCenter) {
            cfg.slotOrder.erase(std::remove(cfg.slotOrder.begin(), cfg.slotOrder.end(), L"controlcenter"),
                               cfg.slotOrder.end());
        }
    }

    return cfg;
}

bool DockConfig::Save() const {
    const std::wstring path = ConfigPath();
    const std::wstring dir = Str::ParentDirectory(path);
    if (!dir.empty()) SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);

    JsonObject root;
    root.Insert(L"configVersion", JsonValue::CreateNumberValue(1));
    root.Insert(L"iconSize", JsonValue::CreateNumberValue(iconSize));
    root.Insert(L"magnification", JsonValue::CreateNumberValue(magnification));
    root.Insert(L"sigmaIcons", JsonValue::CreateNumberValue(sigmaIcons));
    root.Insert(L"iconSpacing", JsonValue::CreateNumberValue(iconSpacing));
    root.Insert(L"paddingX", JsonValue::CreateNumberValue(paddingX));
    root.Insert(L"paddingY", JsonValue::CreateNumberValue(paddingY));
    root.Insert(L"bottomMargin", JsonValue::CreateNumberValue(bottomMargin));
    root.Insert(L"cornerRadius", JsonValue::CreateNumberValue(cornerRadius));
    root.Insert(L"blurRadius", JsonValue::CreateNumberValue(blurRadius));
    root.Insert(L"glassOpacity", JsonValue::CreateNumberValue(glassOpacity));
    root.Insert(L"springResponse", JsonValue::CreateNumberValue(springResponse));
    root.Insert(L"springDamping", JsonValue::CreateNumberValue(springDamping));
    root.Insert(L"separatorWidth", JsonValue::CreateNumberValue(separatorWidth));
    root.Insert(L"tooltipDelayMs", JsonValue::CreateNumberValue(tooltipDelayMs));
    root.Insert(L"hideRevealDelayMs", JsonValue::CreateNumberValue(hideRevealDelayMs));

    root.Insert(L"dockTheme", JsonValue::CreateStringValue(dockTheme));
    root.Insert(L"indicatorStyle", JsonValue::CreateStringValue(indicatorStyle));
    root.Insert(L"indicatorColor", JsonValue::CreateStringValue(indicatorColor));
    root.Insert(L"useMacSystemIcons", JsonValue::CreateBooleanValue(useMacSystemIcons));

    root.Insert(L"dockPosition", JsonValue::CreateStringValue(dockPosition));
    root.Insert(L"dockOffsetX", JsonValue::CreateNumberValue(dockOffsetX));
    root.Insert(L"dockOffsetY", JsonValue::CreateNumberValue(dockOffsetY));
    root.Insert(L"followMouseMonitor", JsonValue::CreateBooleanValue(followMouseMonitor));
    root.Insert(L"taskbarMode", JsonValue::CreateStringValue(taskbarMode));

    root.Insert(L"showRecycleBin", JsonValue::CreateBooleanValue(showRecycleBin));
    root.Insert(L"showRunningUnpinned", JsonValue::CreateBooleanValue(showRunningUnpinned));
    root.Insert(L"enableBounce", JsonValue::CreateBooleanValue(enableBounce));
    root.Insert(L"enableTooltip", JsonValue::CreateBooleanValue(enableTooltip));
    root.Insert(L"smartHide", JsonValue::CreateBooleanValue(smartHide));
    root.Insert(L"hideOnFullscreen", JsonValue::CreateBooleanValue(hideOnFullscreen));
    root.Insert(L"lockDock", JsonValue::CreateBooleanValue(lockDock));
    root.Insert(L"hideDesktopIcons", JsonValue::CreateBooleanValue(hideDesktopIcons));
    root.Insert(L"autoStart", JsonValue::CreateBooleanValue(autoStart));
    root.Insert(L"autoHideDock", JsonValue::CreateBooleanValue(autoHideDock));
    root.Insert(L"dockOnTop", JsonValue::CreateBooleanValue(dockOnTop));
    root.Insert(L"dockMoveMode", JsonValue::CreateBooleanValue(dockMoveMode));

    root.Insert(L"showLaunchpad", JsonValue::CreateBooleanValue(showLaunchpad));
    root.Insert(L"showControlCenter", JsonValue::CreateBooleanValue(showControlCenter));
    root.Insert(L"showDesktopIcon", JsonValue::CreateBooleanValue(showDesktopIcon));
    root.Insert(L"doubleClickDesktopToggles", JsonValue::CreateBooleanValue(doubleClickDesktopToggles));
    root.Insert(L"taskbarTransparent", JsonValue::CreateBooleanValue(taskbarTransparent));

    root.Insert(L"hotkeyModifiers", JsonValue::CreateNumberValue(hotkeyModifiers));
    root.Insert(L"hotkeyKey", JsonValue::CreateNumberValue(hotkeyKey));
    root.Insert(L"hotkeyEnabled", JsonValue::CreateBooleanValue(hotkeyEnabled));
    root.Insert(L"hotkeyShowSeconds", JsonValue::CreateNumberValue(hotkeyShowSeconds));

    JsonArray arr;
    for (const auto& p : pinned) {
        JsonObject item;
        item.Insert(L"name", JsonValue::CreateStringValue(p.name));
        item.Insert(L"target", JsonValue::CreateStringValue(p.target));
        if (!p.args.empty()) item.Insert(L"args", JsonValue::CreateStringValue(p.args));
        if (!p.customIcon.empty()) item.Insert(L"customIcon", JsonValue::CreateStringValue(p.customIcon));
        arr.Append(item);
    }
    root.Insert(L"pinned", arr);

    JsonArray orderArr;
    for (const auto& s : slotOrder) orderArr.Append(JsonValue::CreateStringValue(s));
    root.Insert(L"slotOrder", orderArr);

    const std::string utf8 = Str::ToUtf8(root.Stringify());
    std::ofstream ofs(std::filesystem::path(path), std::ios::binary | std::ios::trunc);
    if (!ofs.is_open()) return false;
    ofs.write(utf8.data(), static_cast<std::streamsize>(utf8.size()));
    return ofs.good();
}
