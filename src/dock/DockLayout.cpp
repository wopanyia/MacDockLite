#include "pch.h"

#include "core/MathUtil.h"
#include "dock/DockLayout.h"

namespace {

float SlotBaseExtent(DockSlotKind kind, const DockConfig& cfg) {
    if (kind == DockSlotKind::Separator) return 2.0f;
    return cfg.iconSize;
}

float ComputeGapBetween(const DockSlotInput& a, const DockSlotInput& b, const DockConfig& cfg) {
    const float avgScale = 0.5f * (a.scale + b.scale);
    const float factor = 1.0f + 0.25f * std::max(0.0f, avgScale - 1.0f);
    const float vis = std::min(a.appearance, b.appearance);
    return cfg.iconSpacing * factor * vis;
}

}  // namespace

DockOrientation DockLayout::ParseOrientation(const std::wstring& position) {
    if (position == L"left") return DockOrientation::Left;
    if (position == L"right") return DockOrientation::Right;
    return DockOrientation::Bottom;
}

std::vector<float> DockLayout::ComputeRestCenters(const std::vector<DockSlotKind>& kinds,
                                                  const DockConfig& cfg) {
    const size_t n = kinds.size();
    std::vector<float> centers(n, 0.0f);
    if (n == 0) return centers;

    float total = 0.0f;
    for (size_t i = 0; i < n; ++i) {
        total += SlotBaseExtent(kinds[i], cfg);
        if (i + 1 < n) total += cfg.iconSpacing;
    }

    float c = -total * 0.5f;
    for (size_t i = 0; i < n; ++i) {
        const float w = SlotBaseExtent(kinds[i], cfg);
        centers[i] = c + w * 0.5f;
        c += w + (i + 1 < n ? cfg.iconSpacing : 0.0f);
    }
    return centers;
}

std::vector<float> DockLayout::ComputeTargetScales(const std::vector<DockSlotKind>& kinds,
                                                   const std::vector<float>& centers,
                                                   float mouseAxisFromCenter, bool hovering,
                                                   const DockConfig& cfg) {
    const size_t n = std::min(kinds.size(), centers.size());
    std::vector<float> targets(kinds.size(), 1.0f);
    if (!hovering || n == 0 || cfg.magnification <= 1.0f) return targets;

    const float pitch = cfg.iconSize + cfg.iconSpacing;
    const float sigma = std::max(12.0f, cfg.sigmaIcons * pitch);
    const float invTwoSigmaSq = 1.0f / (2.0f * sigma * sigma);
    const float gain = cfg.magnification - 1.0f;

    for (size_t i = 0; i < n; ++i) {
        if (kinds[i] == DockSlotKind::Separator) {
            targets[i] = 1.0f;
            continue;
        }
        const float d = mouseAxisFromCenter - centers[i];
        targets[i] = 1.0f + gain * std::exp(-(d * d) * invTwoSigmaSq);
    }
    return targets;
}

DockLayoutResult DockLayout::Compute(const std::vector<DockSlotInput>& inputs, float containerWidth,
                                     float containerHeight, const DockConfig& cfg, int insertGapSlot,
                                     float insertGapWidth) {
    DockLayoutResult out;
    out.orientation = ParseOrientation(cfg.dockPosition);
    const bool vertical = (out.orientation != DockOrientation::Bottom);
    const size_t n = inputs.size();
    out.items.resize(n);

    const float plateThick = cfg.iconSize + cfg.paddingY * 2.0f;
    const float clampedGapWidth = std::max(0.0f, insertGapWidth);

    std::vector<float> extents(n, 0.0f);
    std::vector<float> gaps(n > 1 ? n - 1 : 0, 0.0f);
    float innerLen = clampedGapWidth;

    for (size_t i = 0; i < n; ++i) {
        const auto& in = inputs[i];
        const float vis = mathx::Clamp(in.appearance, 0.0f, 1.0f);
        extents[i] = (in.kind == DockSlotKind::Separator) ? 2.0f : cfg.iconSize * in.scale * vis;
        innerLen += extents[i];
        if (i + 1 < n) {
            gaps[i] = ComputeGapBetween(in, inputs[i + 1], cfg);
            innerLen += gaps[i];
        }
    }

    const float plateLen = innerLen + cfg.paddingX * 2.0f;

    if (!vertical) {
        // ---- 底部水平 Dock ----
        const float plateBottom = containerHeight - cfg.bottomMargin;
        const float plateY = plateBottom - plateThick - cfg.dockOffsetY;
        const float baselineY = plateY + plateThick - cfg.paddingY;
        const float indicatorY = plateY + plateThick - 3.2f;

        out.plateWidth = plateLen;
        out.plateHeight = plateThick;
        out.plateX = (containerWidth - out.plateWidth) * 0.5f + cfg.dockOffsetX;
        out.plateY = plateY;

        float cursorX = out.plateX + cfg.paddingX;
        float minTop = plateY;
        bool gapApplied = false;

        for (size_t i = 0; i < n; ++i) {
            if (!gapApplied && insertGapSlot >= 0 && static_cast<size_t>(insertGapSlot) == i) {
                cursorX += clampedGapWidth;
                gapApplied = true;
            }

            const auto& in = inputs[i];
            DockItemLayout item;
            item.kind = in.kind;
            item.scale = in.scale;
            item.baseX = cursorX;

            if (in.kind == DockSlotKind::Separator) {
                const float sepH = std::max(16.0f, plateThick - 18.0f);
                item.width = 1.5f;
                item.height = sepH;
                item.x = cursorX + in.shiftX;
                item.y = plateY + (plateThick - sepH) * 0.5f;
                item.centerX = item.x + item.width * 0.5f;
                item.centerY = item.y + item.height * 0.5f;
                item.indicatorX = item.centerX;
                item.indicatorY = indicatorY;
            } else {
                const float sz = cfg.iconSize * in.scale;
                const float vis = mathx::Clamp(in.appearance, 0.0f, 1.0f);
                const float drawW = sz * vis * in.squashX;
                const float drawH = sz * vis * in.squashY;
                const float slotCenterX = cursorX + extents[i] * 0.5f + in.shiftX;
                const float lift = std::max(0.0f, in.scale - 1.0f) * 3.0f * vis;

                item.width = drawW;
                item.height = drawH;
                item.x = slotCenterX - drawW * 0.5f;
                item.y = baselineY - drawH - lift - in.jumpOffset;
                item.centerX = slotCenterX;
                item.centerY = item.y + drawH * 0.5f;
                item.indicatorX = slotCenterX;
                item.indicatorY = indicatorY;

                minTop = std::min(minTop, baselineY - sz * vis - lift);
            }

            out.items[i] = item;
            cursorX += extents[i] + (i + 1 < n ? gaps[i] : 0.0f);
        }

        out.interactiveLeft = out.plateX;
        out.interactiveTop = minTop;
        out.interactiveRight = out.plateX + out.plateWidth;
        out.interactiveBottom = plateBottom;
        return out;
    }

    // ---- 左侧 / 右侧竖排 Dock ----
    const bool isLeft = (out.orientation == DockOrientation::Left);
    const float plateX = isLeft ? (cfg.bottomMargin + cfg.dockOffsetY)
                                : (containerWidth - cfg.bottomMargin - plateThick - cfg.dockOffsetY);
    const float plateY = (containerHeight - plateLen) * 0.5f + cfg.dockOffsetX;
    const float baselineX = isLeft ? (plateX + cfg.paddingY) : (plateX + plateThick - cfg.paddingY);
    const float indicatorX = isLeft ? (plateX + 3.2f) : (plateX + plateThick - 3.2f);

    out.plateX = plateX;
    out.plateY = plateY;
    out.plateWidth = plateThick;
    out.plateHeight = plateLen;

    float cursorY = plateY + cfg.paddingX;
    float minLeft = plateX;
    float maxRight = plateX + plateThick;
    bool gapApplied = false;

    for (size_t i = 0; i < n; ++i) {
        if (!gapApplied && insertGapSlot >= 0 && static_cast<size_t>(insertGapSlot) == i) {
            cursorY += clampedGapWidth;
            gapApplied = true;
        }

        const auto& in = inputs[i];
        DockItemLayout item;
        item.kind = in.kind;
        item.scale = in.scale;
        item.baseX = cursorY;

        if (in.kind == DockSlotKind::Separator) {
            const float sepW = std::max(16.0f, plateThick - 18.0f);
            item.width = sepW;
            item.height = 1.5f;
            item.x = plateX + (plateThick - sepW) * 0.5f;
            item.y = cursorY + in.shiftX;
            item.centerX = item.x + item.width * 0.5f;
            item.centerY = item.y + item.height * 0.5f;
            item.indicatorX = indicatorX;
            item.indicatorY = item.centerY;
        } else {
            const float sz = cfg.iconSize * in.scale;
            const float vis = mathx::Clamp(in.appearance, 0.0f, 1.0f);
            const float drawW = sz * vis * in.squashY;
            const float drawH = sz * vis * in.squashX;
            const float slotCenterY = cursorY + extents[i] * 0.5f + in.shiftX;
            const float lift = std::max(0.0f, in.scale - 1.0f) * 3.0f * vis;

            item.width = drawW;
            item.height = drawH;
            if (isLeft) {
                item.x = baselineX + lift + in.jumpOffset;
                maxRight = std::max(maxRight, baselineX + sz * vis + lift);
            } else {
                item.x = baselineX - drawW - lift - in.jumpOffset;
                minLeft = std::min(minLeft, baselineX - sz * vis - lift);
            }
            item.y = slotCenterY - drawH * 0.5f;
            item.centerX = item.x + drawW * 0.5f;
            item.centerY = slotCenterY;
            item.indicatorX = indicatorX;
            item.indicatorY = slotCenterY;
        }

        out.items[i] = item;
        cursorY += extents[i] + (i + 1 < n ? gaps[i] : 0.0f);
    }

    out.interactiveLeft = minLeft;
    out.interactiveTop = plateY;
    out.interactiveRight = maxRight;
    out.interactiveBottom = plateY + plateLen;
    return out;
}

int DockLayout::HitTest(const DockLayoutResult& layout, float dipX, float dipY) {
    const bool vertical = (layout.orientation != DockOrientation::Bottom);
    if (!vertical) {
        if (dipY < layout.interactiveTop - 6.0f || dipY > layout.interactiveBottom) return -1;
        if (dipX < layout.interactiveLeft || dipX > layout.interactiveRight) return -1;
    } else {
        if (dipX < layout.interactiveLeft - 6.0f || dipX > layout.interactiveRight + 6.0f) return -1;
        if (dipY < layout.interactiveTop || dipY > layout.interactiveBottom) return -1;
    }

    int best = -1;
    float bestDist = 1e9f;
    for (size_t i = 0; i < layout.items.size(); ++i) {
        const auto& item = layout.items[i];
        if (item.kind == DockSlotKind::Separator) continue;
        if (!vertical) {
            if (dipX >= item.x - 4.0f && dipX <= item.x + item.width + 4.0f &&
                dipY >= item.y - 6.0f && dipY <= layout.interactiveBottom) {
                const float d = std::fabs(dipX - item.centerX);
                if (d < bestDist) {
                    bestDist = d;
                    best = static_cast<int>(i);
                }
            }
        } else {
            if (dipY >= item.y - 4.0f && dipY <= item.y + item.height + 4.0f &&
                dipX >= layout.interactiveLeft - 6.0f && dipX <= layout.interactiveRight + 6.0f) {
                const float d = std::fabs(dipY - item.centerY);
                if (d < bestDist) {
                    bestDist = d;
                    best = static_cast<int>(i);
                }
            }
        }
    }
    return best;
}

int DockLayout::ComputeDragInsertSlot(const DockLayoutResult& layout, float dipAxisCoord,
                                      size_t fixedCount) {
    const bool vertical = (layout.orientation != DockOrientation::Bottom);
    int slot = 0;
    const size_t maxEnd = std::min(layout.items.size(), fixedCount);
    for (size_t i = 0; i < maxEnd; ++i) {
        const auto k = layout.items[i].kind;
        if (k == DockSlotKind::Separator || k == DockSlotKind::Recent) break;
        const float center = vertical ? layout.items[i].centerY : layout.items[i].centerX;
        if (dipAxisCoord > center) slot = static_cast<int>(i + 1);
    }
    return std::clamp(slot, 0, static_cast<int>(fixedCount));
}

BounceSample DockLayout::SampleBounce(float elapsedSec, float maxJumpHeight, float periodSec) {
    if (elapsedSec < 0.0f || periodSec <= 0.01f) return {};
    const float u = std::fmod(elapsedSec, periodSec) / periodSec;
    constexpr float kAirRatio = 0.84f;
    if (u <= kAirRatio) {
        const float p = u / kAirRatio;
        const float arc = 4.0f * p * (1.0f - p);
        const float mid = std::sin(p * mathx::kPi);
        return {arc * maxJumpHeight, 1.0f - 0.04f * mid, 1.0f + 0.05f * mid};
    }
    const float q = (u - kAirRatio) / (1.0f - kAirRatio);
    const float squash = std::sin(q * mathx::kPi);
    return {0.0f, 1.0f + 0.12f * squash, 1.0f - 0.14f * squash};
}
