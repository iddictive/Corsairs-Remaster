#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace storm::metal::audio {
struct VariationState {
    static constexpr std::size_t noChoice = static_cast<std::size_t>(-1);
    std::uint32_t seed{};
    std::size_t previous{noChoice};
};
struct VariationChoice {
    VariationState next{};
    float gain{1.f};
    float pitch{1.f};
};

inline std::uint32_t VariationSeed(std::string_view alias, std::uint32_t salt = 0)
{
    std::uint32_t seed = 2166136261u ^ salt;
    for (unsigned char c : alias) seed = (seed ^ c) * 16777619u;
    return seed ? seed : 0x243f6a88u;
}

inline float VariationUnit(std::uint32_t &seed)
{
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    // Exact half-open [0, 1) even when converted to float.
    return float(seed >> 8) * (1.f / 16777216.f);
}

inline bool SameVariationAsset(std::string_view first, std::string_view second)
{
    const auto canonical = [](unsigned char ch) {
        if (ch == '/') return static_cast<unsigned char>('\\');
        if (ch >= 'A' && ch <= 'Z') return static_cast<unsigned char>(ch + ('a'-'A'));
        return ch;
    };
    if (first.size() != second.size()) return false;
    for (std::size_t n = 0; n < first.size(); ++n)
        if (canonical(first[n]) != canonical(second[n])) return false;
    return true;
}

// Staged decision: commit result.next only after the event is actually
// admitted, so an inaudible/failed request cannot change the next audible take.
template <class Choices>
VariationChoice PlanEnvironmentVariation(const Choices &choices, VariationState state, std::string_view key,
                                         std::uint32_t salt = 0)
{
    if (!state.seed) state.seed = VariationSeed(key, salt);
    const bool hasPrevious = state.previous < choices.size();
    const auto weight = [](float value) -> double { return std::isfinite(value) && value > 0.f ? value : 0.f; };
    const auto repeated = [&](std::size_t index) {
        return hasPrevious && SameVariationAsset(choices[index].name, choices[state.previous].name);
    };
    double total = 0.0, alternative = 0.0;
    for (std::size_t i = 0; i < choices.size(); ++i) {
        const double w = weight(choices[i].weight);
        total += w;
        if (!repeated(i)) alternative += w;
    }
    if (!(total > 0.0)) return {state};
    double cursor = VariationUnit(state.seed) * (alternative > 0.0 ? alternative : total);
    std::size_t pick = VariationState::noChoice;
    for (std::size_t i = 0; i < choices.size(); ++i) {
        const auto w = weight(choices[i].weight);
        if (w == 0.0 || (alternative > 0.0 && repeated(i))) continue;
        pick = i;
        if (cursor < w) break;
        cursor -= w;
    }
    state.previous = pick;
    // Bounded ornament, not a new primary volume/pitch control.
    const float gain = .94f + .12f * VariationUnit(state.seed);
    const float pitch = .975f + .05f * VariationUnit(state.seed);
    return {state, gain, pitch};
}
}
