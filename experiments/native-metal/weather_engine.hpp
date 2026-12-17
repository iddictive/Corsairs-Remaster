#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

// Meteorology follows elapsed calendar hours, independently of the hour of day.
// Units retain Storm's wind-speed convention, so sailing/AI keep the same contract.
namespace storm_weather {
struct Conditions {
    float coverage=.45f, rain=0.f, speed=10.f, angle=0.f, storm=0.f;
    float mist=0.f;
    float fogDensity() const {
        return .000005f+.00004f*rain+.000018f*mist*(1.f-rain);
    }
};
struct Front {
    uint32_t id=0;
    float x=0.f, z=0.f, radius=0.f, coverage=0.f, rain=0.f, storm=0.f, windAngle=0.f, age=0.f;
    float mist=0.f, windBoost=0.f;
    bool capeVerdeCorridor=false;
};
struct OrographicProfile {
    float windwardUplift=0.f;
    float leeShelter=0.f;
    float bayMistRetention=0.f;
};
inline OrographicProfile evaluateOrography(float x, float z, float windX, float windZ, float worldSpan = 2300.f) {
    OrographicProfile out{};
    if (!std::isfinite(x) || !std::isfinite(z)) return out;
    const float scale = std::clamp(worldSpan / 2300.f, 0.65f, 1.45f);
    const float nx = x / scale;
    const float nz = z / scale;
    const float wMag = std::sqrt(windX * windX + windZ * windZ);
    const float wx = wMag > 1.e-4f ? (windX / wMag) : -0.85f;
    const float wz = wMag > 1.e-4f ? (windZ / wMag) : 0.52f;
    const auto s01 = [](float v) {
        const float t = std::clamp(v, 0.f, 1.f);
        return t * t * (3.f - 2.f * t);
    };

    // Major Caribbean high-relief cordilleras in canonical [-1150..+1150] coordinates.
    struct Ridge { float cx, cz, radius, elevation; };
    static constexpr Ridge ridges[] = {
        {-360.f,  815.f, 210.f, 0.90f}, // Cuba East (Sierra Maestra)
        {-635.f,  868.f, 185.f, 0.72f}, // Cuba West (Escambray / Guaniguanico)
        {  95.f,  608.f, 235.f, 1.00f}, // Hispaniola (Cordillera Central / Pico Duarte)
        {-295.f, -128.f, 175.f, 0.86f}, // Jamaica (Blue Mountains)
        { 506.f,  461.f, 165.f, 0.78f}, // Puerto Rico (Cordillera Central)
        { 535.f,  -35.f, 145.f, 0.82f}, // Guadeloupe (La Soufriere)
        { 783.f, -257.f, 135.f, 0.86f}, // Dominica (Morne Diablotins)
        { 539.f, -386.f, 145.f, 0.84f}, // Martinique (Montagne Pelee)
        { 585.f, -935.f, 285.f, 0.95f}, // Mainland Venezuela (Cordillera de la Costa: Caracas..Cumana)
        {-190.f, -885.f, 275.f, 0.92f}, // Mainland Santa Marta & Darien (Maracaibo..Cartahena..PortoBello)
        {-835.f, -180.f, 290.f, 0.88f}, // Mainland Central America / Maya Mountains (SantaCatalina..Beliz)
    };
    for (const auto &r : ridges) {
        const float ox = (nx - r.cx) / r.radius;
        const float oz = (nz - r.cz) / r.radius;
        const float d2 = ox * ox + oz * oz;
        if (d2 >= 1.35f) continue;
        const float env = s01(1.16f - std::sqrt(d2));
        // (wx, wz) points where air parcels move toward: upwind (windward) has along < 0,
        // downwind (leeward rain-shadow & sheltered anchorage) has along > 0.
        const float along = ox * wx + oz * wz;
        if (along < 0.08f) {
            const float slope = s01((-along + 0.08f) / 0.62f);
            out.windwardUplift = std::max(out.windwardUplift, r.elevation * env * slope);
        }
        if (along > 0.04f) {
            const float shadow = s01((along - 0.04f) / 0.62f);
            out.leeShelter = std::max(out.leeShelter, r.elevation * env * shadow);
        }
    }

    // Sheltered leeward bays, lagoons & enclosed humid basins.
    struct ShelteredBay { float bx, bz, radius, openX, openZ, mistWeight; };
    static constexpr ShelteredBay bays[] = {
        {-935.f,  215.f, 175.f,  0.95f,  0.15f, 0.95f}, // Beliz barrier-reef lagoon & Chetumal/Amatique bays
        { 155.f, -895.f, 165.f,  0.20f,  0.98f, 1.00f}, // Maracaibo enclosed humid basin & Guajira bight
        { 472.f,  -55.f, 115.f, -0.94f, -0.34f, 0.88f}, // Guadeloupe Basse-Terre leeward anchorage
        {  10.f,  612.f, 130.f, -0.96f,  0.28f, 0.86f}, // Hispaniola Gulf of Gonave / Port-au-Prince
        {-355.f,  765.f, 120.f,  0.00f, -1.00f, 0.78f}, // Cuba Santiago southern lee bight
        {-365.f, -935.f, 135.f,  0.30f,  0.95f, 0.82f}, // Darien / PortoBello humid Isthmian gulf
    };
    for (const auto &b : bays) {
        const float dx = (nx - b.bx) / b.radius;
        const float dz = (nz - b.bz) / b.radius;
        const float d2 = dx * dx + dz * dz;
        if (d2 >= 1.f) continue;
        const float kernel = s01(1.f - d2);
        // Direct onshore gale straight into the bay mouth flushes part of the calm pocket;
        // cross-shore or offshore flow keeps the bay sheltered and mist-retentive.
        const float onshoreFlush = std::clamp(-(wx * b.openX + wz * b.openZ), 0.f, 1.f);
        const float enclosure = 1.f - 0.45f * onshoreFlush;
        out.bayMistRetention = std::max(out.bayMistRetention, b.mistWeight * kernel * enclosure);
        out.leeShelter = std::max(out.leeShelter, 0.68f * b.mistWeight * kernel * enclosure);
    }
    return out;
}
struct Engine {
    // Calendar and position are projections of the existing Environment/worldMap
    // owners, rebound at scene entry. They are not a second saved weather clock.
    double calendarHours=0.0;
    float mapX=0.f, mapZ=0.f;
    uint32_t climateSeed=1;
    float worldSizeX=2000.f, worldSizeZ=2000.f;
    static constexpr unsigned frontCount=12;
    // Map travel advances one calendar hour per real second. Weather systems
    // evolve over days, so their coherent cohort clock is slower than that chart.
    static constexpr double cohortHours=16.0;
    uint32_t seed=1;
    Conditions from, to, current;
    float elapsed=0.f, duration=300.f, requestRemaining=0.f, lightningRemaining=15.f;
    float requestedRain=0.f, requestedStorm=0.f, requestedWind=0.f;
    float seaWind=10.f, swellEnergy=0.f;
    bool locked=false, requestedTornado=false, tornadoEmitted=false;
    unsigned month=1;
    static double calendar(int year, unsigned month, unsigned day, float hour) {
        constexpr unsigned before[]={0,0,31,59,90,120,151,181,212,243,273,304,334};
        // WorldMap's existing calendar uses a 28-day February, including leap years.
        return (double(year)*365.0+before[std::clamp(month,1u,12u)]+std::max(day,1u)-1.0)*24.0+hour;
    }
    void setWorldSize(float x, float z) {
        if (std::isfinite(x) && std::isfinite(z) && x>0.f && z>0.f) { worldSizeX=x; worldSizeZ=z; }
    }
    bool front(unsigned index, Front &out) const {
        if (index>=frontCount || !std::isfinite(calendarHours)) return false;
        const double cohortClock=calendarHours/cohortHours;
        const auto birth=static_cast<int64_t>(std::floor(cohortClock))-index;
        const float age=static_cast<float>(cohortClock-double(birth));
        const uint32_t id=static_cast<uint32_t>(birth);
        const auto value=[this,id](uint32_t channel) {
            uint32_t h=id^climateSeed^(channel*0x9e3779b9u);
            h^=h>>16; h*=0x7feb352du; h^=h>>15; h*=0x846ca68bu; h^=h>>16;
            return float(h>>8)/16777216.f;
        };
        const float growth=smooth(age/1.5f), decay=smooth((12.f-age)/3.f);
        const float life=growth*decay;
        // Season belongs to the cell's birth, so month rollover cannot switch it.
        double yearHour=std::fmod(double(birth)*cohortHours,365.0*24.0);
        if (yearHour<0.0) yearHour+=365.0*24.0;
        const bool wetSeason=yearHour>=120.0*24.0 && yearHour<334.0*24.0;
        const bool capeVerdeSeason=yearHour>=151.0*24.0 && yearHour<334.0*24.0; // June - November
        const bool peakHurricaneSeason=yearHour>=212.0*24.0 && yearHour<304.0*24.0; // August - October
        const bool capeVerdeCorridor=capeVerdeSeason && value(14)<(peakHurricaneSeason?.56f:.34f);

        const float spanScale=std::min(worldSizeX,worldSizeZ)/2000.f;
        const float direction=capeVerdeCorridor
            ?(-1.24f+.30f*(value(1)-.5f)) // ESE -> WNW across Lesser Antilles -> Greater Antilles / Yucatan
            :(.35f+.70f*value(1));
        const float drift=(capeVerdeCorridor?(118.f+56.f*value(2)):(80.f+80.f*value(2)))*spanScale;
        // Transport the same moisture cell under its wind, with smooth birth/death.
        const float travel=(age-6.f)*drift;
        out.id=id; out.age=age*static_cast<float>(cohortHours); out.windAngle=direction;
        out.capeVerdeCorridor=capeVerdeCorridor;
        const float midX=capeVerdeCorridor?((-0.05f+.24f*(value(3)-.5f))*worldSizeX):((value(3)-.5f)*worldSizeX);
        const float midZ=capeVerdeCorridor?(( 0.04f+.30f*(value(4)-.5f))*worldSizeZ):((value(4)-.5f)*worldSizeZ);
        out.x=midX+std::sin(direction)*travel;
        out.z=midZ+std::cos(direction)*travel;
        out.radius=std::min(worldSizeX,worldSizeZ)*(capeVerdeCorridor?(.20f+.15f*value(5)):(.18f+.14f*value(5)));
        out.coverage=(.48f+.50f*value(6))*life;
        const float moistureChance=capeVerdeCorridor?(peakHurricaneSeason?.84f:.72f):(wetSeason?.68f:.45f);
        const float moisture=value(7)<moistureChance
            ?((capeVerdeCorridor?.48f:.32f)+(capeVerdeCorridor?.52f:.68f)*value(8))
            :0.f;
        // Active convective windows wide enough that sailing across the map
        // genuinely encounters changing rain/squall/storm fronts; Cape Verde
        // tropical waves retain a persistent convective core across the basin.
        const float showerPhase=std::fmod(out.age+24.f*value(9),24.f);
        const float rawShower=smooth(showerPhase/2.f)*smooth((12.f-showerPhase)/2.5f);
        const float shower=capeVerdeCorridor?std::max(.42f*life,rawShower):rawShower;
        out.rain=moisture*life*shower;
        // Separate tropical rain showers from thunderstorms: only unstable moist
        // cells build into full storms, leaving non-storm downpours distinct.
        const float instability=value(11);
        const float stormGate=capeVerdeCorridor?(peakHurricaneSeason?.44f:.50f):.52f;
        out.storm=(instability>stormGate)
            ?smooth((moisture-.38f)/.30f)*smooth((instability-stormGate)/.28f)*life*shower
            :0.f;
        // Derived from the saved climate seed and cohort, not the frame RNG.
        // Dry fronts may carry mist or brisk trade-wind ridges independently.
        out.mist=smooth((value(10)-.52f)/.48f)*life;
        const float tradeRidge=moisture<=0.f&&value(12)>.45f?(5.f+8.f*value(13))*life:0.f;
        const float stormSurge=capeVerdeCorridor?(6.5f*out.storm):0.f;
        const float frontGradient=(4.5f+8.f*out.coverage+stormSurge)*life*(moisture>0.f?1.f:.50f);
        out.windBoost=std::max(tradeRidge,frontGradient);
        return true;
    }
    Conditions sample(float x, float z) const {
        Conditions c=current;
        if (!std::isfinite(x) || !std::isfinite(z)) return c;
        float cloud=.08f+.12f*current.coverage, rain=0.f, storm=0.f, mist=0.f, windBoost=0.f;
        float windX=.15f*std::sin(current.angle), windZ=.15f*std::cos(current.angle);
        float eyeCalm=0.f;
        for (unsigned i=0;i<frontCount;++i) {
            Front f; if (!front(i,f)) continue;
            const float dx=(x-f.x)/f.radius, dz=(z-f.z)/f.radius;
            const float dist2=dx*dx+dz*dz;
            const float kernel=smooth(1.f-dist2);
            const float cover=f.coverage*kernel;
            cloud=1.f-(1.f-cloud)*(1.f-cover);
            rain=1.f-(1.f-rain)*(1.f-f.rain*kernel*kernel);
            storm=std::max(storm,f.storm*kernel*kernel);
            mist=1.f-(1.f-mist)*(1.f-f.mist*kernel);
            windBoost=std::max(windBoost,f.windBoost*kernel);
            windX+=cover*std::sin(f.windAngle); windZ+=cover*std::cos(f.windAngle);
            // Cyclonic Northern-Hemisphere CCW tangential wind + 18-deg inflow around storm cores.
            if (f.storm>=.35f && dist2>1.e-6f && dist2<1.35f) {
                const float r=std::sqrt(dist2);
                const float eyewall=smooth(r/.18f)*smooth((1.16f-r)/.52f);
                const float swirl=f.storm*eyewall*1.65f;
                windX+=swirl*((-dz-.32f*dx)/r);
                windZ+=swirl*(( dx-.32f*dz)/r);
                windBoost=std::max(windBoost,f.windBoost*eyewall*(1.f+.35f*f.storm));
                if (f.storm>=.65f && r<.14f) {
                    eyeCalm=std::max(eyeCalm,(1.f-smooth(r/.14f))*smooth((f.storm-.65f)/.25f));
                }
            }
        }
        // Orographic windward uplift along high cordilleras and leeward rain-shadow / sheltered bay mist.
        const auto oro=evaluateOrography(x,z,windX,windZ,std::min(worldSizeX,worldSizeZ));
        if (oro.windwardUplift>0.f) {
            cloud=std::clamp(cloud+oro.windwardUplift*(.10f+.18f*cloud),0.f,1.f);
            if (cloud>.28f) {
                rain=std::clamp(rain+oro.windwardUplift*(.11f*std::max(0.f,cloud-.28f)+.24f*rain),0.f,1.f);
            }
        }
        if (oro.leeShelter>0.f || oro.bayMistRetention>0.f) {
            const float stormOverride=1.f-.70f*std::clamp(storm,0.f,1.f);
            rain*=1.f-.24f*oro.leeShelter*stormOverride;
            cloud*=1.f-.12f*oro.leeShelter*stormOverride;
            mist=std::clamp(mist+(.28f*oro.bayMistRetention+.14f*oro.leeShelter)*stormOverride,0.f,1.f);
        }
        if (eyeCalm>0.f) {
            rain*=1.f-.45f*eyeCalm;
        }
        // Current rain/storm retain only the existing smoothed explicit-event overlay.
        const float requestBlend=locked?1.f:std::clamp(requestRemaining/12.f,0.f,1.f);
        c.coverage=cloud+(current.coverage-cloud)*requestBlend;
        c.rain=1.f-(1.f-std::clamp(current.rain,0.f,1.f))*(1.f-rain*(1.f-requestBlend));
        c.storm=std::max(current.storm,storm*(1.f-requestBlend));
        c.mist=mist*(1.f-requestBlend);
        const float leeWindDamp=1.f-.18f*oro.leeShelter*(1.f-.60f*std::clamp(storm,0.f,1.f))*(1.f-requestBlend);
        const float eyeWindDamp=1.f-.42f*eyeCalm*(1.f-requestBlend);
        const float baseSpeed=(current.speed+(windBoost*.65f+16.f*storm)*(1.f-requestBlend))*leeWindDamp*eyeWindDamp;
        // Deterministic multi-period gusting keeps sails, rain slant and ripples
        // alive instead of locking onto a flat constant wind speed.
        const double gustClock=calendarHours*350.0;
        const float phaseA=static_cast<float>(std::fmod(gustClock*.085+double(x)*.004+double(climateSeed&255u)*.13,6.28318530718));
        const float phaseB=static_cast<float>(std::fmod(gustClock*.213-double(z)*.005+double((climateSeed>>8)&255u)*.17,6.28318530718));
        const float gustWave=.62f*std::sin(phaseA)+.38f*std::sin(phaseB);
        const float gustScale=(.08f+.10f*c.storm+.05f*c.coverage)*(locked&&requestedWind<=.01f?0.f:1.f);
        c.speed=std::clamp(baseSpeed*(1.f+gustWave*gustScale),0.5f,40.f);
        const float direction=std::atan2(windX,windZ);
        c.angle=direction+std::remainder(current.angle-direction,6.2831853f)*requestBlend+gustWave*(.055f+.05f*c.storm);
        return c;
    }
    Conditions local() const { return sample(mapX,mapZ); }
    float random() {
        seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5;
        return float(seed >> 8) / 16777216.f;
    }
    void nextFront() {
        from=current; elapsed=0.f; duration=240.f+random()*480.f;
        to.coverage=.18f+random()*.80f;
        // Ordinary precipitation is owned by the regional cells, never a global gate.
        to.rain=0.f; to.storm=0.f;
        to.speed=3.f+random()*17.5f;
        to.angle=current.angle+(random()-.5f)*1.4f;
    }
    void initialize(uint32_t value, unsigned season) {
        seed=value?value:1; climateSeed=seed; month=season; current.angle=random()*6.2831853f;
        current.speed=7.f+random()*8.f; seaWind=current.speed;
        swellEnergy=std::clamp((seaWind-8.f)/20.f,0.f,1.f);
        from=to=current; nextFront();
    }
    float seaWindState() const { return seaWind; }
    float seaSwellState() const { return swellEnergy; }
    // A finite event fades back into the continuing weather; locks last until released.
    void request(float rain, float storm, float wind, float seconds, bool tornado, bool lock) {
        const bool snap = seconds < 0.f;
        requestedRain=std::clamp(rain,0.f,1.f); requestedStorm=std::clamp(storm,0.f,1.f);
        requestedWind=std::clamp(wind,0.f,40.f); requestRemaining=snap?0.f:std::max(0.f,seconds);
        locked=lock; requestedTornado=tornado; tornadoEmitted=false;
        if (snap) {
            current.rain=requestedRain; current.storm=requestedStorm; current.speed=requestedWind;
            current.coverage=(requestedStorm>0.f||requestedRain>0.f)
                ?std::clamp(.55f+std::max(requestedRain,requestedStorm)*.42f,0.f,1.f)
                :.30f;
            seaWind=requestedWind;
            swellEnergy=std::max(requestedStorm,std::clamp((requestedWind-8.f)/20.f,0.f,1.f));
            from=to=current;
        }
    }
    void release() { locked=false; requestRemaining=0.f; requestedTornado=false; }
    // Advance regional/background fronts across skipped hours without snapping
    // live current/seaWind/swellEnergy so [ / ] transitions glide smoothly.
    void advanceFront(float hours) {
        if (!std::isfinite(hours) || hours==0.f) return;
        calendarHours+=double(hours);
        elapsed+=std::abs(hours)*180.f;
        while (elapsed>=duration) {
            const float remainder=elapsed-duration;
            nextFront();
            elapsed=remainder;
        }
    }
    void advanceHours(float hours) {
        if (!std::isfinite(hours) || hours<=0.f) return;
        calendarHours+=hours;
        // Version-1 saves retain their model coordinate: 350 units per game hour.
        // Consume the full calendar interval, including accelerated map travel.
        double remaining=double(hours)*350.0;
        while (remaining>0.0) {
            const float step=static_cast<float>(std::min(remaining,1.0));
            updateStep(step); remaining-=step;
        }
    }
  private:
    static float smooth(float value) {
        const float t=std::clamp(value,0.f,1.f); return t*t*(3.f-2.f*t);
    }
    void updateStep(float dt) {
        elapsed+=dt;
        if (elapsed>=duration) {
            const float remainder=elapsed-duration;
            nextFront(); elapsed=remainder;
        }
        const float t=std::clamp(elapsed/duration,0.f,1.f), blend=t*t*(3.f-2.f*t);
        Conditions target;
        target.coverage=from.coverage+(to.coverage-from.coverage)*blend;
        target.rain=0.f;
        target.speed=from.speed+(to.speed-from.speed)*blend;
        target.angle=from.angle+std::remainder(to.angle-from.angle,6.2831853f)*blend;
        target.storm=0.f;
        if (locked || requestRemaining>0.f) {
            target.rain=requestedRain; target.storm=requestedStorm; target.speed=requestedWind;
            target.coverage=std::max(target.coverage,.55f+requestedRain*.42f);
            if (!locked) requestRemaining=std::max(0.f,requestRemaining-dt);
        }
        if (!locked && requestRemaining<=0.f) requestedTornado=false;
        const float a=1.f-std::exp(-dt/12.f);
        current.coverage+=(target.coverage-current.coverage)*a;
        current.rain+=(target.rain-current.rain)*a;
        current.speed+=(target.speed-current.speed)*a;
        current.angle+=std::remainder(target.angle-current.angle,6.2831853f)*a;
        current.storm+=(target.storm-current.storm)*a;
        // Ocean sea-state inertia: waves track rising wind responsively while
        // subsiding more slowly so long-period dead swell lingers after squalls.
        const auto c=local();
        const float windTau=c.speed>seaWind?18.f:70.f;
        seaWind+=(c.speed-seaWind)*(1.f-std::exp(-dt/windTau));
        const float swellTarget=std::clamp(std::max(c.storm,(c.speed-8.f)/20.f),0.f,1.f);
        const float swellTau=swellTarget>swellEnergy?28.f:140.f;
        swellEnergy+=(swellTarget-swellEnergy)*(1.f-std::exp(-dt/swellTau));
    }
  public:
    bool lightning() {
        const auto c=local();
        if (c.rain<.35f || c.storm<.15f || lightningRemaining>0.f) return false;
        lightningRemaining=4.f+random()*16.f; return true;
    }
    bool tornado() {
        if (!requestedTornado || tornadoEmitted || current.storm<.5f) return false;
        tornadoEmitted=true; return true;
    }
    template<class Attributes> void save(Attributes *a) const {
        a->SetAttributeUseDword("version",1); a->SetAttributeUseDword("seed",seed);
        a->SetAttributeUseDword("climateSeed",climateSeed);
        a->SetAttributeUseFloat("worldSizeX",worldSizeX); a->SetAttributeUseFloat("worldSizeZ",worldSizeZ);
        a->SetAttributeUseDword("month",month);
        a->SetAttributeUseFloat("elapsed",elapsed); a->SetAttributeUseFloat("duration",duration);
        a->SetAttributeUseFloat("remaining",requestRemaining);
        a->SetAttributeUseFloat("lightning",lightningRemaining);
        a->SetAttributeUseFloat("rain",requestedRain); a->SetAttributeUseFloat("storm",requestedStorm);
        a->SetAttributeUseFloat("wind",requestedWind);
        a->SetAttributeUseFloat("seaWind",seaWind); a->SetAttributeUseFloat("swellEnergy",swellEnergy);
        a->SetAttributeUseDword("locked",locked); a->SetAttributeUseDword("tornado",requestedTornado);
        a->SetAttributeUseDword("emitted",tornadoEmitted);
        saveConditions(a->VerifyAttributeClass("from"),from);
        saveConditions(a->VerifyAttributeClass("to"),to);
        saveConditions(a->VerifyAttributeClass("current"),current);
    }
    template<class Attributes> bool load(Attributes *a) {
        if (!a || a->GetAttributeAsDword("version")!=1) return false;
        seed=a->GetAttributeAsDword("seed",1); if (!seed) seed=1;
        climateSeed=a->GetAttributeAsDword("climateSeed",seed); if (!climateSeed) climateSeed=seed;
        setWorldSize(a->GetAttributeAsFloat("worldSizeX",2000.f),a->GetAttributeAsFloat("worldSizeZ",2000.f));
        month=a->GetAttributeAsDword("month",1);
        elapsed=a->GetAttributeAsFloat("elapsed"); duration=std::max(1.f,a->GetAttributeAsFloat("duration",300.f));
        requestRemaining=a->GetAttributeAsFloat("remaining"); lightningRemaining=a->GetAttributeAsFloat("lightning",15.f);
        requestedRain=a->GetAttributeAsFloat("rain"); requestedStorm=a->GetAttributeAsFloat("storm");
        requestedWind=a->GetAttributeAsFloat("wind"); locked=a->GetAttributeAsDword("locked")!=0;
        requestedTornado=a->GetAttributeAsDword("tornado")!=0; tornadoEmitted=a->GetAttributeAsDword("emitted")!=0;
        from=loadConditions(a->GetAttributeClass("from")); to=loadConditions(a->GetAttributeClass("to"));
        current=loadConditions(a->GetAttributeClass("current"));
        seaWind=a->GetAttributeAsFloat("seaWind",current.speed);
        swellEnergy=std::clamp(a->GetAttributeAsFloat("swellEnergy",std::max(current.storm,std::clamp((seaWind-8.f)/20.f,0.f,1.f))),0.f,1.f);
        return true;
    }
  private:
    template<class Attributes> static void saveConditions(Attributes *a, const Conditions &c) {
        a->SetAttributeUseFloat("coverage",c.coverage); a->SetAttributeUseFloat("rain",c.rain);
        a->SetAttributeUseFloat("speed",c.speed); a->SetAttributeUseFloat("angle",c.angle);
        a->SetAttributeUseFloat("storm",c.storm);
    }
    template<class Attributes> static Conditions loadConditions(Attributes *a) {
        if (!a) return {};
        return {a->GetAttributeAsFloat("coverage",.45f),a->GetAttributeAsFloat("rain"),
                a->GetAttributeAsFloat("speed",10.f),a->GetAttributeAsFloat("angle"),a->GetAttributeAsFloat("storm")};
    }
};
} // namespace storm_weather
