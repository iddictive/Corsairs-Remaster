#pragma once
namespace storm_metal {
struct AuthoredSkyFrame { float centerY, cameraOffsetY, cameraCentering; };

inline AuthoredSkyFrame authoredSkyFrame(float cameraY, float /*skyHalfExtent*/, float /*fogRadius*/) {
    // An angular background must retain the same horizon at every altitude.
    // Recenter reflection views too, while retaining their mirrored orientation.
    return {cameraY, 0.f, 1.f};
}

// SKY's five authored faces share this mapping for astronomy opacity and the
// atmospheric field. The same tokens compile as C++ and shader source, so the
// GPU cannot grow a second face/UV convention. Inputs are local to SKY.
// The five photographs do not all agree in exposure or cloud opacity. Keep
// the four-texel detail join, but ease the low-frequency mismatch over 64
// texels on either side. Do not smear edge texels over the cloud detail.
#define STORM_AUTHORED_SKY_COORDINATES \
struct AuthoredSkyCoordinate {int face;float u,v;}; \
inline AuthoredSkyCoordinate authoredSkyFaceCoordinate(int face,float x,float y,float z) { \
    const float ax=x<0.f?-x:x,az=z<0.f?-z:z; \
    if(face==4&&y>0.f)return {4,.5f-x/(2.f*y),.5f+z/(2.f*y)}; \
    if((face==0||face==2)&&az>0.f)return {face,.5f+(face==0?x:-x)/(2.f*az),1.f-y/az}; \
    if((face==1||face==3)&&ax>0.f)return {face,.5f+(face==1?z:-z)/(2.f*ax),1.f-y/ax}; \
    return {-1,0,0}; \
} \
inline AuthoredSkyCoordinate authoredSkyCoordinate(float x,float y,float z) { \
    if(y<0.f)y=0.f; \
    const float ax=x<0.f?-x:x,az=z<0.f?-z:z; \
    const int face=y>0.f&&y>=ax&&y>=az?4:az>=ax?(z<0.f?0:2):(x>0.f?1:3); \
    return authoredSkyFaceCoordinate(face,x,y,z); \
} \
inline float authoredSkyUnit(float v){return v<0.f?0.f:v>1.f?1.f:v;} \
inline AuthoredSkyCoordinate authoredSkyInset(AuthoredSkyCoordinate c){ \
    const float inset=1.f/1024.f; \
    return {c.face,inset+authoredSkyUnit(c.u)*(1.f-2.f*inset), \
                   inset+authoredSkyUnit(c.v)*(1.f-(c.face==4?2.f:1.f)*inset)}; \
} \
struct AuthoredSkyFaceWeights {float x,y,z;}; \
inline float authoredSkyJoinRamp(float t){t=authoredSkyUnit(t);return t*t*(3.f-2.f*t);} \
inline float authoredSkyToneScale(){return 16.f;} \
inline unsigned authoredSkyToneMip(){return 4u;} \
inline AuthoredSkyFaceWeights authoredSkyFaceWeights(float x,float y,float z,float inverseBand=128.f){ \
    const float a=x<0.f?-x:x,b=y<0.f?-y:y,c=z<0.f?-z:z; \
    const float m=a>b?(a>c?a:c):(b>c?b:c); \
    if(!(m>0.f))return {0,0,0}; \
    const float scale=inverseBand/m; \
    const float wx=authoredSkyJoinRamp(1.f-(m-a)*scale),wy=authoredSkyJoinRamp(1.f-(m-b)*scale),wz=authoredSkyJoinRamp(1.f-(m-c)*scale); \
    const float sum=wx+wy+wz;return {wx/sum,wy/sum,wz/sum}; \
}
STORM_AUTHORED_SKY_COORDINATES
#define STORM_SKY_STRING_LITERAL_(...) #__VA_ARGS__
#define STORM_SKY_STRING_LITERAL(...) STORM_SKY_STRING_LITERAL_(__VA_ARGS__)
inline constexpr const char*authoredSkyCoordinatesMSL=STORM_SKY_STRING_LITERAL(STORM_AUTHORED_SKY_COORDINATES);
#undef STORM_SKY_STRING_LITERAL
#undef STORM_SKY_STRING_LITERAL_
#undef STORM_AUTHORED_SKY_COORDINATES
}
