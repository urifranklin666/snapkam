#pragma once
#define SC_ENABLE_VARYING_PACKING 1
#include <std.glsl>
#include <std_texture.glsl>

// Hair system uniforms and attributes (std2_hair.glsl consumes them).
uniform float strandWidth;
uniform float strandTaper;
uniform float clumpInstanceCount;
uniform float clumpRadius;
uniform float clumpTipScale;
uniform float hairstyleInstanceCount;
uniform float hairstyleNoise;
uniform sampler2D sc_StrandDataMapTexture;
uniform vec4 sc_StrandDataMapTextureSize;
vec4 sc_StrandDataMapTextureSampleView(vec2 uv)
{
#ifdef VERTEX_SHADER
    return textureLod(sc_StrandDataMapTexture, uv, 0.0);
#else
    return texture(sc_StrandDataMapTexture, uv);
#endif
}
#ifdef VERTEX_SHADER
attribute vec3 positionNext;
attribute vec3 positionPrevious;
attribute vec4 strandProperties;
#endif
