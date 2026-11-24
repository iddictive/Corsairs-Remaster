#pragma once

#include "dx9render.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace storm::rigging
{
inline float SmoothCoverage(float lo, float hi, float value)
{
    const float t = std::clamp((value - lo) / (hi - lo), 0.f, 1.f);
    return t * t * (3.f - 2.f * t);
}

// Retain the original cutout while the widest line or closest part of the
// group still has a useful screen footprint. Do not widen any geometry.
inline uint32_t CoverageByte(float viewDepth, float hullReach, float width, float pixelScale, float rangeFraction)
{
    if (!(rangeFraction < 1.f))
        return 0;
    if (!std::isfinite(rangeFraction) || rangeFraction < 0.f ||
        !std::isfinite(viewDepth) || !std::isfinite(hullReach) || !std::isfinite(width) ||
        !std::isfinite(pixelScale) || width <= 0.f || pixelScale <= 0.f || viewDepth <= hullReach)
        return 255;
    const float pixels = width * pixelScale / (viewDepth - hullReach);
    const float detail = SmoothCoverage(0.15f, 1.55f, pixels);
    // Feather the last part of the old range, without extending it.
    const float range = 1.f - SmoothCoverage(0.72f, 1.f, rangeFraction);
    return static_cast<uint32_t>(255.f * detail * range + 0.5f);
}

inline bool TextureMinifies(float viewDepth, float hullReach, float tileLength, float pixelScale, float sourceTexels)
{
    const float nearest = viewDepth - hullReach;
    return std::isfinite(nearest) && std::isfinite(tileLength) && std::isfinite(pixelScale) &&
           nearest > 0.f && tileLength > 0.f && pixelScale > 0.f &&
           tileLength * pixelScale < sourceTexels * nearest;
}

struct ScreenCoverage
{
    CVECTOR forward{0.f};
    float pixelScale = 0.f;

    explicit ScreenCoverage(VDX9RENDER &render)
    {
        storm_render::Viewport viewport{};
        storm_render::Matrix projection{}, view{};
        if (render.GetViewport(&viewport) != storm_render::result::ok || !viewport.Width || !viewport.Height)
            return;
        render.GetTransform(storm_render::TransformProjection, &projection);
        if (!(projection._34 > 0.f) || !std::isfinite(projection._34) || projection._44 != 0.f)
            return; // Preserve the legacy path outside the normal perspective view.
        render.GetTransform(storm_render::TransformView, &view);
        forward = CVECTOR(view._13, view._23, view._33);
        pixelScale = 0.5f * std::max(viewport.Width * std::abs(projection._11),
                                    viewport.Height * std::abs(projection._22)) / projection._34;
    }

    uint32_t ForGroup(const CVECTOR &offset, const CVECTOR &boxSize, float tanHalfFov, float maxRange,
                      float width) const
    {
        const float metric = (~offset) * tanHalfFov;
        if (!(metric < maxRange))
            return 0;
        const float hullReach = 0.55f * std::sqrt(~boxSize);
        return CoverageByte(offset | forward, hullReach, width, pixelScale, metric / maxRange);
    }

    bool Minifies(const CVECTOR &offset, const CVECTOR &boxSize, float tileLength, float texels) const
    {
        return TextureMinifies(offset | forward, 0.55f * std::sqrt(~boxSize), tileLength, pixelScale, texels);
    }
};

struct DrawCoverage
{
    uint32_t opacity = 0;
    bool blend = false;
};

inline DrawCoverage GroupDraw(uint32_t opacity)
{
    return {opacity, opacity < 255};
}

inline DrawCoverage GroupDraw(DrawCoverage coverage) { return coverage; }

// Move each unresolved group or minified rung texture into the stock blended,
// read-only depth pass. A minified texture can blend at full group opacity.
// Keep opaque draws first and submit no group twice.
template <typename Render, typename Coverage, typename Draw>
bool DrawCoveragePasses(Render &render, int groups, const char *solid, const char *blended,
                        Coverage coverage, Draw draw)
{
    bool hasSolid = false, hasBlended = false, submitted = false;
    for (int i = 0; i < groups && !(hasSolid && hasBlended); ++i)
    {
        const auto [alpha, blend] = GroupDraw(coverage(i));
        hasSolid |= alpha && !blend;
        hasBlended |= alpha && blend;
    }
    const auto pass = [&](const char *technique, bool blendedGroup, bool fallback) {
        if (!render.TechniqueExecuteStart(technique))
            return false;
        do
        {
            for (int i = 0; i < groups; ++i)
            {
                const auto [alpha, blend] = GroupDraw(coverage(i));
                if (alpha && blend == blendedGroup)
                {
                    draw(i, ((fallback ? 255u : alpha) << 24) | 0xffffffu);
                    submitted = true;
                }
            }
        } while (render.TechniqueExecuteNext());
        return true;
    };
    if (hasSolid)
        pass(solid, false, false);
    if (hasBlended && !pass(blended, true, false))
        pass(solid, true, true);
    return submitted;
}
} // namespace storm::rigging
