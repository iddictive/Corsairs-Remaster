#pragma once

namespace storm_metal {
inline constexpr char particleAtlasMSL[] = R"MSL(
float4 particleAtlasPremultiply(float4 texel) {
    return float4(texel.rgb * texel.a, texel.a);
}

// The flipbook rect is carried flat by each quad; UV derivatives describe its
// projected footprint, not the animation scale or atlas dimensions alone.
float4 particleAtlasSample(texture2d<float> atlas, sampler authored,
                           float2 uv, float4 rect, float2 uvDx, float2 uvDy) {
    const float2 dimensions = float2(atlas.get_width(), atlas.get_height());
    const float2 dx = uvDx * dimensions, dy = uvDy * dimensions;
    const float footprintSq = max(dot(dx,dx),dot(dy,dy));
    const float2 lower = min(rect.xy,rect.zw), upper = max(rect.xy,rect.zw);
    // Texture coordinates are expressed at texel boundaries in a flipbook.
    // Keep texel centers inside the half-open rect, also for flipped UVs.
    const float2 first = ceil(lower*dimensions-.5f);
    const float2 last = ceil(upper*dimensions-.5f)-1.f;
    if (!(footprintSq < 1.f) || !all(isfinite(rect)) || any(lower < 0.f) || any(upper > 1.f) ||
        any(first > last) || any(dimensions < 1.f)) {
        return particleAtlasPremultiply(atlas.sample(authored,uv,gradient2d(uvDx,uvDy)));
    }

    // Four point samples, straight to premultiplied before any interpolation.
    // Neighbor-frame texels and hidden RGB never enter this footprint.
    constexpr sampler pointAtBase(coord::normalized,address::clamp_to_edge,filter::nearest);
    const float2 texel = uv*dimensions-.5f;
    const float2 base = floor(texel);
    const float2 f = fract(texel);
    // Keep bilinear weights near 1:1. At strong magnification, a modest
    // monotone cubic remap rounds bilinear creases without negative lobes.
    const float cubicWeight = .40f*(1.f-smoothstep(.12f,.64f,footprintSq));
    const float2 k = mix(f,f*f*(3.f-2.f*f),cubicWeight);
    const float2 lo = (clamp(base,first,last)+.5f)/dimensions;
    const float2 hi = (clamp(base+1.f,first,last)+.5f)/dimensions;
    const float4 a = particleAtlasPremultiply(atlas.sample(pointAtBase,lo,level(0.f)));
    const float4 b = particleAtlasPremultiply(atlas.sample(pointAtBase,float2(hi.x,lo.y),level(0.f)));
    const float4 c = particleAtlasPremultiply(atlas.sample(pointAtBase,float2(lo.x,hi.y),level(0.f)));
    const float4 d = particleAtlasPremultiply(atlas.sample(pointAtBase,hi,level(0.f)));
    const float4 rebuilt = mix(mix(a,b,k.x),mix(c,d,k.x),k.y);
    const float amount = 1.f - smoothstep(.40f, 1.f, footprintSq);
    if (amount >= 1.f) return rebuilt;
    const float4 original = particleAtlasPremultiply(atlas.sample(authored,uv,gradient2d(uvDx,uvDy)));
    return mix(original, rebuilt, amount);
}

// Procedural substructure is evaluated in frame-local space, never screen
// coordinates or time, so camera movement cannot make it crawl over the smoke.
float4 particleCloseSmoke(float4 source, texture2d<float> atlas,
                          float2 uv, float4 rect, float2 uvDx, float2 uvDy) {
    // The three authored 64x64 cells in the default 512x512 atlas. A nearby
    // frame or alternate atlas keeps the exact original K2 reconstruction.
    if (atlas.get_width()!=512u || atlas.get_height()!=512u ||
        !all(rect.zw-rect.xy==float2(.125f)) ||
        !(all(rect.xy==float2(.5f,.125f)) || all(rect.xy==float2(.625f,.125f)) ||
          all(rect.xy==float2(.75f,0.f)))) return source;
    const float2 dx=uvDx*512.f,dy=uvDy*512.f;
    const float footprintSq=max(dot(dx,dx),dot(dy,dy));
    // Fade into closeups only (about 100-190 physical pixels across the
    // frame); each octave also fades as its own wavelength approaches a pixel.
    if (!(footprintSq<.40f)) return source;
    const float2 p=(uv-rect.xy)*8.f;
    const float2 nearestEdge=min(p,1.f-p);
    const float inside=smoothstep(.035f,.16f,min(nearestEdge.x,nearestEdge.y));
    const float amount=inside*(1.f-smoothstep(.11f,.40f,footprintSq));
    if (amount<=0.f || source.a<=0.f || source.a>=1.f) return source;

    constexpr float tau=6.2831853f;
    const float bend=.75f*sin(tau*dot(p,float2(2.f,-3.f)))+
                     .35f*sin(tau*dot(p,float2(4.f,2.f)));
    const float billow=sin(tau*dot(p,float2(4.f,8.f))+bend)*
                       sin(tau*dot(p,float2(3.f,-4.f))-.6f*bend);
    const float fineWeight=1.f-smoothstep(.07f,.27f,footprintSq);
    const float wisps=sin(tau*dot(p,float2(-9.f,15.f))+1.4f*bend);
    const float modulator=.24f*billow+.12f*fineWeight*wisps;
    // Modify only existing smoke density with the same factor for
    // premultiplied color and alpha; no halos, new coverage, or blend changes.
    return source*(1.f+amount*modulator*(1.f-source.a));
}
)MSL";
} // namespace storm_metal
