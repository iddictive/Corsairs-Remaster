#include "model_realizer.h"

#include "core.h"
#include "c_vector4.h"
#include "lights.h"
#if defined(STORM_METAL_RENDERER_CONSUMERS) && defined(STORM_METAL_WEATHER_VISUAL_STATE)
#include "ship_deck_catalog.hpp"
#include "weather_base.h"
#include "model.h"
#endif
#ifdef STORM_METAL_DYNAMIC_LIGHTING_BRIDGE
extern "C" unsigned StormMetalBeginLandModel(void*, unsigned);
extern "C" void StormMetalEndLandModel(void*, unsigned);
extern "C" bool StormMetalSetGeometryEmitter(void*, bool);
#endif


// ============================================================================================
// Construction, destruction
// ============================================================================================

extern float fCausticScale, fCausticDelta, fFogDensity, fCausticDistance;
extern CVECTOR4 v4CausticColor;
extern bool bCausticEnable;
extern float fCausticFrame;
extern int32_t iCausticTex[32];

LocModelRealizer::LocModelRealizer()
{
    lights = nullptr;
    bShow = true;
}

LocModelRealizer::~LocModelRealizer()
{
}

// Initialization
bool LocModelRealizer::Init()
{
    rs = static_cast<VDX9RENDER *>(core.GetService("dx9render"));
    gs = static_cast<VGEOMETRY *>(core.GetService("geometry"));
    return true;
}

// Execution
void LocModelRealizer::Execute(uint32_t delta_time)
{
}

void LocModelRealizer::Realize(uint32_t delta_time)
{
    Lights* activeLights = lights;
    // The scene catalog supplies dynamic lamps. A shadow pass must not turn an
    // authored prelit model into a fixed-function lit model.
    if (!bShow)
        return;
    auto *pE = core.GetEntityPointer(eid_model);
    if (pE)
    {
        BOOL bLight0Enable;
        uint32_t dwLighting;
        if (activeLights)
        {
            static CVECTOR camPos, camAng;
            rs->GetCamera(camPos, camAng, camAng.x);

            rs->GetRenderState(storm_render::RenderLighting, &dwLighting);
            rs->GetLightEnable(0, &bLight0Enable);

            // calc lightning at camera pos
            activeLights->SetLightsAt(camPos);

            rs->SetRenderState(storm_render::RenderLighting, TRUE);
            rs->LightEnable(0, TRUE);
        }

#ifdef STORM_METAL_DYNAMIC_LIGHTING_BRIDGE
        struct EmitterScope {
            void *device;
            bool previous;
            ~EmitterScope() { StormMetalSetGeometryEmitter(device, previous); }
        } emitter{rs->GetNativeDevice(), StormMetalSetGeometryEmitter(rs->GetNativeDevice(), geometryEmitter)};
        const unsigned previousLandScope = StormMetalBeginLandModel(rs->GetNativeDevice(), 1);
#endif
        {
#if defined(STORM_METAL_RENDERER_CONSUMERS) && defined(STORM_METAL_WEATHER_VISUAL_STATE)
            struct RainDeckScope {
                void *device; bool active;
                ~RainDeckScope(){if(active)StormMetalEndShipDeckSurface(device);}
            } scope{rs->GetNativeDevice(),false};
            if (!checkedRainDeck || rainDeck) {
                auto *model=static_cast<MODEL*>(pE);
                auto *node=model->GetNode(0);
                const char *name=node ? node->GetName() : nullptr;
                if (!checkedRainDeck && node && node->geo && name) {
                    checkedRainDeck=true;
                    if (storm_metal::shipDeckSurfaceEnabled() && !storm_metal::locationDeckTexture(name).empty()) {
                        GEOS::INFO box{}; node->geo->GetInfo(box);
                        rainDeck=std::make_unique<storm::ship::deck_wetness::RainSurface>();
                        rainDeck->sampleRoof(box.boxcenter.x,box.boxcenter.z,box.boxsize.x,box.boxsize.z,
                            box.boxcenter.y+.5f*box.boxsize.y+.02f,box.boxcenter.y-.5f*box.boxsize.y-.02f,
                            [node](float x,float z,float top,float bottom){
                                GEOS::VERTEX a{x,top,z},b{x,bottom,z}; return node->geo->Trace(a,b);
                            });
                    }
                }
                if (rainDeck && name) {
                    if (delta_time) {
                        auto *weather=static_cast<WEATHER_BASE*>(core.GetEntityPointer(core.GetEntityId("weather")));
                        rainDeck->advance(float(delta_time)*.001f,
                            weather ? storm::rain::rate(weather->GetVisualRainDrops()) : 0.f,0.f,0.f);
                    }
                    if(rainDeck->liquid>0.f || rainDeck->damp>0.f)
                        scope.active=StormMetalBeginShipDeckSurface(scope.device,&model->mtx.m[0][0],name,nullptr,0,rainDeck.get());
                }
            }
#endif
            pE->ProcessStage(Stage::realize, delta_time);
        }
#ifdef STORM_METAL_DYNAMIC_LIGHTING_BRIDGE
        StormMetalEndLandModel(rs->GetNativeDevice(), previousLandScope);
#endif
        if (activeLights)
        {
            activeLights->UnsetLights();
            rs->SetRenderState(storm_render::RenderLighting, dwLighting);
            rs->LightEnable(0, bLight0Enable);
        }

        if (bCausticEnable)
        {
            // constants
            // 10 - (caustic scale, caustic frame, 0, 0)
            // 11 - diffuse
            // 12 - (fog density, fog_start, 0, 0)
            // 13 - (0, 0, 0, 0)

            fCausticDelta = fCausticFrame - static_cast<int32_t>(fCausticFrame);
            const auto vec1 = CVECTOR4(fCausticScale, fCausticDelta, 0.0f, 0.0f);
            const auto vec2 = CVECTOR4(fFogDensity, 0.0f, 0.0f, 0.0f);
            const auto vec3 = CVECTOR4(0.0f, 0.0f, 0.0f, 0.0f);
            const auto vec4 = CVECTOR4(0.0f, 1.0f, 0.0f, 0.0f);
            const auto vec5 = CVECTOR4(1.0f / fCausticDistance, 1.0f, 0.0f, 0.0f);
            rs->SetVertexShaderConstantF(10, reinterpret_cast<const float *>(&vec1), 1);
            rs->SetVertexShaderConstantF(11, reinterpret_cast<const float *>(&v4CausticColor), 1);
            rs->SetVertexShaderConstantF(12, reinterpret_cast<const float *>(&vec2), 1);
            rs->SetVertexShaderConstantF(13, reinterpret_cast<const float *>(&vec3), 1);
            rs->SetVertexShaderConstantF(14, reinterpret_cast<const float *>(&vec4), 1);
            rs->SetVertexShaderConstantF(15, reinterpret_cast<const float *>(&vec5), 1);

            rs->TextureSet(1, iCausticTex[static_cast<int32_t>(fCausticFrame) % 32]);
            rs->TextureSet(2, iCausticTex[(static_cast<int32_t>(fCausticFrame) + 1) % 32]);

            // draw caustics
            gs->SetCausticMode(true);
            pE->ProcessStage(Stage::realize, 0);
            gs->SetCausticMode(false);
        }
    }
}

// Messages
uint64_t LocModelRealizer::ProcessMessage(MESSAGE &message)
{
    switch (message.Long())
    {
    case 1:
        eid_model = message.EntityID();
        lights = (Lights *)message.Pointer();
        break;
    case 2:
        bShow = message.Long() != 0;
        break;
    }
    return 0;
}
