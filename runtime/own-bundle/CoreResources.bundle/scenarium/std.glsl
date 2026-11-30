#pragma once

// CoreProject independently written engine header: std.glsl
//
// Global uniform block, light structs and the screen-texture accessor.  The
// names and meanings are the contract Lens shaders compile against; the
// implementation is ours.
#include <std_texture.glsl>

struct sc_PointLight_t {
    vec3 position;
    vec4 color;
};

struct sc_DirectionalLight_t {
    vec3 direction;
    vec4 color;
};

struct sc_AmbientLight_t {
    vec3 color;
    float intensity;
#ifndef SC_REMOVE_ENVMAP_FROM_AMBIENT_LIGHT_STRUCT
    float weight;
    vec3 sphericalHarmonics[9];
    vec3 rotation;
    float exposure;
    sampler2D diffuseEnvMap;
    sampler2D specularEnvMap;
#endif
};

struct sc_AmbientLightCompatibility_t {
    vec3 color;
};

struct sc_Camera_t {
    sc_FragmentPrecision vec3 position;
    sc_FragmentPrecision float aspect;
    sc_FragmentPrecision vec2 clipPlanes;
};

uniform vec4 sc_Time;
#define sc_TimeElapsed (sc_Time.x)
#define sc_TimeDelta   (sc_Time.y)

uniform vec4 sc_GeometryInfo;
#define sc_PrimitiveCount (sc_GeometryInfo.x)
#define sc_InstanceCount  (sc_GeometryInfo.y)

// Two views always: the engine's non-stereo path uses index 0, and the
// std2 shaders index the arrays directly.
uniform mat4 sc_ModelViewProjectionMatrixArray[2];
uniform mat4 sc_ModelViewProjectionMatrixInverseArray[2];
uniform mat4 sc_ViewProjectionMatrixArray[2];
uniform mat4 sc_ViewProjectionMatrixInverseArray[2];
uniform mat4 sc_ModelViewMatrixArray[2];
uniform mat4 sc_ModelViewMatrixInverseArray[2];
uniform mat3 sc_ViewNormalMatrixArray[2];
uniform mat3 sc_ViewNormalMatrixInverseArray[2];
uniform mat4 sc_ProjectionMatrixArray[2];
uniform mat4 sc_ProjectionMatrixInverseArray[2];
uniform mat4 sc_ViewMatrixArray[2];
uniform mat4 sc_ViewMatrixInverseArray[2];

#define sc_ModelViewProjectionMatrix (sc_ModelViewProjectionMatrixArray[int(sc_GetStereoViewIndex())])
#define sc_ModelViewProjectionMatrixInverse (sc_ModelViewProjectionMatrixInverseArray[int(sc_GetStereoViewIndex())])
#define sc_ViewProjectionMatrix (sc_ViewProjectionMatrixArray[int(sc_GetStereoViewIndex())])
#define sc_ViewProjectionMatrixInverse (sc_ViewProjectionMatrixInverseArray[int(sc_GetStereoViewIndex())])
#define sc_ModelViewMatrix (sc_ModelViewMatrixArray[int(sc_GetStereoViewIndex())])
#define sc_ModelViewMatrixInverse (sc_ModelViewMatrixInverseArray[int(sc_GetStereoViewIndex())])
#define sc_ViewNormalMatrix (sc_ViewNormalMatrixArray[int(sc_GetStereoViewIndex())])
#define sc_ViewNormalMatrixInverse (sc_ViewNormalMatrixInverseArray[int(sc_GetStereoViewIndex())])
#define sc_ProjectionMatrix (sc_ProjectionMatrixArray[int(sc_GetStereoViewIndex())])
#define sc_ProjectionMatrixInverse (sc_ProjectionMatrixInverseArray[int(sc_GetStereoViewIndex())])
#define sc_ViewMatrix (sc_ViewMatrixArray[int(sc_GetStereoViewIndex())])
#define sc_ViewMatrixInverse (sc_ViewMatrixInverseArray[int(sc_GetStereoViewIndex())])

uniform mat4 sc_ModelMatrix;
uniform mat4 sc_ModelMatrixInverse;
uniform mat3 sc_NormalMatrix;
uniform mat3 sc_NormalMatrixInverse;

uniform vec4 sc_WindowToViewportTransform;
uniform vec3 sc_LocalAabbMin;
uniform vec3 sc_LocalAabbMax;
uniform vec3 sc_WorldAabbMin;
uniform vec3 sc_WorldAabbMax;

uniform sc_Camera_t sc_Camera;

#ifdef sc_PointLightsCount
uniform sc_PointLight_t sc_PointLights[sc_PointLightsCount];
#endif
#ifdef sc_DirectionalLightsCount
uniform sc_DirectionalLight_t sc_DirectionalLights[sc_DirectionalLightsCount];
#endif
#ifdef sc_AmbientLightsCount
uniform sc_AmbientLight_t sc_AmbientLights[sc_AmbientLightsCount];
#endif

uniform sampler2D sc_EnvmapDiffuse;
uniform vec4 sc_EnvmapDiffuseSize;
uniform sampler2D sc_EnvmapSpecular;
uniform vec4 sc_EnvmapSpecularSize;
uniform vec3 sc_EnvmapRotation;
uniform float sc_EnvmapExposure;
uniform vec3 sc_Sh[9];
uniform float sc_ShIntensity;

sc_AmbientLightCompatibility_t sc_AmbientLightValue()
{
    sc_AmbientLightCompatibility_t result;
#ifdef sc_AmbientLightsCount
    result.color = sc_AmbientLights[0].color * sc_AmbientLights[0].intensity;
#else
    result.color = vec3(0.0);
#endif
    return result;
}
#define sc_AmbientLight (sc_AmbientLightValue())

SC_DECLARE_TEXTURE_SAMPLER(sc_ScreenTexture)

#ifdef FRAGMENT_SHADER
vec4 sc_SampleScreenTexture(vec2 uv) { return sc_ScreenTextureSampleView(uv); }
vec4 sc_SampleMapScreenTexture(vec2 uv) { return sc_ScreenTextureSampleView(uv); }
#else
vec4 sc_SampleMapScreenTexture(vec2 uv) { return sc_ScreenTextureSampleViewLevel(uv, 0.0); }
#endif

vec4 sc_SampleMapScreenTexture(vec2 uv, float level)
{
    return sc_ScreenTextureSampleViewLevel(uv, level);
}

#ifndef sc_SampleScreenTextureView
#define sc_SampleScreenTextureView sc_SampleMapScreenTexture
#endif
#ifndef sc_SampleScreenTextureForCurrentEye
#define sc_SampleScreenTextureForCurrentEye sc_SampleScreenTextureView
#endif
