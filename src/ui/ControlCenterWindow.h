#pragma once

#include <functional>
#include <string>
#include <vector>

#include "app/Theme.h"

class CompositionHost;
class GraphicsDevice;

// 控制中心里每个可交互区域的语义。value 参数仅对滑块类动作有意义。
enum ControlCenterAction {
    kCcToggleWifi = 1,
    kCcToggleBluetooth,
    kCcToggleDarkMode,
    kCcOpenNightLight,
    kCcSetVolume,
    kCcSetBrightness,
    kCcToggleTaskbarTransparent,
    kCcToggleDesktopIcons,
    kCcToggleAutoHideDock,
    kCcOpenSystemSettings,
    kCcOpenWifiSettings,
    kCcOpenBluetoothSettings,
};

// 面板展示所需的状态快照，由宿主（DockWindow）在每次 Show / 动作后刷新。
struct ControlCenterState {
    bool wifiAvailable = false;
    bool wifiOn = false;
    bool bluetoothAvailable = false;
    bool bluetoothOn = false;
    bool darkMode = false;

    bool volumeAvailable = false;
    float volume = 1.0f;
    bool muted = false;

    bool brightnessAvailable = false;
    int brightness = -1;  // -1 表示读不到

    bool taskbarTransparent = false;
    bool desktopIconsHidden = false;
    bool autoHideDock = false;
};

// 仿 macOS 控制中心：毛玻璃圆角面板 + 快捷开关磁贴 + 亮度/音量滑杆。
// 与右键菜单同构：复用主 CompositionHost 的 Compositor，另建 DesktopWindowTarget。
class ControlCenterWindow {
public:
    using ActionCallback = std::function<void(int action, float value)>;

    ControlCenterWindow() = default;
    ControlCenterWindow(const ControlCenterWindow&) = delete;
    ControlCenterWindow& operator=(const ControlCenterWindow&) = delete;
    ~ControlCenterWindow();

    void Initialize(HINSTANCE hInst, CompositionHost& host, GraphicsDevice& gfx);
    void Show(int anchorScreenX, int anchorScreenY, const Theme& theme, float dpiScale,
              const ControlCenterState& state, ActionCallback onAction);
    void Hide();
    bool IsVisible() const { return m_visible; }

    // 宿主在外部状态变化（音量键、任务栏开关等）后刷新面板内容。
    void UpdateState(const ControlCenterState& state);

private:
    enum class HitKind { None, Tile, Slider };

    struct HitRect {
        float left = 0.0f;
        float top = 0.0f;
        float right = 0.0f;
        float bottom = 0.0f;
        HitKind kind = HitKind::None;
        int action = 0;
        bool enabled = true;
    };

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    void Layout();
    void RebuildBackdropBrush();
    void RedrawShadow();
    void RedrawContent();
    int HitTest(float dipX, float dipY) const;
    void ApplySliderValue(int hitIndex, float dipX);
    void ActivateTile(int hitIndex);

    HINSTANCE m_hInst = nullptr;
    CompositionHost* m_host = nullptr;
    GraphicsDevice* m_gfx = nullptr;

    HWND m_hwnd = nullptr;
    wuc::Desktop::DesktopWindowTarget m_target{nullptr};
    wuc::ContainerVisual m_root{nullptr};
    wuc::SpriteVisual m_shadow{nullptr};
    wuc::ContainerVisual m_plate{nullptr};
    wuc::CompositionRoundedRectangleGeometry m_clipGeometry{nullptr};
    wuc::SpriteVisual m_backdrop{nullptr};
    wuc::SpriteVisual m_tint{nullptr};
    wuc::CompositionColorBrush m_tintBrush{nullptr};
    wuc::SpriteVisual m_content{nullptr};

    wuc::CompositionBackdropBrush m_hostBackdrop{nullptr};
    wuc::CompositionDrawingSurface m_shadowSurface{nullptr};
    wuc::CompositionDrawingSurface m_contentSurface{nullptr};
    winrt::com_ptr<IDWriteTextFormat> m_titleFormat;
    winrt::com_ptr<IDWriteTextFormat> m_subFormat;

    bool m_backdropSupported = false;
    bool m_visible = false;
    Theme m_theme{};
    float m_dpiScale = 1.0f;
    float m_panelWidthDip = 320.0f;
    float m_panelHeightDip = 424.0f;
    float m_shadowPadDip = 14.0f;
    int m_anchorX = 0;
    int m_anchorY = 0;

    ControlCenterState m_state{};
    std::vector<HitRect> m_hits;
    int m_hoverIndex = -1;
    int m_pressedIndex = -1;
    int m_draggingSlider = -1;
    ActionCallback m_onAction;
};
