#pragma once

// CoreProject independently written engine header: std_fs.glsl
//
// Fragment-stage helpers: screen coordinates, the previous colour, blend-mode
// adjustments, stereo discard and the complexity hook.
#ifdef FRAGMENT_SHADER

#include <std.glsl>
#include <std_texture.glsl>

#if !defined(STD_DISABLE_VERTEX_NORMAL) || !defined(STD_DISABLE_VERTEX_TANGENT)
vec3 unpackNormal(sampler2D tex, vec2 coords)
{
    vec3 n = normalize(varNormal);
    #ifdef SC_STD2
    vec3 t = normalize(varTangent.xyz);
    vec3 b = normalize(cross(varNormal, varTangent.xyz) * varTangent.w);
    #else
    vec3 t = normalize(varTangent);
    vec3 b = normalize(cross(varNormal, varTangent) * varBitangentSign);
    #endif
    vec3 sampled = texture(tex, coords).xyz * 2.0 - 1.0;
    return normalize(mat3(t, b, n) * normalize(sampled));
}
#endif

vec2 sc_GetGlobalScreenCoords()
{
    return gl_FragCoord.xy * sc_WindowToViewportTransform.xy + sc_WindowToViewportTransform.zw;
}

vec2 sc_GetViewScreenCoords()
{
    return sc_ScreenCoordsGlobalToView(sc_GetGlobalScreenCoords());
}

vec4 sc_GetFramebufferColor()
{
#ifdef sc_FramebufferFetch
    return gl_LastFragData[0];
#else
    return sc_ScreenTextureSampleView(sc_GetViewScreenCoords());
#endif
}

vec2 getScreenUV() { return sc_GetViewScreenCoords(); }
bool sc_GetGlFrontFacing() { return gl_FrontFacing; }
vec2 getScreenTextureUV() { return sc_GetViewScreenCoords(); }
vec4 getFramebufferColor() { return sc_GetFramebufferColor(); }

vec4 sc_ApplyBlendModeModifications(vec4 color)
{
#if defined(sc_BlendMode_MultiplyOriginal)
    return vec4(mix(vec3(1.0), color.rgb, color.a), color.a);
#elif defined(sc_BlendMode_Screen) || defined(sc_BlendMode_PremultipliedAlphaHardware)
    return vec4(color.rgb * color.a, color.a);
#else
    return color;
#endif
}

void stereoDiscardFragment()
{
#if (sc_StereoRenderingMode == sc_StereoRendering_InstancedClipped) && !sc_StereoRendering_IsClipDistanceEnabled
    if (varClipDistance < 0.0) discard;
#endif
}

#define sc_DiscardStereoFragment() stereoDiscardFragment()

#if defined(sc_ShaderComplexityAnalyzer)
uniform float shaderComplexityValue;
vec4 getPixelRenderingCost() { return vec4(shaderComplexityValue / 255.0, 0.0, 0.0, 1.0); }
#else
vec4 getPixelRenderingCost() { return vec4(0.0); }
#endif

#endif // FRAGMENT_SHADER
