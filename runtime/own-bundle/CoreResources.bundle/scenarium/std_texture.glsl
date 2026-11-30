#pragma once

#ifndef GLES20STD_TEXTURE
#define GLES20STD_TEXTURE

// CoreProject independently written engine header: std_texture.glsl
//
// Texture declaration and sampling.  A Lens declares a texture with
// SC_DECLARE_TEXTURE_SAMPLER(name) and then calls nameSampleView(uv),
// nameSampleViewLevel(uv, lod) and the other variants.  UV transforms,
// min/max and software wrap modes are honoured at compile time.
#include <std_stereo_view_index.glsl>

#define sc_TextureRenderingLayout_Regular 0
#define sc_TextureRenderingLayout_StereoInstancedClipped 1
#define sc_TextureRenderingLayout_StereoMultiview 2

#define SC_SUPPORT_2D_ARRAY_TEXTURE 1
#define SC_SUPPORT_3D_TEXTURE 1
#define SC_TEXTURE2DLOD_IS_SUPPORTED 1
#define SC_TESTURE2DLOD_IS_SUPPORTED 1

#define sc_SamplerTypeIndex_Undefined 0
#define sc_SamplerTypeIndex_sampler2D 1
#define sc_SamplerTypeIndex_sampler2DArray 2
#define sc_SamplerTypeIndex_samplerExternalOES 3
#define sc_SamplerTypeIndex_sampler3D 4
#define sc_SamplerTypeIndex_samplerCube 5

// Global/view coordinate conversion for stereo render targets.
vec2 sc_SamplingCoordsGlobalToView(vec3 uvi, float renderingLayout, float viewIndex)
{
    if (renderingLayout == float(sc_TextureRenderingLayout_StereoInstancedClipped))
        uvi.y = 2.0 * uvi.y + viewIndex - 1.0;
    return uvi.xy;
}

vec2 sc_ScreenCoordsGlobalToView(vec2 uv)
{
    return uv;
}

vec3 sc_SamplingCoordsViewToGlobal(vec2 uv, float renderingLayout, float viewIndex)
{
    if (renderingLayout == float(sc_TextureRenderingLayout_Regular))
        return vec3(uv, 0.0);
    if (renderingLayout == float(sc_TextureRenderingLayout_StereoInstancedClipped))
        return vec3(uv.x, uv.y * 0.5 + (0.5 - viewIndex * 0.5), 0.0);
    return vec3(uv, viewIndex);
}

vec4 sc_SampleView(sampler2D sampler, vec2 uv, float renderingLayout, float viewIndex)
{
#ifdef VERTEX_SHADER
    return textureLod(sampler, sc_SamplingCoordsViewToGlobal(uv, renderingLayout, viewIndex).xy, 0.0);
#else
    return texture(sampler, sc_SamplingCoordsViewToGlobal(uv, renderingLayout, viewIndex).xy);
#endif
}

#ifdef FRAGMENT_SHADER
vec4 sc_SampleView(sampler2D sampler, vec2 uv, float renderingLayout, float viewIndex, float bias)
{
    return texture(sampler, sc_SamplingCoordsViewToGlobal(uv, renderingLayout, viewIndex).xy, bias);
}
#endif

vec4 sc_SampleViewLevel(sampler2D sampler, vec2 uv, float level, float renderingLayout, float viewIndex)
{
    return textureLod(sampler, sc_SamplingCoordsViewToGlobal(uv, renderingLayout, viewIndex).xy, level);
}

#if defined(sc_EnableFeatureLevelES3)
vec4 sc_SampleView(sampler2DArray sampler, vec2 uv, float renderingLayout, float viewIndex)
{
    return texture(sampler, sc_SamplingCoordsViewToGlobal(uv, renderingLayout, viewIndex));
}
#ifdef FRAGMENT_SHADER
vec4 sc_SampleView(sampler2DArray sampler, vec2 uv, float renderingLayout, float viewIndex, float bias)
{
    return texture(sampler, sc_SamplingCoordsViewToGlobal(uv, renderingLayout, viewIndex), bias);
}
#endif
vec4 sc_SampleViewLevel(sampler2DArray sampler, vec2 uv, float level, float renderingLayout, float viewIndex)
{
    return textureLod(sampler, sc_SamplingCoordsViewToGlobal(uv, renderingLayout, viewIndex), level);
}
#endif


// std2 call styles: (size, uv, layout, viewIndex, bias/level, sampler) and
// (sampler, size, uv, layout, viewIndex, bias/level).  Size and layout are
// hints in the original; sampling only needs the uv and the sampler.
vec4 sc_TextureBias(sampler2D tex, vec2 uv, float bias)
{
#ifdef FRAGMENT_SHADER
    return texture(tex, uv, bias);
#else
    return textureLod(tex, uv, 0.0);
#endif
}
vec4 sc_TextureBias(sampler2DArray tex, vec3 uv, float bias)
{
#ifdef FRAGMENT_SHADER
    return texture(tex, uv, bias);
#else
    return textureLod(tex, uv, 0.0);
#endif
}
vec4 sc_TextureLevel(sampler2D tex, vec2 uv, float level)
{
    return textureLod(tex, uv, level);
}
vec4 sc_TextureLevel(sampler2DArray tex, vec3 uv, float level)
{
    return textureLod(tex, uv, level);
}
vec4 sc_SampleView(vec2 texSize, vec2 uv, int renderingLayout, int viewIndex, float bias, sampler2D tex)
{
    return sc_TextureLevel(tex, uv, bias);
}
vec4 sc_SampleViewLevel(vec2 texSize, vec2 uv, int renderingLayout, int viewIndex, float level, sampler2D tex)
{
    return textureLod(tex, uv, level);
}
vec4 sc_SampleView(vec2 texSize, vec2 uv, int renderingLayout, int viewIndex, float bias, sampler2DArray tex)
{
    return sc_TextureLevel(tex, vec3(uv, float(viewIndex)), bias);
}
vec4 sc_SampleViewLevel(vec2 texSize, vec2 uv, int renderingLayout, int viewIndex, float level, sampler2DArray tex)
{
    return textureLod(tex, vec3(uv, float(viewIndex)), level);
}
vec4 sc_SampleView(sampler2D tex, vec2 texSize, vec2 uv, int renderingLayout, int viewIndex, float bias)
{
    return sc_TextureLevel(tex, uv, bias);
}
vec4 sc_SampleViewLevel(sampler2D tex, vec2 texSize, vec2 uv, int renderingLayout, int viewIndex, float level)
{
    return textureLod(tex, uv, level);
}
vec4 sc_SampleView(sampler2DArray tex, vec2 texSize, vec2 uv, int renderingLayout, int viewIndex, float bias)
{
    return sc_TextureLevel(tex, vec3(uv, float(viewIndex)), bias);
}
vec4 sc_SampleViewLevel(sampler2DArray tex, vec2 texSize, vec2 uv, int renderingLayout, int viewIndex, float level)
{
    return textureLod(tex, vec3(uv, float(viewIndex)), level);
}


vec2 sc_QuantizeUV(vec2 uv) { return uv; }
vec3 sc_QuantizeUV(vec3 uv) { return uv; }
#ifndef quantizeUV
#define quantizeUV sc_QuantizeUV
#endif
vec2 sc_PlatformFlipV(vec2 uv) { return uv; }
vec3 sc_PlatformFlipV(vec3 uv) { return uv; }
#ifndef sc_platformUVFlip
#define sc_platformUVFlip sc_PlatformFlipV
#endif
#ifndef sc_PlatformFlipUV
#define sc_PlatformFlipUV sc_PlatformFlipV
#endif
#define depthToGlobal depthScreenToViewSpace
#define depthToLocal depthViewToScreenSpace


// ---- std2 material-texture entry points ------------------------------
void sc_SoftwareWrap(inout float uv, int mode, bool useClampToBorder, inout float borderFactor);
vec2 sc_SoftwareWrap(vec2 uv, int modeU, int modeV);

vec2 sc_Std2TextureUv(inout vec2 uv, bool useTransform, mat3 transform,
                      ivec2 wrapModes, bool useMinMax, vec4 minMax)
{
    vec2 result = uv;
    if (useTransform)
        result = (transform * vec3(result, 1.0)).xy;
    result = sc_SoftwareWrap(result, wrapModes.x, wrapModes.y);
    if (useMinMax)
        result = clamp(result, minMax.xy, minMax.zw);
    uv = result;
    return result;
}

vec4 sc_InternalTextureLevel(sampler2D tex, vec2 uv, float level)
{
    return textureLod(tex, uv, level);
}
vec4 sc_InternalTextureLevel(sampler2D tex, vec2 size, vec2 uv, float level)
{
    return textureLod(tex, uv, level);
}
vec4 sc_InternalTextureLevel(vec2 size, vec2 uv, float level, sampler2D tex)
{
    return textureLod(tex, uv, level);
}
vec4 sc_InternalTextureLevel(sampler2DArray tex, vec3 uv, float level)
{
    return textureLod(tex, uv, level);
}
vec4 sc_InternalTextureLevel(sampler2DArray tex, vec2 size, vec3 uv, float level)
{
    return textureLod(tex, uv, level);
}
vec4 sc_InternalTextureLevel(vec2 size, vec3 uv, float level, sampler2DArray tex)
{
    return textureLod(tex, uv, level);
}
vec4 sc_InternalTextureBiasOrLevel(sampler2D tex, vec2 uv, float bias)
{
    return textureLod(tex, uv, bias);
}
vec4 sc_InternalTextureBiasOrLevel(sampler2D tex, vec2 size, vec2 uv, float bias)
{
    return textureLod(tex, uv, bias);
}
vec4 sc_InternalTextureBiasOrLevel(vec2 size, vec2 uv, float bias, sampler2D tex)
{
    return textureLod(tex, uv, bias);
}
vec4 sc_InternalTexture(sampler2D tex, vec2 uv)
{
    return texture(tex, uv);
}
#define sc_textureLod sc_InternalTextureLevel

vec4 sc_SampleTextureBiasOrLevel(vec2 dims, int renderingLayout, int viewIndex,
                                 inout vec2 uv, bool useTransform, mat3 transform,
                                 ivec2 wrapModes, bool useMinMax, vec4 minMax,
                                 bool useBorder, vec4 border, float biasOrLevel,
                                 sampler2D tex)
{
    vec2 sampled = sc_Std2TextureUv(uv, useTransform, transform, wrapModes, useMinMax, minMax);
    vec4 result = sc_TextureBias(tex, sampled, biasOrLevel);
    if (useBorder) result = mix(border, result, step(0.0, sampled.x) * step(sampled.x, 1.0)
                                                   * step(0.0, sampled.y) * step(sampled.y, 1.0));
    return result;
}
vec4 sc_SampleTextureLevel(vec2 dims, int renderingLayout, int viewIndex,
                           inout vec2 uv, bool useTransform, mat3 transform,
                           ivec2 wrapModes, bool useMinMax, vec4 minMax,
                           bool useBorder, vec4 border, float level, sampler2D tex)
{
    vec2 sampled = sc_Std2TextureUv(uv, useTransform, transform, wrapModes, useMinMax, minMax);
    vec4 result = textureLod(tex, sampled, level);
    return result;
}
vec4 sc_SampleTextureBiasOrLevel(vec2 dims, int renderingLayout, int viewIndex,
                                 inout vec2 uv, bool useTransform, mat3 transform,
                                 ivec2 wrapModes, bool useMinMax, vec4 minMax,
                                 bool useBorder, vec4 border, float biasOrLevel,
                                 sampler2DArray tex)
{
    vec2 sampled = sc_Std2TextureUv(uv, useTransform, transform, wrapModes, useMinMax, minMax);
    return sc_TextureBias(tex, vec3(sampled, float(viewIndex)), biasOrLevel);
}
vec4 sc_SampleTextureLevel(vec2 dims, int renderingLayout, int viewIndex,
                           inout vec2 uv, bool useTransform, mat3 transform,
                           ivec2 wrapModes, bool useMinMax, vec4 minMax,
                           bool useBorder, vec4 border, float level, sampler2DArray tex)
{
    vec2 sampled = sc_Std2TextureUv(uv, useTransform, transform, wrapModes, useMinMax, minMax);
    return textureLod(tex, vec3(sampled, float(viewIndex)), level);
}
vec4 sc_SampleTextureBiasOrLevel(sampler2D tex, vec2 dims, int renderingLayout, int viewIndex,
                                 inout vec2 uv, bool useTransform, mat3 transform,
                                 ivec2 wrapModes, bool useMinMax, vec4 minMax,
                                 bool useBorder, vec4 border, float biasOrLevel)
{
    return sc_SampleTextureBiasOrLevel(dims, renderingLayout, viewIndex, uv, useTransform,
                                       transform, wrapModes, useMinMax, minMax, useBorder,
                                       border, biasOrLevel, tex);
}
vec4 sc_SampleTextureLevel(sampler2D tex, vec2 dims, int renderingLayout, int viewIndex,
                           inout vec2 uv, bool useTransform, mat3 transform,
                           ivec2 wrapModes, bool useMinMax, vec4 minMax,
                           bool useBorder, vec4 border, float level)
{
    return sc_SampleTextureLevel(dims, renderingLayout, viewIndex, uv, useTransform,
                                 transform, wrapModes, useMinMax, minMax, useBorder,
                                 border, level, tex);
}


vec4 sc_InternalTextureLevel(vec2 uv, float level, sampler2D tex) { return textureLod(tex, uv, level); }
vec4 sc_InternalTextureLevel(vec3 uv, float level, sampler2DArray tex) { return textureLod(tex, uv, level); }
vec4 sc_InternalTextureLevel(vec3 uv, float level, sampler3D tex) { return textureLod(tex, uv, level); }
vec4 sc_InternalTextureLevel(vec3 uv, float level, samplerCube tex) { return textureLod(tex, uv, level); }
vec4 sc_InternalTextureLevel(sampler3D tex, vec3 uv, float level) { return textureLod(tex, uv, level); }
vec4 sc_InternalTextureLevel(samplerCube tex, vec3 uv, float level) { return textureLod(tex, uv, level); }
vec4 sc_InternalTextureBiasOrLevel(vec2 uv, float bias, sampler2D tex) { return sc_TextureBias(tex, uv, bias); }
vec4 sc_InternalTextureBiasOrLevel(vec3 uv, float bias, sampler2DArray tex)
{
    return textureLod(tex, uv, bias);
}
vec4 sc_InternalTextureBiasOrLevel(vec3 uv, float bias, sampler3D tex)
{
    return textureLod(tex, uv, bias);
}
vec4 sc_InternalTextureBiasOrLevel(vec3 uv, float bias, samplerCube tex)
{
    return textureLod(tex, uv, bias);
}
vec4 sc_InternalTextureBiasOrLevel(sampler3D tex, vec3 uv, float bias)
{
    return textureLod(tex, uv, bias);
}
vec4 sc_InternalTextureBiasOrLevel(samplerCube tex, vec3 uv, float bias)
{
    return textureLod(tex, uv, bias);
}

// Software sampling: -1 disabled, 0 clamp, 1 repeat, 2 mirrored, 3 border
// (border reads are clamped here; the host multiplies by its border colour).
void sc_SoftwareWrap(inout float uv, int mode, bool useClampToBorder, inout float borderFactor)
{
    if (mode == SOFTWARE_WRAP_MODE_CLAMP_TO_EDGE || mode == SOFTWARE_WRAP_MODE_CLAMP_TO_BORDER) {
        float clamped = clamp(uv, 0.0, 1.0);
        if (useClampToBorder) borderFactor *= step(abs(uv - clamped), 0.00001);
        uv = clamped;
    } else if (mode == SOFTWARE_WRAP_MODE_REPEAT) {
        uv = fract(uv);
    } else if (mode == SOFTWARE_WRAP_MODE_MIRRORED_REPEAT) {
        float f = fract(uv);
        float i = uv - f;
        uv = mix(f, 1.0 - f, clamp(step(0.25, fract(i * 0.5)), 0.0, 1.0));
    }
}

vec2 sc_SoftwareWrap(vec2 uv, int modeU, int modeV)
{
    if (modeU == 0) uv.x = clamp(uv.x, 0.0, 1.0);
    else if (modeU == 1) uv.x = fract(uv.x);
    else if (modeU == 2) uv.x = 1.0 - abs(mod(uv.x, 2.0) - 1.0);
    else if (modeU == 3) uv.x = clamp(uv.x, 0.0, 1.0);
    if (modeV == 0) uv.y = clamp(uv.y, 0.0, 1.0);
    else if (modeV == 1) uv.y = fract(uv.y);
    else if (modeV == 2) uv.y = 1.0 - abs(mod(uv.y, 2.0) - 1.0);
    else if (modeV == 3) uv.y = clamp(uv.y, 0.0, 1.0);
    return uv;
}

vec4 sc_texture2DLod(sampler2D tex, vec2 uv, float lod)
{
    return textureLod(tex, uv, lod);
}

vec4 sc_texture2DLod(sampler2D tex, vec2 size, vec2 uv, float lod)
{
    return textureLod(tex, uv, lod);
}

vec4 sc_texture2DArrayLod(sampler2DArray tex, vec3 uvw, float lod)
{
    return textureLod(tex, uvw, lod);
}

vec4 sc_texture3DLod(sampler3D tex, vec3 uvw, float lod)
{
    return textureLod(tex, uvw, lod);
}

vec4 sc_textureCubeLod(samplerCube tex, vec3 uvw, float lod)
{
    return textureLod(tex, uvw, lod);
}

vec4 sc_textureExternalOESLod(sampler2D tex, vec2 size, vec2 uv, float lod)
{
    return texture(tex, uv);
}


// ---- Sampling macros used by archived shaders -------------------------
#define CLAMP_UV(uv, uvMin, uvMax, useClampToBorder, borderFactor) {\
    float clamped = clamp(uv, uvMin, uvMax);\
    if (useClampToBorder) borderFactor *= step(abs(uv - clamped), 0.00001);\
    uv = clamped;\
}

#define SOFTWARE_WRAP(uv, mode, useClampToBorder, borderFactor) {\
    if (mode == SOFTWARE_WRAP_MODE_CLAMP_TO_EDGE || mode == SOFTWARE_WRAP_MODE_CLAMP_TO_BORDER) {\
        CLAMP_UV(uv, 0.0, 1.0, useClampToBorder, borderFactor);\
    } else if (mode == SOFTWARE_WRAP_MODE_REPEAT) {\
        uv = fract(uv);\
    } else if (mode == SOFTWARE_WRAP_MODE_MIRRORED_REPEAT) {\
        float f = fract(uv);\
        float i = uv - f;\
        uv = mix(f, 1.0 - f, clamp(step(0.25, fract(i * 0.5)), 0.0, 1.0));\
    }\
}

#define QUANTIZE_UV(A) A

#ifdef FRAGMENT_SHADER
#define TEXTURE2D(sampler, uv, bias) texture(sampler, uv, bias)
#define TEXTURE2DARRAY(sampler, uv, bias) texture(sampler, uv, bias)
#define TEXTURE3D(sampler, uv, bias) texture(sampler, uv, bias)
#define TEXTURECUBE(sampler, uv, bias) texture(sampler, uv, bias)
#else
#define TEXTURE2D(sampler, uv, bias) texture(sampler, uv)
#define TEXTURE2DARRAY(sampler, uv, bias) texture(sampler, uv)
#define TEXTURE3D(sampler, uv, bias) texture(sampler, uv)
#define TEXTURECUBE(sampler, uv, bias) texture(sampler, uv)
#endif

#macro SAMPLE_TEXTURE(result, sampler, uvIn, useUvTransform, uvTransform, wrapU, wrapV, useUvMinMax, uvMinMax, useClampToBorder, borderColor, mipBias)
{
    vec2 uvTemp = uvIn;
    float borderFactor = 1.0;
    SOFTWARE_WRAP(uvTemp.x, wrapU, useClampToBorder && !useUvMinMax, borderFactor);
    SOFTWARE_WRAP(uvTemp.y, wrapV, useClampToBorder && !useUvMinMax, borderFactor);
    if (useUvMinMax) {
        CLAMP_UV(uvTemp.x, uvMinMax.x, uvMinMax.z, useClampToBorder, borderFactor);
        CLAMP_UV(uvTemp.y, uvMinMax.y, uvMinMax.w, useClampToBorder, borderFactor);
    }
    if (useUvTransform) uvTemp = (uvTransform * vec3(uvTemp, 1.0)).xy;
    uvTemp = QUANTIZE_UV(uvTemp);
    result = TEXTURE2D(sampler, uvTemp, mipBias);
    if (useClampToBorder) result = mix(borderColor, result, borderFactor);
}
#endmacro

#define SAMPLE_TEXTURE_2D_ARRAY(tex, sampler, uvwIn, useUvTransform, uvTransform, mipBias) {\
    vec2 uvTemp = uvwIn.xy;\
    if (useUvTransform) uvTemp = (uvTransform * vec3(uvTemp, 1.0)).xy;\
    tex = TEXTURE2DARRAY(sampler, vec3(QUANTIZE_UV(uvTemp), uvwIn.z), mipBias);\
}

#define SAMPLE_TEXTURE_3D(tex, sampler, uvwIn, mipBias) {\
    tex = TEXTURE3D(sampler, QUANTIZE_UV(uvwIn), mipBias);\
}

#define SAMPLE_TEXTURE_CUBE(tex, sampler, uvwIn, mipBias) {\
    tex = TEXTURECUBE(sampler, QUANTIZE_UV(uvwIn), mipBias);\
}

#define SAMPLE_DEPTH_TEXTURE_SCREEN_SPACE(tex, sampler, uvIn, useUvTransform, uvTransform) {\
    vec2 uvTemp = uvIn;\
    if (useUvTransform) uvTemp = (uvTransform * vec3(uvTemp, 1.0)).xy;\
    tex = texture(sampler, QUANTIZE_UV(uvTemp)).r;\
}
#define SAMPLE_DEPTH_TEXTURE SAMPLE_DEPTH_TEXTURE_SCREEN_SPACE
#define SAMPLE_DEPTH_TEXTURE_VIEW_SPACE(tex, sampler, uvIn, useUvTransform, uvTransform, projectionTerms) {\
    vec2 uvTemp = uvIn;\
    if (useUvTransform) uvTemp = (uvTransform * vec3(uvTemp, 1.0)).xy;\
    tex = depthScreenToViewSpace(texture(sampler, QUANTIZE_UV(uvTemp)).r, projectionTerms);\
}
#define SAMPLE_DEPTH_TEXTURE_NDC SAMPLE_DEPTH_TEXTURE_VIEW_SPACE


// The declaration macro.  It generates the sampler, its property uniforms and
// the sampling entry points.  Everything is per-name so several textures can
// coexist.
#macro SC_DECLARE_TEXTURE_SAMPLER(NAME)

uniform sampler2D NAME;
uniform vec4 NAME##Size;
uniform mat3 NAME##Transform;
uniform vec4 NAME##UvMinMax;
uniform vec4 NAME##BorderColor;
uniform vec4 NAME##ArrayCount;

#ifndef SC_USE_UV_TRANSFORM_##NAME
#define SC_USE_UV_TRANSFORM_##NAME false
#endif
#ifndef SC_SOFTWARE_WRAP_MODE_U_##NAME
#define SC_SOFTWARE_WRAP_MODE_U_##NAME SOFTWARE_WRAP_MODE_DISABLED
#endif
#ifndef SC_SOFTWARE_WRAP_MODE_V_##NAME
#define SC_SOFTWARE_WRAP_MODE_V_##NAME SOFTWARE_WRAP_MODE_DISABLED
#endif
#ifndef SC_USE_UV_MIN_MAX_##NAME
#define SC_USE_UV_MIN_MAX_##NAME false
#endif
#ifndef SC_USE_CLAMP_TO_BORDER_##NAME
#define SC_USE_CLAMP_TO_BORDER_##NAME false
#endif
#ifndef NAME##UV
#define NAME##UV 0
#endif

#define NAME##Runtime 1
#define NAME##SamplerType sampler2D
#define NAME##SamplerTypeIndex sc_SamplerTypeIndex_sampler2D
#define NAME##Layout sc_TextureRenderingLayout_Regular
#define NAME##HasSwappedViews 0

vec2 NAME##_Uv(vec2 uv)
{
    // Legacy order: software wrap, then min/max, then the UV transform.
    vec2 result = sc_SoftwareWrap(uv, SC_SOFTWARE_WRAP_MODE_U_##NAME, SC_SOFTWARE_WRAP_MODE_V_##NAME);
    #if SC_USE_UV_MIN_MAX_##NAME
    result = clamp(result, NAME##UvMinMax.xy, NAME##UvMinMax.zw);
    #endif
    #if SC_USE_UV_TRANSFORM_##NAME
    result = (NAME##Transform * vec3(result, 1.0)).xy;
    #endif
    return result;
}

vec4 NAME##SampleView(vec2 uv)
{
#ifdef VERTEX_SHADER
    return textureLod(NAME, NAME##_Uv(uv), 0.0);
#else
    return texture(NAME, NAME##_Uv(uv));
#endif
}

#ifdef FRAGMENT_SHADER
vec4 NAME##SampleViewBias(vec2 uv, float bias)
{
    return texture(NAME, NAME##_Uv(uv), bias);
}
#endif

vec4 NAME##SampleViewLevel(vec2 uv, float level)
{
    return textureLod(NAME, NAME##_Uv(uv), level);
}

vec4 NAME##SampleViewIndex(vec2 uv, int viewIndex)
{
    return texture(NAME, NAME##_Uv(uv));
}

#ifdef FRAGMENT_SHADER
vec4 NAME##SampleViewIndexBias(vec2 uv, int viewIndex, float bias)
{
    return texture(NAME, NAME##_Uv(uv), bias);
}
#endif

vec4 NAME##SampleViewIndexLevel(vec2 uv, int viewIndex, float level)
{
    return textureLod(NAME, NAME##_Uv(uv), level);
}

vec4 NAME##SampleLevel(vec2 uv, float level)
{
    return NAME##SampleViewLevel(uv, level);
}

#ifdef FRAGMENT_SHADER
vec4 NAME##SampleBias(vec2 uv, float bias)
{
    return NAME##SampleViewBias(uv, bias);
}
#endif

vec4 NAME##Sample(vec2 uv)
{
    return NAME##SampleView(uv);
}

#endmacro

// Arrays and cubes are less common; the same property surface is provided.
#macro SC_DECLARE_TEXTURE_2D_ARRAY(NAME)
uniform sampler2DArray NAME;
uniform vec4 NAME##Size;
uniform vec4 NAME##ArrayCount;
uniform mat3 NAME##Transform;
#ifndef SC_USE_UV_TRANSFORM_##NAME
#define SC_USE_UV_TRANSFORM_##NAME false
#endif
#define NAME##Runtime 1
#define NAME##SamplerType sampler2DArray
#define NAME##SamplerTypeIndex sc_SamplerTypeIndex_sampler2DArray
vec4 NAME##SampleView(vec3 uvw)
{
    vec3 result = uvw;
    #if SC_USE_UV_TRANSFORM_##NAME
    result.xy = (NAME##Transform * vec3(result.xy, 1.0)).xy;
    #endif
    return texture(NAME, result);
}
vec4 NAME##SampleViewLevel(vec3 uvw, float level)
{
    return textureLod(NAME, uvw, level);
}
vec4 NAME##SampleViewIndex(vec3 uvw, int viewIndex) { return NAME##SampleView(uvw); }
vec4 NAME##SampleViewIndexLevel(vec3 uvw, int viewIndex, float level) { return NAME##SampleViewLevel(uvw, level); }
#endmacro

#macro SC_DECLARE_TEXTURE_CUBE(NAME)
uniform samplerCube NAME;
uniform vec4 NAME##Size;
#define NAME##Runtime 1
vec4 NAME##SampleView(vec3 uvw) { return texture(NAME, uvw); }
vec4 NAME##SampleViewLevel(vec3 uvw, float level) { return textureLod(NAME, uvw, level); }
#endmacro

#macro SC_DECLARE_TEXTURE_3D(NAME)
uniform sampler3D NAME;
uniform vec4 NAME##Size;
uniform vec2 NAME##Depth;
vec4 NAME##SampleView(vec3 uvw) { return texture(NAME, uvw); }
vec4 NAME##SampleViewLevel(vec3 uvw, float level) { return textureLod(NAME, uvw, level); }
#endmacro


// Older Lens shaders declare with DECLARE_TEXTURE and sample with the
// per-name functions generated above.
#macro DECLARE_TEXTURE(NAME)
SC_DECLARE_TEXTURE_SAMPLER(NAME)
#endmacro

#macro DECLARE_TEXTURE_2D_ARRAY(NAME)
SC_DECLARE_TEXTURE_2D_ARRAY(NAME)
#endmacro

#macro DECLARE_TEXTURE_CUBE(NAME)
SC_DECLARE_TEXTURE_CUBE(NAME)
#endmacro

#macro DECLARE_TEXTURE_3D(NAME)
SC_DECLARE_TEXTURE_3D(NAME)
#endmacro

#macro SAMPLE_TEX(NAME, UV, MIP_BIAS)
vec4 NAME##Sample = NAME##SampleView(UV);
#endmacro

#macro SAMPLE_TEX_2D_ARRAY(NAME, UVW, MIP_BIAS)
vec4 NAME##Sample = NAME##SampleView(UVW);
#endmacro

#endif // GLES20STD_TEXTURE
