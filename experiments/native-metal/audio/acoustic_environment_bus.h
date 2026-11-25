#pragma once

#include "acoustic_environment.h"
#include "third_party/miniaudio.h"
#include <algorithm>
#include <atomic>
#include <cstring>
#include <optional>
#include <string_view>

namespace storm::metal::audio
{
constexpr AcousticSpace ClassifyAcousticSpace(std::string_view locationType, bool coastalTown, float depth)
{
    if (depth > 0.f) return AcousticSpace::submerged;
    if (locationType == "town" && coastalTown) return AcousticSpace::shoreline;
    if (locationType == "house" || locationType == "shop" || locationType == "tavern" ||
        locationType == "residence" || locationType == "shipyard")
        return AcousticSpace::interior;
    return AcousticSpace::openWater; // Outdoors and unknown sailing coast stay unprocessed.
}

// Stock foley aliases called by the spatial character path. Exclude already
// reverberant church/echo assets and all speech, UI, music and untagged FX.
constexpr bool IsAcousticFootfall(std::string_view name)
{
    constexpr std::string_view surfaces[]{"wood","stone","stairway","carpet","grass","ground","sand","iron"};
    if (!(name.starts_with("step_") || name.starts_with("run_"))) return false;
    const auto surface = name.substr(name.starts_with("step_") ? 5 : 4);
    return std::find(std::begin(surfaces),std::end(surfaces),surface) != std::end(surfaces);
}

class AcousticEnvironmentBus final : private ma_node_base
{
public:
    AcousticEnvironmentBus() : ma_node_base{} {}
    AcousticEnvironmentBus(const AcousticEnvironmentBus &) = delete;
    AcousticEnvironmentBus &operator=(const AcousticEnvironmentBus &) = delete;

    void SetScene(AcousticSpace space, uint64_t location, float reflection = 1.f)
    {
        if (location != location_) { location_ = location; ++generation_; }
        reflection_.store(reflection, std::memory_order_relaxed);
        scene_.store((generation_ << 3) | static_cast<uint32_t>(space), std::memory_order_relaxed);
    }

    bool Attach(ma_engine &engine, ma_sound &voice) { return AttachOutput(engine, &voice); }

    bool AttachOutput(ma_engine &engine, ma_node *upstream)
    {
        if (!attached_)
        {
            const auto channels = ma_engine_get_channels(&engine);
            const auto rate = ma_engine_get_sample_rate(&engine);
            if (channels != 2 || rate < 8000 || rate > 96000) return false;
            static const ma_node_vtable vtable{Process, nullptr, 1, 1,
                MA_NODE_FLAG_CONTINUOUS_PROCESSING | MA_NODE_FLAG_ALLOW_NULL_INPUT};
            auto config = ma_node_config_init();
            config.vtable = &vtable;
            config.pInputChannels = &channels;
            config.pOutputChannels = &channels;
            effect_.emplace(rate);
            if (ma_node_init(ma_engine_get_node_graph(&engine), &config, nullptr, this) != MA_SUCCESS)
            {
                effect_.reset();
                return false;
            }
            if (ma_node_attach_output_bus(this, 0, ma_engine_get_endpoint(&engine), 0) != MA_SUCCESS)
            {
                ma_node_uninit(this, nullptr);
                effect_.reset();
                return false;
            }
            attached_ = true;
        }
        return ma_node_attach_output_bus(upstream, 0, this, 0) == MA_SUCCESS;
    }

    // Call after releasing upstream voices and before destroying the engine.
    void Uninit()
    {
        if (!attached_) return;
        ma_node_uninit(this, nullptr);
        attached_ = false;
        effect_.reset();
    }

private:
    static void Process(ma_node *node, const float **input, ma_uint32 *read,
                        float **output, ma_uint32 *written)
    {
        auto &bus = *static_cast<AcousticEnvironmentBus *>(static_cast<ma_node_base *>(node));
        const auto scene = bus.scene_.load(std::memory_order_relaxed);
        if (scene >> 3 != bus.observedGeneration_)
        {
            bus.observedGeneration_ = scene >> 3;
            bus.effect_->Reset();
        }
        const auto frames = std::min(*read, *written);
        if (input && input[0])
            std::memcpy(output[0], input[0], frames * 2 * sizeof(float));
        else
            std::fill_n(output[0], frames * 2, 0.f);
        bus.effect_->Process(output[0], frames, static_cast<AcousticSpace>(scene & 7u),
            bus.reflection_.load(std::memory_order_relaxed));
        *read = *written = frames;
    }

    std::optional<AcousticEnvironment> effect_;
    std::atomic<uint32_t> scene_{0};
    std::atomic<float> reflection_{1.f};
    uint64_t location_ = 0; // Game-thread-only.
    uint32_t generation_ = 0, observedGeneration_ = 0;
    bool attached_ = false;
};
} // namespace storm::metal::audio
