#pragma once
#include <algorithm>
#include <cmath>

namespace storm::ship
{
struct HullCleavageDecision
{
    bool shouldCleave = false;
    bool multiSplit = false;
    float strength = 0.f;
};

// Single source of truth for hull structural cleavage across all damage sources
// (nuclear blasts, conventional missiles, thermobaric hits, overkill damage).
inline HullCleavageDecision evaluateHullCleavage(
    float damageWork,
    float maxHP,
    float curHP,
    bool wasDead,
    float directStrength = 0.f)
{
    HullCleavageDecision out{};
    if (!std::isfinite(damageWork) || damageWork <= 0.f) return out;
    const float safeMax = std::max(400.f, std::isfinite(maxHP) ? maxHP : 400.f);
    const float safeCur = wasDead ? 0.f : std::max(0.f, std::isfinite(curHP) ? curHP : 0.f);
    const float safeDirect = std::clamp(std::isfinite(directStrength) ? directStrength : 0.f, 0.f, 1.f);
    const float damageFrac = damageWork / safeMax;
    const float remainingFrac = wasDead ? 0.f : std::clamp((safeCur - damageWork) / safeMax, 0.f, 1.f);
    const bool overkill = !wasDead && damageWork >= std::max(safeCur * 1.15f, safeMax * .32f);
    const float effectiveLoad = damageFrac + (wasDead ? .30f : (1.f - remainingFrac) * .35f) + safeDirect * .45f;
    if (effectiveLoad < .55f && !overkill && safeDirect < .35f) return out;
    out.shouldCleave = true;
    out.multiSplit = (effectiveLoad >= 1.25f) || (safeDirect >= .65f);
    out.strength = std::clamp(std::max(safeDirect, (effectiveLoad - .25f) * .65f), .38f, .98f);
    return out;
}
}
