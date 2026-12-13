#pragma once

// MacDock Lite 主窗口：仅实现 macOS 风格程序坞（Dock）。
// 双窗口结构：m_renderHwnd 负责 Composition 渲染，m_inputHwnd 负责命中测试与拖放。

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "app/Config.h"
#include "app/Theme.h"
#include "core/Spring.h"
#include "dock/DockEffects.h"
#include "dock/DockLayout.h"
#include "dock/DockTooltip.h"
#include "dock/DockZOrder.h"
#include "render/CompositionHost.h"
#include "render/GlassPlate.h"
#include "render/GraphicsDevice.h"
#include "shell/AppResolver.h"
#include "shell/DesktopIcons.h"
#include "shell/DropTarget.h"
#include "shell/FullscreenDetector.h"
#include "shell/IconExtractor.h"
#include "shell/RecycleBin.h"
#include "shell/TaskbarAppearance.h"
#include "shell/TaskbarController.h"
#include "shell/WindowTracker.h"
#include "ui/ContextMenuWindow.h"
#include "ui/ControlCenterWindow.h"
#include "ui/LaunchpadWindow.h"

class DockWindow {
public:
    using WakeCallback = std::function<void()>;

    DockWindow() = default;
    DockWindow(const DockWindow&) = delete;
    DockWindow& operator=(const DockWindow&) = delete;
    ~DockWindow();

    void Create(HINSTANCE hInst, const DockConfig& config, WakeCallback onWake);
    void ReloadConfig(const DockConfig& config);
    void HandleDeviceLost();

    // 推进一帧动画并应用到 Composition 视觉树，返回是否仍有动画在运行。
    bool Step(float dt);

    HWND RenderHwnd() const { return m_renderHwnd; }
    HWND InputHwnd() const { return m_inputHwnd; }

private:
    struct ItemEntry {
        DockSlotKind kind = DockSlotKind::Pinned;
        DockItemConfig config;
        ResolvedAppIdentity identity;
        std::wstring recentKey;
        std::vector<TrackedWindow> windows;
        std::vector<DWORD> pids;

        IconBitmap bitmap;
        wuc::SpriteVisual visual{nullptr};
        wuc::CompositionSurfaceBrush brush{nullptr};
        wuc::CompositionDrawingSurface surface{nullptr};
        wuc::CompositionColorBrush separatorBrush{nullptr};
        wuc::SpriteVisual indicatorVisual{nullptr};

        Spring scale{1.0f, 0.0f, 1.0f};
        Spring pressDim{1.0f, 0.0f, 1.0f};
        Spring appearance{1.0f, 0.0f, 1.0f};
        Spring shiftX{0.0f, 0.0f, 0.0f};
        Spring indicatorOpacity{0.0f, 0.0f, 0.0f};

        bool running = false;
        int bouncesRemaining = 0;
        float bounceElapsed = -1.0f;
        float prevLayoutX = 0.0f;
        bool hasPrevLayoutX = false;
    };

    enum class DragPhase { None, Pending, Active };

    static LRESULT CALLBACK RenderWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK InputWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    LRESULT HandleRenderMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleInputMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    void UpdateMonitorMetrics(HMONITOR preferredMonitor = nullptr);
    void ApplyTaskbarMode();
    void RebuildPlate();
    void RebuildVisuals();
    IconBitmap ExtractItemIcon(const DockItemConfig& cfg, int extractPx);
    std::unique_ptr<ItemEntry> CreateIconEntry(DockSlotKind kind, const DockItemConfig& cfg, IconBitmap bmp);
    std::unique_ptr<ItemEntry> CreateSeparatorEntry();
    void EnsureSeparator();
    void UploadItemSurface(ItemEntry& item);
    void RefreshTrashIcon(bool hasItems);
    void SyncRunningApps();
    void CheckOcclusion();
    void CheckMultiMonitorFollow();
    // 触边探测（移植 Lume DockSummonEdge）：用光标位置而不是窗口命中判定。
    void ProbeEdge();
    // 依据当前状态决定是否需要临时置顶。
    void SyncZOrderState();
    void ApplyLayout(const DockLayoutResult& layout);
    void SyncInputWindowBounds(const DockLayoutResult& layout);
    void ApplyTheme(const Theme& theme);
    void Wake();

    // 内部拖拽重排 & 拖出移除
    void BeginDragFrom(size_t index, float dipX, float dipY);
    void UpdateDrag(float dipX, float dipY);
    void FinishDrag(bool commit);
    void CancelDrag();
    void SyncPinnedToConfig();
    size_t FixedCount() const;  // 可拖动重排的固定图标数量（Pinned+Settings+ShowDesktop+Trash）
    int FindTrashIndex() const;
    static bool IsFixedKind(DockSlotKind kind);

    // 外部 OLE 拖放（拖入固定 / 拖入回收站）
    void RegisterExternalDropTarget();
    void RevokeExternalDropTarget();
    DWORD HandleExternalDragOver(POINT screenPt, const std::vector<std::wstring>& paths);
    void HandleExternalDragLeave();
    void HandleExternalDrop(POINT screenPt, const std::vector<std::wstring>& paths);

    // 右键菜单与配置写入
    void ShowItemContextMenu(size_t index, int anchorScreenX, int anchorScreenY);
    void ShowGlobalContextMenu(int anchorScreenX, int anchorScreenY);
    void PinRecentItem(size_t index);
    void UnpinItem(size_t index, bool withPuff);
    bool IsTargetPinned(const std::wstring& target) const;
    void AddDockItem(const DockItemConfig& cfg);
    void ChooseAndAddDockItem();
    void ChooseCustomIcon(const std::wstring& pinnedTarget);
    void ClearCustomIcon(const std::wstring& pinnedTarget);
    void SetDockTheme(const std::wstring& themeId);
    void SetIndicatorStyle(const std::wstring& style);
    void SetIndicatorColor(const std::wstring& color);
    void SetTaskbarMode(const std::wstring& mode);
    void ToggleSmartHide();
    void ToggleLockDock();
    void ToggleDesktopIcons();
    void ToggleAutoStart();
    void ToggleAutoHideDock();
    void ResetDock();

    // ---- 启动台 / 控制中心 ----
    void ShowLaunchpad();
    void ToggleLaunchpad();
    void ShowControlCenter();

    // ---- 桌面图标双击切换 ----
    void HandleDesktopDoubleClick(int screenX, int screenY);

    // ---- 任务栏透明 ----
    void ApplyTaskbarAppearance();

    // 整栏位置边界钳制（保证底托不超出屏幕）
    void ClampDockOffsets();
    // 方向键微调位置：0=左 1=右 2=上 3=下
    void NudgeDockPosition(int dir);

    // 全局热键呼出
    void RegisterHotKey();
    void UnregisterHotKey();
    void BeginHotkeyRecord();
    void ApplyHotkeyRecord(unsigned int modifiers, unsigned int key);

    void CreateTrayIcon();
    void RemoveTrayIcon();
    void ShowTrayBalloon(const wchar_t* title, const wchar_t* text);

    HINSTANCE m_hInst = nullptr;
    DockConfig m_config;
    Theme m_theme;
    WakeCallback m_onWake;

    HWND m_renderHwnd = nullptr;
    HWND m_inputHwnd = nullptr;
    HMONITOR m_monitor = nullptr;
    NOTIFYICONDATAW m_trayIcon{};
    bool m_trayAdded = false;

    GraphicsDevice m_gfx;
    CompositionHost m_comp;
    GlassPlate m_plate;
    DockEffects m_effects;
    DockTooltip m_tooltip;
    RecycleBin m_recycleBin;
    WindowTracker m_windowTracker;
    TaskbarController m_taskbar;
    TaskbarAppearance m_taskbarAppearance;
    ContextMenuWindow m_contextMenu;
    LaunchpadWindow m_launchpad;
    ControlCenterWindow m_controlCenter;
    DesktopDoubleClickWatcher m_desktopTap;
    DockDropTarget* m_dropTarget = nullptr;

    wuc::ContainerVisual m_dockStage{nullptr};
    wuc::ContainerVisual m_itemsLayer{nullptr};
    wuc::ContainerVisual m_dragLayer{nullptr};
    std::vector<std::unique_ptr<ItemEntry>> m_items;

    float m_dpiScale = 1.0f;
    int m_monitorLeftPx = 0;
    int m_monitorTopPx = 0;
    int m_monitorRightPx = 1920;
    int m_monitorBottomPx = 1080;
    int m_windowLeftPx = 0;
    int m_windowTopPx = 860;
    int m_windowWidthPx = 1920;
    int m_windowHeightPx = 220;
    float m_containerDipW = 1920.0f;
    float m_containerDipH = 220.0f;

    bool m_pointerInside = false;
    bool m_trackingLeave = false;

    // explorer 崩溃风暴看门狗：短时间内反复重启说明有东西在和 shell 打架，
    // 立刻把自己动过的东西全部还原并停手（宁可少个功能，也不能让桌面黑闪）。
    int m_explorerStrikes = 0;
    ULONGLONG m_lastExplorerRestartTick = 0;
    bool m_explorerPanic = false;
    bool m_releasingCapture = false;
    float m_pointerDipX = 0.0f;
    float m_pointerDipY = 0.0f;
    int m_pressedIndex = -1;
    RECT m_lastInputRectPx{};
    DockLayoutResult m_layout{};

    // 内部拖拽状态
    DragPhase m_dragPhase = DragPhase::None;
    std::unique_ptr<ItemEntry> m_draggedItem;
    float m_dragStartDipX = 0.0f;
    float m_dragStartDipY = 0.0f;
    float m_dragGrabOffsetX = 0.0f;
    float m_dragGrabOffsetY = 0.0f;
    float m_dragCurCenterDipX = 0.0f;
    float m_dragCurCenterDipY = 0.0f;
    float m_dragDrawSizeDip = 48.0f;
    float m_dragDrawWidthDip = 48.0f;
    float m_dragDrawHeightDip = 48.0f;
    int m_dragOriginalSlot = -1;
    int m_insertGapSlot = -1;
    bool m_dragDetached = false;
    bool m_layoutStructureChanged = false;
    Spring m_insertGapWidth{0.0f, 0.0f, 0.0f};
    Spring m_dragOpacity{1.0f, 0.0f, 1.0f};

    // 外部 OLE 拖放状态
    bool m_extDropActive = false;
    bool m_extDropOverTrash = false;

    // 右键（仅用于弹出菜单，不再支持拖动整栏）
    bool m_rightButtonDown = false;
    float m_rightStartDipX = 0.0f;
    float m_rightStartDipY = 0.0f;

    // 位置微调模式：方向键移动 Dock（dockMoveMode 开关打开时生效）
    bool m_moveKeyDown[4] = {false, false, false, false};
    float m_moveKeyHold[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    float m_moveKeyRepeat[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    float m_moveSaveTimer = 0.0f;

    // 智能隐藏 / 全屏避让状态
    bool m_occludedHide = false;
    bool m_fullscreenActive = false;
    bool m_revealActive = false;
    bool m_revealPending = false;
    float m_revealHoldSec = 0.0f;
    float m_hideCooldownSec = 0.0f;
    Spring m_hideProgress{0.0f, 0.0f, 0.0f};

    // 自动隐藏 + 快捷键呼出状态
    bool m_hotkeyRegistered = false;
    bool m_hotkeyRevealActive = false;  // 快捷键呼出后处于展示状态
    float m_hotkeyRevealTimer = 0.0f;   // 等待鼠标到达 Dock 的剩余时长（秒）
    bool m_hotkeyRevealEngaged = false; // 鼠标已经到达过 Dock：此后由鼠标进出决定显隐
    float m_hotkeyRevealLeaveSec = 0.0f;// 鼠标离开 Dock 后的收起延迟计时
    bool m_recordingHotkey = false;     // 正在录制快捷键

    // ---- 触边呼出（移植 Lume DockSummonEdge）----
    DockZOrder m_zorder;
    bool m_edgeHeld = false;       // 光标停留在停靠边附近（进 2px 触发，退 8px 解除）
    bool m_cursorOverPlate = false;// 光标落在「当前可见的 Dock 面板」上
    bool m_inputBandShrunk = false;// 输入窗口是否已收缩成 3px 触边条（带滞回）
    float m_autoHideLinger = 0.0f; // 收起前的驻留计时，防抖
    bool m_dockOverlapped = false; // 是否有窗口压住 Dock 所在区域（自动隐藏只在被压住时才收）
    float m_pressStaleSec = 0.0f;  // 「按键已抬起但 UNUP 还没到」的宽限计时，避免快点击被吞
    float m_zTickAccum = 0.0f;     // 任务栏透明补偿计时
};
