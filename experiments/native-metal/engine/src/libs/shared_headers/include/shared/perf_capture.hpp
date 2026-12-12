#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

namespace storm::perf
{

// Single-process flight: StormScript owns transitions, render and audio
// publish the actual images and PCM offsets at its cue boundaries.
inline const bool passage = std::getenv("STORM_BENCH_PASSAGE") != nullptr;
inline int32_t shot = 0, seaTimeMs = 0;
inline std::atomic<size_t> mixSamples{0};

struct GpuFrameMetrics
{
    uint64_t draws = 0;
    uint64_t verts = 0;
    uint64_t bytes = 0;
    uint64_t syncs = 0;
    uint64_t legacy3DDraws = 0;
    uint64_t legacyShadowDraws = 0;
    double waitMs = 0.0;
    double drawableMs = 0.0;
    double gpuMs = 0.0;
    uint32_t clusterImpacts = 0;
    uint32_t missileVfxHeads = 0;
    uint32_t missileVfxPuffs = 0;
};

struct EntityStat
{
    double totalMs = 0.0;
    double maxMs = 0.0;
    uint64_t calls = 0;
};

struct CaptureState
{
    using Clock = std::chrono::steady_clock;

    bool active = false;
    bool completedFlag = false;
    double durationSec = 5.0;
    Clock::time_point startTime{};
    Clock::time_point frameStart{}, lastEnd{};
    std::vector<double> cadenceMs;

    std::vector<double> frameMs;
    std::vector<double> scriptMs;
    std::vector<double> executeMs;
    std::vector<double> realizeMs;
    std::vector<double> controlsMs;
    std::vector<double> lifecycleMs;
    std::vector<double> gpuFrameMs;

    std::unordered_map<std::string, EntityStat> executeClasses;
    std::unordered_map<std::string, EntityStat> realizeClasses;

    double curScriptMs = 0.0;
    double curExecuteMs = 0.0;
    double curRealizeMs = 0.0;
    double curControlsMs = 0.0;
    double curLifecycleMs = 0.0;

    uint64_t sumDraws = 0;
    uint64_t maxDraws = 0;
    uint64_t sumVerts = 0;
    uint64_t sumBytes = 0;
    uint64_t sumSyncs = 0;
    uint64_t sumLegacy3D = 0;
    uint64_t sumLegacyShadow = 0;
    double sumWaitMs = 0.0;
    double maxWaitMs = 0.0;
    double sumDrawableMs = 0.0;
    double maxDrawableMs = 0.0;
    double sumGpuMs = 0.0;
    double maxGpuMs = 0.0;
    uint64_t gpuSamples = 0;
    uint64_t sumClusterImpacts = 0;
    uint32_t maxClusterImpacts = 0;
    uint64_t sumMissileHeads = 0;
    uint64_t sumMissilePuffs = 0;
    uint64_t gpuFrames = 0;

    std::string lastReportPath;
};

inline CaptureState &State()
{
    static CaptureState s;
    return s;
}

inline bool IsActive() noexcept
{
    return State().active;
}

inline std::string CleanTypeName(const char *raw)
{
    if (!raw)
        return "unknown";
    std::string s(raw);
    size_t i = 0;
    while (i < s.size() && s[i] >= '0' && s[i] <= '9')
        ++i;
    if (i > 0 && i < s.size())
        return s.substr(i);
    return s;
}

inline void Start(double seconds = 5.0)
{
    auto &s = State();
    s.active = true;
    s.completedFlag = false;
    s.durationSec = std::clamp(seconds, 1.0, passage ? 100.0 : 30.0);
    s.startTime = CaptureState::Clock::now();
    s.frameStart = s.lastEnd = s.startTime;
    s.cadenceMs.clear();

    s.frameMs.clear();
    s.scriptMs.clear();
    s.executeMs.clear();
    s.realizeMs.clear();
    s.controlsMs.clear();
    s.lifecycleMs.clear();
    s.gpuFrameMs.clear();
    s.executeClasses.clear();
    s.realizeClasses.clear();

    s.sumDraws = s.maxDraws = s.sumVerts = s.sumBytes = s.sumSyncs = 0;
    s.sumLegacy3D = s.sumLegacyShadow = 0;
    s.sumWaitMs = s.maxWaitMs = s.sumDrawableMs = s.maxDrawableMs = 0.0;
    s.sumGpuMs = s.maxGpuMs = 0.0;
    s.gpuSamples = s.sumClusterImpacts = s.sumMissileHeads = s.sumMissilePuffs = s.gpuFrames = 0;
    s.maxClusterImpacts = 0;
}

inline void BeginFrame()
{
    auto &s = State();
    if (!s.active)
        return;
    s.frameStart = CaptureState::Clock::now();
    s.curScriptMs = s.curExecuteMs = s.curRealizeMs = s.curControlsMs = s.curLifecycleMs = 0.0;
}

inline void AddPhaseMs(double &dst, double ms)
{
    dst += ms;
}

inline void RecordEntitySample(bool isRealize, const char *rawTypeName, double ms)
{
    auto &s = State();
    if (!s.active)
        return;
    auto &map = isRealize ? s.realizeClasses : s.executeClasses;
    auto &entry = map[CleanTypeName(rawTypeName)];
    entry.totalMs += ms;
    if (ms > entry.maxMs)
        entry.maxMs = ms;
    ++entry.calls;
}

inline void RecordGpuFrame(const GpuFrameMetrics &m)
{
    auto &s = State();
    if (!s.active)
        return;
    ++s.gpuFrames;
    s.sumDraws += m.draws;
    if (m.draws > s.maxDraws)
        s.maxDraws = m.draws;
    s.sumVerts += m.verts;
    s.sumBytes += m.bytes;
    s.sumSyncs += m.syncs;
    s.sumLegacy3D += m.legacy3DDraws;
    s.sumLegacyShadow += m.legacyShadowDraws;
    s.sumWaitMs += m.waitMs;
    if (m.waitMs > s.maxWaitMs)
        s.maxWaitMs = m.waitMs;
    s.sumDrawableMs += m.drawableMs;
    if (m.drawableMs > s.maxDrawableMs)
        s.maxDrawableMs = m.drawableMs;
    s.sumClusterImpacts += m.clusterImpacts;
    if (m.clusterImpacts > s.maxClusterImpacts)
        s.maxClusterImpacts = m.clusterImpacts;
    s.sumMissileHeads += m.missileVfxHeads;
    s.sumMissilePuffs += m.missileVfxPuffs;
}

inline void RecordGpuCommandDuration(double gpuMs)
{
    auto &s = State();
    if (!s.active || !(gpuMs > 0.0))
        return;
    s.sumGpuMs += gpuMs;
    if (gpuMs > s.maxGpuMs)
        s.maxGpuMs = gpuMs;
    ++s.gpuSamples;
    s.gpuFrameMs.push_back(gpuMs);
}

inline double Percentile(std::vector<double> vals, double q)
{
    if (vals.empty())
        return 0.0;
    std::sort(vals.begin(), vals.end());
    const double clampedQ = std::clamp(q, 0.0, 1.0);
    const size_t rank = static_cast<size_t>(std::ceil(clampedQ * static_cast<double>(vals.size())));
    const size_t idx = std::clamp<size_t>(rank > 0 ? rank - 1 : 0, 0, vals.size() - 1);
    return vals[idx];
}

inline double Mean(const std::vector<double> &vals)
{
    if (vals.empty())
        return 0.0;
    double sum = 0.0;
    for (double v : vals)
        sum += v;
    return sum / static_cast<double>(vals.size());
}

inline void WriteReportFile(const std::string &path, const std::string &body)
{
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(path).parent_path(), ec);
    if (FILE *f = std::fopen(path.c_str(), "w"))
    {
        std::fwrite(body.data(), 1, body.size(), f);
        std::fclose(f);
    }
}

inline bool EndFrameAndMaybeFinish()
{
    auto &s = State();
    if (!s.active)
        return false;
    const auto now = CaptureState::Clock::now();
    const double fMs = std::chrono::duration<double, std::milli>(now - s.frameStart).count();
    // The limiter sleeps outside CoreImpl::Run. End-to-end intervals include
    // it; retain the independent CPU work series for profiling.
    s.cadenceMs.push_back(std::chrono::duration<double, std::milli>(now - s.lastEnd).count());
    s.lastEnd = now;
    s.frameMs.push_back(fMs);
    s.scriptMs.push_back(s.curScriptMs);
    s.executeMs.push_back(s.curExecuteMs);
    s.realizeMs.push_back(s.curRealizeMs);
    s.controlsMs.push_back(s.curControlsMs);
    s.lifecycleMs.push_back(s.curLifecycleMs);

    const double elapsedSec = std::chrono::duration<double>(now - s.startTime).count();
    if (elapsedSec < s.durationSec && !(passage && shot < 0))
        return false;

    s.active = false;
    s.completedFlag = true;

    const size_t n = std::max<size_t>(1, s.frameMs.size());
    const double avgFrame = Mean(s.frameMs);
    const double p50Frame = Percentile(s.frameMs, 0.50);
    const double p95Frame = Percentile(s.frameMs, 0.95);
    const double p99Frame = Percentile(s.frameMs, 0.99);
    const double maxFrame = Percentile(s.frameMs, 1.0);
    const double avgFps = n / elapsedSec;

    std::string out;
    char buf[1024];
    std::snprintf(buf, sizeof(buf),
                  "# Corsairs In-Game Perf Capture\n\n"
                  "- Frames: **%zu** over **%.2f s**\n"
                  "- Avg FPS: **%.1f** | Avg frame: **%.2f ms** | P50: **%.2f ms** | P95: **%.2f ms** | P99: **%.2f ms** | Max: **%.2f ms**\n\n"
                  "## Frame Phases (ms / frame)\n\n"
                  "| Phase | Avg (ms) | P50 (ms) | P95 (ms) | P99 (ms) | Max (ms) | %% of frame |\n"
                  "| --- | ---: | ---: | ---: | ---: | ---: | ---: |\n",
                  n, elapsedSec, avgFps, avgFrame, p50Frame, p95Frame, p99Frame, maxFrame);
    out += buf;

    auto addPhase = [&](const char *name, const std::vector<double> &v) {
        const double a = Mean(v);
        const double p50 = Percentile(v, 0.50);
        const double p95 = Percentile(v, 0.95);
        const double p99 = Percentile(v, 0.99);
        const double m = Percentile(v, 1.0);
        const double pct = avgFrame > 0.0 ? (a / avgFrame) * 100.0 : 0.0;
        std::snprintf(buf, sizeof(buf), "| %s | %.2f | %.2f | %.2f | %.2f | %.2f | %.1f%% |\n",
                      name, a, p50, p95, p99, m, pct);
        out += buf;
    };
    addPhase("Script (Compiler+frame)", s.scriptMs);
    addPhase("Execute (total)", s.executeMs);
    addPhase("Realize (total + Metal encode)", s.realizeMs);
    addPhase("Controls", s.controlsMs);
    addPhase("EntityLifecycle", s.lifecycleMs);

    auto dumpClasses = [&](const char *title, const std::unordered_map<std::string, EntityStat> &map) {
        std::snprintf(buf, sizeof(buf), "\n## %s (Top by Avg ms/frame)\n\n| Class | Calls/frame | Avg ms/frame | Max call (ms) | %% of frame |\n| --- | ---: | ---: | ---: | ---: |\n", title);
        out += buf;
        std::vector<std::pair<std::string, EntityStat>> sorted(map.begin(), map.end());
        std::sort(sorted.begin(), sorted.end(), [](const auto &a, const auto &b) {
            return a.second.totalMs > b.second.totalMs;
        });
        const size_t limit = std::min<size_t>(sorted.size(), 18);
        for (size_t i = 0; i < limit; ++i)
        {
            const double avgCls = sorted[i].second.totalMs / static_cast<double>(n);
            const double avgCalls = static_cast<double>(sorted[i].second.calls) / static_cast<double>(n);
            const double pct = avgFrame > 0.0 ? (avgCls / avgFrame) * 100.0 : 0.0;
            std::snprintf(buf, sizeof(buf), "| %s | %.1f | %.3f | %.3f | %.1f%% |\n",
                          sorted[i].first.c_str(), avgCalls, avgCls, sorted[i].second.maxMs, pct);
            out += buf;
        }
    };
    dumpClasses("Execute Entities", s.executeClasses);
    dumpClasses("Realize Entities", s.realizeClasses);

    const double gf = static_cast<double>(std::max<uint64_t>(1, s.gpuFrames));
    const double avgGpu = s.gpuSamples ? (s.sumGpuMs / static_cast<double>(s.gpuSamples)) : 0.0;
    const double p50Gpu = Percentile(s.gpuFrameMs, 0.50);
    const double p95Gpu = Percentile(s.gpuFrameMs, 0.95);
    const double p99Gpu = Percentile(s.gpuFrameMs, 0.99);
    std::snprintf(buf, sizeof(buf),
                  "\n## GPU / Metal (%llu frames)\n\n"
                  "- Avg draws/frame: **%.1f** (max %llu) | Avg verts/frame: **%.0f** | Avg upload: **%.2f MB/frame**\n"
                  "- Avg GPU cmd time: **%.2f ms** (p50 %.2f ms, p95 %.2f ms, p99 %.2f ms, max %.2f ms, samples=%llu)\n"
                  "- Avg GPU waitMs: **%.2f ms** (max %.2f ms) | Avg drawableMs: **%.2f ms** (max %.2f ms) | Avg syncs: **%.2f**\n"
                  "- Legacy3D draws/frame: **%.1f** | LegacyShadow draws/frame: **%.1f**\n"
                  "- Avg ClusterImpacts: **%.1f** (max %u) | Avg MissileVfx heads: **%.1f** | puffs: **%.1f**\n",
                  (unsigned long long)s.gpuFrames,
                  static_cast<double>(s.sumDraws) / gf, (unsigned long long)s.maxDraws,
                  static_cast<double>(s.sumVerts) / gf,
                  (static_cast<double>(s.sumBytes) / gf) / 1048576.0,
                  avgGpu, p50Gpu, p95Gpu, p99Gpu, s.maxGpuMs, (unsigned long long)s.gpuSamples,
                  s.sumWaitMs / gf, s.maxWaitMs,
                  s.sumDrawableMs / gf, s.maxDrawableMs,
                  static_cast<double>(s.sumSyncs) / gf,
                  static_cast<double>(s.sumLegacy3D) / gf,
                  static_cast<double>(s.sumLegacyShadow) / gf,
                  static_cast<double>(s.sumClusterImpacts) / gf, s.maxClusterImpacts,
                  static_cast<double>(s.sumMissileHeads) / gf,
                  static_cast<double>(s.sumMissilePuffs) / gf);
    out += buf;

    std::string primaryPath = "Logs/perf-capture-latest.md";
    if (const char *custom = std::getenv("STORM_PERF_OUTPUT"))
    {
        if (*custom)
            primaryPath = custom;
    }
    else if (const char *ud = std::getenv("STORM_USERDATA"))
    {
        if (*ud)
            primaryPath = std::string(ud) + "/Logs/perf-capture-latest.md";
    }
    WriteReportFile(primaryPath, out);
    if (const char *csvPath = std::getenv("STORM_PERF_CSV"); csvPath && *csvPath)
    {
        std::string csv;
        csv.reserve(s.frameMs.size() * 64 + 80);
        csv += "frame,frame_ms,script_ms,execute_ms,realize_ms,controls_ms,lifecycle_ms,cadence_ms\n";
        for (size_t i = 0; i < s.frameMs.size(); ++i)
        {
            const double sc = i < s.scriptMs.size() ? s.scriptMs[i] : 0.0;
            const double ex = i < s.executeMs.size() ? s.executeMs[i] : 0.0;
            const double re = i < s.realizeMs.size() ? s.realizeMs[i] : 0.0;
            const double ct = i < s.controlsMs.size() ? s.controlsMs[i] : 0.0;
            const double lc = i < s.lifecycleMs.size() ? s.lifecycleMs[i] : 0.0;
            std::snprintf(buf, sizeof(buf), "%zu,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f\n",
                          i, s.frameMs[i], sc, ex, re, ct, lc, s.cadenceMs[i]);
            csv += buf;
        }
        WriteReportFile(csvPath, csv);
    }
    s.lastReportPath = primaryPath;
    std::fprintf(stderr,
                 "[StormPerf] Capture finished (%zu frames, avg %.1f FPS, avg=%.2fms p50=%.2fms p95=%.2fms p99=%.2fms max=%.2fms) -> %s\n",
                 n, avgFps, avgFrame, p50Frame, p95Frame, p99Frame, maxFrame, primaryPath.c_str());
    return true;
}

} // namespace storm::perf
