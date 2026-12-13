#pragma once

#include <string>
#include <vector>

#include "app/Config.h"

enum class DockOrientation {
    Bottom,
    Left,
    Right,
};

enum class DockSlotKind {
    Pinned,        // 用户固定应用
    Separator,     // 固定区与右侧区之间的分割线
    Recent,        // 未固定但正在运行的应用
    Trash,         // 系统回收站
    Settings,      // 常驻设置按钮
    ShowDesktop,   // 常驻桌面按钮（切换桌面图标显隐）
    Launchpad,     // 启动台（全屏应用网格）
    ControlCenter, // 控制中心（快捷开关面板）
};

struct DockSlotInput {
    DockSlotKind kind = DockSlotKind::Pinned;
    float scale = 1.0f;        // 鱼眼缩放倍率
    float appearance = 1.0f;   // 出现/消失过渡宽度比例 [0, 1]
    float shiftX = 0.0f;       // 重排让位瞬态主轴偏移（DIP）
    float jumpOffset = 0.0f;   // Bounce 朝桌面内侧跳起偏移（DIP）
    float squashX = 1.0f;      // 弹跳挤压主轴倍率
    float squashY = 1.0f;      // 弹跳挤压副轴倍率
};

struct DockItemLayout {
    DockSlotKind kind = DockSlotKind::Pinned;
    float x = 0.0f;   // 绘制左上角 X（DIP）
    float y = 0.0f;   // 绘制左上角 Y（DIP，含跳动与挤压）
    float width = 48.0f;
    float height = 48.0f;
    float baseX = 0.0f;  // 主轴槽位起点（Bottom 为 X，Left/Right 为 Y）
    float scale = 1.0f;
    float centerX = 0.0f;
    float centerY = 0.0f;
    float indicatorX = 0.0f;
    float indicatorY = 0.0f;
};

struct DockLayoutResult {
    DockOrientation orientation = DockOrientation::Bottom;
    float plateX = 0.0f;
    float plateY = 0.0f;
    float plateWidth = 0.0f;
    float plateHeight = 0.0f;
    float interactiveLeft = 0.0f;
    float interactiveTop = 0.0f;
    float interactiveRight = 0.0f;
    float interactiveBottom = 0.0f;
    std::vector<DockItemLayout> items;
};

struct BounceSample {
    float jumpY = 0.0f;
    float scaleX = 1.0f;
    float scaleY = 1.0f;
};

namespace DockLayout {

DockOrientation ParseOrientation(const std::wstring& position);

// 计算带分割线的未放大槽位主轴中心坐标（相对于容器主轴中心）。
std::vector<float> ComputeRestCenters(const std::vector<DockSlotKind>& kinds, const DockConfig& cfg);

// 根据鼠标主轴位置与是否悬停，计算每个槽位的目标缩放倍率（高斯鱼眼曲线）。
std::vector<float> ComputeTargetScales(const std::vector<DockSlotKind>& kinds,
                                       const std::vector<float>& centers, float mouseAxisFromCenter,
                                       bool hovering, const DockConfig& cfg);

// 根据各槽位输入状态及可选的拖拽占位空隙，计算完整布局（支持 Bottom / Left / Right，单位：DIP）。
DockLayoutResult Compute(const std::vector<DockSlotInput>& inputs, float containerWidth,
                         float containerHeight, const DockConfig& cfg, int insertGapSlot = -1,
                         float insertGapWidth = 0.0f);

// 命中测试：返回鼠标所在图标索引（跳过分割线），未命中返回 -1。
int HitTest(const DockLayoutResult& layout, float dipX, float dipY);

// 根据指针主轴坐标计算拖拽应插入的槽位下标（落在固定图标区间内）。
int ComputeDragInsertSlot(const DockLayoutResult& layout, float dipAxisCoord, size_t fixedEndIndex);

// 采样 macOS 风格弹跳 + 落地挤压曲线。
BounceSample SampleBounce(float elapsedSec, float maxJumpHeight, float periodSec = 0.62f);

}  // namespace DockLayout
