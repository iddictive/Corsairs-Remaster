#!/usr/bin/env python3
"""Source-only particle/fire/smoke migration and blend-contract probe."""

from pathlib import Path
import re


ROOT = Path(__file__).resolve().parent
SOURCE = ROOT / "engine"


def need(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


def block(text: str, signature: str, following: str) -> str:
    start = text.index(signature)
    end = text.index(following, start)
    return text[start:end]


# The K2 compatibility renderer uses indexed dynamic buffers. Metal uses
# the compact bridge; neither path should fall back to UP submission.
k2 = (SOURCE / "src/libs/particles/src/system/particle_processor/bb_processor.cpp").read_text()
particle_fx = (SOURCE / "src/techniques/particles/particles.fx").read_text()
tornado_fx = (SOURCE / "src/techniques/effects/tornado.fx").read_text()
tornado_sources = [
    SOURCE / "src/libs/tornado/src/tornado_particles.cpp",
    SOURCE / "src/libs/tornado/src/noise_cloud.cpp",
]
need("DrawPrimitiveUP" not in k2 and "DrawIndexedPrimitiveUP" not in k2,
     "K2 billboard particles must not regress to a UP submission")
for token in ("storm_render::usage::dynamic", "CreateIndexBuffer", "DrawBuffer", '"AdvancedParticles"'):
    need(token in k2, f"K2 programmable buffer contract missing {token}")
advanced = block(particle_fx, "technique AdvancedParticles", "}")
for token in ("VertexShader = VERTEX_SHADER", "PixelShader = PIXEL_SHADER",
              "SrcBlend = one", "DestBlend = invsrcalpha"):
    need(token in advanced, f"AdvancedParticles blend/shader contract missing {token}")
fire = block(particle_fx, "technique particlesfire", "technique AdvancedParticles")
need(re.search(r"Srcblend\s*=\s*srcalpha", fire, re.I) is not None and
     re.search(r"Destblend\s*=\s*one", fire, re.I) is not None,
     "legacy additive fire must remain SRCALPHA/ONE")

tornado = tornado_sources[0].read_text()
cloud = tornado_sources[1].read_text()
patched_k2 = k2
bridge = (SOURCE / "src/libs/renderer/include/metal_particle_bridge.h").read_text()
backend = (ROOT / "backend.mm").read_text()
atlas = (ROOT / "particle_atlas_msl.hpp").read_text()
presentation = (ROOT / "particle_presentation.hpp").read_text()

need("DrawPrimitiveUP" not in tornado + cloud and "DrawIndexedPrimitiveUP" not in tornado + cloud,
     "classified tornado paths must contain no UP submission in engine source")
k2_guard = block(patched_k2, "// The bridge disables depth writes", "#else")
need("StormMetalAdvancedParticle" in k2_guard,
     "K2 Metal path must allocate compact logical-particle records")
k2_submit = block(patched_k2, "StormMetalDrawAdvancedParticles", "#else")
need("StormMetalParticlePremultipliedAlpha" in k2_submit and "return;" in k2_submit,
     "K2 Metal path must preserve ONE/INVSRCALPHA and exit before legacy upload")
need(patched_k2.index("StormMetalDrawAdvancedParticles") < patched_k2.index("pRS->UnLockVertexBuffer"),
     "K2 Metal native submission must precede and bypass expanded vertex upload")
need("#ifndef STORM_METAL_PARTICLE_BRIDGE\n        auto *pV" in patched_k2 and
     "nativeParticles.push_back(native);\n#else" in patched_k2,
     "K2 CPU quad expansion must be excluded from Metal-enabled compilation")

k2_constructor = block(k2, "BillBoardProcessor::BillBoardProcessor()", "BillBoardProcessor::~BillBoardProcessor()")
need(re.search(r"#ifndef STORM_METAL_PARTICLE_BRIDGE\s+CreateVertexDeclaration\(\);[\s\S]+?UnLockIndexBuffer\(pIBuffer\);\s+#endif", k2_constructor) is not None,
     "Metal must not allocate unused legacy quad buffers")
active = block(backend, 'extern "C" void StormMetalDrawAdvancedParticles', 'extern "C" bool StormMetalDrawCompactPrimitive')
need("drawAdvancedBillboards(particles,count,blend)" in active, "policy must own active compact billboard submission")
renderer = block(backend, " void drawAdvancedBillboards(", " bool drawIslandForest(")
for token in ("worldBillboardView()", "physicalProjection()", "screenViewport()", "arenaBudget",
              "if(!bounds.visible)continue;", "advancedParticleBatch[used++]=adjusted;"):
    need(token in renderer, f"compact billboard presentation missing {token}")
need("STORM_METAL_PARTICLE_PRESENTATION" in backend, "missing controlled A/B mode")
need("addPower < 1.f" in presentation and "bounds.majorPixels < 0.f" in presentation,
     "mixed additive and uncertain/large samples must not fade")
need("newBufferWithBytes:data" in backend, "burst upload must support non-retained spill")
need("particleAtlasSample(t[0]" in backend and "particleAtlasSample(t[1]" in backend,
     "both authored frames need the same sampling policy")
for token in ("const float2 first", "const float2 last", "particleAtlasPremultiply(atlas.sample(pointAtBase",
              "gradient2d(uvDx,uvDy)", "smoothstep(.40f, 1.f, footprintSq)"):
    need(token in atlas, f"atlas frame isolation or continuity contract missing {token}")

# A shared atlas cell alone cannot opt another effect into close smoke.
manager = (SOURCE / "src/libs/particles/src/manager/particle_manager.cpp").read_text()
smoke_scope = block(manager, "pSys->SetCloseSmokeDetail(", "#endif")
for token in ('ShortProjectName == "default"', '"particles_list.tga"', '"SmallSmoke"', '"large_smoke"'):
    need(token in smoke_scope, f"close smoke identity gate missing {token}")
need("native.closeSmokeDetail = pR->CloseSmokeDetail && AddPower >= .98f" in k2_guard,
     "only verified cosmetic systems and near-source-over billboards may request smoke detail")
for text, token in ((bridge, "sizeof(StormMetalAdvancedParticle) == 72"),
                    (backend, "sizeof(BridgeAdvanced)==72"),
                    (renderer, "const bool closeSmoke=magnify&&blend==1&&rs[storm_render::RenderSeparateAlphaBlend]==0"),
                    (renderer, "arenaBudget=544*1024")):
    need(token in text, f"close-smoke bridge contract missing {token}")
need(all(token in atlas for token in ("atlas.get_width()!=512u", "float2(.125f)", "const float2 p=(uv-rect.xy)*8.f",
                                      "amount*modulator*(1.f-source.a)")),
     "smoke must be anchored in the authored frame and alter only existing density")
# Bound the worst case without assuming a phase of either stripe or animation.
for density in [i / 100 for i in range(101)]:
    for span in (0., .5, 1.):
        for wave in (-.36, 0., .36):
            result = density * (1. + span * wave * (1. - density))
            need(0. <= result <= 1. and (density not in (0., 1.) or result == density),
                 "smoke microdetail introduced artificial alpha coverage or overflow")

for source, plane in ((tornado, "StormMetalParticleCameraXY"), (cloud, "StormMetalParticleWorldXZ")):
    guarded = block(source, "#ifdef STORM_METAL_PARTICLE_BRIDGE", "#endif")
    need("StormMetalDrawParticleSprites" in guarded and plane in guarded,
         f"Metal-native compact sprite path missing {plane}")
    need("return;" in guarded, "Metal bridge must terminate before CPU quad expansion/upload")
    need(source.index("return;", source.index("#ifdef STORM_METAL_PARTICLE_BRIDGE")) < source.index("LockVertexBuffer"),
         "Metal-enabled path reaches CPU-expanded vertex upload")
    need("StormMetalParticleStraightAlpha" in guarded,
         "native particle call must carry exact straight-alpha blend selection")
for token in ("CreateVertexBuffer", "CreateIndexBuffer", "storm_render::usage::dynamic", "DrawBuffer"):
    need(token in tornado and token in cloud, f"non-Metal fallback missing canonical buffer contract {token}")
need("D3DBLEND_SRCALPHA / D3DBLEND_INVSRCALPHA" in bridge,
     "bridge ABI must document the exact native blend factors")
for technique in ("TornadoPillarParticles", "TornadoGroundParticles", "TornadoClouds"):
    section = block(tornado_fx, f"technique {technique}", "}")
    need(re.search(r"SrcBlend\s*=\s*srcalpha", section, re.I) is not None and
         re.search(r"DestBlend\s*=\s*invsrcalpha", section, re.I) is not None,
         f"{technique} must preserve SRCALPHA/INVSRCALPHA")

print("PASS particle/fire/smoke inventory, no tornado UP, Metal compact admission, bounded retained upload, atlas filtering, indexed fallback, alpha/blend parity")
