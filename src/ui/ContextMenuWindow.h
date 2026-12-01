#pragma once

#include <functional>
#include <string>
#include <vector>

#include "app/Theme.h"

class CompositionHost;
class GraphicsDevice;

struct ContextMenuItem {
    int id = 0;
    std::wstring label;
    bool enabled = true;
    bool checked = false;
    bool destructive = false;  // 如「强制退出」，悬停高亮采用 macOS 警示红
    bool separator = false;
    std::vector<ContextMenuItem> children;  // 非空表示父项，悬停展开二级菜单

    static ContextMenuItem Separator() {
        ContextMenuItem it;
        it.separator = true;
        it.enabled = false;
        return it;
    }
};

// 仿 macOS 风格毛玻璃右键弹出菜单（原生 Composition 模糊 + D2D 自绘圆角胶囊高亮）。
class ContextMenuWindow {
public:
    using SelectCallback = std::function<void(int id)>;

    ContextMenuWindow() = default;
    ContextMenuWindow(const ContextMenuWindow&) = delete;
    ContextMenuWindow& operator=(const ContextMenuWindow&) = delete;
    ~ContextMenuWindow();

    void Initialize(HINSTANCE hInst, CompositionHost& host, GraphicsDevice& gfx, bool noActivate = false);
    void Show(int anchorScreenX, int anchorScreenY, const std::vector<ContextMenuItem>& items,
              const Theme& theme, float dpiScale, SelectCallback onSelect);
    void Hide();
    bool IsVisible() const { return m_visible; }

private:
    struct ItemRect {
        float topDip = 0.0f;
        float bottomDip = 0.0f;
    };

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    void RebuildBackdropBrush();
    void RedrawShadow();
    void RedrawContent();
    int HitTestItem(float dipX, float dipY) const;
    void ActivateItem(int index);
    void OpenSubmenu(int index);   // 悬停父项时在右侧展开二级菜单
    void CloseSubmenu();           // 关闭子菜单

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
    winrt::com_ptr<IDWriteTextFormat> m_textFormat;

    bool m_backdropSupported = false;
    bool m_visible = false;
    Theme m_theme{};
    float m_dpiScale = 1.0f;
    float m_menuWidthDip = 180.0f;
    float m_menuHeightDip = 100.0f;
    float m_shadowPadDip = 12.0f;

    std::vector<ContextMenuItem> m_items;
    std::vector<ItemRect> m_itemRects;
    int m_hoverIndex = -1;
    SelectCallback m_onSelect;

    // 二级子菜单（复用同一窗口类，独立实例）
    std::unique_ptr<ContextMenuWindow> m_submenu;
    int m_openSubmenuIndex = -1;  // 当前展开子菜单的父项索引
};
