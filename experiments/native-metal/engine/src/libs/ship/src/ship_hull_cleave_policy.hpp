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
    const bool isNuclear = safeDirect > 0.f;

    bool shouldCleave = false;
    if (isNuclear)
    {
        // Nuclear blasts cleave only near ground zero (or closer-mid on already crippled/dead hulls).
        shouldCleave = (safeDirect >= .58f) || ((wasDead || remainingFrac <= .30f) && safeDirect >= .40f);
    }
    else
    {
        // Conventional ordnance never chops a healthy ship in half on one hit unless it is
        // catastrophic overkill (>135% max HP on a small hull); otherwise requires crippled/dead hull + heavy blow.
        const bool catastrophicOverkill = !wasDead && damageFrac >= 1.35f;
        const bool crippledBreak = (wasDead || remainingFrac <= .22f) &&
            (damageFrac >= .45f || (!wasDead && damageWork >= safeCur * 1.45f && damageFrac >= .35f));
        shouldCleave = catastrophicOverkill || crippledBreak;
    }
    if (!shouldCleave) return out;

    out.shouldCleave = true;
    out.multiSplit = (isNuclear && safeDirect >= .86f && damageFrac >= 1.5f);
    out.strength = std::clamp(isNuclear ? safeDirect : std::min(.85f, damageFrac * .55f), .30f, .95f);
    return out;
}
}
